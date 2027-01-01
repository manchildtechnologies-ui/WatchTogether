// test_play <video id>...: asks YouTube for each video as the app does, reads its first bytes and
// plays its first seconds.
#include "../src/big_heap.hpp"
#include "../src/platform.hpp"
#include "../src/player.hpp"
#include "../src/youtube_net.hpp"

#include <atomic>
#include <cstdio>
#include <vector>

int main(int argc, char **argv)
{
    wt::big_heap_open();
    std::string text, error;
    yt::Config config;
    if (!wt::read_file("assets/youtube.json", text, 65536) || !yt::parse_config(text, config, error))
        return 2;
    int bad = 0;
    for (int i = 1; i < argc; ++i)
    {
        yt::Choice choice;
        std::string agent;
        if (!yt::resolve(config, argv[i], choice, agent, error))
        {
            std::printf("%s: no player: %s\n", argv[i], error.c_str());
            ++bad;
            continue;
        }
        const std::size_t at = choice.video_url.find("itag=");
        std::printf("%s: %dp %s size %lld\n", argv[i], choice.height,
                    choice.video_url.substr(at, 8).c_str(), static_cast<long long>(choice.video_size));
        std::vector<std::uint8_t> out(256 * 1024);
        std::atomic<bool> stop{false};
        for (const std::string &url : {choice.video_url, choice.audio_url})
        {
            yt::RangeFetcher fetcher;
            std::string why;
            const long status = fetcher.fetch(url, agent, true, 0, out.data(), out.size(), stop, why);
            std::printf("   %ld %s %.4s\n", status, why.c_str(), reinterpret_cast<char *>(out.data()) + 4);
            bad += status != 206;
        }
        static wt::Player player;
        player.set_line(0, wt::mono_us(), true);
        bool good = player.start(choice, agent, true);
        for (int t = 0; good && t < 150 && player.state() != wt::Player::State::ready &&
                        player.state() != wt::Player::State::failed; ++t)
            wt::sleep_ms(100);
        good = good && player.state() == wt::Player::State::ready;
        std::printf("   %s %s\n", good ? "plays" : "FAIL", player.error().c_str());
        bad += !good;
        player.stop();
    }
    return bad != 0;
}
