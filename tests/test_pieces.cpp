// test_pieces <video id> <seconds>...: plays from each of these moments for a while, through
// YouTube's list of pieces, and checks that the picture and the sound follow the clock.
#include "../src/big_heap.hpp"
#include "../src/platform.hpp"
#include "../src/player.hpp"
#include "../src/youtube_net.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>

int main(int argc, char **argv)
{
    using State = wt::Player::State;
    wt::big_heap_open();
    std::string text, error, agent;
    yt::Config config;
    if (argc < 3 || !wt::read_file("assets/youtube.json", text, 65536) ||
        !yt::parse_config(text, config, error))
        return 2;
    config.max_height = 1080;
    yt::Choice choice;
    const std::int64_t asked = wt::mono_ms();
    if (!yt::resolve(config, argv[1], choice, agent, error) || !choice.video_list)
        return std::printf("FAIL no list: %s\n", error.c_str()), 1;
    std::printf("%s: %dp, %d pieces, %lld s, found in %lld ms\n", argv[1], choice.height,
                choice.video_list->count(), static_cast<long long>(choice.duration_ms / 1000),
                static_cast<long long>(wt::mono_ms() - asked));
    // Does this visitor get the plain file past the first minute?
    yt::RangeFetcher fetcher;
    static std::uint8_t out[1000];
    std::atomic<bool> stop{false};
    std::printf("  the plain file after a minute: %ld\n",
                fetcher.fetch(choice.audio_url, agent, true, 1200000, out, sizeof out, stop, error));
    static wt::Player player;
    int bad = 0;
    for (int i = 2; i < argc; ++i)
    {
        const std::int64_t from = std::atoll(argv[i]) * 1000000, began = wt::mono_us();
        player.set_line(from, began, i > 2);
        if (i == 2 && !player.start(choice, agent, true))
            return 1;
        int serial = 0, last = -1, pictures = 0;
        while (player.state() == State::starting && wt::mono_us() - began < 15000000)
            wt::sleep_ms(5);
        if (i == 2)
            player.set_line(from, wt::mono_us(), true);
        std::int64_t settled = 0;
        const std::int64_t line = i == 2 ? wt::mono_us() : began;
        while (player.state() == State::ready && wt::mono_us() - began < 9000000)
        {
            (void)player.frame(serial);
            pictures += serial != last;
            last = serial;
            const std::int64_t off = player.shown_pts_us() - (from + wt::mono_us() - line);
            if (settled == 0 && off > -100000 && off < 100000)
                settled = wt::mono_us() - began;
            wt::sleep_ms(5);
        }
        const std::int64_t off = player.shown_pts_us() / 1000 - (from + wt::mono_us() - line) / 1000;
        const std::int64_t sound = player.audio_error_us();
        const bool good = player.state() == State::ready && settled > 0 && off > -100 && off < 40 &&
                          sound > -40000 && sound < 40000;
        std::printf("%s  from %s s: there after %lld ms, %d pictures, picture %lld ms off, sound %lld us off %s\n",
                    good ? "ok  " : "FAIL", argv[i], static_cast<long long>(settled / 1000), pictures,
                    static_cast<long long>(off), static_cast<long long>(sound), player.error().c_str());
        bad += !good;
    }
    player.stop();
    return bad != 0;
}
