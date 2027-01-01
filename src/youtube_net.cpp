/*
 * Watch Together - YouTube requests over HTTPS (libcurl + OpenSSL from PacBrew).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "youtube_net.hpp"

#include "http.hpp"
#include "platform.hpp"
#include "trace.hpp"
#include "util.hpp"

#include <curl/curl.h>

#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <span>
#include <sys/socket.h>
#include <sys/time.h>

namespace yt
{
namespace
{
constexpr std::size_t max_response = 8u * 1024u * 1024u;

size_t collect(char *data, size_t size, size_t count, void *user)
{
    auto *out = static_cast<std::string *>(user);
    const size_t bytes = size * count;
    if (out->size() + bytes > max_response)
        return 0; // abort oversized responses
    out->append(data, bytes);
    return bytes;
}

// v11 watchdog evidence: the job thread's last logged call was write:ok (the
// TLS close_notify sent to YouTube), then nothing more. Our wrappers cover
// read()/write()/close(); they don't cover recv()/send(). OpenSSL's FreeBSD
// socket BIO uses recv() for reads — so after sending close_notify it blocks
// in recv() waiting for YouTube's close_notify reply, which may never arrive.
// SO_RCVTIMEO caps that recv() (and any other blocking receive on this socket)
// at 5 seconds. The actual API response arrived in ~630ms in every log seen so
// far, so 5 s is a safe timeout for real data and an instant kill for the hang.
// SO_LINGER is kept too (RST on close, skipping TCP FIN wait); belt and braces.
int force_abrupt_close(void *, curl_socket_t socket_fd, curlsocktype) noexcept
{
    const linger abrupt{1, 0};
    (void)setsockopt(socket_fd, SOL_SOCKET, SO_LINGER, &abrupt, sizeof abrupt);
    timeval rcv_timeout{5, 0}; // 5-second cap on any blocking recv()
    (void)setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &rcv_timeout, sizeof rcv_timeout);
    (void)wt::set_nonblocking(socket_fd); // curl's own attempt does nothing in a PS5 app
    return CURL_SOCKOPT_OK;
}

// "https://host[:port]/..." -> host and port (443 default).
bool split_url(const std::string &url, std::string &host, unsigned &port)
{
    const std::size_t scheme = url.find("://");
    if (scheme == std::string::npos)
        return false;
    const std::size_t start = scheme + 3;
    const std::size_t end = url.find_first_of(":/?", start);
    host = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    port = url.compare(0, 5, "http:") == 0 ? 80 : 443;
    if (end != std::string::npos && url[end] == ':')
    {
        unsigned value = 0;
        for (std::size_t i = end + 1; i < url.size() && url[i] >= '0' && url[i] <= '9'; ++i)
            value = value * 10 + static_cast<unsigned>(url[i] - '0');
        if (value > 0 && value < 65536)
            port = value;
    }
    return !host.empty();
}

// Resolves on the calling (large-stack) thread and hands curl the answer, so
// curl never starts its own resolver thread with a default-sized stack.
// Friends may send links, but not to things in the host's home.
bool is_public(std::uint32_t ip)
{
    const std::uint32_t a = ip >> 24, b = ip >> 16 & 255;
    return !(a == 0 || a == 10 || a == 127 || a >= 224 || (a == 100 && b >= 64 && b < 128) ||
             (a == 169 && b == 254) || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) ||
             (a == 192 && b == 0) || (a == 198 && (b == 18 || b == 19)));
}

curl_slist *resolve_for(const std::string &url, std::string &error, bool public_only = false)
{
    std::string host;
    unsigned port = 443;
    if (!split_url(url, host, port))
    {
        error = "Bad address";
        return nullptr;
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *found = nullptr;
    const int rc = getaddrinfo(host.c_str(), nullptr, &hints, &found);
    if (rc != 0 || found == nullptr)
    {
        error = "Could not find " + host + ". Check the PS5's internet connection.";
        trace("net: %s (%s)", error.c_str(), gai_strerror(rc));
        return nullptr;
    }
    const auto *in = reinterpret_cast<const sockaddr_in *>(found->ai_addr);
    const auto *b = reinterpret_cast<const unsigned char *>(&in->sin_addr.s_addr);
    char entry[320];
    std::snprintf(entry, sizeof entry, "%s:%u:%u.%u.%u.%u", host.c_str(), port, b[0], b[1], b[2],
                  b[3]);
    const std::uint32_t ip = ntohl(in->sin_addr.s_addr);
    freeaddrinfo(found);
    if (public_only && !is_public(ip))
    {
        error = "Only the host's PS5 can open links to devices at home";
        return nullptr;
    }
    return curl_slist_append(nullptr, entry);
}

bool post_json(const Config &config, const Client &client, const std::string &body,
               std::string &response, std::string &error)
{
    trace("post: %s client=%s body=%zu bytes", client.url.c_str(), client.name.c_str(),
          body.size());
    curl_slist *resolve = resolve_for(client.url, error);
    if (resolve == nullptr)
        return false;
    CURL *curl = curl_easy_init();
    if (curl == nullptr)
    {
        curl_slist_free_all(resolve);
        error = "Out of memory";
        return false;
    }
    curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve);
    // A fresh CURL* is created and destroyed on every call: there is never a
    // second request to reuse a kept-alive connection for, so do not ask
    // curl to keep one open. This also means curl_easy_cleanup() closes the
    // connection immediately rather than deciding what to do with one it
    // thinks might still be wanted.
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, force_abrupt_close);
    curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    if (!client.client_id.empty())
        headers = curl_slist_append(headers, ("X-YouTube-Client-Name: " + client.client_id).c_str());
    if (!client.client_version.empty())
        headers = curl_slist_append(headers,
                                    ("X-YouTube-Client-Version: " + client.client_version).c_str());
    headers = curl_slist_append(headers, ("Origin: " + config.origin).c_str());

    std::array<char, CURL_ERROR_SIZE> curl_error{};
    response.clear();
    response.reserve(256 * 1024); // avoid repeated reallocation while a reply streams in
    curl_easy_setopt(curl, CURLOPT_URL, client.url.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, client.user_agent.c_str());
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, ""); // gzip/deflate/zstd as built
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 25L);
    curl_easy_setopt(curl, CURLOPT_CAINFO, wt::asset_path("cacert.pem").c_str());
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, config.verify_tls ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, config.verify_tls ? 2L : 0L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, curl_error.data());

    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    trace("post: perform rc=%d http=%ld received=%zu", static_cast<int>(rc), status,
          response.size());
    curl_slist_free_all(headers);
    curl_slist_free_all(resolve);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK)
    {
        error = std::string("Network problem: ") +
                (curl_error[0] != '\0' ? curl_error.data() : curl_easy_strerror(rc));
        return false;
    }
    if (status != 200)
    {
        error = "YouTube answered with error " + wt::num(status);
        return false;
    }
    return true;
}

} // namespace

void net_init() noexcept
{
    static pthread_mutex_t init_lock = PTHREAD_MUTEX_INITIALIZER;
    static bool done = false;
    pthread_mutex_lock(&init_lock);
    if (!done)
    {
        trace("net: curl_global_init start");
        const CURLcode rc = curl_global_init(CURL_GLOBAL_DEFAULT);
        trace("net: curl_global_init rc=%d (%s)", static_cast<int>(rc), curl_version());
        done = true;
    }
    pthread_mutex_unlock(&init_lock);
}

bool load_config(Config &config, std::string &source, std::string &error)
{
    const std::string paths[] = {wt::data_path("youtube.json"), wt::asset_path("youtube.json")};
    std::string first_error;
    for (const std::string &path : paths)
    {
        std::string text;
        if (!wt::read_file(path, text, 64 * 1024))
            continue;
        std::string why;
        if (parse_config(text, config, why))
        {
            source = path;
            trace("config: loaded %s (%zu player clients)", path.c_str(), config.players.size());
            return true;
        }
        trace("config: %s invalid: %s", path.c_str(), why.c_str());
        if (first_error.empty())
            first_error = path + ": " + why;
    }
    error = first_error.empty() ? "The YouTube settings file is missing" : first_error;
    return false;
}

bool search(Config &config, std::string_view query, std::vector<Result> &results,
            std::string &error)
{
    std::string response;
    if (!post_json(config, config.search, search_body(config, query), response, error))
        return false;
    trace("search: parsing %zu bytes", response.size());
    results = parse_search(response, 20);
    int live = 0, unknown = 0;
    for (const Result &r : results)
    {
        live += r.live ? 1 : 0;
        unknown += !r.live && r.length.empty() ? 1 : 0;
    }
    trace("search: %zu results from %zu bytes, %d live, %d without a length, format %s",
          results.size(), response.size(), live, unknown,
          response.find("\"lockupViewModel\"") == std::string::npos ? "old" : "new or mixed");
    if (results.empty())
    {
        error = "No videos found";
        return false;
    }
    config.visitor_data = parse_visitor_data(response);
    trace("search: visitor_data=%s", config.visitor_data.empty() ? "(none)" : "(present)");
    return true;
}

// The video as a list of pieces. YouTube cuts the plain files off after about a minute for some
// visitors (error 403); this way, the one its own players use, goes on to the end.
static void use_pieces(const Config &config, const Client &client, const PlayerInfo &info,
                       Choice &choice)
{
    if (info.status != "OK" || info.hls.empty() || info.duration_ms <= 0)
        return;
    constexpr std::size_t most = 24 * 1024 * 1024; // a day of video
    std::string manifest, video_url, audio_url, video, audio;
    int height = 0;
    Playlist pictures, sound;
    if (!download(info.hls, manifest, most, config.verify_tls, client.user_agent) ||
        !pick_hls(manifest, config.max_height, video_url, audio_url, height) ||
        !download(video_url, video, most, config.verify_tls, client.user_agent) ||
        !download(audio_url, audio, most, config.verify_tls, client.user_agent) ||
        !pictures.parse(std::move(video), ".ts") || !sound.parse(std::move(audio), ".aac"))
    {
        trace("resolve: no usable list of pieces, %s", choice.ok ? "using the files" : "nothing left");
        return;
    }
    trace("resolve: %dp in %d pieces", height, pictures.count());
    choice.ok = true;
    choice.why.clear();
    choice.height = height;
    if (choice.duration_ms <= 0)
        choice.duration_ms = info.duration_ms;
    choice.video_list = SharedList{std::move(pictures)};
    choice.audio_list = SharedList{std::move(sound)};
}

bool resolve(Config &config, std::string_view video_id, Choice &choice, std::string &user_agent,
             std::string &error)
{
    if (config.visitor_data.empty())
    {
        // YouTube hands every new visitor an id and expects it back. A search is
        // the usual way to get one; someone who joins a room never made one.
        std::vector<Result> unused;
        std::string why;
        (void)search(config, "music", unused, why);
    }
    for (const Client &client : config.players)
    {
        std::string response, why;
        if (!post_json(config, client, player_body(client, video_id, config.visitor_data), response,
                       why))
        {
            error = why;
            continue;
        }
        PlayerInfo info;
        if (!parse_player(response, info))
        {
            error = info.reason;
            continue;
        }
        choice = choose(info, config.max_height);
        trace("resolve: %s status=%s formats=%zu -> %s", client.name.c_str(), info.status.c_str(),
              info.adaptive.size(), choice.ok ? "ok" : choice.why.c_str());
        use_pieces(config, client, info, choice);
        if (choice.ok)
        {
            user_agent = client.user_agent;
            return true;
        }
        error = choice.why;
    }
    if (error.empty())
        error = "No YouTube player is configured";
    return false;
}

/* ---- media ranges ---- */
struct RangeFetcher::State
{
    CURL *curl = nullptr;
    curl_slist *resolve = nullptr;
    std::uint8_t *out = nullptr;
    std::size_t capacity = 0;
    std::size_t got = 0;
    const std::atomic<bool> *stop = nullptr;
    bool link = false, public_only = false;
    std::string host; // of whole(), which may change from file to file
    bool (*take)(void *, const char *, std::size_t) = nullptr;
    void *user = nullptr;
};

namespace
{
size_t into_buffer(char *data, size_t size, size_t count, void *user)
{
    auto *s = static_cast<RangeFetcher::State *>(user);
    const size_t bytes = size * count;
    if (bytes > s->capacity - s->got)
        return 0;
    __builtin_memcpy(s->out + s->got, data, bytes);
    s->got += bytes;
    return bytes;
}
size_t hand_over(char *data, size_t size, size_t count, void *user)
{
    auto *s = static_cast<RangeFetcher::State *>(user);
    s->got += size * count;
    return s->take(s->user, data, size * count) ? size * count : 0;
}
int check_stop(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return static_cast<RangeFetcher::State *>(user)->stop->load() ? 1 : 0;
}
} // namespace

RangeFetcher::RangeFetcher() : s_{new State}
{
}

RangeFetcher::~RangeFetcher()
{
    if (s_->curl != nullptr)
        curl_easy_cleanup(s_->curl);
    curl_slist_free_all(s_->resolve);
    delete s_;
}

void RangeFetcher::for_link(bool public_only, bool fresh)
{
    s_->link = true;
    s_->public_only = public_only;
    if (!fresh)
        return;
    if (s_->curl != nullptr)
        curl_easy_cleanup(s_->curl);
    s_->curl = nullptr;
    curl_slist_free_all(s_->resolve);
    s_->resolve = nullptr;
}

long RangeFetcher::fetch(const std::string &url, const std::string &user_agent, bool verify_tls,
                         std::int64_t offset, std::uint8_t *out, std::size_t bytes,
                         const std::atomic<bool> &stop, std::string &error)
{
    if (s_->curl == nullptr)
    {
        s_->resolve = resolve_for(url, error, s_->public_only);
        if (s_->resolve == nullptr)
            return 0;
        s_->curl = curl_easy_init();
        if (s_->curl == nullptr)
            return 0;
    }
    CURL *curl = s_->curl; // kept, so the connection is reused for the next range
    s_->out = out;
    s_->capacity = bytes;
    s_->got = 0;
    s_->stop = &stop;
    const std::string range =
        wt::num(offset) + "-" + wt::num(offset + static_cast<std::int64_t>(bytes) - 1);
    curl_easy_setopt(curl, CURLOPT_RESOLVE, s_->resolve);
    curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, force_abrupt_close);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, s_->link ? 0L : 1L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1000L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 8L);
    curl_easy_setopt(curl, CURLOPT_CAINFO, wt::asset_path("cacert.pem").c_str());
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, verify_tls ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, verify_tls ? 2L : 0L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, into_buffer);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, s_);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, check_stop);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, s_);
    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (rc == CURLE_OK && status == 206 && s_->got == bytes)
        return 206;
    if (!stop.load())
    {
        trace("media: range %s failed: curl=%d http=%ld got=%zu", range.c_str(),
              static_cast<int>(rc), status, s_->got);
        error = status >= 400 ? (s_->link ? "The video stopped coming (error " : "YouTube stopped the stream (error ") + wt::num(status) + ")"
                              : std::string("Network problem: ") + curl_easy_strerror(rc);
    }
    // Start the next try from a clean connection and a fresh address.
    curl_easy_cleanup(curl);
    s_->curl = nullptr;
    curl_slist_free_all(s_->resolve);
    s_->resolve = nullptr;
    return status >= 400 ? status : 0;
}

namespace
{
struct Look
{
    std::size_t got = 0;
    std::int64_t total = -1;
    const std::atomic<bool> *stop = nullptr;
};
size_t look_header(char *data, size_t size, size_t count, void *user)
{
    auto *look = static_cast<Look *>(user);
    std::string line(data, size * count);
    for (char &c : line)
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    if (line.compare(0, 14, "content-range:") == 0)
        if (const std::size_t at = line.find('/'); at != std::string::npos)
        {
            std::int64_t n = 0;
            for (std::size_t i = at + 1; i < line.size() && line[i] >= '0' && line[i] <= '9'; ++i)
                n = n < 1000000000000000 ? n * 10 + (line[i] - '0') : n;
            look->total = n;
        }
    return size * count;
}
size_t look_body(char *, size_t size, size_t count, void *user)
{
    auto *look = static_cast<Look *>(user);
    look->got += size * count;
    return look->got > 64 * 1024 ? 0 : size * count; // enough seen: it sends the whole file
}
int look_stop(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return static_cast<Look *>(user)->stop->load() ? 1 : 0;
}
} // namespace

long RangeFetcher::whole(const std::string &url, const std::string &user_agent, bool verify_tls,
                         bool (*take)(void *, const char *, std::size_t), void *user,
                         const std::atomic<bool> &stop, std::string &error)
{
    std::string host;
    unsigned port = 0;
    if (!split_url(url, host, port))
    {
        error = "Bad address";
        return 0;
    }
    if (s_->curl == nullptr || host != s_->host)
    {
        if (s_->curl != nullptr)
            curl_easy_cleanup(s_->curl);
        s_->curl = nullptr;
        curl_slist_free_all(s_->resolve);
        s_->resolve = resolve_for(url, error);
        if (s_->resolve == nullptr || (s_->curl = curl_easy_init()) == nullptr)
            return 0;
        s_->host = host;
    }
    CURL *curl = s_->curl; // kept, so the connection is reused for the next file
    s_->got = 0;
    s_->stop = &stop;
    s_->take = take;
    s_->user = user;
    curl_easy_setopt(curl, CURLOPT_RESOLVE, s_->resolve);
    curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, force_abrupt_close);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1000L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 8L);
    curl_easy_setopt(curl, CURLOPT_CAINFO, wt::asset_path("cacert.pem").c_str());
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, verify_tls ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, verify_tls ? 2L : 0L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, hand_over);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, s_);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, check_stop);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, s_);
    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (rc == CURLE_OK && status == 200)
        return 200;
    if (!stop.load() && rc != CURLE_WRITE_ERROR) // that one is `take` saying no
    {
        trace("media: a piece failed: curl=%d http=%ld got=%zu", static_cast<int>(rc), status,
              s_->got);
        error = status >= 400 ? "YouTube stopped the stream (error " + wt::num(status) + ")"
                              : std::string("Network problem: ") + curl_easy_strerror(rc);
    }
    curl_easy_cleanup(curl);
    s_->curl = nullptr;
    return status >= 400 ? status : 0;
}

bool open_link(const std::string &link, bool public_only, Link &out, std::string &error,
               const std::atomic<bool> &stop)
{
    std::string url = link;
    while (!url.empty() && static_cast<unsigned char>(url.back()) <= ' ')
        url.pop_back();
    while (!url.empty() && static_cast<unsigned char>(url.front()) <= ' ')
        url.erase(0, 1);
    if (url.find("://") == std::string::npos)
        url = "https://" + url;
    for (int hop = 0; hop < 6 && !stop.load(); ++hop)
    {
        std::string host;
        unsigned port = 0;
        if ((url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) ||
            !split_url(url, host, port) || host.find('@') != std::string::npos)
        {
            error = "That is not a web address";
            return false;
        }
        curl_slist *resolve = resolve_for(url, error, public_only);
        if (resolve == nullptr)
            return false;
        CURL *curl = curl_easy_init();
        Look look;
        look.stop = &stop;
        curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve);
        curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
        curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, force_abrupt_close);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_RANGE, "0-1023");
        curl_easy_setopt(curl, CURLOPT_USERAGENT, link_agent);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 12L);
        curl_easy_setopt(curl, CURLOPT_CAINFO, wt::asset_path("cacert.pem").c_str());
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, look_header);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &look);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, look_body);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &look);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, look_stop);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &look);
        const CURLcode rc = curl_easy_perform(curl);
        long status = 0;
        const char *next = nullptr, *type = nullptr;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &next);
        curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &type);
        const std::string to = next != nullptr ? next : "", kind = type != nullptr ? type : "";
        curl_easy_cleanup(curl);
        curl_slist_free_all(resolve);
        trace("link: curl=%d http=%ld type=%s size=%lld", static_cast<int>(rc), status, kind.c_str(),
              static_cast<long long>(look.total));
        if (status >= 300 && status < 400 && !to.empty())
        {
            url = to;
            continue;
        }
        if (status == 0)
            error = std::string("That site did not answer: ") + curl_easy_strerror(rc);
        else if (status == 401 || status == 403)
            error = "That site does not allow this link to be opened";
        else if (status == 404 || status == 410)
            error = "There is nothing at that link (any more)";
        else if (status >= 400)
            error = "That site answered with error " + wt::num(status);
        else if (kind.find("text/") == 0)
            error = "That link opens a web page, not a video file";
        else if (kind.find("mpegurl") != std::string::npos || kind.find("dash+xml") != std::string::npos)
            error = "That link is a stream list (.m3u8), which cannot be played yet";
        else if (status != 206 || look.total <= 0)
            error = "That site does not let videos be watched while they download";
        else
        {
            out.url = url;
            out.host = host;
            out.size = look.total;
            std::string path = url.substr(0, url.find_first_of("?#"));
            out.name = wt::clean_text(wt::url_decode(path.substr(path.rfind('/') + 1)), 100);
            if (out.name.empty())
                out.name = host;
            return true;
        }
        return false;
    }
    if (error.empty())
        error = "That link keeps sending us elsewhere";
    return false;
}

bool download(const std::string &url, std::string &out, std::size_t max_bytes, bool verify_tls,
              const std::string &user_agent)
{
    std::string error;
    curl_slist *resolve = resolve_for(url, error);
    if (resolve == nullptr)
        return false;
    CURL *curl = curl_easy_init();
    out.clear();
    curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve);
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, force_abrupt_close);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    if (!user_agent.empty())
    {
        curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());
        curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    }
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE, static_cast<long>(max_bytes));
    curl_easy_setopt(curl, CURLOPT_CAINFO, wt::asset_path("cacert.pem").c_str());
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, verify_tls ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, verify_tls ? 2L : 0L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out);
    const CURLcode rc = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    curl_slist_free_all(resolve);
    return rc == CURLE_OK && out.size() <= max_bytes;
}
} // namespace yt
