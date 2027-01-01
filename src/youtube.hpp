/*
 * Watch Together - YouTube search and stream selection (no network code here).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Talks to YouTube's internal "InnerTube" API the way public tools such as
 * yt-dlp do. Everything YouTube-specific that tends to change (endpoints,
 * client names/versions, user agents, request context) lives in a JSON config
 * file so it can be replaced without rebuilding:
 *   /data/watch-together/youtube.json   (optional override, e.g. copied over FTP)
 *   /app0/assets/youtube.json      (shipped default)
 * youtube_net.cpp performs the HTTPS requests with libcurl.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace yt
{
struct Client
{
    std::string name;
    std::string url;            // POST endpoint
    std::string user_agent;     // also used for the media requests
    std::string client_id;      // X-YouTube-Client-Name
    std::string client_version; // X-YouTube-Client-Version
    std::string context_json;   // raw {"client":{...}} object
    std::string extra_members;  // raw extra body members, without braces (may be empty)
};

struct Config
{
    Client search;
    std::string search_params; // result filter (videos only)
    std::vector<Client> players;
    int max_height = 480;
    bool verify_tls = true;
    std::string origin = "https://www.youtube.com";
    // Populated at runtime from the first successful search reply.
    // Included in all subsequent player requests to prove anonymous session continuity.
    std::string visitor_data;
};

// Returns false and sets error on malformed or incomplete config.
bool parse_config(std::string_view json, Config &out, std::string &error);

std::string json_escape(std::string_view text);
std::string search_body(const Config &config, std::string_view query);
std::string player_body(const Client &client, std::string_view video_id,
                        std::string_view visitor_data = {});
std::string parse_visitor_data(std::string_view json);

struct Result
{
    std::string id;
    std::string title;   // clean UTF-8
    std::string channel; // clean UTF-8
    std::string length;  // e.g. 3:45, empty when YouTube did not say
    bool live = false;   // on air now, or not started yet
    std::int64_t size = 0; // of a file, see media.hpp
};

std::vector<Result> parse_search(std::string_view json, std::size_t max_results);

struct Format
{
    int itag = 0;
    std::string url;
    std::string mime;
    int width = 0;
    int height = 0;
    long bitrate = 0;
    int fps = 0;
    std::int64_t size = 0;        // bytes, 0 when unknown
    std::int64_t duration_ms = 0;
    bool original_audio = true;  // false for dubbed tracks
    bool ciphered = false; // needs YouTube's player JavaScript to unlock: unusable
};

struct PlayerInfo
{
    std::string status; // "OK" when playable
    std::string reason;
    std::string title;
    std::string channel;
    std::int64_t duration_ms = 0;
    std::string hls; // HLS manifest URL, if offered
    std::vector<Format> muxed;
    std::vector<Format> adaptive;
};

bool parse_player(std::string_view json, PlayerInfo &out);

// One track of a video as a list of short pieces (an HLS media playlist).
class Playlist
{
  public:
    // Only whole recordings made of plain pieces: false for live ones and anything fancier.
    bool parse(std::string text, const char *extension);
    int count() const
    {
        return static_cast<int>(parts_.size());
    }
    std::string url(int index) const
    {
        const Part &p = parts_[static_cast<std::size_t>(index)];
        return text_.substr(p.at, p.length);
    }
    // The same list, with the pieces called "0.ts", "1.ts" and so on.
    const std::string &local() const
    {
        return local_;
    }

  private:
    struct Part
    {
        std::size_t at, length;
    };
    std::string text_, local_;
    std::vector<Part> parts_;
};

// Shares one Playlist between copies of a Choice: a long one is megabytes. (The PS5's C++
// library comes without what std::shared_ptr needs.)
class SharedList
{
  public:
    SharedList() = default;
    explicit SharedList(Playlist &&list) : p_{new Held{std::move(list), {1}}}
    {
    }
    SharedList(const SharedList &o) : p_{o.p_}
    {
        if (p_ != nullptr)
            p_->users.fetch_add(1);
    }
    SharedList &operator=(SharedList o)
    {
        Held *p = p_;
        p_ = o.p_;
        o.p_ = p;
        return *this;
    }
    ~SharedList()
    {
        if (p_ != nullptr && p_->users.fetch_sub(1) == 1)
            delete p_;
    }
    const Playlist *get() const
    {
        return p_ != nullptr ? &p_->list : nullptr;
    }
    const Playlist *operator->() const
    {
        return get();
    }
    explicit operator bool() const
    {
        return p_ != nullptr;
    }

  private:
    struct Held
    {
        Playlist list;
        std::atomic<int> users;
    };
    Held *p_ = nullptr;
};

// The best H.264 picture at or below max_height in an HLS manifest, with the original sound.
bool pick_hls(std::string_view manifest, int max_height, std::string &video_url,
              std::string &audio_url, int &height);

struct Choice
{
    bool ok = false;
    bool file = false; // one file with picture and sound, not from YouTube
    std::string video_url; // "room:<number>" is a file this PS5 passes on itself,
                           // "asset:<name>" one shipped with the app
    std::string audio_url;
    SharedList video_list, audio_list; // when set, used instead of the urls
    std::int64_t video_size = 0;
    std::int64_t audio_size = 0;
    std::int64_t duration_ms = 0;
    int height = 0;
    std::string title;
    std::string channel;
    std::string public_ip; // the address YouTube saw us come from
    std::string why;       // failure reason
};

// The best H.264 video at or below max_height, with the original AAC audio.
Choice choose(const PlayerInfo &info, int max_height);

} // namespace yt
