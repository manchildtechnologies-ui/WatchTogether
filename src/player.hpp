/*
 * Watch Together - plays one video in step with the room.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * There is no "current position" in here to keep in sync. The room says where
 * the video should be at any moment (set_line) and the picture and the sound
 * each chase that on their own thread: they wait when early, skip when late,
 * and jump when far off. Pausing and seeking are only changes to that line.
 */
#pragma once

#include "segment_source.hpp"
#include "stream_source.hpp"
#include "util.hpp"
#include "youtube.hpp"

#include <atomic>
#include <cstdint>
#include <string>

struct AVFrame;

namespace wt
{
class Player
{
  public:
    static constexpr int width = 1920;
    static constexpr int height = 1080;

    enum class State : int
    {
        idle,
        starting,
        ready, // first picture decoded, sound open
        failed,
    };

    ~Player()
    {
        stop();
    }
    bool start(const yt::Choice &choice, const std::string &user_agent, bool verify_tls);
    void stop();
    // "At local time at_us the video is at pos_us, and it moves if playing."
    void set_line(std::int64_t pos_us, std::int64_t at_us, bool playing);
    void set_volume(int percent)
    {
        volume_.store(percent);
    }
    // Length of the opened video, 0 while unknown.
    std::int64_t duration_ms() const
    {
        return duration_.load();
    }
    State state() const
    {
        return static_cast<State>(state_.load());
    }
    std::string error();
    // The picture due now (RGBA, width x height), or null before the first one.
    // Valid until the next call. `serial` changes with every new picture.
    const std::uint32_t *frame(int &serial);
    // True while the picture is stuck behind the room.
    bool buffering() const;

    // For tests and the log.
    std::int64_t shown_pts_us() const
    {
        return shown_pts_.load();
    }
    std::int64_t audio_error_us() const
    {
        return audio_error_.load();
    }
    std::int64_t target_us(std::int64_t now_us);

  private:
    struct Input;
    static void *video_entry(void *self);
    static void *audio_entry(void *self);
    void run_video();
    void run_audio();
    void convert(const AVFrame *frame, void *&sws, std::uint32_t *out);
    void fail(const std::string &why);
    bool playing();
    int free_buffer();
    void publish(int index, std::int64_t pts);

    yt::Choice choice_;
    StreamSource video_source_;
    StreamSource audio_source_;
    SegmentSource video_pieces_; // used instead of those two when the video comes in pieces
    SegmentSource audio_pieces_;
    std::uint8_t *memory_ = nullptr;
    std::uint32_t *buffers_[3]{};
    Thread video_thread_;
    Thread audio_thread_;

    Mutex lock_;
    std::string error_;
    std::int64_t line_pos_ = 0;
    std::int64_t line_at_ = 0;
    bool line_playing_ = false;
    int ready_ = -1;
    int reading_ = -1;
    int serial_ = 0;

    std::atomic<bool> stop_{true};
    std::atomic<int> state_{0};
    std::atomic<int> volume_{80};
    std::atomic<bool> audio_open_{false};
    std::atomic<std::int64_t> shown_pts_{-1};
    std::atomic<std::int64_t> on_time_at_{0};
    std::atomic<std::int64_t> audio_error_{0};
    std::atomic<std::int64_t> duration_{0};
};
} // namespace wt
