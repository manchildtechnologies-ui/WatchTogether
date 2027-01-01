/*
 * Watch Together - the rules of a room. No sockets, threads or clocks in here:
 * the caller passes the time in, which keeps every rule testable.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Playback is described by one line: "at time `at` the video was at `pos`".
 * Everyone works out the current position from that and the shared clock, so
 * nothing has to be sent while a video simply plays.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wt
{
struct Video
{
    std::string id;
    std::string title;
    std::string by;
    std::int64_t size = 0; // of a file passed on by the host; its id is "file:<number>"
    std::string type;      // and what browsers should take it for
};

struct Member
{
    int id = 0;
    std::string token;
    std::string name;
    std::string kind; // "ps5" or "web"
    std::string pic;  // see gallery_number() and photo_number(); empty: the name's first letter
    bool host = false;
    bool ready = false; // has the current video buffered (or cannot play it)
    std::int64_t last_seen = 0;
    std::int64_t lost_at = 0; // their waiting connection broke then, nothing heard since
};

struct Chat
{
    int n = 0;
    std::string from; // empty for messages from the room itself
    std::string text;
    std::string who; // whom it is about, or who wrote it
    std::string pic; // and their picture at that moment
};

struct QueueItem
{
    int id = 0;
    Video video;
    std::string added_by;
};

enum class Phase
{
    empty,   // nothing chosen yet
    loading, // waiting for everyone to buffer
    playing,
    paused,
    ended,
};

class Room
{
  public:
    static constexpr std::size_t max_members = 12;
    static constexpr std::size_t max_queue = 50;
    static constexpr std::int64_t load_wait_ms = 20000;   // slowest friend we wait for
    static constexpr std::int64_t member_timeout_ms = 28000;
    static constexpr std::int64_t lost_wait_ms = 5000; // time to come back after a broken connection
    static constexpr std::int64_t start_delay_ms = 400;   // lets a "play" reach everyone first

    // Null when the room is full.
    // `back` is for someone who only reconnects: nobody needs to hear about that.
    Member *join(std::string_view name, std::string_view kind, bool host, std::int64_t now,
                 bool back = false, std::string_view pic = {}, std::string_view photo = {});
    Member *find(std::string_view token);
    enum class Exit
    {
        left,
        lost,
        reconnecting
    };
    void leave(int member_id, std::int64_t now, Exit why = Exit::left);
    void heard(int member_id, std::int64_t now);
    void connection_broke(int member_id, std::int64_t now);

    // The photo with this number (a JPEG), or null.
    const std::string *photo(int number) const;

    // Runs one command from a member. Returns false with a readable reason.
    bool command(int member_id, std::string_view json, std::int64_t now, std::string &error);
    // Starts, ends and times things out. Call several times a second.
    void tick(std::int64_t now);

    std::string state_json(int member_id, std::int64_t now) const;
    std::int64_t position(std::int64_t now) const;

    // Changes whenever members would see something new.
    int seq() const
    {
        return seq_;
    }
    Phase phase() const
    {
        return phase_;
    }
    const std::vector<Member> &members() const
    {
        return members_;
    }
    const std::vector<QueueItem> &queue() const
    {
        return queue_;
    }
    // Tells what file a number stands for. Without this, only YouTube videos are accepted.
    using FileInfo = bool (*)(int number, Video &out);
    void set_files(FileInfo f)
    {
        files_ = f;
    }
    int load_number() const
    {
        return load_;
    }

  private:
    void load(const Video &video, std::int64_t now);
    bool next(std::int64_t now);
    void set_line(std::int64_t pos, std::int64_t at);
    void say(std::string_view from, std::string_view text, const Member *about = nullptr);
    // Which picture to show for this choice; a new photo is kept and gets a number.
    std::string take_picture(std::string_view pic, std::string_view photo);
    void maybe_start(std::int64_t now);
    Member *by_id(int id);

    FileInfo files_ = nullptr;
    std::vector<Member> members_;
    std::vector<QueueItem> queue_;
    std::vector<Chat> chat_;
    struct Photo
    {
        int number = 0;
        std::string jpeg;
    };
    std::vector<Photo> photos_;
    int next_photo_ = 1;
    Video video_;
    Phase phase_ = Phase::empty;
    std::int64_t pos_ = 0;
    std::int64_t at_ = 0;
    std::int64_t duration_ = 0;
    std::int64_t load_deadline_ = 0;
    bool start_playing_ = true;
    bool host_only_ = false;
    int seq_ = 1;
    int stats_lines_ = 0;
    int load_ = 0;
    int next_member_ = 1;
    int next_queue_ = 1;
    int next_chat_ = 1;
};
} // namespace wt
