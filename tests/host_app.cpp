// Two copies of the real app on one PC, driven only by controller buttons: one
// hosts, one joins with the code. Saves a picture of every screen.
#include "../src/big_heap.hpp"
#include "../src/app.hpp"
#include "../src/http.hpp"
#include "../src/platform.hpp"
#include "../src/qr.hpp"
#include "../src/screen_tile.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace wt;

static int failures = 0;
static std::string out_dir;
static std::uint32_t *shots[2];
static App *apps[2];
static long draws[2];
static std::int64_t draw_us[2];

static void ok(bool good, const char *what)
{
    std::printf("%s  %s\n", good ? "ok  " : "FAIL", what);
    failures += good ? 0 : 1;
}

static void step(std::uint32_t host, std::uint32_t guest)
{
    const std::uint32_t held[2] = {host, guest};
    for (int i = 0; i < 2; ++i)
    {
        apps[i]->update(held[i]);
        Canvas c{shots[i]};
        const std::int64_t t = mono_us();
        if (apps[i]->draw(c))
        {
            ++draws[i];
            draw_us[i] += mono_us() - t;
        }
    }
}
static void run(int ms)
{
    for (const std::int64_t end = mono_ms() + ms; mono_ms() < end; sleep_ms(8))
        step(0, 0);
}
static void tap(int who, std::uint32_t b)
{
    step(who == 0 ? b : 0, who == 1 ? b : 0);
    step(0, 0);
}
template <class F> static bool wait(int ms, F done)
{
    for (const std::int64_t end = mono_ms() + ms; mono_ms() < end; sleep_ms(8))
    {
        step(0, 0);
        if (done())
            return true;
    }
    return false;
}
static void shot(int who, const char *name)
{
    run(300); // the page has arrived; the rest settles at once
    apps[who]->settle_for_test();
    step(0, 0);
    FILE *f = std::fopen((out_dir + "/" + name + ".ppm").c_str(), "wb");
    if (f == nullptr)
        return;
    std::fprintf(f, "P6 1920 1080 255\n");
    std::string row(1920 * 3, '\0');
    for (int y = 0; y < 1080; ++y)
    {
        for (int x = 0; x < 1920; ++x)
            for (int k = 0; k < 3; ++k)
                row[static_cast<std::size_t>(x * 3 + k)] =
                    static_cast<char>(shots[who][y * 1920 + x] >> (8 * k));
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
}
// Types on a keyboard whose cursor starts at (row, col).
static void type(int who, const char *const *keys, const char *text, int row, int col)
{
    for (; *text != '\0'; ++text)
    {
        if (*text == ' ')
        {
            tap(who, pad::triangle);
            continue;
        }
        for (int r = 0; r < 4; ++r)
            if (const char *at = std::strchr(keys[r], *text))
            {
                const int c = static_cast<int>(at - keys[r]);
                // The last row of the code keyboard is short: leave it, then go across.
                for (; row > r; --row)
                    tap(who, pad::up);
                for (; col < c; ++col)
                    tap(who, pad::right);
                for (; col > c; --col)
                    tap(who, pad::left);
                for (; row < r; ++row)
                    tap(who, pad::down);
                tap(who, pad::cross);
                break;
            }
    }
}

static const char *const small[4] = {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm.?!"};
static const char *const symbols[4] = {"1234567890", "@#$%&*-+()", "_\":;/\\|~=^", ",<>[]{}`.?"};

static int finish()
{
    for (int i = 0; i < 2; ++i)
        std::printf("      %ld drawings, %lld us each\n", draws[i],
                    static_cast<long long>(draw_us[i] / (draws[i] > 0 ? draws[i] : 1)));
    delete apps[0];
    delete apps[1];
    std::printf("%s (%d failed)\n", failures == 0 ? "ALL OK" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}

// Films from a network folder and from a link, with tests/file_servers.py running.
static int files_part(App &host, App &guest)
{
    const auto together = [&](const char *what) {
        const bool on = wait(12000, [&] {
            return host.room().phase == Phase::playing && guest.room().phase == Phase::playing;
        });
        run(2500);
        const std::int64_t a = host.player().shown_pts_us(), b = guest.player().shown_pts_us();
        std::printf("      %s: host %lld ms, guest %lld ms %s\n", host.room().video.title.c_str(),
                    static_cast<long long>(a / 1000), static_cast<long long>(b / 1000),
                    guest.player().error().c_str());
        ok(on && a > 0 && (a > b ? a - b : b - a) < 90000, what);
    };
    tap(0, pad::triangle);
    tap(0, pad::l1);
    shot(0, "20-network-empty");
    tap(0, pad::cross);
    type(0, small, "127.0.0.1", 1, 0);
    tap(0, pad::r2);
    type(0, symbols, "/", 0, 0);
    tap(0, pad::r2);
    type(0, small, "films", 2, 4);
    ok(host.typed_for_test() == "127.0.0.1/films", "an address can be typed");
    shot(0, "21-address");
    tap(0, pad::options);
    type(0, small, "bad", 1, 0);
    tap(0, pad::options);
    tap(0, pad::l2);
    type(0, small, "secret", 1, 0);
    shot(0, "22-password");
    ok(host.typed_for_test() == "SECRET", "capitals can be typed");
    tap(0, pad::options);
    run(1500);
    shot(0, "23-refused-login");
    tap(0, pad::circle); // back to the list, forget it and add it again as a guest
    tap(0, pad::square);
    tap(0, pad::cross);
    type(0, small, "127.0.0.1", 1, 0);
    tap(0, pad::options);
    tap(0, pad::options); // no user name
    run(1500);
    shot(0, "24-no-share-list"); // the PC test cannot list shares
    tap(0, pad::circle);
    tap(0, pad::square);
    tap(0, pad::cross);
    type(0, small, "127.0.0.1", 1, 0);
    tap(0, pad::r2);
    type(0, symbols, "/", 0, 0);
    tap(0, pad::r2);
    type(0, small, "films", 2, 4);
    tap(0, pad::options);
    tap(0, pad::options);
    run(1500);
    shot(0, "25-folder"); // back, locked, Series, 4k.mp4, hevc 10bit.mkv...
    tap(0, pad::down);
    tap(0, pad::cross);
    run(1000);
    shot(0, "26-series");
    tap(0, pad::circle); // up again
    run(1000);
    tap(0, pad::down);
    tap(0, pad::down); // from Series, which stays chosen
    tap(0, pad::cross);
    together("a film from the network folder plays for both");
    tap(1, pad::down);
    shot(1, "27-film-guest");
    tap(1, pad::r1);
    tap(0, pad::triangle);
    tap(0, pad::l1); // the link tab
    type(0, small, "http", 1, 0);
    tap(0, pad::r2);
    type(0, symbols, "://", 1, 9);
    tap(0, pad::r2);
    type(0, small, "127.0.0.1", 2, 4);
    tap(0, pad::r2);
    type(0, symbols, ":44580/", 0, 0);
    tap(0, pad::r2);
    type(0, small, "moved", 2, 4);
    tap(0, pad::options);
    run(1500);
    shot(0, "28-link");
    tap(0, pad::cross);
    ok(wait(4000, [&] { return guest.room().video.title == "sun rise.mp4"; }), "the link was opened");
    together("a film from a link plays for both");
    tap(1, pad::circle);
    tap(1, pad::circle);
    run(1500);
    shot(0, "29-guest-left");
    return finish();
}

int main(int argc, char **argv)
{
    big_heap_open();
    out_dir = argc > 1 ? argv[1] : "/tmp";
    // The fast screen copy against the pixel-by-pixel formula.
    {
        constexpr std::size_t bytes = 0x1000000;
        auto *flat = static_cast<std::uint32_t *>(std::malloc(1920 * 1080 * 4));
        auto *tiled = static_cast<std::uint8_t *>(std::aligned_alloc(4096, bytes));
        for (unsigned i = 0; i < 1920 * 1080; ++i)
            flat[i] = i * 2654435761U;
        const Tiler tiler;
        const std::int64_t t = mono_us();
        tiler.copy(flat, tiled, 0, 1080);
        const std::int64_t took = mono_us() - t;
        long wrong = 0;
        for (unsigned y = 0; y < 1080; ++y)
            for (unsigned x = 0; x < 1920; ++x)
            {
                std::uint32_t v = 0;
                const std::size_t at = tiled_place(x, y);
                if (at + 4 > bytes)
                    ++wrong;
                else
                    std::memcpy(&v, tiled + at, 4);
                wrong += v != flat[y * 1920 + x];
            }
        std::printf("      screen copy took %lld us\n", static_cast<long long>(took));
        ok(wrong == 0, "the fast screen copy puts every pixel where the formula says");
        std::free(flat);
        std::free(tiled);
    }
    // QR codes of several lengths, read back by tests/check_shots.py.
    const char *links[] = {"http://192.168.1.23:41780/#7K2M", "http://10.0.0.2:41781/#0000", "A",
                           "http://255.255.255.255:42035/#ZZZZ"};
    for (int i = 0; i < 4; ++i)
    {
        bool cells[qr_size][qr_size];
        ok(make_qr(links[i], cells), "QR code made");
        FILE *f = std::fopen((out_dir + "/qr" + num(i) + ".pgm").c_str(), "wb");
        std::fprintf(f, "P5 %d %d 255\n", (qr_size + 8) * 8, (qr_size + 8) * 8);
        for (int y = 0; y < (qr_size + 8) * 8; ++y)
            for (int x = 0; x < (qr_size + 8) * 8; ++x)
            {
                const int cx = x / 8 - 4, cy = y / 8 - 4;
                const bool dark = cx >= 0 && cy >= 0 && cx < qr_size && cy < qr_size && cells[cy][cx];
                std::fputc(dark ? 0 : 255, f);
            }
        std::fclose(f);
    }

    std::remove(data_path("settings.json").c_str());
    for (int i = 0; i < 2; ++i)
    {
        setenv("WT_NAME", i == 0 ? "Vin" : "Sam", 1);
        shots[i] = static_cast<std::uint32_t *>(std::malloc(1920 * 1080 * 4));
        apps[i] = new App;
        ok(apps[i]->start(), "app started");
    }
    static const char *const text_keys[4] = {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm.?!"};
    static const char *const code_keys[4] = {"0123456789", "ABCDEFGHJK", "MNPQRSTVWX", "YZ"};
    App &host = *apps[0], &guest = *apps[1];

    shot(0, "1-home");
    // Everyone picks a picture: the host their console's own, the guest one from the gallery.
    for (int i = 0; i < 2; ++i)
    {
        tap(i, pad::down);
        tap(i, pad::down);
        tap(i, pad::cross);
        if (i == 0) // under Custom
        {
            shot(0, "1a-avatars");
            tap(0, pad::options);
            tap(0, pad::right);
            tap(0, pad::options);
            tap(0, pad::l1);
            ok(host.favorites_for_test() == 2, "favorites can be marked");
            shot(0, "1h-favorites");
            tap(0, pad::options);
            ok(host.favorites_for_test() == 1, "and removed again");
            tap(0, pad::r1);
            tap(0, pad::r1);
            shot(0, "1i-icons");
            for (int k = 0; k < 6; ++k)
                tap(0, pad::right);
            shot(0, "1j-icons-2");
            tap(0, pad::r1);
        }
        for (int k = 0; k < (i == 0 ? 1 : 2); ++k)
            tap(i, pad::right);
    }
    tap(1, pad::down);
    tap(0, pad::cross);
    tap(1, pad::cross);
    ok(host.picture_for_test() == "account", "the console's own picture can be chosen");
    ok(guest.picture_for_test() == "g32", "and one of the avatars");
    shot(0, "1b-picture-host");
    tap(0, pad::square);
    shot(0, "1f-large");
    ok(host.message_size_for_test() == 2, "messages can be large");
    tap(0, pad::square);
    shot(0, "1g-small");
    ok(host.message_size_for_test() == 0, "or small");
    tap(0, pad::square);
    ok(host.message_size_for_test() == 1, "and medium again");
    shot(1, "1c-picture-guest");
    tap(1, pad::triangle);
    shot(1, "1d-name");
    tap(1, pad::circle);
    for (int i = 0; i < 2; ++i)
        tap(i, pad::circle);
    shot(0, "1e-home-picture");
    tap(0, pad::options);
    ok(host.settings_for_test(), "the settings open from the first page");
    shot(0, "1k-settings");
    tap(0, pad::circle);
    tap(0, pad::up);
    tap(0, pad::up);
    tap(1, pad::up);
    tap(1, pad::up);
    tap(0, pad::cross);
    ok(wait(4000, [&] { return host.room().seq != 0; }), "the host is in their own room");
    shot(0, "2-lobby-host");
    tap(0, pad::right);
    tap(0, pad::right);
    tap(0, pad::cross);
    ok(host.sharing_for_test(), "the code can fill the screen");
    shot(0, "2b-share");
    tap(0, pad::square);
    tap(0, pad::circle);
    ok(!host.sharing_for_test() && host.in_room_for_test(), "Circle only closes that");
    tap(0, pad::circle);
    shot(0, "2c-close-asks");
    tap(0, pad::circle);
    ok(host.in_room_for_test(), "Circle in the lobby asks first");
    tap(0, pad::left);
    tap(0, pad::cross);
    run(400);
    shot(0, "2d-invite");
    {
        // A full room: the list becomes smaller.
        RoomAddress at;
        (void)decode_room_code(host.code_for_test(), at);
        std::vector<std::string> tokens;
        for (const char *name : {"Alexandra the Great", "Bo", "Casey", "Dana", "Eli", "Flo", "Gus"})
        {
            const HttpReply r = http_request(0x7F000001U, at.port, "POST", "/api/join",
                                             "{\"key\":\"" + at.key + "\",\"name\":\"" + name +
                                                 "\",\"kind\":\"web\",\"pic\":\"g" + num(25 + static_cast<int>(tokens.size())) + "\"}", 3000);
            const std::size_t i = r.body.find("\"token\":\"");
            tokens.push_back(i == std::string::npos ? "" : r.body.substr(i + 9, r.body.find('"', i + 9) - i - 9));
        }
        ok(wait(3000, [&] { return host.room().members.size() == 8; }), "eight people in the lobby");
        run(6000);
        shot(0, "2e-full");
        for (const std::string &t : tokens)
            (void)http_request(0x7F000001U, at.port, "POST", "/api/leave?t=" + t, "", 3000);
        ok(wait(3000, [&] { return host.room().members.size() == 1; }), "and they left");
    }
    tap(0, pad::left);

    tap(1, pad::down);
    tap(1, pad::cross);
    type(1, code_keys, "Y0Z9XY1K7Z5M", 1, 0);
    ok(guest.typed_for_test() == "Y0Z9XY1K7Z5M", "every corner of the code keyboard can be reached");
    for (int i = 0; i < 12; ++i)
        tap(1, pad::square);
    const std::string room_code = host.code_for_test();
    type(1, code_keys, room_code.c_str(), 2, 0);
    shot(1, "3-code-entry");
    tap(1, pad::options);
    ok(wait(6000, [&] { return guest.room().seq != 0; }), "the guest joined with the typed code");
    ok(wait(3000, [&] { return host.room().members.size() == 2; }), "the host sees two people");
    shot(0, "4b-joined");
    ok(host.room().members[1].pic == "g32" && host.room().chat.back().pic == "g32" &&
           host.room().chat.back().who == "Sam",
       "the message about joining has the guest's picture");
    ok(wait(3000, [&] { return guest.has_face_for_test(guest.room().members[0].pic); }) &&
           guest.room().members[0].pic == "p1",
       "the host's photo reached the guest");
    shot(1, "4-lobby-guest");
    if (argc > 2)
        return files_part(host, guest);

    tap(0, pad::triangle);
    type(0, text_keys, "big buck bunny", 1, 0);
    tap(0, pad::options);
    run(100);
    shot(0, "5-searching");
    ok(wait(15000, [&] { return host.results_for_test() > 0; }), "search found videos");
    run(3500);
    shot(0, "6-results");
    tap(0, pad::cross); // play the first
    run(150);
    shot(0, "7-loading");
    const bool started = wait(30000, [&] {
        return host.room().phase == Phase::playing && guest.room().phase == Phase::playing;
    });
    ok(started, "the video started for both");
    run(5000);
    auto apart = [&] {
        const std::int64_t a = host.player().shown_pts_us(), b = guest.player().shown_pts_us();
        std::printf("      pictures: host %lld ms, guest %lld ms; sound off by %lld / %lld us\n",
                    static_cast<long long>(a / 1000), static_cast<long long>(b / 1000),
                    static_cast<long long>(host.player().audio_error_us()),
                    static_cast<long long>(guest.player().audio_error_us()));
        return (a > b ? a - b : b - a) < 90000 && a > 0;
    };
    ok(apart(), "both show the same moment while playing");
    tap(1, pad::down);
    shot(1, "8-playing-guest");
    run(5000);
    shot(0, "9-playing-no-overlay");

    tap(1, pad::cross); // the guest pauses
    ok(wait(3000, [&] { return host.room().phase == Phase::paused; }), "the guest can pause for both");
    run(600);
    ok(apart(), "both stopped at the same moment");
    shot(0, "10-paused");
    tap(0, pad::right);
    tap(0, pad::right);
    tap(0, pad::right);
    const std::int64_t before = host.room().pos;
    run(2500);
    ok(host.room().pos == before + 30000, "three presses jump 30 seconds");
    ok(apart(), "both jumped to the same moment");
    tap(0, pad::cross);
    run(3000);
    ok(host.room().phase == Phase::playing && apart(), "playing again, together");
    tap(0, pad::triangle); // back in the results: queue the second one
    tap(0, pad::down);
    tap(0, pad::square);
    ok(wait(2000, [&] { return guest.room().queue.size() == 1; }), "a video went in the queue");
    tap(0, pad::circle);

    tap(1, pad::square);
    tap(1, pad::down);
    tap(1, pad::cross);
    run(400);
    shot(0, "11-chat-toast");
    tap(1, pad::up);
    tap(1, pad::cross);
    type(1, text_keys, "no", 1, 0);
    ok(guest.chat_typing_for_test(), "a message is typed in the chat panel");
    tap(1, pad::circle);
    ok(!guest.chat_typing_for_test() && guest.in_room_for_test(), "Circle brings the ready-made ones back");
    tap(1, pad::cross);
    const std::int64_t playing_at = guest.player().shown_pts_us();
    type(1, text_keys, "this bit is great", 1, 0);
    shot(1, "12-chat-typing");
    ok(guest.player().shown_pts_us() > playing_at + 500000, "the video goes on while typing");
    tap(1, pad::options);
    run(400);
    ok(host.room().chat.back().text == "This bit is great" && !guest.chat_typing_for_test(),
       "it was sent, and the ready-made ones are back");
    shot(1, "13-chat");

    tap(0, pad::options);
    tap(0, pad::down);
    tap(0, pad::cross); // host only
    ok(wait(2000, [&] { return guest.room().host_only; }), "only the host may control now");
    shot(0, "14-panel");
    tap(1, pad::circle);
    tap(1, pad::cross);
    run(500);
    ok(host.room().phase == Phase::playing, "the guest can no longer pause");
    shot(1, "15-refused");
    tap(0, pad::up); // friends outside my home (there is no router code on the PC)
    tap(0, pad::cross);
    run(300);
    shot(0, "16-outside-failed");
    tap(0, pad::circle);
    const std::string first = host.room().video.id;
    tap(0, pad::r1);
    ok(wait(25000, [&] {
           return host.room().video.id != first && host.room().phase == Phase::playing &&
                  guest.room().phase == Phase::playing;
       }),
       "the queued video follows");
    run(2500);
    ok(apart(), "and it is in step as well");

    tap(0, pad::options);
    for (int i = 0; i < 3; ++i)
        tap(0, pad::down);
    tap(0, pad::cross);
    ok(host.message_size_for_test() == 2, "the size can be changed in a room");
    host.toast_for_test("Sam added a video");
    shot(0, "16b-large-in-room");
    tap(0, pad::up);
    tap(0, pad::cross); // 1080p for the host only
    run(300);
    const bool sharp = wait(15000, [&] { return host.player().state() == Player::State::ready; });
    run(4000);
    ok(sharp && apart(), "changing the picture quality keeps the host in step");
    tap(0, pad::up);
    tap(0, pad::up);
    tap(0, pad::up); // wraps round to "close the room"
    tap(0, pad::cross);
    shot(0, "17-close-confirm");
    const std::int64_t t = mono_ms();
    tap(0, pad::cross);
    ok(wait(8000, [&] { return !host.in_room_for_test(); }), "the host closed the room");
    std::printf("      closing took %lld ms\n", static_cast<long long>(mono_ms() - t));
    ok(wait(15000, [&] { return !guest.in_room_for_test(); }), "the guest was told");
    ok(guest.over_for_test() && guest.player().state() == Player::State::idle,
       "the guest sees that the party is over, and the video stopped");
    shot(1, "18-guest-over");
    tap(1, pad::cross);
    ok(guest.over_for_test(), "a button pressed at that moment does not skip it");
    run(1000);
    tap(1, pad::cross);
    ok(!guest.over_for_test() && !host.over_for_test(), "then Cross leads home; the host never saw it");
    shot(1, "19-guest-home");
    return finish();
}
