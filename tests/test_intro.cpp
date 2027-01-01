// The opening film: plays through, any button skips it, and the app opens without it too.
#include "../src/app.hpp"
#include "../src/platform.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace wt;

static int failures = 0;
static std::uint32_t *screen;
static void ok(bool good, const char *what)
{
    std::printf("%s  %s\n", good ? "ok  " : "FAIL", what);
    failures += good ? 0 : 1;
}
static void save(const std::string &path)
{
    if (FILE *f = std::fopen(path.c_str(), "wb"))
    {
        std::fprintf(f, "P6 1920 1080 255\n");
        for (int i = 0; i < 1920 * 1080; ++i)
            std::fwrite(&screen[i], 1, 3, f);
        std::fclose(f);
    }
}

struct Result
{
    long ms = 0;
    int pictures = 0;
    std::int64_t worst_sound = 0;
    bool typed = false; // the skip also pressed something on the first page
};
// Holds `button` from down_ms to up_ms.
static Result open_app(const std::string &shots, std::uint32_t button, long down_ms, long up_ms)
{
    App &app = *new App;
    Result r;
    ok(app.start(true), "the app starts");
    const std::int64_t began = mono_ms();
    Canvas c{screen};
    long next_shot = 1000;
    while (app.intro_for_test() && mono_ms() - began < 20000)
    {
        const long at = static_cast<long>(mono_ms() - began);
        app.update(at >= down_ms && at < up_ms ? button : 0);
        if (app.intro_for_test() && app.draw(c))
        {
            ++r.pictures;
            if (!shots.empty() && at >= next_shot)
            {
                save(shots + "/intro-" + std::to_string(next_shot / 1000) + ".ppm");
                next_shot += 4000;
            }
        }
        const std::int64_t off = app.player().audio_error_us();
        if (at > 2000 && (off < 0 ? -off : off) > r.worst_sound)
            r.worst_sound = off < 0 ? -off : off;
        sleep_ms(4);
    }
    r.ms = static_cast<long>(mono_ms() - began);
    // The skipping button stays down for a moment, then comes up.
    for (int i = 0; i < 100; ++i)
    {
        app.update(i < 20 ? button : 0);
        (void)app.draw(c);
        sleep_ms(8);
    }
    r.typed = app.in_room_for_test() || !app.typed_for_test().empty();
    if (!shots.empty())
        save(shots + "/intro-home.ppm");
    delete &app;
    return r;
}

int main(int argc, char **argv)
{
    screen = static_cast<std::uint32_t *>(std::calloc(1920 * 1080, 4));
    const std::string shots = argc > 1 ? argv[1] : "";
    const long never = 1 << 30;
    Result r = open_app(shots, 0, never, never);
    std::printf("      %ld ms, %d pictures, sound at most %lld ms off\n", r.ms, r.pictures,
                static_cast<long long>(r.worst_sound / 1000));
    ok(r.ms > 9900 && r.ms < 12000, "the film plays to its end, then the app opens");
    ok(r.pictures > 225, "without dropping pictures");
    ok(r.worst_sound < 40000, "with the sound in step");
    r = open_app("", pad::cross, 2000, never);
    std::printf("      %ld ms\n", r.ms);
    ok(r.ms >= 2000 && r.ms < 2300, "Cross skips it at once");
    ok(!r.typed, "and does nothing else");
    r = open_app("", 0x100000, 1500, never);
    ok(r.ms >= 1500 && r.ms < 1800, "so does the touch pad");
    r = open_app("", pad::cross, 0, 1000);
    ok(r.ms > 9900, "the button that opened the app does not skip it");
    setenv("WT_ASSETS", (std::string(std::getenv("WT_ASSETS")) + "-no-film").c_str(), 1);
    r = open_app("", 0, never, never);
    ok(r.ms < 300, "without the film the app opens at once");
    std::printf("%s (%d failed)\n", failures == 0 ? "ALL OK" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
