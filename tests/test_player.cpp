// Plays a real YouTube video on the PC against a simulated room and measures the sync.
#include "../src/platform.hpp"
#include "../src/player.hpp"
#include "../src/youtube_net.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>

extern std::atomic<double> host_audio_level;
using namespace wt;

static Player player;
static int bad = 0;
static void check(const char *name, bool ok, const char *detail)
{
    std::printf("%s %-34s %s\n", ok ? "ok  " : "FAIL", name, detail);
    bad += ok ? 0 : 1;
}
// Watches for a while and reports how far picture and sound were from the room.
static void measure(const char *name, int run_ms, bool moving)
{
    std::int64_t worst = 0, sound = 0;
    int serial = 0, first = -1, frames = 0;
    for (const std::int64_t end = mono_ms() + run_ms; mono_ms() < end; sleep_ms(5))
    {
        player.frame(serial);
        first = first < 0 ? serial : first;
        const std::int64_t off = std::llabs(player.shown_pts_us() - player.target_us(mono_us()));
        worst = off > worst ? off : worst;
        const std::int64_t a = std::llabs(player.audio_error_us());
        sound = a > sound ? a : sound;
    }
    frames = serial - first;
    char text[200];
    std::snprintf(text, sizeof text, "picture within %lld ms, sound within %lld ms, %d pictures, level %.0f",
                  static_cast<long long>(worst / 1000), static_cast<long long>(sound / 1000), frames,
                  host_audio_level.load());
    check(name, worst < 90000 && player.state() == Player::State::ready && !player.buffering() &&
                    (!moving || (sound < 35000 && frames > run_ms / 1000 * 22)), text);
}

int main(int argc, char **argv)
{
    const char *id = argc > 1 ? argv[1] : "aqz-KE-bpKQ";
    yt::net_init();
    yt::Config config;
    std::string source, error, agent;
    if (!yt::load_config(config, source, error))
        return 1;
    if (argc > 2)
        config.max_height = std::atoi(argv[2]);
    yt::Choice c;
    if (!yt::resolve(config, id, c, agent, error))
    {
        std::printf("resolve failed: %s\n", error.c_str());
        return 1;
    }
    std::printf("%s by %s, %dp, %lld ms, video %lld KB, audio %lld KB, ip %s\n", c.title.c_str(),
                c.channel.c_str(), c.height, static_cast<long long>(c.duration_ms),
                static_cast<long long>(c.video_size / 1024), static_cast<long long>(c.audio_size / 1024),
                c.public_ip.empty() ? "unknown" : "seen");
    const std::int64_t begin = mono_ms();
    player.set_line(0, mono_us(), false);
    player.start(c, agent, true);
    while (player.state() == Player::State::starting && mono_ms() - begin < 20000)
        sleep_ms(5);
    char text[100];
    std::snprintf(text, sizeof text, "after %lld ms", static_cast<long long>(mono_ms() - begin));
    check("ready", player.state() == Player::State::ready, text);
    player.set_line(0, mono_us() + 400000, true);
    sleep_ms(1500);
    measure("plays from the start", 5000, true);
    const std::int64_t mid = c.duration_ms * 1000 / 2;
    player.set_line(mid, mono_us() + 400000, true);
    sleep_ms(4000);
    measure("jump to the middle", 4000, true);
    player.set_line(player.target_us(mono_us()), mono_us(), false);
    sleep_ms(300);
    measure("paused", 1000, false);
    player.set_line(30000000, mono_us(), false);
    sleep_ms(3500);
    measure("seek back while paused", 500, false);
    int serial = 0;
    if (const std::uint32_t *f = player.frame(serial))
    {
        FILE *out = std::fopen("/tmp/wt-frame.ppm", "wb");
        std::fprintf(out, "P6 1920 1080 255\n");
        for (int i = 0; i < 1920 * 1080; ++i)
            std::fwrite(&f[i], 1, 3, out);
        std::fclose(out);
    }
    player.set_line(30000000, mono_us(), true);
    sleep_ms(1500);
    measure("resume", 3000, true);
    player.set_line(player.target_us(mono_us()) + 600000, mono_us(), true);
    sleep_ms(1500);
    measure("small nudge forward", 2000, true);
    player.set_line(c.duration_ms * 1000 - 2000000, mono_us(), true);
    sleep_ms(6000);
    check("survives the end", player.state() == Player::State::ready, "");
    player.set_line(1000000, mono_us(), true);
    sleep_ms(4000);
    measure("starts over after the end", 2000, true);
    const std::int64_t t = mono_ms();
    player.stop();
    std::snprintf(text, sizeof text, "%lld ms", static_cast<long long>(mono_ms() - t));
    check("stops quickly", mono_ms() - t < 500, text);
    return bad == 0 ? 0 : 1;
}
