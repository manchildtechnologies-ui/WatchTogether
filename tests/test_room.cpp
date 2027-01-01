// Rules of the room, room codes and text helpers. No sockets.
#include "../src/json.hpp"
#include "../src/room.hpp"
#include "../src/room_client.hpp"
#include "../src/room_code.hpp"
#include "../src/util.hpp"
#include "../src/youtube.hpp"

#include <cstdio>
#include <cstdlib>

using namespace wt;
static int checks = 0;
#define CHECK(x)                                                                                   \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(x))                                                                                  \
        {                                                                                          \
            std::printf("FAILED line %d: %s\n", __LINE__, #x);                                     \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

static bool cmd(Room &r, int who, const char *json, std::int64_t now)
{
    std::string error;
    return r.command(who, json, now, error);
}

static void codes()
{
    for (int i = 0; i < 2000; ++i)
    {
        RoomAddress a, b;
        CHECK(random_bytes(&a.ip, 4));
        a.ip |= 1;
        a.port = port_base + i % 256;
        a.key = make_room_key();
        const std::string code = encode_room_code(a);
        CHECK(code.size() == 14);
        CHECK(decode_room_code(code, b));
        CHECK(a.ip == b.ip && a.port == b.port && a.key == b.key);
        CHECK(code.substr(10) == a.key);
    }
    RoomAddress a{0xC0A80105, port_base, "7K2M"}, b;
    std::string code = encode_room_code(a);
    for (char &c : code)
        c = c == '0' ? 'o' : c == '1' ? 'l' : c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    CHECK(decode_room_code(code, b) && b.ip == a.ip && b.key == a.key);
    CHECK(!decode_room_code("ABCD-EFGH", b));
    CHECK(!decode_room_code("ABCD-EFGH-JKMU", b)); // U is not in the alphabet
    CHECK(!decode_room_code("ABCD-EFGH-JKMN-P", b));
    std::uint32_t ip = 0;
    CHECK(parse_ip("192.168.1.5", ip) && ip == 0xC0A80105 && ip_text(ip) == "192.168.1.5");
    CHECK(!parse_ip("192.168.1", ip) && !parse_ip("1.2.3.256", ip) && !parse_ip("1.2.3.4.5", ip));
    CHECK(is_private_ip(0xC0A80105) && is_private_ip(0x64400001) && !is_private_ip(0x08080808));
}

static void pictures()
{
    for (const char *s : {"", "a", "ab", "abc", "abcd"})
        CHECK(from_base64(base64(s)) == s);
    CHECK(base64("ab") == "YWI=" && from_base64("Y\x01").empty());
    std::string raw(3000, '\0');
    CHECK(random_bytes(raw.data(), raw.size()) && from_base64(base64(raw)) == raw);
    CHECK(gallery_number("g0") == 0 && gallery_number("g41") == 41 && gallery_number("g42") == -1);
    CHECK(gallery_number("g") == -1 && gallery_number("g-1") == -1 && gallery_number("p3") == -1);
    CHECK(photo_number("p7") == 7 && photo_number("p0") == 0 && photo_number("p7/..") == 0);
    // The start of a JPEG of w x h, padded; `mark` makes each one different.
    const auto jpeg = [](int w, int h, char mark) {
        std::string b("\xFF\xD8\xFF\xE0\x00\x04zz\xFF\xC0\x00\x11\x08", 13);
        for (const int v : {h, w})
        {
            b += static_cast<char>(v >> 8);
            b += static_cast<char>(v & 255);
        }
        return b + std::string(200, mark);
    };
    CHECK(small_jpeg(jpeg(192, 192, 'a')) && !small_jpeg(jpeg(4000, 192, 'a')));
    CHECK(!small_jpeg(jpeg(192, 192, 'a').substr(0, 12)) && !small_jpeg(std::string(500, 'x')));
    CHECK(!small_jpeg(jpeg(192, 192, 'a') + std::string(photo_bytes, 'a')));

    Room r;
    CHECK(r.join("Ann", "ps5", true, 0, false, "g5")->pic == "g5");
    CHECK(r.join("Bob", "web", false, 0, false, "g99")->pic.empty());
    const std::string face = jpeg(192, 192, 'c');
    Member *cat = r.join("Cat", "web", false, 0, false, "photo", face);
    CHECK(cat->pic == "p1" && *r.photo(1) == face && r.photo(2) == nullptr);
    const int id = cat->id;
    CHECK(r.state_json(1, 0).find("\"who\":\"Cat\",\"pic\":\"p1\"") != std::string::npos);
    r.leave(id, 0);
    CHECK(r.join("Cat", "web", false, 0, false, "photo", face)->pic == "p1"); // the same one again
    const int before = r.seq();
    CHECK(cmd(r, 1, "{\"type\":\"pic\",\"pic\":\"g2\"}", 0) && r.members()[0].pic == "g2");
    CHECK(r.seq() > before);
    CHECK(!cmd(r, 1, "{\"type\":\"pic\",\"pic\":\"photo\",\"photo\":\"AAAA\"}", 0));
    CHECK(r.members()[0].pic == "g2");
    for (int i = 0; i < 40; ++i) // old ones make room, but never one in use
        CHECK(cmd(r, 1, ("{\"type\":\"pic\",\"pic\":\"photo\",\"photo\":\"" +
                         base64(jpeg(64, 64, static_cast<char>('0' + i))) + "\"}").c_str(), 0));
    CHECK(r.photo(1) != nullptr && r.photo(2) == nullptr && r.photo(41) != nullptr);
    RoomState s;
    std::int64_t t = 0;
    CHECK(parse_state(r.state_json(1, 0), s, t) && s.members[0].pic == "p41" && s.chat[0].pic == "g5");
}

static void pieces()
{
    const std::string manifest =
        "#EXTM3U\r\n"
        "#EXT-X-MEDIA:URI=\"https://a/dub\",TYPE=AUDIO,GROUP-ID=\"2\",NAME=\"x, y=1\",DEFAULT=NO\r\n"
        "#EXT-X-MEDIA:URI=\"https://a/low\",TYPE=AUDIO,GROUP-ID=\"1\",DEFAULT=YES\r\n"
        "#EXT-X-MEDIA:URI=\"https://a/own\",TYPE=AUDIO,GROUP-ID=\"2\",DEFAULT=YES\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=9,CODECS=\"avc1.4D,mp4a.40\",RESOLUTION=1280x720,AUDIO=\"1\"\r\nhttps://v/720low\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=99,CODECS=\"avc1.4D,mp4a.40\",RESOLUTION=1280x720,AUDIO=\"2\"\r\nhttps://v/720\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=999,CODECS=\"vp09.0,mp4a.40\",RESOLUTION=1280x720,AUDIO=\"2\"\r\nhttps://v/vp9\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=500,CODECS=\"avc1.64,mp4a.40\",RESOLUTION=1080x1920,AUDIO=\"2\"\r\nhttps://v/tall\r\n";
    std::string v, a;
    int h = 0;
    CHECK(yt::pick_hls(manifest, 720, v, a, h) && v == "https://v/720" && a == "https://a/own" && h == 720);
    CHECK(yt::pick_hls(manifest, 1080, v, a, h) && v == "https://v/tall" && h == 1920);
    CHECK(!yt::pick_hls(manifest, 480, v, a, h) && !yt::pick_hls("", 1080, v, a, h));
    std::string open_choice = manifest; // as YouTube lists a video with dubbed sound
    open_choice.insert(9, "#EXT-X-MEDIA:URI=\"https://a/first\",TYPE=AUDIO,GROUP-ID=\"2\",NAME=\"Deutsch - dubbed-auto\",YT-EXT-AUDIO-CONTENT-ID=\"de.10\",DEFAULT=NO\r\n"
                          "#EXT-X-MEDIA:URI=\"https://a/orig\",TYPE=AUDIO,GROUP-ID=\"2\",NAME=\"English - original\",YT-EXT-AUDIO-CONTENT-ID=\"en.4\",DEFAULT=NO\r\n");
    CHECK(yt::pick_hls(open_choice, 720, v, a, h) && a == "https://a/orig");
    const std::string list = "#EXTM3U\n#EXT-X-TARGETDURATION:8\n#EXTINF:3.6,\nhttps://s/a?x=1\n"
                             "#EXTINF:4.07,\nhttps://s/b\n";
    yt::Playlist p;
    CHECK(!p.parse(list, ".ts")); // no end: live
    CHECK(p.parse(list + "#EXT-X-ENDLIST\n", ".ts") && p.count() == 2);
    CHECK(p.url(0) == "https://s/a?x=1" && p.url(1) == "https://s/b");
    CHECK(p.local().find("#EXTINF:4.07,\n1.ts\n#EXT-X-ENDLIST") != std::string::npos);
    CHECK(!p.parse("#EXTM3U\n#EXT-X-KEY:METHOD=AES-128\n" + list + "#EXT-X-ENDLIST\n", ".ts"));
    CHECK(!p.parse("#EXTM3U\n#EXTINF:1,\nfile:///etc/passwd\n#EXT-X-ENDLIST\n", ".ts"));
}

static void text()
{
    CHECK(video_id_from("https://www.youtube.com/watch?v=aqz-KE-bpKQ&t=5") == "aqz-KE-bpKQ");
    CHECK(video_id_from("  https://youtu.be/aqz-KE-bpKQ?si=abc ") == "aqz-KE-bpKQ");
    CHECK(video_id_from("https://m.youtube.com/shorts/aqz-KE-bpKQ") == "aqz-KE-bpKQ");
    CHECK(video_id_from("https://www.youtube.com/watch?list=PL1&v=aqz-KE-bpKQ") == "aqz-KE-bpKQ");
    CHECK(video_id_from("aqz-KE-bpKQ") == "aqz-KE-bpKQ");
    CHECK(video_id_from("https://evil.example/watch?v=aqz-KE-bpKQ").empty());
    CHECK(video_id_from("aqz-KE-bpK\"").empty() && video_id_from("").empty());
    CHECK(clean_text("  a\n\tb  ", 10) == "a b");
    CHECK(clean_text("Beyonc\xC3\xA9 \xF0\x9F\x8E\xB5", 20) == "Beyonc\xC3\xA9 \xF0\x9F\x8E\xB5");
    CHECK(clean_text("\xC3\xA9\xC3\xA9\xC3\xA9", 2) == "\xC3\xA9\xC3\xA9");
    CHECK(clean_text("x\xFF\xC3", 9) == "x");
    CHECK(clean_text("a\xE2\x80\xAE" "b", 9) == "ab"); // right-to-left override
    CHECK(clock_text(65000) == "1:05" && clock_text(3723000) == "1:02:03");
    CHECK(url_decode(url_encode("a b&c=\xC3\xA9")) == "a b&c=\xC3\xA9");
}

static void rules()
{
    Room r;
    const int host = r.join("Vin", "ps5", true, 0)->id;
    const int friend_ = r.join("Vin", "web", false, 0)->id;
    CHECK(r.members()[1].name == "Vin 2");
    CHECK(r.phase() == Phase::empty);
    CHECK(!cmd(r, host, "{\"type\":\"load\",\"id\":\"nope\"}", 0));
    CHECK(cmd(r, host, "{\"type\":\"load\",\"id\":\"aqz-KE-bpKQ\",\"title\":\"A \\\"b\\\"\"}", 1000));
    CHECK(r.phase() == Phase::loading && r.load_number() == 1);
    // Waits for the slow friend, and ignores a "ready" for another video.
    cmd(r, host, "{\"type\":\"ready\",\"load\":1,\"duration\":60000}", 1500);
    cmd(r, friend_, "{\"type\":\"ready\",\"load\":0}", 1600);
    r.tick(5000);
    CHECK(r.phase() == Phase::loading && r.position(5000) == 0);
    cmd(r, friend_, "{\"type\":\"ready\",\"load\":1}", 6000);
    CHECK(r.phase() == Phase::playing);
    CHECK(r.position(6000) == 0 && r.position(6400) == 0 && r.position(7400) == 1000);
    cmd(r, friend_, "{\"type\":\"pause\"}", 8400);
    CHECK(r.phase() == Phase::paused && r.position(99999) == 2000);
    cmd(r, host, "{\"type\":\"play\"}", 10000);
    CHECK(r.position(11400) == 3000);
    cmd(r, host, "{\"type\":\"seek\",\"pos\":30000}", 12000);
    CHECK(r.position(12400) == 30000 && r.position(13400) == 31000);
    cmd(r, host, "{\"type\":\"seek\",\"pos\":999999}", 13000);
    CHECK(r.position(13000) == 60000); // clamped to the length
    r.tick(13500);
    CHECK(r.phase() == Phase::ended);
    cmd(r, host, "{\"type\":\"play\"}", 14000);
    CHECK(r.phase() == Phase::playing && r.position(15400) == 1000);

    // The queue moves on by itself.
    cmd(r, friend_, "{\"type\":\"queue\",\"id\":\"YE7VzlLtp-4\"}", 15400);
    CHECK(r.queue().size() == 1 && r.phase() == Phase::playing);
    for (std::int64_t t = 16000; t < 78000; t += 5000)
    {
        for (const Member &m : r.members())
            r.find(m.token)->last_seen = t;
        r.tick(t);
    }
    CHECK(r.queue().empty() && r.phase() == Phase::loading && r.load_number() == 2);

    // Someone who never buffers holds the room for 20 seconds at most.
    const std::int64_t t = 80000;
    for (const Member &m : r.members())
        r.find(m.token)->last_seen = t + 20000;
    cmd(r, host, "{\"type\":\"load\",\"id\":\"aqz-KE-bpKQ\"}", t);
    cmd(r, host, "{\"type\":\"ready\",\"load\":3,\"duration\":60000}", t + 100);
    r.tick(t + 19000);
    CHECK(r.phase() == Phase::loading);
    r.tick(t + 20000);
    CHECK(r.phase() == Phase::playing);

    // Pausing while it loads means it starts paused.
    cmd(r, host, "{\"type\":\"load\",\"id\":\"aqz-KE-bpKQ\"}", t + 20100);
    cmd(r, host, "{\"type\":\"pause\"}", t + 20200);
    cmd(r, host, "{\"type\":\"ready\",\"load\":4,\"duration\":60000}", t + 20300);
    cmd(r, friend_, "{\"type\":\"cant\",\"load\":4}", t + 20400);
    CHECK(r.phase() == Phase::paused);

    // Host-only mode: guests may chat and queue, nothing else.
    CHECK(!cmd(r, friend_, "{\"type\":\"hostonly\",\"on\":true}", t));
    CHECK(cmd(r, host, "{\"type\":\"hostonly\",\"on\":true}", t));
    CHECK(!cmd(r, friend_, "{\"type\":\"play\"}", t) && r.phase() == Phase::paused);
    CHECK(!cmd(r, friend_, "{\"type\":\"load\",\"id\":\"aqz-KE-bpKQ\"}", t));
    CHECK(cmd(r, friend_, "{\"type\":\"queue\",\"id\":\"aqz-KE-bpKQ\"}", t));
    CHECK(cmd(r, friend_, "{\"type\":\"chat\",\"text\":\"hi <b>\\\"\"}", t));

    // What a member receives is valid and says the same thing.
    RoomState s;
    std::int64_t now = 0;
    CHECK(parse_state(r.state_json(friend_, 123456), s, now));
    CHECK(now == 123456 && s.you == friend_ && s.me()->name == "Vin 2" && s.phase == Phase::paused);
    CHECK(s.members.size() == 2 && s.members[0].host && s.queue.size() == 1 && s.host_only);
    CHECK(s.chat.back().text == "hi <b>\"" && s.chat.back().from == "Vin 2");
    CHECK(s.position(123456) == r.position(123456));

    // Silent members disappear.
    r.find(r.members()[0].token)->last_seen = 200000;
    r.tick(200000);
    CHECK(r.members().size() == 1 && r.members()[0].id == host);
    Room full;
    for (std::size_t i = 0; i < Room::max_members; ++i)
        CHECK(full.join("x", "web", false, 0) != nullptr);
    CHECK(full.join("x", "web", false, 0) == nullptr);
    CHECK(!cmd(full, 1, "[", 0) && !cmd(full, 1, "{\"type\":\"what\"}", 0) && !cmd(full, 99, "{}", 0));
}

static bool said(const Room &r, int you, const char *text)
{
    return r.state_json(you, 0).find(text) != std::string::npos;
}
static void test_leaving()
{
    Room r;
    const int host = r.join("Ann", "ps5", true, 0)->id;
    const int bob = r.join("Bob", "web", false, 0)->id;
    r.leave(bob, 10);
    CHECK(said(r, host, "Bob left the room"));
    const int cat = r.join("Cat", "web", false, 100)->id;
    r.connection_broke(cat, 1000);
    r.heard(cat, 3000); // back in time
    r.heard(host, 9000);
    r.tick(9000);
    CHECK(r.members().size() == 2 && !said(r, host, "Cat lost"));
    r.connection_broke(cat, 10000);
    r.tick(14900);
    CHECK(r.members().size() == 2);
    r.tick(15100);
    CHECK(r.members().size() == 1 && said(r, host, "Cat lost connection"));
    const int dan = r.join("Dan", "web", false, 16000)->id;
    const int before = r.seq();
    r.leave(dan, 16100, Room::Exit::reconnecting);
    r.join("Dan", "web", false, 16100, true);
    CHECK(r.members().size() == 2 && r.seq() > before && !said(r, host, "Dan l"));
}

int main()
{
    test_leaving();
    codes();
    pictures();
    pieces();
    text();
    rules();
    std::printf("room tests passed (%d checks)\n", checks);
}
