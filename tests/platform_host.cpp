// Stands in for the console on a PC: files from ./assets, silent audio at real speed.
#include "../src/platform.hpp"
#include "../src/trace.hpp"
#include "../src/util.hpp"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

std::atomic<double> host_audio_level{0}; // loudness of what was played, for tests
std::atomic<long> host_audio_grains{0};

extern "C" void trace_open(void)
{
}
extern "C" void trace(const char *format, ...)
{
    static const std::int64_t start = wt::mono_ms();
    if (std::getenv("WT_QUIET") != nullptr)
        return;
    char line[600];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    std::fprintf(stderr, "[%7lld] %s\n", static_cast<long long>(wt::mono_ms() - start), line);
}

namespace wt
{
std::string asset_path(const char *name)
{
    const char *root = std::getenv("WT_ASSETS");
    return std::string(root != nullptr ? root : "assets") + "/" + name;
}
std::string data_path(const char *name)
{
    const char *dir = std::getenv("WT_DATA");
    return std::string(dir != nullptr ? dir : "/tmp/watch-together-test-") + name;
}
bool read_file(const std::string &path, std::string &out, std::size_t max_bytes)
{
    FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr)
        return false;
    out.resize(max_bytes + 1);
    const std::size_t n = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    out.resize(n);
    return n > 0 && n <= max_bytes;
}
bool write_file(const std::string &path, const std::string &text)
{
    FILE *f = std::fopen(path.c_str(), "wb");
    if (f == nullptr)
        return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    return std::fclose(f) == 0 && ok;
}
std::string user_name()
{
    const char *name = std::getenv("WT_NAME");
    return name != nullptr ? name : "Vintendo";
}
std::string user_picture()
{
    const char *file = std::getenv("WT_PICTURE");
    return file != nullptr ? file : "";
}
static thread_local std::int64_t next_grain = 0; // each player's sound thread has its own device
int audio_open()
{
    next_grain = mono_us(); // opened on the thread that plays
    return 1;
}
void audio_write(int, const std::int16_t *samples)
{
    // The device queues two grains, then makes the caller wait.
    const std::int64_t now = mono_us();
    if (next_grain < now)
        next_grain = now;
    next_grain += static_cast<std::int64_t>(audio_grain) * 1000000 / audio_rate;
    double sum = 0;
    for (int i = 0; i < audio_grain * 2; ++i)
        sum += static_cast<double>(samples[i]) * samples[i];
    host_audio_level.store(host_audio_level.load() * 0.99 + sum / (audio_grain * 2) * 0.01);
    host_audio_grains.fetch_add(1);
    const std::int64_t ahead = next_grain - now - audio_latency_us;
    if (ahead > 0)
    {
        timespec ts{0, static_cast<long>(ahead * 1000)};
        nanosleep(&ts, nullptr);
    }
}
void audio_close(int)
{
}
std::size_t big_free_space()
{
    return std::size_t{1} << 30;
}
void *big_alloc(std::size_t bytes)
{
    return std::aligned_alloc(4096, (bytes + 4095) & ~std::size_t{4095});
}
void keep_awake()
{
}
} // namespace wt
