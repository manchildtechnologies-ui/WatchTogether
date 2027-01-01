/*
 * Watch Together - reads a video that comes as a list of short pieces (HLS).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Fetches the pieces in order, ahead of the reader, into one ring of memory.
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
class SegmentSource
{
  public:
    SegmentSource() = default;
    ~SegmentSource()
    {
        close();
    }
    // `memory` holds `capacity` bytes, owned by the caller.
    bool open(yt::SharedList list, std::string user_agent, bool verify_tls,
              std::uint8_t *memory, std::int64_t capacity);
    void close();
    // Ends every wait at once; read() fails from then on.
    void interrupt()
    {
        stop_.store(true);
    }
    const yt::Playlist *list() const
    {
        return list_.get();
    }
    // Bytes of one piece. Blocks until some are there. 0 at its end, -1 on failure.
    // Asking for a piece that is not next moves the fetching there.
    int read(int index, std::int64_t offset, std::uint8_t *out, int bytes);
    bool ended() const // by a failure or interrupt()
    {
        return stop_.load() || failed_.load();
    }
    std::string error();
    std::int64_t buffered();

  private:
    struct Part
    {
        int index = 0;
        std::int64_t start = 0; // in the stream that goes through the ring
        std::int64_t length = 0;
        bool done = false;
    };
    static void *entry(void *self);
    static bool take(void *self, const char *data, std::size_t bytes);
    void run();
    Part *find(int index);

    yt::SharedList list_;
    std::string agent_;
    bool verify_ = true;
    std::uint8_t *memory_ = nullptr;
    std::int64_t capacity_ = 0;
    Mutex lock_;
    std::vector<Part> parts_; // consecutive pieces, the first is the one being read
    int next_ = 0;            // the piece to fetch after those
    std::int64_t write_ = 0, read_ = 0;
    int round_ = 0; // counts the moves
    std::string error_;
    // The fetching thread's own:
    int job_ = 0, job_round_ = 0;
    std::int64_t skip_ = 0; // bytes a failed try already delivered
    std::atomic<bool> stop_{true};
    std::atomic<bool> failed_{false};
    Thread thread_;
};
} // namespace wt
