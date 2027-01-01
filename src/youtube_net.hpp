/*
 * Watch Together - YouTube requests (blocking; call from a worker thread).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "youtube.hpp"

#include <atomic>
#include <string>
#include <string_view>
#include <vector>

namespace yt
{
inline constexpr const char *link_agent = "WatchTogether/1.1";
void net_init() noexcept;
// Reads youtube.json from the data folder, falling back to the one in the app.
bool load_config(Config &config, std::string &source, std::string &error);
bool search(Config &config, std::string_view query, std::vector<Result> &results,
            std::string &error);
// Tries each configured player client in order; user_agent is the one the
// media requests must use.
bool resolve(Config &config, std::string_view video_id, Choice &choice,
             std::string &user_agent, std::string &error);
// Fetches parts of one media file over a connection it keeps open.
class RangeFetcher
{
  public:
    struct State;
    RangeFetcher();
    ~RangeFetcher();
    RangeFetcher(const RangeFetcher &) = delete;
    RangeFetcher &operator=(const RangeFetcher &) = delete;
    // 206 on success; an HTTP error status, or 0 for a network failure.
    long fetch(const std::string &url, const std::string &user_agent, bool verify_tls,
               std::int64_t offset, std::uint8_t *out, std::size_t bytes,
               const std::atomic<bool> &stop, std::string &error);
    // A whole file, handed over as it arrives until `take` returns false. 200 on success.
    long whole(const std::string &url, const std::string &user_agent, bool verify_tls,
               bool (*take)(void *, const char *, std::size_t), void *user,
               const std::atomic<bool> &stop, std::string &error);
    // From now on for a link someone gave: no redirects, and with `public_only` no
    // addresses inside the home. `fresh` drops the connection to the last file.
    void for_link(bool public_only, bool fresh);

  private:
    State *s_;
};

// A video file somewhere on the web.
struct Link
{
    std::string url; // after redirects
    std::string name;
    std::string host;
    std::int64_t size = 0;
};
// Looks at a link: is it a video file, how large, and can one start in the middle of it?
bool open_link(const std::string &link, bool public_only, Link &out, std::string &error,
               const std::atomic<bool> &stop);

// A small file in one go (thumbnails, lists).
bool download(const std::string &url, std::string &out, std::size_t max_bytes, bool verify_tls,
              const std::string &user_agent = {});
} // namespace yt
