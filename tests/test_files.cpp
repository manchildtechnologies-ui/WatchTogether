// Files from links and network folders: found, listed, passed on whole, and played in step.
// Needs tests/file_servers.py running over the folder given as the first argument.
#include "../src/big_heap.hpp"
#include "../src/http.hpp"
#include "../src/json.hpp"
#include "../src/media.hpp"
#include "../src/platform.hpp"
#include "../src/player.hpp"
#include "../src/room_server.hpp"
#include "../src/smb.hpp"
#include "../src/youtube_net.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace wt;
extern std::atomic<double> host_audio_level;

static int failures = 0;
static void ok(bool good, const std::string &what)
{
    std::printf("%s  %s\n", good ? "ok  " : "FAIL", what.c_str());
    failures += good ? 0 : 1;
}
static std::atomic<bool> never{false};
static const std::string web = "http://127.0.0.1:44580";

static std::string refused(const std::string &link, bool public_only)
{
    yt::Link l;
    std::string error;
    return yt::open_link(link, public_only, l, error, never) ? "accepted" : error;
}

static void play(const std::string &name, const std::string &url, std::int64_t size, bool sound)
{
    static Player player;
    yt::Choice c;
    c.ok = c.file = true;
    c.video_url = c.audio_url = url;
    c.video_size = c.audio_size = size;
    host_audio_level.store(0);
    bool good = player.start(c, yt::link_agent, true);
    player.set_line(0, mono_us(), false);
    for (int i = 0; i < 800 && player.state() == Player::State::starting; ++i)
        sleep_ms(10);
    good = good && player.state() == Player::State::ready;
    player.set_line(0, mono_us(), true);
    sleep_ms(1800);
    const auto off = [&] {
        const std::int64_t d = player.target_us(mono_us()) - player.shown_pts_us();
        return static_cast<int>(d / 1000);
    };
    const int start = off();
    player.set_line(12000000, mono_us(), true); // a jump
    sleep_ms(2200);
    const int jump = off();
    const double level = host_audio_level.load();
    ok(good && start > -60 && start < 130 && jump > -60 && jump < 130 && (level > 0) == sound &&
           player.duration_ms() > 19000 && player.duration_ms() < 21500,
       name + ": plays, picture " + num(start) + " ms and after a jump " + num(jump) +
           " ms behind, length " + num(player.duration_ms()) + " " + player.error());
    player.stop();
}

int main(int argc, char **argv)
{
    big_heap_open();
    yt::net_init();
    const std::string root = argc > 1 ? argv[1] : ".";
    std::string error;

    // ---- links
    yt::Link link;
    ok(yt::open_link(web + "/moved", false, link, error, never) && link.name == "sun rise.mp4" &&
           link.size > 1000000 && link.url == web + "/sun%20rise.mp4?k=1",
       "a link that leads elsewhere is followed: " + link.name + " " + error);
    ok(refused(web + "/sun%20rise.mp4", true).find("devices at home") != std::string::npos,
       "a friend's link may not lead into the home");
    ok(refused(web + "/page", false).find("web page") != std::string::npos, "a web page is refused");
    ok(refused(web + "/list", false).find("m3u8") != std::string::npos, "a stream list is refused");
    ok(refused(web + "/none", false).find("nothing at that link") != std::string::npos, "a dead link");
    ok(refused(web + "/round", false).find("elsewhere") != std::string::npos, "a link in circles ends");
    ok(refused(web + "/whole/sun%20rise.mp4", false).find("while they download") != std::string::npos,
       "a site that only sends whole files is refused");
    ok(refused("file:///etc/passwd", false).find("not a web address") != std::string::npos,
       "only web addresses");

    // ---- network folders
    SmbPlace place;
    ok(parse_smb_address("\\\\nas\\films\\new\\", place) && place.server == "nas" && place.path == "films/new",
       "\\\\nas\\films\\new");
    ok(parse_smb_address("smb://10.0.0.5", place) && place.server == "10.0.0.5" && place.path.empty(),
       "smb://10.0.0.5");
    ok(!parse_smb_address(" // ", place), "an empty address is refused");
    place = {};
    place.server = "127.0.0.1";
    place.user = "sam";
    place.password = "secret";
    std::vector<SmbEntry> all;
    SmbClient smb;
    ok(smb.list(place, "films", all, never, error), "the folder opens " + error);
    std::string names;
    for (const SmbEntry &e : all)
        names += e.name + (e.folder ? "/ " : " ");
    std::printf("      %s\n", names.c_str());
    ok(names.find("locked/ Series/ ") == 0 && names.find("notes") == std::string::npos,
       "folders first, only videos");
    ok(smb.list(place, "films/Series", all, never, error) && all.size() == 3 &&
           all[0].name == "Episode 1.mkv" && all[1].name == "Episode 2.mkv" && all[2].name == "Episode 10.mkv",
       "episode 2 comes before episode 10 " + error);
    ok(!smb.list(place, "films/locked", all, never, error) && error.find("may not open") != std::string::npos,
       "a locked folder: " + error);
    ok(!smb.list(place, "music", all, never, error) && error.find("no shared folder") != std::string::npos,
       "a share that does not exist: " + error);
    SmbPlace wrong = place;
    wrong.user = "bad";
    ok(!smb.list(wrong, "films", all, never, error) && smb.login_refused(), "a wrong password: " + error);
    wrong.server = "127.0.0.9";
    const std::int64_t t = mono_ms();
    ok(!smb.list(wrong, "films", all, never, error) && mono_ms() - t < 6000, "nobody there: " + error);

    // ---- passed on by the room
    RoomServer server;
    ok(server.start("ABCD", "page", nullptr, true), "room open");
    const auto call = [&](const std::string &path, const std::string &body) {
        return http_request(0x7F000001U, server.port(), "POST", path, body, 15000);
    };
    const auto text = [](const HttpReply &r, const char *key) {
        mini_json::Document d;
        return d.parse(r.body) ? d.str(d.get(d.root(), key)) : std::string{};
    };
    const std::string host = text(call("/api/join", "{\"key\":\"\",\"name\":\"Vin\",\"kind\":\"ps5\",\"host\":\"" +
                                                         server.host_secret() + "\"}"), "token");
    const std::string guest = text(call("/api/join", "{\"key\":\"ABCD\",\"name\":\"Sam\",\"kind\":\"web\"}"), "token");
    const std::string ask = "{\"url\":\"" + web + "/sun%20rise.mp4\"}";
    ok(call("/api/open?t=" + guest, ask).status == 502, "the room refuses a guest's link into the home");
    const HttpReply opened = call("/api/open?t=" + host, ask);
    const std::string id = text(opened, "id");
    ok(opened.status == 200 && media_number(id) > 0, "the host may open it: " + opened.body);
    ok(call("/api/cmd?t=" + guest, "{\"type\":\"load\",\"id\":\"file:999\"}").status == 409,
       "a file nobody shared cannot be played");
    ok(call("/api/cmd?t=" + guest, "{\"type\":\"load\",\"id\":\"" + id + "\"}").status == 200, "a shared one can");
    const std::string state = http_request(0x7F000001U, server.port(), "GET", "/api/state?since=0&t=" + guest, "", 3000).body;
    ok(state.find("\"title\":\"sun rise.mp4\"") != std::string::npos && state.find("\"size\":") != std::string::npos &&
           state.find("secret") == std::string::npos,
       "everyone sees its name and size");

    const std::string relay = "http://127.0.0.1:" + num(server.port()) + "/media/";
    ok(http_request(0x7F000001U, server.port(), "GET", "/media/" + num(media_number(id)), "", 3000).status == 404,
       "strangers get nothing");
    const char *files[] = {"sun rise.mp4", "hevc 10bit.mkv", "old.avi", "silent.webm", "tv.ts", "4k.mp4"};
    for (const char *name : files)
    {
        MediaFile f;
        f.title = name;
        f.place = place;
        f.path = std::string("films/") + name;
        std::string whole;
        read_file(root + "/" + name, whole, 400u << 20);
        f.size = static_cast<std::int64_t>(whole.size());
        const std::string n = num(media().add(f));
        if (name == files[0])
        {
            // Read it back in odd pieces, as a browser does.
            yt::RangeFetcher fetch;
            fetch.for_link(false, true);
            std::string got(whole.size(), '\0');
            bool good = whole.size() > 3000000;
            const std::int64_t began = mono_us();
            for (std::size_t at = whole.size(); at > 0 && good;)
            {
                const std::size_t take = at < 1234567 ? at : 1234567;
                at -= take; // backwards
                good = fetch.fetch(relay + n + "?t=" + guest, yt::link_agent, true, static_cast<std::int64_t>(at),
                                   reinterpret_cast<std::uint8_t *>(got.data()) + at, take, never, error) == 206;
            }
            const std::int64_t us = mono_us() - began;
            ok(good && got == whole, "the file arrives byte for byte, " +
                                         num(static_cast<std::int64_t>(whole.size()) / (us / 1000 + 1) / 1000) + " MB/s " + error);
            play(std::string(name) + " on a friend's PS5", relay + n + "?t=" + guest, f.size, true);
        }
        play(name, "room:" + n, f.size, std::strcmp(name, "silent.webm") != 0);
    }
    MediaFile gone;
    gone.title = "gone.mp4";
    gone.place = place;
    gone.path = "films/gone.mp4";
    gone.size = 5000000;
    std::uint8_t byte[16];
    const int n = media().add(gone);
    ok(!media().fetch(n, 0, byte, 16, never, error) && error.find("not there") != std::string::npos,
       "a file that was removed: " + error);
    const std::int64_t stopping = mono_ms();
    server.stop();
    ok(mono_ms() - stopping < 2500, "the room closes quickly");
    ok(!media().fetch(n, 0, byte, 16, never, error), "and its files with it");
    std::printf("%s (%d failed)\n", failures == 0 ? "ALL OK" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
