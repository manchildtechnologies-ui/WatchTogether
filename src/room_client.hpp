/*
 * Watch Together - this PS5's place in a room (its own or a friend's).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "room.hpp"
#include "room_code.hpp"
#include "util.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace wt
{
// The room as last heard from the host. Times are on the room clock.
struct RoomState
{
    int seq = 0;
    int you = 0;
    int load = 0;
    Phase phase = Phase::empty;
    Video video;
    std::int64_t pos = 0;
    std::int64_t at = 0;
    std::int64_t duration = 0;
    bool host_only = false;
    std::vector<Member> members;
    std::vector<QueueItem> queue;
    std::vector<Chat> chat;

    std::int64_t position(std::int64_t room_now) const;
    const Member *me() const;
};
bool parse_state(std::string_view json, RoomState &out, std::int64_t &server_now);

class RoomClient
{
  public:
    enum class Status : int
    {
        idle,
        joining,
        joined,
        reconnecting,
        closed, // see problem()
    };

    ~RoomClient()
    {
        leave();
    }
    void join(const RoomAddress &address, std::string name, std::string host_secret = {},
              std::string pic = {}, std::string photo = {}); // photo: a JPEG
    void leave(); // tells the host and stops both threads

    Status status() const
    {
        return static_cast<Status>(status_.load());
    }
    std::string problem();
    // Copies the state when it is newer than `out`; true when it was.
    bool state(RoomState &out);
    std::int64_t room_now() const
    {
        return mono_ms() + offset_.load();
    }
    int ping_ms() const
    {
        return ping_.load();
    }

    void send(std::string json);
    void send_simple(const char *type);
    void seek(std::int64_t pos);
    void video(const char *type, const Video &v); // "load" or "queue"
    // A friend's photo by its number. Asks for it the first time; true once it is here (empty when
    // the host no longer has it).
    bool photo(int number, std::string &jpeg);
    int photos_here() const // goes up with every photo that arrives
    {
        return photos_here_.load();
    }
    std::string take_error(); // a command the host refused
    // Asks the host to open a link to a video file. Waits for the answer.
    bool open_link(const std::string &link, Video &out, std::string &error);
    std::string file_url(const std::string &id); // where the host passes a file on

  private:
    static void *poll_entry(void *self);
    static void *send_entry(void *self);
    void run_poll();
    void run_send();
    bool do_join();
    void accept(std::string_view json, std::int64_t sent_at, bool instant);
    void close_with(std::string why);
    std::string token();

    RoomAddress address_;
    std::string name_;
    std::string host_secret_;
    std::string pic_;
    std::string photo_;
    struct Photo
    {
        int number = 0;
        bool here = false;
        std::string jpeg;
    };
    std::vector<Photo> photos_;
    std::atomic<int> photos_here_{0};
    Mutex lock_;
    std::string token_;
    std::string problem_;
    std::string error_;
    RoomState state_;
    std::vector<std::string> outbox_;
    std::atomic<std::int64_t> offset_{0};
    std::atomic<int> ping_{-1};
    std::atomic<int> status_{0};
    std::atomic<bool> stop_{true};
    Thread poll_thread_;
    Thread send_thread_;
};
} // namespace wt
