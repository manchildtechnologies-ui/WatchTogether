/*
 * Watch Together - reads a media file from YouTube while it is still arriving.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Holds a moving window of 1 MiB blocks in memory: a few behind the reader and
 * the rest ahead of it. Nothing is written to the console's storage.
 */
#pragma once

#include "util.hpp"
#include "youtube_net.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace wt
{
// Length of a file shipped with the app, or -1. The player opens it as "asset:<name>".
std::int64_t asset_size(const std::string &name);

class StreamSource
{
  public:
    static constexpr std::int64_t block = 1024 * 1024;

    StreamSource() = default;
    ~StreamSource()
    {
        close();
    }
    bool open(std::string url, std::string user_agent, bool verify_tls, std::int64_t size,
              std::uint8_t *memory, int blocks); // memory holds `blocks` blocks, owned by the caller
    void close();
    // Ends every wait at once; read() fails from then on.
    void interrupt()
    {
        stop_.store(true);
    }
    // Blocks until data is there. 0 at the end of the file, -1 on failure.
    int read(std::int64_t offset, std::uint8_t *out, int bytes);
    std::int64_t size() const
    {
        return size_;
    }
    bool failed() const
    {
        return failed_.load();
    }
    std::string error();
    // Bytes ready from the reader's position onwards.
    std::int64_t buffered();

  private:
    struct Slot
    {
        std::int64_t index = -1; // which block of the file
        bool ready = false;
        std::uint8_t *data = nullptr;
    };
    static void *entry(void *self);
    void run();
    Slot *find(std::int64_t index);

    std::string url_;
    std::string asset_; // a file shipped with the app
    int file_ = 0; // a file this PS5 passes on itself: its number in media()
    std::string agent_;
    bool verify_ = true;
    std::int64_t size_ = 0;
    std::vector<Slot> slots_;
    std::int64_t cursor_ = 0; // block the reader is in
    std::int64_t offset_ = 0;
    Mutex lock_;
    std::string error_;
    std::atomic<bool> stop_{true};
    std::atomic<bool> failed_{false};
    Thread thread_;
};
} // namespace wt
