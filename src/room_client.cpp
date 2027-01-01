/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "room_client.hpp"

#include "http.hpp"
#include "json.hpp"
#include "media.hpp"
#include "trace.hpp"

namespace wt
{
std::int64_t RoomState::position(std::int64_t now) const
{
    std::int64_t p = pos;
    if (phase == Phase::playing && now > at)
        p += now - at;
    return duration > 0 && p > duration ? duration : p;
}

const Member *RoomState::me() const
{
    for (const Member &m : members)
        if (m.id == you)
            return &m;
    return nullptr;
}

namespace
{
Video read_video(const mini_json::Document &d, int n)
{
    // The host cleaned these too, but a guest should not have to trust that.
    const std::string id = d.str(d.get(n, "id"));
    const double size = d.num(d.get(n, "size"));
    const bool file = media_number(id) > 0 && size > 0 && size < 1e15;
    return {file ? id : video_id_from(id), clean_text(d.str(d.get(n, "title")), 100),
            clean_text(d.str(d.get(n, "by")), 60), file ? static_cast<std::int64_t>(size) : 0,
            {}};
}
std::string read_pic(const std::string &pic)
{
    return gallery_number(pic) >= 0 || photo_number(pic) > 0 ? pic : std::string{};
}
std::string error_of(const std::string &body, const char *fallback)
{
    mini_json::Document d;
    std::string text;
    if (d.parse(body))
        text = clean_text(d.str(d.get(d.root(), "error")), 120);
    return text.empty() ? fallback : text;
}
} // namespace

bool parse_state(std::string_view json, RoomState &s, std::int64_t &server_now)
{
    mini_json::Document d;
    if (!d.parse(json))
        return false;
    const int r = d.root();
    if (d.get(r, "seq") < 0 || d.get(r, "phase") < 0)
        return false;
    s = RoomState{};
    auto integer = [&](int n) { return static_cast<std::int64_t>(d.num(n)); };
    server_now = integer(d.get(r, "now"));
    s.seq = static_cast<int>(integer(d.get(r, "seq")));
    s.you = static_cast<int>(integer(d.get(r, "you")));
    s.load = static_cast<int>(integer(d.get(r, "load")));
    const std::string phase = d.str(d.get(r, "phase"));
    s.phase = phase == "loading"   ? Phase::loading
              : phase == "playing" ? Phase::playing
              : phase == "paused"  ? Phase::paused
              : phase == "ended"   ? Phase::ended
                                   : Phase::empty;
    s.video = read_video(d, d.get(r, "video"));
    s.pos = integer(d.get(r, "pos"));
    s.at = integer(d.get(r, "at"));
    s.duration = integer(d.get(r, "duration"));
    s.host_only = d.truthy(d.get(r, "hostOnly"));
    const int members = d.get(r, "members");
    for (int n = d.first(members); n >= 0 && s.members.size() < Room::max_members; n = d.next(n))
    {
        Member m;
        m.id = static_cast<int>(integer(d.get(n, "id")));
        m.name = clean_text(d.str(d.get(n, "name")), 24);
        m.kind = d.str(d.get(n, "kind"));
        m.pic = read_pic(d.str(d.get(n, "pic")));
        m.host = d.truthy(d.get(n, "host"));
        m.ready = d.truthy(d.get(n, "ready"));
        s.members.push_back(m);
    }
    const int queue = d.get(r, "queue");
    for (int n = d.first(queue); n >= 0 && s.queue.size() < Room::max_queue; n = d.next(n))
        s.queue.push_back({static_cast<int>(integer(d.get(n, "item"))),
                           read_video(d, d.get(n, "video")),
                           clean_text(d.str(d.get(n, "from")), 24)});
    const int chat = d.get(r, "chat");
    for (int n = d.first(chat); n >= 0 && s.chat.size() < 100; n = d.next(n))
        s.chat.push_back({static_cast<int>(integer(d.get(n, "n"))),
                          clean_text(d.str(d.get(n, "from")), 24),
                          clean_text(d.str(d.get(n, "text")), 200),
                          clean_text(d.str(d.get(n, "who")), 24),
                          read_pic(d.str(d.get(n, "pic")))});
    return true;
}

void RoomClient::join(const RoomAddress &address, std::string name, std::string host_secret,
                      std::string pic, std::string photo)
{
    leave();
    address_ = address;
    name_ = std::move(name);
    host_secret_ = std::move(host_secret);
    pic_ = std::move(pic);
    photo_ = std::move(photo);
    photos_.clear();
    token_.clear();
    problem_.clear();
    error_.clear();
    outbox_.clear();
    state_ = RoomState{};
    ping_.store(-1);
    offset_.store(0);
    status_.store(static_cast<int>(Status::joining));
    stop_.store(false);
    poll_thread_.start(poll_entry, this, 512 * 1024);
    send_thread_.start(send_entry, this, 512 * 1024);
}

void RoomClient::leave()
{
    const bool was_in = status() == Status::joined || status() == Status::reconnecting;
    stop_.store(true);
    poll_thread_.join();
    send_thread_.join();
    if (was_in && !token_.empty())
        (void)http_request(address_.ip, address_.port, "POST", "/api/leave?t=" + token_, "", 700);
    token_.clear();
    status_.store(static_cast<int>(Status::idle));
}

std::string RoomClient::problem()
{
    Lock lock{lock_};
    return problem_;
}

std::string RoomClient::token()
{
    Lock lock{lock_};
    return token_;
}

bool RoomClient::state(RoomState &out)
{
    Lock lock{lock_};
    if (state_.seq == out.seq && state_.you == out.you)
        return false;
    out = state_;
    return true;
}

void RoomClient::close_with(std::string why)
{
    {
        Lock lock{lock_};
        problem_ = std::move(why);
    }
    status_.store(static_cast<int>(Status::closed));
}

// An instant answer also tells us how far apart the two clocks are.
void RoomClient::accept(std::string_view json, std::int64_t sent_at, bool instant)
{
    RoomState s;
    std::int64_t server_now = 0;
    if (!parse_state(json, s, server_now))
        return;
    if (instant)
    {
        const std::int64_t t = mono_ms();
        offset_.store(server_now - (sent_at + t) / 2);
        ping_.store(static_cast<int>(t - sent_at));
    }
    Lock lock{lock_};
    state_ = s;
}

bool RoomClient::do_join()
{
    const std::string body = "{\"key\":" + json_quote(address_.key) +
                             ",\"name\":" + json_quote(name_) + ",\"kind\":\"ps5\",\"host\":" +
                             json_quote(host_secret_) + ",\"token\":" + json_quote(token()) + ",\"pic\":" + json_quote(pic_) +
                             (photo_.empty() ? std::string{} : ",\"photo\":\"" + base64(photo_) + "\"") +
                             "}";
    const std::int64_t sent = mono_ms();
    const HttpReply r =
        http_request(address_.ip, address_.port, "POST", "/api/join", body, 8000, &stop_);
    trace("client: join answered %d after %lld ms", r.status,
          static_cast<long long>(mono_ms() - sent));
    if (r.status == 0)
        return false;
    if (r.status != 200)
    {
        close_with(error_of(r.body, "The host refused the connection"));
        return false;
    }
    mini_json::Document d;
    if (!d.parse(r.body))
        return false;
    {
        Lock lock{lock_};
        token_ = d.str(d.get(d.root(), "token"));
    }
    accept(d.raw(d.get(d.root(), "state")), sent, true);
    status_.store(static_cast<int>(Status::joined));
    return true;
}

void *RoomClient::poll_entry(void *self)
{
    static_cast<RoomClient *>(self)->run_poll();
    return nullptr;
}

void *RoomClient::send_entry(void *self)
{
    static_cast<RoomClient *>(self)->run_send();
    return nullptr;
}

void RoomClient::run_poll()
{
    int misses = 0;
    while (!stop_.load() && status() != Status::closed)
    {
        if (status() == Status::joining || (status() == Status::reconnecting && token().empty()))
        {
            if (do_join())
                misses = 0;
            else if (status() != Status::closed && !stop_.load())
            {
                if (++misses >= (status() == Status::joining ? 2 : 30))
                    close_with("Could not reach the host. Check the code, and that their room is "
                               "still open.");
                else
                    sleep_ms(700);
            }
            continue;
        }
        int seq = 0;
        {
            Lock lock{lock_};
            seq = state_.seq;
        }
        const HttpReply r =
            http_request(address_.ip, address_.port, "GET",
                         "/api/state?t=" + token() + "&since=" + num(seq), "", 22000, &stop_);
        if (stop_.load())
            break;
        if (r.status == 200)
        {
            misses = 0;
            accept(r.body, 0, false);
            status_.store(static_cast<int>(Status::joined));
        }
        else if (r.status == 401)
        {
            // We were away too long (rest mode, dropped Wi-Fi): join again.
            Lock lock{lock_};
            token_.clear();
            status_.store(static_cast<int>(Status::reconnecting));
        }
        else if (r.status == 410)
            close_with("The host closed the room");
        else
        {
            trace("client: lost the host (%d), try %d", r.status, misses);
            status_.store(static_cast<int>(Status::reconnecting));
            if (++misses >= 30)
                close_with("Lost the connection to the host");
            else
                sleep_ms(misses < 3 ? 200 : 1000);
        }
    }
}

void RoomClient::run_send()
{
    std::int64_t next_ping = 0;
    std::int64_t best_trip = 100000;
    int pings = 0;
    while (!stop_.load())
    {
        std::string body;
        {
            Lock lock{lock_};
            if (!outbox_.empty() && !token_.empty())
            {
                body = outbox_.front();
                outbox_.erase(outbox_.begin());
            }
        }
        if (!body.empty())
        {
            const HttpReply r = http_request(address_.ip, address_.port, "POST",
                                             "/api/cmd?t=" + token(), body, 6000, &stop_);
            if (r.status != 200 && !stop_.load())
            {
                Lock lock{lock_};
                error_ = r.status == 0 ? "The host did not answer"
                                       : error_of(r.body, "The host refused that");
            }
            continue;
        }
        int wanted = 0;
        {
            Lock lock{lock_};
            for (const Photo &p : photos_)
                if (!p.here && !token_.empty())
                    wanted = p.number;
        }
        if (wanted != 0)
        {
            const HttpReply r = http_request(address_.ip, address_.port, "GET",
                                             "/photo/" + num(wanted) + "?t=" + token(), "", 4000,
                                             &stop_);
            const bool good = r.status == 200 && small_jpeg(r.body);
            Lock lock{lock_};
            for (std::size_t i = 0; i < photos_.size(); ++i)
                if (photos_[i].number == wanted)
                {
                    photos_[i].here = true;
                    if (good)
                        photos_[i].jpeg = r.body;
                }
            photos_here_.fetch_add(1);
            continue;
        }
        const std::int64_t t = mono_ms();
        if (status() == Status::joined && t >= next_ping)
        {
            const HttpReply r = http_request(address_.ip, address_.port, "GET",
                                             "/api/time?t=" + token(), "", 4000, &stop_);
            const std::int64_t back = mono_ms();
            mini_json::Document d;
            if (r.status == 200 && d.parse(r.body))
            {
                // The quickest trip gives the truest clock. Forget old ones slowly.
                const std::int64_t trip = back - t;
                ping_.store(static_cast<int>(trip));
                if (trip <= best_trip)
                {
                    best_trip = trip;
                    offset_.store(static_cast<std::int64_t>(d.num(d.get(d.root(), "now"))) -
                                  (t + back) / 2);
                }
                else
                    best_trip += 2;
            }
            next_ping = back + (++pings < 6 ? 300 : 5000);
        }
        sleep_ms(10);
    }
}

void RoomClient::send(std::string json)
{
    Lock lock{lock_};
    if (outbox_.size() < 32)
        outbox_.push_back(std::move(json));
}

void RoomClient::send_simple(const char *type)
{
    send(std::string("{\"type\":\"") + type + "\"}");
}

void RoomClient::seek(std::int64_t pos)
{
    send("{\"type\":\"seek\",\"pos\":" + num(pos < 0 ? 0 : pos) + "}");
}

void RoomClient::video(const char *type, const Video &v)
{
    send(std::string("{\"type\":\"") + type + "\",\"id\":" + json_quote(v.id) +
         ",\"title\":" + json_quote(v.title) + ",\"by\":" + json_quote(v.by) + "}");
}

bool RoomClient::open_link(const std::string &link, Video &out, std::string &error)
{
    const HttpReply r = http_request(address_.ip, address_.port, "POST", "/api/open?t=" + token(),
                                     "{\"url\":" + json_quote(link) + "}", 40000, &stop_);
    mini_json::Document d;
    if (r.status != 200 || !d.parse(r.body))
    {
        error = r.status == 0 ? "The host did not answer" : error_of(r.body, "That link did not work");
        return false;
    }
    out = read_video(d, d.root());
    if (out.id.empty())
        error = "That link did not work";
    return !out.id.empty();
}

std::string RoomClient::file_url(const std::string &id)
{
    return "http://" + ip_text(address_.ip) + ":" + num(address_.port) + "/media/" +
           num(media_number(id)) + "?t=" + token();
}

bool RoomClient::photo(int number, std::string &jpeg)
{
    Lock lock{lock_};
    for (const Photo &p : photos_)
        if (p.number == number)
        {
            jpeg = p.jpeg;
            return p.here;
        }
    if (photos_.size() < 64)
        photos_.push_back({number, false, {}});
    return false;
}

std::string RoomClient::take_error()
{
    Lock lock{lock_};
    std::string out;
    out.swap(error_);
    return out;
}
} // namespace wt
