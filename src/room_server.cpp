/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "room_server.hpp"

#include "http.hpp"
#include "json.hpp"
#include "media.hpp"
#include "room_code.hpp"
#include "trace.hpp"
#include "youtube_net.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdlib>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace wt
{
namespace
{
constexpr std::size_t max_request = 48 * 1024; // a photo of a friend, as text
constexpr std::size_t max_conns = 48;
constexpr std::size_t spare_conns = 10;
constexpr std::int64_t long_poll_ms = 15000;
constexpr int fails_per_minute = 20; // wrong room keys, all visitors together

std::string query_value(std::string_view query, std::string_view name)
{
    while (!query.empty())
    {
        const std::size_t amp = query.find('&');
        const std::string_view pair = query.substr(0, amp);
        if (pair.size() > name.size() && pair.substr(0, name.size()) == name &&
            pair[name.size()] == '=')
            return url_decode(pair.substr(name.size() + 1));
        if (amp == std::string_view::npos)
            break;
        query.remove_prefix(amp + 1);
    }
    return {};
}

// The value of a header; `name` is "\r\n<name in small letters>:".
std::string_view header_value(std::string_view head, std::string_view name)
{
    for (std::size_t i = 0; i + name.size() < head.size(); ++i)
    {
        std::size_t k = 0;
        while (k < name.size())
        {
            const char c = head[i + k];
            if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != name[k])
                break;
            ++k;
        }
        if (k < name.size())
            continue;
        i += k;
        while (i < head.size() && head[i] == ' ')
            ++i;
        return head.substr(i, head.find("\r\n", i) - i);
    }
    return {};
}

// Reads digits from the front. -1 when there are none.
std::int64_t take_number(std::string_view &s)
{
    std::int64_t v = -1;
    while (!s.empty() && s[0] >= '0' && s[0] <= '9')
    {
        v = v < 0 ? 0 : v;
        v = v < 100000000000000000 ? v * 10 + (s[0] - '0') : v;
        s.remove_prefix(1);
    }
    return v;
}

long header_length(std::string_view head)
{
    std::string_view v = header_value(head, "\r\ncontent-length:");
    const std::int64_t n = take_number(v);
    return n < 0 ? 0 : n > 100000000 ? 100000000 : static_cast<long>(n);
}

bool file_info(int number, Video &out)
{
    MediaFile f;
    if (!media().get(number, f))
        return false;
    out.title = f.title;
    out.by = f.from;
    out.size = f.size;
    out.type = media_type(f.url.empty() ? f.path : f.title);
    return true;
}

// Looks at a link and gives it a number friends can ask for.
std::string open_for_room(const std::string &link, bool trusted, const std::atomic<bool> &stop,
                          std::string &error)
{
    yt::Link found;
    if (!yt::open_link(link, !trusted, found, error, stop))
        return {};
    MediaFile f;
    f.title = found.name;
    f.from = found.host;
    f.url = found.url;
    f.link = link;
    f.public_only = !trusted;
    f.size = found.size;
    const int n = media().add(f);
    if (n == 0)
    {
        error = "Too many files in this room";
        return {};
    }
    return "{\"id\":" + json_quote(media_id(n)) + ",\"title\":" + json_quote(f.title) +
           ",\"by\":" + json_quote(f.from) + ",\"size\":" + num(f.size) + "}";
}

std::string error_json(std::string_view text)
{
    return "{\"error\":" + json_quote(text) + "}";
}
} // namespace

bool RoomServer::open_listener(int port)
{
#ifdef __linux__
    if (std::getenv("WT_NO_LISTEN") != nullptr) // tests: refuse like a PS5
    {
        errno = EACCES;
        return false;
    }
#endif
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    const int on = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_port = htons(static_cast<std::uint16_t>(port));
    at.sin_addr.s_addr = htonl(loopback_ ? INADDR_LOOPBACK : INADDR_ANY);
    if (bind(fd, reinterpret_cast<sockaddr *>(&at), sizeof at) != 0 || listen(fd, 16) != 0)
    {
        const int why = errno;
        close(fd);
        errno = why;
        return false;
    }
    set_nonblocking(fd);
    listen_fd_ = fd;
    port_ = port;
    return true;
}

bool RoomServer::start(std::string key, std::string page, Search search, bool loopback_only)
{
    stop();
    key_ = std::move(key);
    page_ = std::move(page);
    search_ = search;
    loopback_ = loopback_only;
    room_ = Room{};
    room_.set_files(file_info);
    fails_ = 0;
    unsigned char raw[16];
    if (key_.empty() || !random_bytes(raw, sizeof raw))
    {
        trace("server: no random numbers, so no safe room code");
        return false;
    }
    host_secret_.clear();
    for (const unsigned char b : raw)
        host_secret_.push_back(static_cast<char>('a' + (b & 15)));
    for (int i = 0; i < 16 && listen_fd_ < 0; ++i)
        open_listener(port_base + i);
    use_gateway_ = listen_fd_ < 0;
    if (use_gateway_)
    {
        trace("server: could not listen (errno %d), using the helper", errno);
        if (!gateway_.open(port_base, 16))
            return false;
        port_ = gateway_.port();
    }
    trace("server: listening on port %d", port_);
    if (!media().start())
        trace("server: no memory for files; only YouTube will work");
    stop_.store(false);
    return thread_.start(thread_entry, this, 512 * 1024) &&
           search_thread_.start(search_entry, this, 1024 * 1024);
}

void RoomServer::stop()
{
    stop_.store(true);
    thread_.join();
    search_thread_.join();
    media().stop();
    if (listen_fd_ >= 0)
        close(listen_fd_);
    listen_fd_ = -1;
    gateway_.close();
    searches_.clear();
}

// Enough open connections for the next friends to arrive on.
void RoomServer::keep_spares(std::int64_t now)
{
    std::size_t spares = 0;
    for (const Conn &c : conns_)
        spares += c.spare ? 1 : 0;
    while (spares < spare_conns && conns_.size() < max_conns + spare_conns && now >= retry_spare_)
    {
        Conn c;
        c.fd = gateway_.connect_spare();
        c.opened = now;
        c.spare = true;
        if (c.fd < 0)
        {
            trace("server: no connection to the helper (errno %d)", errno);
            retry_spare_ = now + 500;
            return;
        }
        conns_.push_back(c);
        ++spares;
    }
}

void *RoomServer::thread_entry(void *self)
{
    static_cast<RoomServer *>(self)->run();
    return nullptr;
}

void *RoomServer::search_entry(void *self)
{
    static_cast<RoomServer *>(self)->run_search();
    return nullptr;
}

void RoomServer::run_search()
{
    while (!stop_.load())
    {
        int id = 0;
        bool link = false, trusted = false;
        std::string query;
        {
            Lock lock{search_lock_};
            for (const SearchJob &job : searches_)
                if (job.status == 0)
                {
                    id = job.id;
                    query = job.query;
                    link = job.link;
                    trusted = job.trusted;
                    break;
                }
        }
        if (id == 0)
        {
            sleep_ms(30);
            continue;
        }
        std::string error;
        std::string results = link                 ? open_for_room(query, trusted, stop_, error)
                              : search_ != nullptr ? search_(query, error)
                                                   : std::string{};
        Lock lock{search_lock_};
        for (SearchJob &job : searches_)
            if (job.id == id)
            {
                job.status = results.empty() ? 502 : 200;
                job.reply = results.empty()
                                ? error_json(error.empty() ? "Search is not available" : error)
                              : link ? results
                                     : "{\"results\":" + results + "}";
            }
    }
}

void RoomServer::respond(Conn &c, int status, std::string_view type, std::string_view body,
                         bool keep)
{
    const char *reason = status == 200 ? "OK" : "Error";
    c.out = "HTTP/1.1 " + num(status) + " " + reason + "\r\nContent-Type: " + std::string(type) +
            "\r\nContent-Length: " + num(static_cast<std::int64_t>(body.size())) +
            "\r\nCache-Control: " + (keep ? "private, max-age=86400" : "no-store") +
            "\r\nX-Content-Type-Options: nosniff\r\n"
            "Referrer-Policy: strict-origin-when-cross-origin\r\nX-Frame-Options: DENY\r\n"
            "Connection: close\r\n\r\n";
    c.out += body;
    c.sent = 0;
    c.done = true;
    c.waiting_member = 0;
    c.search = 0;
}

// Starts sending a file, or the part a browser asks for, as web servers do.
void RoomServer::send_file(Conn &c, std::string_view head, int number, std::int64_t now)
{
    Video v;
    if (!file_info(number, v))
        return json(c, 404, error_json("That file is no longer shared"));
    std::int64_t from = 0, to = v.size - 1;
    std::string_view range = header_value(head, "\r\nrange:");
    const bool part = range.substr(0, 6) == "bytes=";
    if (part)
    {
        range.remove_prefix(6);
        const std::int64_t a = take_number(range);
        if (!range.empty() && range[0] == '-')
            range.remove_prefix(1);
        const std::int64_t b = take_number(range);
        if (a < 0) // the last b bytes
            from = b < 0 || b > v.size ? 0 : v.size - b;
        else
        {
            from = a;
            to = b >= 0 && b < to ? b : to;
        }
    }
    if (from > to)
    {
        c.out = "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" + num(v.size) +
                "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        c.sent = 0;
        c.done = true;
        return;
    }
    c.out = std::string("HTTP/1.1 ") + (part ? "206 Partial Content" : "200 OK") +
            "\r\nContent-Type: " + v.type + "\r\nContent-Length: " + num(to - from + 1) +
            "\r\nAccept-Ranges: bytes\r\n";
    if (part)
        c.out += "Content-Range: bytes " + num(from) + "-" + num(to) + "/" + num(v.size) + "\r\n";
    c.out += "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
             "Connection: close\r\n\r\n";
    c.sent = 0;
    c.file = number;
    c.at = from;
    c.end = to + 1;
    c.moved = now;
}

void RoomServer::pump(Conn &c, std::int64_t now)
{
    for (int i = 0; i < 6 && c.fd >= 0; ++i)
    {
        bool over = false;
        if (c.sent >= c.out.size())
        {
            c.sent = 0;
            c.out.clear();
            if (c.at < c.end)
            {
                std::size_t want = 256 * 1024;
                if (c.end - c.at < static_cast<std::int64_t>(want))
                    want = static_cast<std::size_t>(c.end - c.at);
                c.out.resize(want);
                std::size_t got = 0;
                const Media::Got how = media().copy(c.file, c.at, c.out.data(), want, got);
                c.out.resize(got);
                c.at += static_cast<std::int64_t>(got);
                over = how == Media::Got::bad;
                if (how == Media::Got::wait)
                    break;
            }
            else
                over = true;
        }
        if (!over)
        {
            const auto n = send(c.fd, c.out.data() + c.sent, c.out.size() - c.sent,
                                MSG_NOSIGNAL | MSG_DONTWAIT);
            if (n > 0)
            {
                c.sent += static_cast<std::size_t>(n);
                c.moved = now;
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                break;
        }
        close(c.fd);
        c.fd = -1;
    }
    // A paused phone may keep its connection a while, but not for ever.
    if (c.fd >= 0 && now - c.moved > 10 * 60 * 1000)
    {
        close(c.fd);
        c.fd = -1;
    }
}

void RoomServer::handle(Conn &c)
{
    const std::size_t head_end = c.in.find("\r\n\r\n");
    if (head_end == std::string::npos)
        return;
    const std::string_view head{c.in.data(), head_end};
    const long length = header_length(head);
    if (length > static_cast<long>(max_request))
        return json(c, 413, error_json("Too large"));
    if (c.in.size() < head_end + 4 + static_cast<std::size_t>(length))
        return;
    if (stop_.load())
        return json(c, 410, error_json("The host closed the room"));
    const std::string_view body{c.in.data() + head_end + 4, static_cast<std::size_t>(length)};
    const std::string_view line = head.substr(0, head.find("\r\n"));
    const std::size_t s1 = line.find(' ');
    const std::size_t s2 = s1 == std::string_view::npos ? s1 : line.find(' ', s1 + 1);
    if (s2 == std::string_view::npos)
        return json(c, 400, error_json("Bad request"));
    const std::string_view method = line.substr(0, s1);
    const std::string_view target = line.substr(s1 + 1, s2 - s1 - 1);
    const std::size_t mark = target.find('?');
    const std::string_view path = target.substr(0, mark);
    const std::string_view query =
        mark == std::string_view::npos ? std::string_view{} : target.substr(mark + 1);
    const std::int64_t now = mono_ms();

    if (method == "GET" && path == "/")
        return respond(c, 200, "text/html; charset=utf-8", page_);
    if (method == "GET" && path == "/avatars.jpg" && !gallery_.empty())
        return respond(c, 200, "image/jpeg", gallery_, true);
    if (method == "GET" && path == "/over.jpg" && !over_.empty())
        return respond(c, 200, "image/jpeg", over_, true);

    if (method == "POST" && path == "/api/join")
    {
        if (now - fail_window_ > 60000)
        {
            fail_window_ = now;
            fails_ = 0;
        }
        if (fails_ >= fails_per_minute)
            return json(c, 429, error_json("Too many wrong codes. Wait a minute."));
        mini_json::Document d;
        const bool ok = d.parse(body);
        const std::string secret = ok ? d.str(d.get(d.root(), "host")) : std::string{};
        const bool host = !secret.empty() && secret == host_secret_;
        if (!ok || (!host && clean_room_key(d.str(d.get(d.root(), "key"))) != key_))
        {
            ++fails_;
            return json(c, 403, error_json("That room code is not right"));
        }
        // Someone who lost the connection comes back as themselves.
        Member *old = room_.find(d.str(d.get(d.root(), "token")));
        const bool back = old != nullptr;
        if (back)
            room_.leave(old->id, now, Room::Exit::reconnecting);
        const Member *m = room_.join(d.str(d.get(d.root(), "name")),
                                     d.str(d.get(d.root(), "kind")), host, now, back,
                                     d.str(d.get(d.root(), "pic")),
                                     from_base64(d.str(d.get(d.root(), "photo"))));
        if (m == nullptr)
            return json(c, 409, error_json("This room is full"));
        return json(c, 200, "{\"token\":" + json_quote(m->token) +
                                ",\"state\":" + room_.state_json(m->id, now) + "}");
    }

    Member *me = room_.find(query_value(query, "t"));
    if (me == nullptr)
        return json(c, path.substr(0, 5) == "/api/" ? 401 : 404, error_json("Not in this room"));
    room_.heard(me->id, now);

    if (method == "GET" && path == "/api/state")
    {
        int since = 0;
        for (const char ch : query_value(query, "since"))
            since = ch >= '0' && ch <= '9' && since < 100000000 ? since * 10 + (ch - '0') : since;
        if (since != room_.seq())
            return json(c, 200, room_.state_json(me->id, now));
        c.waiting_member = me->id;
        c.since = since;
        c.deadline = now + long_poll_ms;
        return;
    }
    if (method == "GET" && path.substr(0, 7) == "/media/")
    {
        std::string_view rest = path.substr(7);
        return send_file(c, head, static_cast<int>(take_number(rest) & 0x7FFFFFFF), now);
    }
    if (method == "GET" && path.substr(0, 7) == "/photo/")
    {
        std::string_view rest = path.substr(7);
        const std::string *jpeg = room_.photo(static_cast<int>(take_number(rest) & 0x7FFFFFFF));
        return jpeg != nullptr ? respond(c, 200, "image/jpeg", *jpeg, true)
                               : json(c, 404, error_json("No such picture"));
    }
    if (method == "POST" && path == "/api/open")
    {
        mini_json::Document d;
        const std::string link = d.parse(body) ? d.str(d.get(d.root(), "url")) : std::string{};
        if (link.empty() || link.size() > 4000)
            return json(c, 400, error_json("Paste a link first"));
        Lock lock{search_lock_};
        if (searches_.size() >= 4)
            return json(c, 429, error_json("The PS5 is busy. Try again."));
        SearchJob job;
        job.id = next_search_;
        job.query = link;
        job.link = true;
        job.trusted = me->host;
        searches_.push_back(job);
        c.search = next_search_++;
        return;
    }
    if (method == "GET" && path == "/api/time")
        return json(c, 200, "{\"now\":" + num(now) + "}");
    if (method == "GET" && path == "/api/search")
    {
        const std::string q = clean_text(query_value(query, "q"), 100);
        if (q.empty())
            return json(c, 400, error_json("Type something to search for"));
        Lock lock{search_lock_};
        if (searches_.size() >= 4)
            return json(c, 429, error_json("Search is busy. Try again."));
        SearchJob job;
        job.id = next_search_;
        job.query = q;
        searches_.push_back(job);
        c.search = next_search_++;
        return;
    }
    if (method == "POST" && path == "/api/cmd")
    {
        std::string error;
        if (!room_.command(me->id, body, now, error))
            return json(c, 409, error_json(error));
        return json(c, 200, "{\"ok\":true}");
    }
    if (method == "POST" && path == "/api/leave")
    {
        room_.leave(me->id, now);
        return json(c, 200, "{\"ok\":true}");
    }
    json(c, 404, error_json("Not found"));
}

void RoomServer::run()
{
    std::vector<pollfd> polls;
    std::int64_t retry_listen = 0;
    std::int64_t closing_at = 0;
    for (;;)
    {
        const std::int64_t before = mono_ms();
        // Stay a moment after closing: a friend's app may be between two
        // requests, and would otherwise keep trying to reach a closed room.
        if (stop_.load() && closing_at == 0)
            closing_at = before;
        if (closing_at != 0 && before - closing_at > 700)
            break;
        if (use_gateway_)
        {
            if (!gateway_.running() && closing_at == 0 && before >= retry_listen)
            {
                // Same port, so codes still work.
                if (!gateway_.open(port_, 1))
                    retry_listen = mono_ms() + 1000;
            }
            if (gateway_.running() && closing_at == 0)
                keep_spares(mono_ms());
        }
        else if (listen_fd_ < 0 && before >= retry_listen)
        {
            // Rest mode closes sockets; come back on the same port so codes still work.
            if (!open_listener(port_))
                retry_listen = before + 1000;
            else
                trace("server: listening again on port %d", port_);
        }
        polls.clear();
        polls.push_back({listen_fd_, POLLIN, 0});
        for (const Conn &c : conns_)
            polls.push_back({c.fd, static_cast<short>(c.done || (c.file != 0 && c.sent < c.out.size()) ? POLLOUT : POLLIN), 0});
        const int ready = poll(polls.data(), static_cast<nfds_t>(polls.size()), 25);
        const std::int64_t now = mono_ms();

        if (ready > 0 && (polls[0].revents & (POLLERR | POLLNVAL | POLLHUP)) != 0)
        {
            close(listen_fd_);
            listen_fd_ = -1;
        }
        // Existing connections first: polls[i + 1] matches conns_[i].
        for (std::size_t i = 0; i < conns_.size(); ++i)
        {
            Conn &c = conns_[i];
            // Look even without news from poll(), which can miss some on a PS5.
            if (!c.done && c.fd >= 0)
            {
                char buffer[4096];
                const auto n = recv(c.fd, buffer, sizeof buffer, MSG_DONTWAIT);
                if (n > 0)
                {
                    if (c.spare)
                    {
                        c.spare = false; // a friend is on it now
                        c.opened = now;
                    }
                    c.in.append(buffer, static_cast<std::size_t>(n));
                    if (c.in.size() > max_request + 4096)
                        json(c, 413, error_json("Too large"));
                    else if (c.waiting_member == 0 && c.search == 0 && c.file == 0)
                        handle(c);
                }
                else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
                {
                    if (c.waiting_member != 0)
                        room_.connection_broke(c.waiting_member, now);
                    close(c.fd);
                    c.fd = -1;
                }
            }
        }
        if (listen_fd_ >= 0 && ready > 0 && (polls[0].revents & POLLIN) != 0)
            for (int once = 0; once < 1; ++once) // the next one wakes poll() again
            {
                const int fd = accept(listen_fd_, nullptr, nullptr);
                if (fd < 0)
                    break;
                if (conns_.size() >= max_conns)
                {
                    close(fd);
                    break;
                }
                const int on = 1;
                (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
#ifdef SO_NOSIGPIPE
                (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
                set_nonblocking(fd);
                Conn c;
                c.fd = fd;
                c.opened = now;
                conns_.push_back(c);
            }

        room_.tick(now);

        for (Conn &c : conns_)
        {
            if (c.fd < 0)
                continue;
            if (closing_at != 0 && !c.done && (c.waiting_member != 0 || c.search != 0))
            {
                json(c, 410, error_json("The host closed the room"));
                c.waiting_member = 0;
            }
            if (!c.done && c.waiting_member != 0 && (c.since != room_.seq() || now >= c.deadline))
            {
                bool here = false;
                for (const Member &m : room_.members())
                    here = here || m.id == c.waiting_member;
                if (here)
                    json(c, 200, room_.state_json(c.waiting_member, now));
                else
                    json(c, 401, error_json("Not in this room"));
            }
            if (!c.done && c.search != 0)
            {
                Lock lock{search_lock_};
                for (std::size_t i = 0; i < searches_.size(); ++i)
                    if (searches_[i].id == c.search && searches_[i].status != 0)
                    {
                        json(c, searches_[i].status, searches_[i].reply);
                        searches_.erase(searches_.begin() + static_cast<std::ptrdiff_t>(i));
                        break;
                    }
            }
            if (c.file != 0)
                pump(c, now);
            else if (c.done)
            {
                const auto n =
                    send(c.fd, c.out.data() + c.sent, c.out.size() - c.sent,
                         MSG_NOSIGNAL | MSG_DONTWAIT);
                if (n > 0)
                    c.sent += static_cast<std::size_t>(n);
                const bool failed =
                    n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR;
                if (failed || c.sent >= c.out.size())
                {
                    close(c.fd);
                    c.fd = -1;
                }
            }
            else if (!c.spare && c.waiting_member == 0 && c.search == 0 && now - c.opened > 10000)
            {
                close(c.fd); // never finished its request
                c.fd = -1;
            }
        }
        for (std::size_t i = conns_.size(); i-- > 0;)
            if (conns_[i].fd < 0)
            {
                // Drop the search of someone who hung up, or the slot leaks.
                if (conns_[i].search != 0)
                {
                    Lock lock{search_lock_};
                    for (std::size_t k = searches_.size(); k-- > 0;)
                        if (searches_[k].id == conns_[i].search)
                            searches_.erase(searches_.begin() + static_cast<std::ptrdiff_t>(k));
                }
                conns_.erase(conns_.begin() + static_cast<std::ptrdiff_t>(i));
            }
    }
    for (const Conn &c : conns_)
        close(c.fd);
    conns_.clear();
}
} // namespace wt
