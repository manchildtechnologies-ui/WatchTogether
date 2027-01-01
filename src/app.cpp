/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app.hpp"

#include "http.hpp"
#include "json.hpp"
#include "platform.hpp"
#include "trace.hpp"
#include "ui.hpp"

#include <cstring>

namespace wt
{
namespace
{
// The YouTube settings carry an anonymous session that searches refresh, and
// three threads use them, so each works on a copy.
Mutex config_lock;
yt::Config shared_config;

yt::Config take_config()
{
    Lock lock{config_lock};
    return shared_config;
}
void keep_visitor(const yt::Config &used)
{
    Lock lock{config_lock};
    if (!used.visitor_data.empty())
        shared_config.visitor_data = used.visitor_data;
}

std::string search_for_web(const std::string &query, std::string &error)
{
    yt::Config config = take_config();
    std::vector<yt::Result> found;
    const bool ok = yt::search(config, query, found, error);
    keep_visitor(config);
    if (!ok)
        return {};
    std::string out = "[";
    for (const yt::Result &r : found)
        out += (out.size() > 1 ? ",{\"id\":" : "{\"id\":") + json_quote(r.id) +
               ",\"title\":" + json_quote(r.title) + ",\"by\":" + json_quote(r.channel) +
               ",\"length\":" + json_quote(r.length) + "}";
    return out + "]";
}

void drop_last_char(std::string &s)
{
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80)
        s.pop_back();
    if (!s.empty())
        s.pop_back();
}

std::string folder_name(const std::string &path) // the last part
{
    const std::size_t at = path.rfind('/');
    return at == std::string::npos ? path : path.substr(at + 1);
}
} // namespace

std::string dashed(const std::string &code) // for a code still being typed
{
    std::string out;
    for (std::size_t i = 0; i < code.size(); ++i)
    {
        if (i > 0 && i % 4 == 0)
            out += '-';
        out += code[i];
    }
    return out;
}

App::~App()
{
    quit_.store(true);
    search_thread_.join();
    resolve_thread_.join();
    player_.stop();
    client_.leave();
    server_.stop();
}

bool App::start(bool with_intro)
{
    if (!load_fonts())
        return false;
    std::string text;
    if (read_file(data_path("settings.json"), text, 16 * 1024))
    {
        mini_json::Document d;
        if (d.parse(text))
        {
            const int root = d.root();
            settings_.name = clean_text(d.str(d.get(root, "name")), 20);
            settings_.last_code = clean_text(d.str(d.get(root, "code")), 20);
            settings_.pic = clean_text(d.str(d.get(root, "pic")), 10);
            const auto volume = static_cast<int>(d.num(d.get(root, "volume"), 80));
            const auto quality = static_cast<int>(d.num(d.get(root, "quality"), 720));
            settings_.volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
            settings_.quality = quality == 480 || quality == 1080 ? quality : 720;
            const auto size = static_cast<int>(d.num(d.get(root, "messages"), 1));
            settings_.message_size = size == 0 || size == 2 ? size : 1;
            const std::string marked = clean_text(d.str(d.get(root, "favorites")), 400);
            for (std::size_t at = 0; at < marked.size();)
            {
                const std::size_t end = marked.find(' ', at);
                const std::string pic = marked.substr(at, end == std::string::npos ? end : end - at);
                if (gallery_number(pic) >= 0 && !favorite(pic))
                    settings_.favorites.push_back(pic);
                at = end == std::string::npos ? marked.size() : end + 1;
            }
        }
    }
    if (!read_file(asset_path("avatars.jpg"), text, 1024 * 1024) || !faces_.load(text))
        trace("pictures: the gallery could not be read");
    load_art();
    if ((settings_.pic == "account" || settings_.pic == "file") && !load_own_picture(settings_.pic))
        settings_.pic.clear();
    load_places();
    show_places();
    if (settings_.name.empty())
        settings_.name = clean_text(user_name(), 20);
    if (settings_.name.empty())
        settings_.name = "PS5";
    yt::net_init();
    std::string source, error;
    if (!yt::load_config(shared_config, source, error))
        problem_ = "The YouTube settings file is damaged: " + error;
    player_.set_volume(settings_.volume);
    thumbnails_.start(shared_config.verify_tls);
    search_thread_.start(search_entry, this, 2 * 1024 * 1024);
    resolve_thread_.start(resolve_entry, this, 2 * 1024 * 1024);
    if (with_intro)
        begin_intro();
    return true;
}

void App::begin_intro()
{
    yt::Choice film;
    film.ok = film.file = true;
    film.video_url = film.audio_url = "asset:intro.mp4";
    film.video_size = film.audio_size = asset_size("intro.mp4");
    player_.set_line(0, mono_us(), false); // holds the first picture until the sound is there too
    intro_ = film.video_size > 0 && player_.start(film, "", true);
    if (!intro_)
        trace("intro: not shown");
}

void App::update_intro(std::uint32_t held)
{
    const std::int64_t now = mono_ms();
    if (intro_at_ == 0)
        intro_at_ = now; // counted from the first look at the controller, however slow the start
    // The button that opened the app may still be down: only one pressed after that skips.
    const bool skip = (held & ~held_) != 0 && now - intro_at_ > 300;
    held_ = held;
    const Player::State state = player_.state();
    if (state == Player::State::ready && !intro_runs_)
    {
        intro_runs_ = true;
        player_.set_line(0, mono_us(), true);
    }
    const std::int64_t length = player_.duration_ms();
    const bool over = intro_runs_ ? player_.target_us(mono_us()) >= length * 1000
                                  : now - intro_at_ > 5000; // cannot be read: open without it
    if (!skip && !over && state != Player::State::failed)
        return;
    trace("intro: %s after %lld ms", skip ? "skipped" : over && intro_runs_ ? "over" : "given up",
          static_cast<long long>(now - intro_at_));
    player_.stop();
    intro_ = false;
    repeat_at_ = now + 380; // the button that skipped does nothing else
    enter_ = 0;             // the first page glides in
    dirty_ = true;
}

void App::save()
{
    std::string marked;
    for (const std::string &pic : settings_.favorites)
        marked += (marked.empty() ? "" : " ") + pic;
    (void)write_file(data_path("settings.json"),
                     "{\"name\":" + json_quote(settings_.name) +
                         ",\"pic\":" + json_quote(settings_.pic) +
                         ",\"code\":" + json_quote(settings_.last_code) +
                         ",\"volume\":" + num(settings_.volume) +
                         ",\"quality\":" + num(settings_.quality) +
                         ",\"favorites\":" + json_quote(marked) +
                         ",\"messages\":" + num(settings_.message_size) + "}\n");
}

void App::load_places()
{
    std::string text;
    mini_json::Document d;
    if (!read_file(data_path("folders.json"), text, 64 * 1024) || !d.parse(text))
        return;
    for (int n = d.first(d.root()); n >= 0 && places_.size() < 20; n = d.next(n))
    {
        SmbPlace p;
        p.server = d.str(d.get(n, "server"));
        p.path = d.str(d.get(n, "path"));
        p.user = d.str(d.get(n, "user"));
        p.password = d.str(d.get(n, "password"));
        p.remember = d.truthy(d.get(n, "remember"));
        if (!p.server.empty())
            places_.push_back(p);
    }
}

void App::save_places()
{
    std::string out = "[";
    for (const SmbPlace &p : places_)
        out += (out.size() > 1 ? std::string{",\n"} : std::string{}) + "{\"server\":" +
               json_quote(p.server) + ",\"path\":" + json_quote(p.path) + ",\"user\":" +
               json_quote(p.user) + ",\"remember\":" + (p.remember ? "true" : "false") +
               ",\"password\":" + json_quote(p.remember ? p.password : std::string{}) + "}";
    (void)write_file(data_path("folders.json"), out + "]\n");
}

void App::toast(const std::string &text, bool bad, int ms)
{
    if (toasts_.size() >= 4)
        toasts_.erase(toasts_.begin());
    toasts_.push_back({text, mono_ms() + ms, bad, {}, {}, false, 0});
    dirty_ = true;
}

const char *App::size_name(int size)
{
    return size == 0 ? "Small" : size == 1 ? "Medium" : "Large";
}

void App::next_message_size()
{
    settings_.message_size = (settings_.message_size + 1) % 3;
    save();
    // Shows at once what that looks like.
    toasts_.clear();
    toast(std::string(size_name(settings_.message_size)) + " chat messages look like this");
    toasts_.back().chat = true;
    const Member *me = in_room_ ? room_.me() : nullptr;
    toasts_.back().who = me != nullptr ? me->name : settings_.name;
    toasts_.back().pic = me != nullptr ? me->pic : settings_.pic;
}

void App::go(Screen s)
{
    screen_ = s;
    leave_armed_ = chat_typing_ = false;
    input_at_ = mono_ms();
    dirty_ = true;
}

bool App::is_host() const
{
    return hosting_;
}
bool App::can_control() const
{
    return hosting_ || !room_.host_only;
}

// ---- background work --------------------------------------------------------

void *App::search_entry(void *self)
{
    static_cast<App *>(self)->run_search();
    return nullptr;
}
void *App::resolve_entry(void *self)
{
    static_cast<App *>(self)->run_resolve();
    return nullptr;
}

void App::run_search()
{
    int done = 0;
    SmbClient smb;
    while (!quit_.load())
    {
        int job = 0, tab = 0, number = 0;
        std::string text;
        SmbPlace place;
        {
            Lock lock{jobs_};
            job = search_job_;
            tab = search_tab_;
            text = search_text_;
            place = search_place_;
            number = search_place_number_;
        }
        if (job == done)
        {
            sleep_ms(20);
            continue;
        }
        done = job;
        std::vector<Row> rows;
        std::string error;
        bool login = false;
        if (tab == youtube_tab)
        {
            yt::Config config = take_config();
            std::vector<yt::Result> found;
            const bool ok = yt::search(config, text, found, error);
            keep_visitor(config);
            if (ok && found.empty())
                error = "Nothing found. Try other words.";
            for (const yt::Result &r : found)
                rows.push_back({Row::Kind::video, r, 0});
        }
        else if (tab == link_tab)
        {
            Row r;
            if (const std::string id = video_id_from(text); !id.empty())
            {
                r.v.id = id;
                r.v.title = "YouTube video";
                r.v.channel = "youtube.com";
                rows.push_back(r);
            }
            else if (Video v; client_.open_link(text, v, error))
            {
                r.v.id = v.id;
                r.v.title = v.title;
                r.v.channel = v.by + "  ·  " + size_text(v.size);
                r.v.size = v.size;
                rows.push_back(r);
            }
        }
        else
        {
            Row up;
            up.kind = Row::Kind::up;
            up.place = number;
            up.v.title = "Back";
            up.v.channel = text.empty() ? "All computers" : place.server;
            rows.push_back(up);
            std::vector<SmbEntry> all;
            if (!smb.list(place, text, all, quit_, error))
                login = smb.login_refused();
            else if (all.empty())
                error = text.empty() ? "This computer shares no folders" : "No videos in this folder";
            for (const SmbEntry &e : all)
            {
                Row r;
                r.kind = e.folder ? Row::Kind::folder : Row::Kind::file;
                r.place = number;
                r.v.title = e.name;
                r.v.id = text.empty() ? e.name : text + "/" + e.name; // the path
                r.v.size = e.size;
                r.v.channel = e.folder ? (text.empty() ? "Shared folder" : "Folder") : size_text(e.size);
                rows.push_back(r);
            }
        }
        Lock lock{jobs_};
        search_found_.swap(rows);
        search_error_ = error;
        search_login_ = login;
        search_done_ = job;
    }
}

void App::run_resolve()
{
    int done = 0;
    while (!quit_.load())
    {
        int job = 0;
        std::string id;
        yt::Choice choice;
        {
            Lock lock{jobs_};
            job = resolve_job_;
            id = resolve_id_;
            choice = resolve_file_;
        }
        if (job == done)
        {
            sleep_ms(10);
            continue;
        }
        done = job;
        yt::Config config = take_config();
        std::string agent = yt::link_agent, error;
        if (choice.ok)
            trace("stream: a file of %lld KB", static_cast<long long>(choice.video_size / 1024));
        else if (!yt::resolve(config, id, choice, agent, error))
        {
            choice.ok = false;
            choice.why = error;
        }
        keep_visitor(config);
        Lock lock{jobs_};
        resolved_ = choice;
        resolved_agent_ = agent;
        if (!choice.public_ip.empty())
            public_ip_ = choice.public_ip;
        resolve_done_ = job;
    }
}

// ---- rooms ------------------------------------------------------------------

void App::host_room()
{
    problem_.clear();
    const std::uint32_t ip = local_ip();
    if (ip == 0)
    {
        problem_ = "This PS5 is not connected to a network.";
        return;
    }
    std::string page;
    if (!read_file(asset_path("web/index.html"), page, 512 * 1024))
        page = "Watch Together";
    std::string gallery;
    if (read_file(asset_path("avatars.jpg"), gallery, 1024 * 1024))
        server_.set_gallery(std::move(gallery));
    std::string over;
    if (read_file(asset_path("over.jpg"), over, 2 * 1024 * 1024))
        server_.set_over(std::move(over));
    address_.ip = ip;
    address_.key = make_room_key();
    trace("room: opening");
    if (!server_.start(address_.key, page, search_for_web))
    {
        problem_ = server_.problem().empty() ? "The room could not be opened on this PS5."
                                             : server_.problem();
        return;
    }
    address_.port = server_.port();
    hosting_ = true;
    client_.join({0x7F000001U, address_.port, address_.key}, settings_.name,
                 server_.host_secret(), settings_.pic, own_photo());
    enter_room();
}

void App::join_code(const std::string &code)
{
    problem_.clear();
    RoomAddress a;
    if (!decode_room_code(code, a))
    {
        problem_ = "That code is not right. It has 12 letters and numbers.";
        go(Screen::home);
        return;
    }
    address_ = a;
    hosting_ = false;
    client_.join(a, settings_.name, {}, settings_.pic, own_photo());
    enter_room();
    settings_.last_code = encode_room_code(a);
    save();
}

void App::enter_room()
{
    in_room_ = true;
    room_ = {};
    faces_.forget_photos();
    photos_seen_ = client_.photos_here();
    chat_seen_ = -1;
    stream_load_ = 0;
    stream_ready_ = stream_bad_ = false;
    seek_target_ = -1;
    serial_ = -1;
    panel_pick_ = 0;
    tabs_[link_tab] = Tab{}; // its files belonged to the last room
    tabs_[youtube_tab].in_rows = false;
    tab_ = youtube_tab;
    toasts_.clear();
    last_status_ = RoomClient::Status::joining;
    go(Screen::room);
}

void App::leave_room(const std::string &why)
{
    player_.stop();
    client_.leave();
    portmap_.close();
    if (hosting_)
        server_.stop();
    hosting_ = in_room_ = false;
    room_ = {};
    toasts_.clear();
    side_ = 0;
    sharing_ = false;
    lobby_pick_ = 0;
    problem_ = why;
    go(Screen::home);
}

// A guest whose room is gone.
void App::party_over(const std::string &why)
{
    leave_room({});
    over_why_ = why;
    over_at_ = mono_ms();
    if (over_ == nullptr)
        over_ = static_cast<std::uint32_t *>(big_alloc(static_cast<std::size_t>(screen_w) * screen_h * 4));
    over_loaded_ = over_ != nullptr && load_picture("over.jpg", over_, screen_w, screen_h);
    trace("room: over (%s), picture %s", why.c_str(), over_loaded_ ? "shown" : "missing");
    go(Screen::over);
}

void App::press_over(std::uint32_t b)
{
    // Not by a button someone was just pressing for the video.
    if ((b != pad::cross && b != pad::circle) || mono_ms() - over_at_ < 900)
        return;
    go(Screen::home);
}

std::string App::home_code() const
{
    return encode_room_code(address_);
}

std::string App::outside_code() const
{
    RoomAddress a = address_;
    a.ip = portmap_.public_ip();
    return portmap_.state() == PortMap::State::open ? encode_room_code(a) : std::string{};
}

void App::begin_stream()
{
    player_.stop();
    serial_ = -1;
    stream_ready_ = stream_bad_ = false;
    dirty_ = true;
    {
        Lock lock{config_lock};
        shared_config.max_height = settings_.quality;
    }
    yt::Choice file;
    if (const int number = media_number(room_.video.id); number > 0)
    {
        file.ok = file.file = true;
        file.video_url = hosting_ ? "room:" + num(number) : client_.file_url(room_.video.id);
        file.audio_url = file.video_url;
        file.video_size = file.audio_size = room_.video.size;
        file.title = room_.video.title;
        file.channel = room_.video.by;
    }
    Lock lock{jobs_};
    resolve_file_ = file;
    resolve_id_ = room_.video.id;
    ++resolve_job_;
}

void App::follow_room()
{
    if (room_.phase == Phase::empty)
    {
        if (stream_load_ != 0)
        {
            player_.stop();
            stream_load_ = 0;
            serial_ = -1;
        }
        return;
    }
    if (room_.load != stream_load_)
    {
        stream_load_ = room_.load;
        stream_tries_ = 0;
        seek_target_ = -1;
        begin_stream();
    }

    // The room's line, moved from the room clock to this console's.
    const std::int64_t offset = client_.room_now() - mono_ms();
    if (room_.phase == Phase::playing)
        player_.set_line(room_.pos * 1000, (room_.at - offset) * 1000, true);
    else
        player_.set_line(room_.pos * 1000, mono_us(), false);

    bool arrived = false;
    yt::Choice choice;
    std::string agent;
    {
        Lock lock{jobs_};
        if (resolve_done_ == resolve_job_ && resolve_done_ != 0 && !stream_bad_ &&
            player_.state() == Player::State::idle)
        {
            arrived = true;
            choice = resolved_;
            agent = resolved_agent_;
        }
    }
    bool failed = false;
    if (arrived)
    {
        if (!choice.ok)
        {
            failed = true;
            stream_why_ = choice.why;
        }
        else if (!player_.start(choice, agent, take_config().verify_tls))
        {
            failed = true;
            stream_why_ = player_.error();
        }
    }
    if (player_.state() == Player::State::failed)
    {
        failed = true;
        stream_why_ = player_.error();
    }
    if (failed)
    {
        // Links expire and connections drop: ask YouTube again before giving up.
        trace("stream: %s (try %d)", stream_why_.c_str(), stream_tries_ + 1);
        const bool was_playing = player_.state() == Player::State::failed;
        player_.stop();
        if (was_playing && stream_tries_ < 2)
        {
            ++stream_tries_;
            begin_stream();
            return;
        }
        stream_bad_ = true;
        dirty_ = true;
        client_.send("{\"type\":\"cant\",\"load\":" + num(stream_load_) + "}");
    }
    if (!stream_ready_ && player_.state() == Player::State::ready)
    {
        stream_ready_ = true;
        dirty_ = true;
        Lock lock{jobs_};
        client_.send("{\"type\":\"ready\",\"load\":" + num(stream_load_) +
                     ",\"duration\":" + num(player_.duration_ms()) +
                     ",\"title\":" + json_quote(resolved_.title) +
                     ",\"by\":" + json_quote(resolved_.channel) + "}");
    }
    if (room_.phase == Phase::playing)
        keep_awake();
}

// ---- input ------------------------------------------------------------------

void App::update(std::uint32_t held)
{
    if (intro_)
        return update_intro(held);
    const std::int64_t now = mono_ms();
    if (leaving_)
    {
        if (leave_drawn_)
        {
            leaving_ = false;
            leave_room({});
        }
        return;
    }
    std::uint32_t pressed = held & ~held_;
    if (pressed != 0)
        repeat_at_ = now + 380;
    else if ((held & pad::repeats) != 0 && now >= repeat_at_)
    {
        pressed = held & pad::repeats;
        repeat_at_ = now + 85;
    }
    held_ = held;
    for (std::uint32_t bit = 1; bit != 0 && pressed != 0 && !leaving_; bit <<= 1)
        if ((pressed & bit) != 0)
            press(bit);
    if (pressed != 0)
        dirty_ = true;

    if (in_room_)
    {
        const RoomClient::Status status = client_.status();
        if (status == RoomClient::Status::closed)
        {
            if (!hosting_ && room_.seq != 0)
                party_over(client_.problem());
            else
                leave_room(client_.problem());
            return;
        }
        if (status != last_status_)
        {
            last_status_ = status;
            dirty_ = true;
        }
        if (const int here = client_.photos_here(); here != photos_seen_)
        {
            photos_seen_ = here; // draw again, now with that face
            dirty_ = true;
        }
        if (client_.state(room_))
        {
            dirty_ = true;
            for (const Chat &m : room_.chat)
                if (m.n > chat_seen_ && chat_seen_ >= 0 && screen_ != Screen::chat)
                {
                    toast(m.from.empty() ? m.text : m.from + ": " + m.text);
                    toasts_.back().who = m.who; // "Sam joined": Sam's face goes with it
                    toasts_.back().pic = m.pic;
                    toasts_.back().chat = !m.from.empty();
                }
            if (!room_.chat.empty())
                chat_seen_ = room_.chat.back().n;
            else if (chat_seen_ < 0)
                chat_seen_ = 0;
        }
        if (const std::string error = client_.take_error(); !error.empty())
            toast(error, true);
        if (room_.seq != 0)
            follow_room();
        if (seek_target_ >= 0 && now >= seek_send_at_)
        {
            client_.seek(seek_target_);
            seek_target_ = -1;
        }
        if (const PortMap::State s = portmap_.state(); s != last_map_)
        {
            last_map_ = s;
            if (s == PortMap::State::open)
                toast("Friends outside your home can now join with the internet code");
            else if (s == PortMap::State::failed)
                toast(portmap_.problem(), true, 9000);
            dirty_ = true;
        }
    }
    {
        Lock lock{jobs_};
        Tab &t = tabs_[search_tab_];
        if (t.busy && search_done_ == search_job_)
        {
            t.busy = false;
            t.rows = search_found_;
            t.problem = search_error_;
            t.pick = search_tab_ == folder_tab && t.rows.size() > 1 ? 1 : 0;
            for (std::size_t i = 0; i < t.rows.size() && !came_from_.empty(); ++i)
                if (t.rows[i].kind == Row::Kind::folder && t.rows[i].v.id == came_from_)
                    t.pick = static_cast<int>(i);
            came_from_.clear();
            t.fresh = true;
            t.in_rows = !t.rows.empty();
            if (search_login_ && search_place_number_ < static_cast<int>(places_.size()))
            {
                // Choosing it again asks for the password.
                places_[static_cast<std::size_t>(search_place_number_)].password.clear();
                login_for_ = search_place_number_;
            }
            dirty_ = true;
        }
    }
    for (std::size_t i = 0; i < toasts_.size();)
        if (now >= toasts_[i].until)
        {
            toasts_.erase(toasts_.begin() + static_cast<std::ptrdiff_t>(i));
            dirty_ = true;
        }
        else
            ++i;
}

void App::press(std::uint32_t b)
{
    input_at_ = mono_ms();
    switch (screen_)
    {
    case Screen::home:
        return press_home(b);
    case Screen::profile:
        return press_profile(b);
    case Screen::keyboard:
        return press_keyboard(b);
    case Screen::room:
        return press_room(b);
    case Screen::search:
        return press_search(b);
    case Screen::chat:
        return press_chat(b);
    case Screen::panel:
        return press_panel(b);
    case Screen::over:
        return press_over(b);
    }
}

void App::press_home(std::uint32_t b)
{
    if ((b == pad::up || b == pad::left) && home_pick_ > 0)
        --home_pick_;
    if ((b == pad::down || b == pad::right) && home_pick_ < 2)
        ++home_pick_;
    if (b == pad::options)
    {
        panel_pick_ = 0;
        return go(Screen::panel);
    }
    if (b != pad::cross)
        return;
    if (home_pick_ == 0)
        host_room();
    else if (home_pick_ == 1)
        open_entry(Entry::code);
    else
        open_profile();
}

std::string App::own_photo() const
{
    return settings_.pic == "account" || settings_.pic == "file" ? faces_.jpeg(settings_.pic)
                                                                 : std::string{};
}

bool App::load_own_picture(const std::string &pic)
{
    std::string files[3];
    if (pic == "account")
        files[0] = user_picture();
    else
    {
        files[0] = data_path("avatar.jpg");
        files[1] = data_path("avatar.png");
        files[2] = data_path("avatar.webp");
    }
    std::string bytes;
    for (const std::string &file : files)
        if (!file.empty())
        {
            const bool read = read_file(file, bytes, 8 * 1024 * 1024);
            const bool good = read && faces_.put(pic, bytes, 6000);
            if (read || pic == "account")
                trace("pictures: %s: %s", pic.c_str(),
                      good ? "ready" : read ? "not a picture we can show" : "cannot be read");
            if (good)
                return true;
        }
    return false;
}

bool App::favorite(const std::string &pic) const
{
    for (const std::string &f : settings_.favorites)
        if (f == pic)
            return true;
    return false;
}

void App::show_pics(int tab)
{
    pic_tab_ = tab;
    pics_.clear();
    if (tab == 0 || tab == 1)
        for (int i = tab == 0 ? gallery_first : 0; i < (tab == 0 ? gallery_size : gallery_first); ++i)
            pics_.push_back("g" + num(i));
    else if (tab == 2)
    {
        pics_.assign(1, std::string{}); // the first letter
        for (const char *own : {"account", "file"})
            if (faces_.has(own) && load_own_picture(own))
                pics_.emplace_back(own);
    }
    else
        pics_ = settings_.favorites;
    pic_pick_ = 0;
    for (std::size_t i = 0; i < pics_.size(); ++i)
        if (pics_[i] == settings_.pic)
            pic_pick_ = static_cast<int>(i);
    pic_glide_.placed = false;
    dirty_ = true;
}

void App::open_profile()
{
    for (const char *own : {"account", "file"})
        (void)load_own_picture(own);
    const int number = gallery_number(settings_.pic);
    show_pics(settings_.pic.empty() || number >= gallery_first ? 0 : number >= 0 ? 1 : 2);
    go(Screen::profile);
}

void App::press_profile(std::uint32_t b)
{
    if (b == pad::l1 || b == pad::r1)
        return show_pics((pic_tab_ + (b == pad::r1 ? 1 : 3)) % 4);
    if (b == pad::triangle)
        return open_entry(Entry::name);
    if (b == pad::square)
        return next_message_size();
    if (b == pad::circle)
        return go(Screen::home);
    const int count = static_cast<int>(pics_.size());
    if (count == 0)
        return;
    const int page = pic_pick_ / pic_page, col = pic_pick_ % pic_cols;
    const int row = pic_pick_ % pic_page / pic_cols;
    const std::string pic = pics_[static_cast<std::size_t>(pic_pick_)];
    int to = pic_pick_;
    if (b == pad::left)
        to = col > 0 ? pic_pick_ - 1 : page > 0 ? pic_pick_ - pic_page + pic_cols - 1 : pic_pick_;
    else if (b == pad::right && col < pic_cols - 1)
        to = pic_pick_ + 1 < count ? pic_pick_ + 1 : pic_pick_;
    else if (b == pad::right && (page + 1) * pic_page < count) // on to the next page
        to = pic_pick_ + pic_page - pic_cols + 1;
    else if (b == pad::up && row > 0)
        to = pic_pick_ - pic_cols;
    else if (b == pad::down && row < pic_rows - 1 && (pic_pick_ / pic_cols + 1) * pic_cols < count)
        to = pic_pick_ + pic_cols;
    else if (b == pad::cross)
    {
        settings_.pic = pic;
        save();
    }
    else if (b == pad::options)
    {
        if (gallery_number(pic) < 0)
            return toast("Only avatars and icons can be favorites");
        if (favorite(pic))
        {
            for (std::size_t i = 0; i < settings_.favorites.size(); ++i)
                if (settings_.favorites[i] == pic)
                    settings_.favorites.erase(settings_.favorites.begin() + static_cast<std::ptrdiff_t>(i));
        }
        else
            settings_.favorites.push_back(pic);
        save();
        if (pic_tab_ == 3)
        {
            const int at = pic_pick_;
            show_pics(3);
            const int left = static_cast<int>(pics_.size());
            pic_pick_ = at < left ? at : left > 0 ? left - 1 : 0;
        }
    }
    to = to >= count ? count - 1 : to;
    if (to / pic_page != page)
        pic_glide_.placed = false;
    pic_pick_ = to;
}

void App::open_entry(Entry e)
{
    entry_ = e;
    typed_.clear();
    key_layer_ = 0;
    if (e == Entry::smb_address)
        typed_ = adding_.server;
    else if (e == Entry::smb_user)
        typed_ = adding_.user;
    if (e == Entry::name)
        typed_ = settings_.name;
    else if (e == Entry::code)
        for (const char c : settings_.last_code)
            if (c != '-')
                typed_ += c;
    key_row_ = e == Entry::code && typed_.size() == 12 ? 4 : 1;
    key_col_ = key_row_ == 4 ? 9 : 0;
    // A message is typed beside the video, everything else on a page of its own.
    go(e == Entry::chat ? Screen::chat : Screen::keyboard);
    chat_typing_ = e == Entry::chat;
    if (chat_typing_)
        key_glide_.placed = false;
}

void App::finish_entry()
{
    if (entry_ == Entry::smb_address)
    {
        if (!parse_smb_address(typed_, adding_))
            return toast("Type an address, such as 192.168.1.20 or nas/films", true);
        return open_entry(Entry::smb_user);
    }
    if (entry_ == Entry::smb_user)
    {
        adding_.user = clean_text(typed_, 100);
        if (!adding_.user.empty())
            return open_entry(Entry::smb_password);
        typed_.clear();
    }
    if (entry_ == Entry::smb_user || entry_ == Entry::smb_password)
    {
        adding_.password = typed_;
        typed_.clear();
        int at = login_for_;
        if (at < 0 || at >= static_cast<int>(places_.size()))
        {
            at = static_cast<int>(places_.size());
            places_.push_back(adding_);
        }
        places_[static_cast<std::size_t>(at)] = adding_;
        login_for_ = -1;
        save_places();
        go(Screen::search);
        return browse(at, adding_.path);
    }
    const std::string text = clean_text(typed_, entry_ == Entry::chat ? 200 : 20);
    if (entry_ == Entry::name)
    {
        if (!text.empty())
            settings_.name = text;
        save();
        go(Screen::profile);
    }
    else if (entry_ == Entry::code)
        join_code(text);
    else
    {
        if (!text.empty())
            client_.send("{\"type\":\"chat\",\"text\":" + json_quote(text) + "}");
        go(Screen::chat);
    }
}

const char *const *App::keys(bool code) const
{
    return code                ? code_keys
           : key_layer_ == 1 ? caps_keys
           : key_layer_ == 2 ? symbol_keys
                             : text_keys;
}

bool App::type(std::uint32_t b, std::string &text, std::size_t max, bool code)
{
    const char *const *keys = this->keys(code);
    if (!code && (b == pad::l2 || b == pad::r2))
    {
        const int layer = b == pad::l2 ? 1 : 2;
        key_layer_ = key_layer_ == layer ? 0 : layer;
        return false;
    }
    auto add = [&](char c) {
        if (text.size() >= max || (code && c == ' '))
            return;
        // Names and messages start with a capital by themselves.
        const bool name = screen_ == Screen::keyboard && entry_ == Entry::name;
        if (!code && (name || chat_typing_) && c >= 'a' && c <= 'z' &&
            (text.empty() || (name && text.back() == ' ')))
            c = static_cast<char>(c - 32);
        text += c;
    };
    // The bottom row has three wide keys: columns 0-3, 4-6 and 7-9.
    if (b == pad::up)
        key_row_ = (key_row_ + key_rows - 1) % key_rows;
    else if (b == pad::down)
        key_row_ = (key_row_ + 1) % key_rows;
    else if (b == pad::left)
        key_col_ = key_row_ < 4 ? (key_col_ + key_cols - 1) % key_cols
                                : (key_col_ < 4 ? 9 : key_col_ < 7 ? 1 : 5);
    else if (b == pad::right)
        key_col_ = key_row_ < 4 ? (key_col_ + 1) % key_cols
                                : (key_col_ < 4 ? 5 : key_col_ < 7 ? 8 : 1);
    else if (b == pad::square)
        drop_last_char(text);
    else if (b == pad::triangle && !code)
        add(' ');
    else if (b == pad::options)
        return true;
    else if (b == pad::cross)
    {
        if (key_row_ < 4)
            add(keys[key_row_][key_col_]);
        else if (key_col_ < 4)
        {
            if (code)
                text.clear();
            else
                add(' ');
        }
        else if (key_col_ < 7)
            drop_last_char(text);
        else
            return true;
    }
    if (code && key_row_ == 3 && key_col_ > 1)
        key_col_ = b == pad::left ? 1 : b == pad::right ? 0 : 1;
    return false;
}

void App::press_keyboard(std::uint32_t b)
{
    if (b == pad::circle)
    {
        typed_.clear();
        return go(entry_ == Entry::name   ? Screen::profile
                  : entry_ == Entry::code ? Screen::home
                                          : Screen::search);
    }
    if (entry_ == Entry::smb_password && b == pad::l1)
    {
        adding_.remember = !adding_.remember;
        return;
    }
    const std::size_t max = entry_ == Entry::code ? 12 : entry_ == Entry::name ? 20 : 200;
    if (type(b, typed_, max, entry_ == Entry::code))
        finish_entry();
}

std::string App::web_link(std::uint32_t ip) const
{
    return "http://" + ip_text(ip) + ":" + num(address_.port) + "/#" + address_.key;
}

// Before the first video. The other buttons do the same as during one.
void App::press_lobby(std::uint32_t b)
{
    if (room_.seq == 0)
        return;
    if (b == pad::left && lobby_pick_ > 0)
        --lobby_pick_;
    else if (b == pad::right && lobby_pick_ < 2)
        ++lobby_pick_;
    else if (b == pad::circle)
    {
        // Not at once: the panel opens on its last line, which closes or leaves the room.
        panel_pick_ = static_cast<int>(panel_items().size()) - 1;
        go(Screen::panel);
    }
    if (b != pad::cross)
        return;
    if (lobby_pick_ == 0)
        press_room(pad::triangle);
    else if (lobby_pick_ == 2)
        sharing_ = true;
    else if (!hosting_)
        press_room(pad::square);
    else if (portmap_.state() == PortMap::State::open)
        sharing_ = true; // with the code for friends elsewhere
    else if (portmap_.state() != PortMap::State::opening)
        portmap_.open(address_.port);
}

void App::press_room(std::uint32_t b)
{
    if (sharing_)
    {
        if (b == pad::cross || b == pad::circle)
            sharing_ = false;
        return;
    }
    switch (b)
    {
    case pad::triangle:
        tabs_[tab_].in_rows = !tabs_[tab_].rows.empty();
        key_row_ = 1;
        key_col_ = key_layer_ = 0;
        return go(Screen::search);
    case pad::square:
        chat_pick_ = 0;
        return go(Screen::chat);
    case pad::options:
        panel_pick_ = 0;
        return go(Screen::panel);
    case pad::up:
    case pad::down: {
        const int v = settings_.volume + (b == pad::up ? 5 : -5);
        settings_.volume = v < 0 ? 0 : v > 100 ? 100 : v;
        player_.set_volume(settings_.volume);
        volume_shown_until_ = mono_ms() + 1500;
        save();
        return;
    }
    default:
        break;
    }
    if (room_.phase == Phase::empty)
        return press_lobby(b);
    if (!can_control() && (b & (pad::cross | pad::left | pad::right | pad::r1)) != 0)
        return toast("Only the host can control this room");
    if (b == pad::cross)
        client_.send_simple(room_.phase == Phase::playing ? "pause" : "play");
    else if (b == pad::r1)
        client_.send_simple("skip");
    else if (b == pad::left || b == pad::right)
    {
        // Several presses make one jump, so the room is not reloaded each time.
        std::int64_t from = seek_target_ >= 0 ? seek_target_ : room_.position(client_.room_now());
        from += b == pad::right ? 10000 : -10000;
        if (room_.duration > 0 && from > room_.duration - 1000)
            from = room_.duration - 1000;
        seek_target_ = from < 0 ? 0 : from;
        seek_send_at_ = mono_ms() + 450;
    }
}

void App::show_tab(int tab)
{
    tab_ = (tab + tab_count) % tab_count;
    key_row_ = 1;
    key_col_ = key_layer_ = 0;
    tabs_[tab_].in_rows = !tabs_[tab_].rows.empty();
    row_glide_.placed = false;
    dirty_ = true;
}

// Hands what is set up in search_text_ and search_place_ to the background thread. Lock held.
void App::begin_job(int tab)
{
    for (Tab &t : tabs_)
        t.busy = false;
    tabs_[tab].busy = true;
    tabs_[tab].problem.clear();
    search_tab_ = tab;
    ++search_job_;
}

void App::show_places()
{
    Tab &t = tabs_[folder_tab];
    place_ = -1;
    folder_.clear();
    t.rows.clear();
    t.problem.clear();
    for (std::size_t i = 0; i < places_.size(); ++i)
    {
        Row r;
        r.kind = Row::Kind::place;
        r.place = static_cast<int>(i);
        r.v.title = places_[i].path.empty() ? places_[i].server : folder_name(places_[i].path);
        r.v.channel = (places_[i].path.empty() ? std::string{} : "On " + places_[i].server + "  ·  ") +
                      (places_[i].user.empty() ? "Guest" : places_[i].user);
        t.rows.push_back(r);
    }
    Row add;
    add.kind = Row::Kind::add;
    add.v.title = "Add a computer";
    add.v.channel = "A PC, Mac or disk station that shares folders (SMB)";
    t.rows.push_back(add);
    t.pick = 0;
    t.fresh = t.in_rows = true;
}

void App::browse(int place, const std::string &path)
{
    place_ = place;
    folder_ = path;
    tabs_[folder_tab].rows.clear();
    tabs_[folder_tab].in_rows = true;
    Lock lock{jobs_};
    search_text_ = path;
    search_place_ = places_[static_cast<std::size_t>(place)];
    search_place_number_ = place;
    begin_job(folder_tab);
}

void App::press_search(std::uint32_t b)
{
    Tab &t = tabs_[tab_];
    if (b == pad::l1 || b == pad::r1)
        return show_tab(tab_ + (b == pad::r1 ? 1 : -1));
    if (b == pad::circle)
    {
        // Up one folder first, as in any file list.
        if (tab_ == folder_tab && place_ >= 0 && !t.rows.empty())
            return press_row(t.rows[0], false);
        return go(Screen::room);
    }
    if (!t.in_rows)
    {
        if (tab_ == folder_tab)
            return;
        if (b == pad::right && !t.rows.empty() &&
            (key_row_ < 4 ? key_col_ == key_cols - 1 : key_col_ >= 7))
        {
            t.in_rows = true;
            return;
        }
        const std::size_t max = tab_ == link_tab ? 1000 : 80;
        if (type(b, t.typed, max, false) && !clean_text(t.typed, max).empty())
        {
            Lock lock{jobs_};
            search_text_ = clean_text(t.typed, max);
            begin_job(tab_);
        }
        return;
    }
    const int count = static_cast<int>(t.rows.size());
    if (b == pad::left && tab_ != folder_tab)
        t.in_rows = false;
    else if (b == pad::up && t.pick > 0)
        --t.pick;
    else if (b == pad::down && t.pick + 1 < count)
        ++t.pick;
    else if ((b == pad::cross || b == pad::square) && t.pick < count && !t.busy)
        press_row(t.rows[static_cast<std::size_t>(t.pick)], b == pad::square);
}

void App::press_row(Row row, bool queue)
{
    switch (row.kind)
    {
    case Row::Kind::add:
        if (queue)
            return;
        if (!hosting_)
            return toast("Only the host can play from a network folder. Links work for everyone.");
        adding_ = SmbPlace{};
        login_for_ = -1;
        return open_entry(Entry::smb_address);
    case Row::Kind::place: {
        const auto i = static_cast<std::size_t>(row.place);
        if (queue) // Square forgets it
        {
            places_.erase(places_.begin() + row.place);
            save_places();
            login_for_ = -1;
            return show_places();
        }
        if (!hosting_)
            return toast("Only the host can play from a network folder. Links work for everyone.");
        if (!places_[i].user.empty() && places_[i].password.empty())
        {
            adding_ = places_[i];
            login_for_ = row.place;
            return open_entry(Entry::smb_password);
        }
        return browse(row.place, places_[i].path);
    }
    case Row::Kind::up: {
        if (queue)
            return;
        if (folder_ == places_[static_cast<std::size_t>(place_)].path || folder_.empty())
        {
            {
                Lock lock{jobs_}; // forget a listing still on its way
                tabs_[folder_tab].busy = false;
            }
            return show_places();
        }
        came_from_ = folder_;
        const std::size_t at = folder_.rfind('/');
        return browse(place_, at == std::string::npos ? std::string{} : folder_.substr(0, at));
    }
    case Row::Kind::folder:
        if (!queue)
            browse(row.place, row.v.id);
        return;
    case Row::Kind::video:
    case Row::Kind::file:
        break;
    }
    if (row.v.live)
        return toast("Live streams cannot be watched together yet", true);
    if (!queue && !can_control())
        return toast("Only the host can change the video. Square adds it to the queue.");
    Video v{row.v.id, row.v.title, row.v.channel, 0, {}};
    if (row.kind == Row::Kind::file)
    {
        MediaFile f;
        f.title = clean_text(row.v.title, 100);
        f.place = places_[static_cast<std::size_t>(row.place)];
        f.from = clean_text(f.place.server, 60);
        f.path = row.v.id;
        f.size = row.v.size;
        const int n = media().add(f);
        if (n == 0)
            return toast("This file cannot be shared", true);
        v.id = media_id(n);
        v.by = f.from;
    }
    trace("room: asking for %s", v.id.c_str());
    client_.video(queue ? "queue" : "load", v);
    if (!queue)
        go(Screen::room);
}

void App::press_chat(std::uint32_t b)
{
    if (chat_typing_)
    {
        if (b == pad::circle)
        {
            typed_.clear();
            chat_typing_ = false;
            dirty_ = true;
        }
        else if (type(b, typed_, 200, false))
            finish_entry();
        return;
    }
    if (b == pad::circle || b == pad::square)
        return go(Screen::room);
    if (b == pad::up && chat_pick_ > 0)
        --chat_pick_;
    if (b == pad::down && chat_pick_ < quick_count)
        ++chat_pick_;
    if (b != pad::cross)
        return;
    if (chat_pick_ == 0)
        return open_entry(Entry::chat);
    client_.send(std::string("{\"type\":\"chat\",\"text\":") +
                 json_quote(quick_chat[chat_pick_ - 1]) + "}");
}

std::vector<App::Item> App::panel_items() const
{
    std::vector<Item> items;
    if (!in_room_)
        return {{Item::Kind::quality}, {Item::Kind::message_size}};
    if (is_host())
    {
        items.push_back({Item::Kind::outside});
        items.push_back({Item::Kind::host_only});
    }
    items.push_back({Item::Kind::quality});
    items.push_back({Item::Kind::message_size});
    if (!room_.queue.empty())
        items.push_back({Item::Kind::next});
    for (const QueueItem &q : room_.queue)
        items.push_back({Item::Kind::queued, q.id});
    items.push_back({Item::Kind::leave});
    return items;
}

void App::press_panel(std::uint32_t b)
{
    if (b == pad::circle || b == pad::options)
        return go(in_room_ ? Screen::room : Screen::home);
    const std::vector<Item> items = panel_items();
    const int count = static_cast<int>(items.size());
    if (panel_pick_ >= count)
        panel_pick_ = count - 1;
    if (b == pad::up || b == pad::down)
    {
        leave_armed_ = false;
        panel_pick_ = (panel_pick_ + (b == pad::up ? count - 1 : 1)) % count;
        return;
    }
    const Item item = items[static_cast<std::size_t>(panel_pick_)];
    if (b == pad::square && item.kind == Item::Kind::queued)
        client_.send("{\"type\":\"remove\",\"item\":" + num(item.id) + "}");
    if (b != pad::cross)
        return;
    switch (item.kind)
    {
    case Item::Kind::outside:
        if (portmap_.state() == PortMap::State::off || portmap_.state() == PortMap::State::failed)
            portmap_.open(address_.port);
        else if (portmap_.state() == PortMap::State::open)
            portmap_.close();
        break;
    case Item::Kind::host_only:
        client_.send(std::string("{\"type\":\"hostonly\",\"on\":") +
                     (room_.host_only ? "false}" : "true}"));
        break;
    case Item::Kind::quality:
        settings_.quality = settings_.quality == 480   ? 720
                            : settings_.quality == 720 ? 1080
                                                       : 480;
        save();
        if (in_room_ && stream_load_ != 0)
        {
            stream_tries_ = 0;
            begin_stream();
        }
        break;
    case Item::Kind::message_size:
        next_message_size();
        break;
    case Item::Kind::next:
        client_.send_simple("skip");
        break;
    case Item::Kind::queued:
        client_.send("{\"type\":\"playnow\",\"item\":" + num(item.id) + "}");
        break;
    case Item::Kind::leave:
        if (is_host() && room_.members.size() > 1 && !leave_armed_)
            leave_armed_ = true;
        else
        {
            leaving_ = true;
            leave_drawn_ = false;
        }
        break;
    }
}
} // namespace wt
