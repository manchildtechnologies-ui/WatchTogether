/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "room.hpp"

#include "json.hpp"
#include "media.hpp"
#include "trace.hpp"
#include "util.hpp"

namespace wt
{
namespace
{
constexpr std::int64_t max_position = 24LL * 3600 * 1000;

const char *phase_text(Phase p)
{
    switch (p)
    {
    case Phase::loading:
        return "loading";
    case Phase::playing:
        return "playing";
    case Phase::paused:
        return "paused";
    case Phase::ended:
        return "ended";
    default:
        return "empty";
    }
}

std::string new_token()
{
    unsigned char raw[16];
    if (!random_bytes(raw, sizeof raw))
        return {};
    std::string out;
    for (const unsigned char b : raw)
    {
        out.push_back("0123456789abcdef"[b >> 4]);
        out.push_back("0123456789abcdef"[b & 15]);
    }
    return out;
}

std::string video_json(const Video &v)
{
    return "{\"id\":" + json_quote(v.id) + ",\"title\":" + json_quote(v.title) +
           ",\"by\":" + json_quote(v.by) +
           (v.size > 0 ? ",\"size\":" + num(v.size) + ",\"type\":" + json_quote(v.type) : std::string{}) +
           "}";
}
} // namespace

Member *Room::by_id(int id)
{
    for (Member &m : members_)
        if (m.id == id)
            return &m;
    return nullptr;
}

Member *Room::find(std::string_view token)
{
    if (token.size() != 32)
        return nullptr;
    for (Member &m : members_)
        if (m.token == token)
            return &m;
    return nullptr;
}

const std::string *Room::photo(int number) const
{
    for (const Photo &p : photos_)
        if (p.number == number)
            return &p.jpeg;
    return nullptr;
}

std::string Room::take_picture(std::string_view pic, std::string_view photo)
{
    if (photo.empty() || !small_jpeg(photo))
        return gallery_number(pic) >= 0 ? std::string(pic) : std::string{};
    for (const Photo &p : photos_)
        if (p.jpeg == photo) // someone who came back
            return "p" + num(p.number);
    if (photos_.size() >= 24) // forget the oldest that nobody here uses
        for (std::size_t i = 0; i < photos_.size(); ++i)
        {
            bool used = false;
            for (const Member &m : members_)
                used = used || photo_number(m.pic) == photos_[i].number;
            if (!used)
            {
                photos_.erase(photos_.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
    photos_.push_back({next_photo_++, std::string(photo)});
    return "p" + num(photos_.back().number);
}

void Room::say(std::string_view from, std::string_view text, const Member *about)
{
    chat_.push_back({next_chat_++, std::string(from), std::string(text),
                     about != nullptr ? about->name : std::string{},
                     about != nullptr ? about->pic : std::string{}});
    if (chat_.size() > 60)
        chat_.erase(chat_.begin());
    ++seq_;
}

Member *Room::join(std::string_view name, std::string_view kind, bool host, std::int64_t now,
                   bool back, std::string_view pic, std::string_view photo)
{
    if (members_.size() >= max_members)
        return nullptr;
    std::string base = clean_text(name, 20);
    if (base.empty())
        base = "Friend";
    std::string unique = base;
    for (int n = 2;; ++n)
    {
        bool taken = false;
        for (const Member &m : members_)
            taken = taken || m.name == unique;
        if (!taken)
            break;
        unique = base + " " + num(n);
    }
    Member m;
    m.id = next_member_++;
    m.token = new_token();
    if (m.token.empty())
        return nullptr;
    m.name = unique;
    m.kind = kind == "ps5" ? "ps5" : "web";
    m.host = host;
    m.pic = take_picture(pic, photo);
    m.last_seen = now;
    members_.push_back(m);
    if (!back)
        say("", m.name + " joined", &m);
    ++seq_;
    return &members_.back();
}

void Room::heard(int member_id, std::int64_t now)
{
    if (Member *m = by_id(member_id))
    {
        m->last_seen = now;
        m->lost_at = 0;
    }
}

void Room::connection_broke(int member_id, std::int64_t now)
{
    if (Member *m = by_id(member_id); m != nullptr && m->lost_at == 0)
        m->lost_at = now;
}

void Room::leave(int member_id, std::int64_t now, Exit why)
{
    for (std::size_t i = 0; i < members_.size(); ++i)
        if (members_[i].id == member_id)
        {
            const Member gone = members_[i];
            members_.erase(members_.begin() + static_cast<std::ptrdiff_t>(i));
            if (why != Exit::reconnecting)
                say("", gone.name + (why == Exit::left ? " left the room" : " lost connection"), &gone);
            ++seq_;
            maybe_start(now); // they may have been the one we were waiting for
            return;
        }
}

std::int64_t Room::position(std::int64_t now) const
{
    std::int64_t p = pos_;
    if (phase_ == Phase::playing && now > at_)
        p += now - at_;
    if (duration_ > 0 && p > duration_)
        p = duration_;
    return p;
}

void Room::set_line(std::int64_t pos, std::int64_t at)
{
    if (pos < 0)
        pos = 0;
    if (duration_ > 0 && pos > duration_)
        pos = duration_;
    pos_ = pos;
    at_ = at;
    ++seq_;
}

void Room::load(const Video &video, std::int64_t now)
{
    video_ = video;
    ++load_;
    duration_ = 0;
    phase_ = Phase::loading;
    start_playing_ = true;
    load_deadline_ = now + load_wait_ms;
    for (Member &m : members_)
        m.ready = false;
    set_line(0, now);
}

bool Room::next(std::int64_t now)
{
    if (queue_.empty())
        return false;
    const Video video = queue_.front().video;
    queue_.erase(queue_.begin());
    load(video, now);
    return true;
}

void Room::maybe_start(std::int64_t now)
{
    if (phase_ != Phase::loading)
        return;
    bool all = !members_.empty();
    bool any = false;
    for (const Member &m : members_)
    {
        all = all && m.ready;
        any = any || m.ready;
    }
    if (!all && !(any && now >= load_deadline_))
        return;
    phase_ = start_playing_ ? Phase::playing : Phase::paused;
    set_line(pos_, now + start_delay_ms);
}

void Room::tick(std::int64_t now)
{
    for (std::size_t i = members_.size(); i-- > 0;)
        if (now - members_[i].last_seen > member_timeout_ms ||
            (members_[i].lost_at != 0 && now - members_[i].lost_at > lost_wait_ms))
            leave(members_[i].id, now, Exit::lost);
    maybe_start(now);
    if (phase_ == Phase::playing && duration_ > 0 && position(now) >= duration_)
        if (!next(now))
        {
            phase_ = Phase::ended;
            set_line(duration_, now);
        }
}

bool Room::command(int member_id, std::string_view json, std::int64_t now, std::string &error)
{
    Member *me = by_id(member_id);
    mini_json::Document d;
    if (me == nullptr || !d.parse(json) || !d.is(d.root(), mini_json::Type::object))
    {
        error = "Bad request";
        return false;
    }
    const int root = d.root();
    const std::string type = d.str(d.get(root, "type"));

    if (type == "chat")
    {
        const std::string text = clean_text(d.str(d.get(root, "text")), 200);
        if (text.empty())
            return true;
        say(me->name, text, me);
        return true;
    }
    if (type == "pic")
    {
        const std::string photo = from_base64(d.str(d.get(root, "photo")));
        const std::string pic = d.str(d.get(root, "pic"));
        if (pic == "photo" && !small_jpeg(photo))
        {
            error = "That picture did not work. Try another one.";
            return false;
        }
        me->pic = take_picture(pic, photo);
        ++seq_;
        return true;
    }
    if (type == "stats")
    {
        // How well a phone or browser keeps up. Numbers only, and not without end.
        const auto n = [&](const char *key) {
            const double v = d.num(d.get(root, key));
            return v > -1e6 && v < 1e6 ? static_cast<int>(v) : 0;
        };
        if (stats_lines_ < 300)
        {
            ++stats_lines_;
            trace("browser %d: %d stops, %d jumps, %d speed changes, %d ms off, lead %d, gentle %d, "
                  "quiet %d",
                  me->id, n("stops"), n("jumps"), n("speeds"), n("drift"), n("lead"), n("gentle"),
                  n("quiet"));
        }
        return true;
    }
    if (type == "ready" || type == "cant")
    {
        if (static_cast<int>(d.num(d.get(root, "load"), -1)) != load_)
            return true; // about an earlier video
        const auto duration = static_cast<std::int64_t>(d.num(d.get(root, "duration")));
        if (type == "ready" && duration_ == 0 && duration > 0 && duration < max_position)
        {
            duration_ = duration;
            ++seq_;
        }
        if (type == "ready" && video_.title.empty())
        {
            video_.title = clean_text(d.str(d.get(root, "title")), 100);
            ++seq_;
        }
        if (!me->ready)
        {
            me->ready = true;
            ++seq_;
            if (type == "cant")
                say("", me->name + " can't play this video", me);
        }
        maybe_start(now);
        return true;
    }

    const bool allowed = !host_only_ || me->host;
    if (type == "queue" || type == "load")
    {
        Video v;
        v.id = video_id_from(d.str(d.get(root, "id")));
        v.title = clean_text(d.str(d.get(root, "title")), 100);
        v.by = clean_text(d.str(d.get(root, "by")), 60);
        if (const std::string id = d.str(d.get(root, "id")); media_number(id) > 0)
        {
            if (files_ == nullptr || !files_(media_number(id), v))
            {
                error = "That file is no longer shared";
                return false;
            }
            v.id = id;
        }
        if (v.id.empty())
        {
            error = "That is not a YouTube video link";
            return false;
        }
        if (type == "load" && allowed)
        {
            load(v, now);
            say("", me->name + " started a video", me);
            return true;
        }
        if (type == "load")
        {
            error = "Only the host can change the video";
            return false;
        }
        if (allowed && (phase_ == Phase::empty || phase_ == Phase::ended))
        {
            load(v, now); // nothing on: no point in queueing
            return true;
        }
        if (queue_.size() >= max_queue)
        {
            error = "The queue is full";
            return false;
        }
        queue_.push_back({next_queue_++, v, me->name});
        ++seq_;
        return true;
    }

    if (!allowed)
    {
        error = "Only the host can control this room";
        return false;
    }
    if (type == "play")
    {
        if (phase_ == Phase::loading)
        {
            start_playing_ = true;
            ++seq_;
        }
        else if (phase_ == Phase::paused)
        {
            phase_ = Phase::playing;
            set_line(pos_, now + start_delay_ms);
        }
        else if (phase_ == Phase::ended)
        {
            phase_ = Phase::playing;
            set_line(0, now + start_delay_ms);
        }
        return true;
    }
    if (type == "pause")
    {
        if (phase_ == Phase::loading)
        {
            start_playing_ = false;
            ++seq_;
        }
        else if (phase_ == Phase::playing)
        {
            const std::int64_t p = position(now);
            phase_ = Phase::paused;
            set_line(p, now);
        }
        return true;
    }
    if (type == "seek")
    {
        const double wanted = d.num(d.get(root, "pos"), -1);
        if (wanted < 0 || wanted > static_cast<double>(max_position) || phase_ == Phase::empty)
        {
            error = "Bad position";
            return false;
        }
        if (phase_ == Phase::ended)
            phase_ = Phase::paused;
        set_line(static_cast<std::int64_t>(wanted), now + start_delay_ms);
        return true;
    }
    if (type == "skip")
    {
        if (!next(now) && phase_ != Phase::empty)
        {
            error = "The queue is empty";
            return false;
        }
        return true;
    }
    if (type == "remove" || type == "playnow")
    {
        const int id = static_cast<int>(d.num(d.get(root, "item"), -1));
        for (std::size_t i = 0; i < queue_.size(); ++i)
            if (queue_[i].id == id)
            {
                const Video v = queue_[i].video;
                queue_.erase(queue_.begin() + static_cast<std::ptrdiff_t>(i));
                ++seq_;
                if (type == "playnow")
                    load(v, now);
                return true;
            }
        return true; // someone else already removed it
    }
    if (type == "hostonly" && me->host)
    {
        host_only_ = d.truthy(d.get(root, "on"));
        say("", host_only_ ? "Only the host can control the video now"
                           : "Everyone can control the video now");
        return true;
    }
    error = "Unknown command";
    return false;
}

std::string Room::state_json(int member_id, std::int64_t now) const
{
    std::string s = "{\"now\":" + num(now) + ",\"seq\":" + num(seq_) +
                    ",\"you\":" + num(member_id) + ",\"load\":" + num(load_) +
                    ",\"phase\":\"" + phase_text(phase_) + "\",\"video\":" + video_json(video_) +
                    ",\"pos\":" + num(pos_) + ",\"at\":" + num(at_) +
                    ",\"duration\":" + num(duration_) +
                    ",\"hostOnly\":" + (host_only_ ? "true" : "false") + ",\"members\":[";
    bool first = true;
    for (const Member &m : members_)
    {
        s += (first ? "" : ",");
        s += "{\"id\":" + num(m.id) + ",\"name\":" + json_quote(m.name) + ",\"kind\":\"" + m.kind +
             "\",\"pic\":\"" + m.pic + "\",\"host\":" + (m.host ? "true" : "false") +
             ",\"ready\":" + (m.ready ? "true" : "false") + "}";
        first = false;
    }
    s += "],\"queue\":[";
    first = true;
    for (const QueueItem &q : queue_)
    {
        s += (first ? "" : ",");
        s += "{\"item\":" + num(q.id) + ",\"from\":" + json_quote(q.added_by) +
             ",\"video\":" + video_json(q.video) + "}";
        first = false;
    }
    s += "],\"chat\":[";
    first = true;
    for (const Chat &c : chat_)
    {
        s += (first ? "" : ",");
        s += "{\"n\":" + num(c.n) + ",\"from\":" + json_quote(c.from) +
             ",\"text\":" + json_quote(c.text) +
             (c.who.empty() ? std::string{}
                            : ",\"who\":" + json_quote(c.who) + ",\"pic\":\"" + c.pic + "\"") +
             "}";
        first = false;
    }
    return s + "]}";
}
} // namespace wt
