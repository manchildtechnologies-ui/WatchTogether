// Many threads take, grow, check and give back blocks around the size where the app's own area starts.
#include "../src/big_heap.hpp"
#include "../src/util.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>

static std::atomic<int> bad{0};
static bool holds(const unsigned char *p, std::size_t n, unsigned char v)
{
    for (std::size_t i = 0; i < n; i += 61)
        if (p[i] != v)
            return false;
    return p[n - 1] == v;
}
static void *work(void *arg)
{
    unsigned r = static_cast<unsigned>(reinterpret_cast<std::size_t>(arg)) * 7919 + 1;
    const auto rnd = [&] { return r = r * 1103515245 + 12345, (r >> 8) & 0xffffff; };
    unsigned char *p[24] = {};
    std::size_t n[24] = {};
    for (int step = 0; step < 6000; ++step)
    {
        const unsigned i = rnd() % 24;
        const auto v = static_cast<unsigned char>(i + 1);
        if (p[i] != nullptr && !holds(p[i], n[i], v))
            ++bad;
        const std::size_t want = 1 + rnd() % (rnd() % 8 == 0 ? 3000000 : 90000);
        const unsigned kind = rnd() % 4;
        if (kind == 0 && p[i] != nullptr)
        {
            const std::size_t same = want < n[i] ? want : n[i];
            p[i] = static_cast<unsigned char *>(std::realloc(p[i], want));
            if (p[i] == nullptr || !holds(p[i], same, v))
                ++bad;
        }
        else
        {
            std::free(p[i]);
            void *q = nullptr;
            if (kind == 1)
            {
                q = std::calloc(1, want);
                if (q != nullptr && !holds(static_cast<unsigned char *>(q), want, 0))
                    ++bad;
            }
            else if (kind == 2)
            {
                if (posix_memalign(&q, 64, want) != 0 || reinterpret_cast<std::size_t>(q) % 64 != 0)
                    ++bad;
            }
            else
                q = std::malloc(want);
            p[i] = static_cast<unsigned char *>(q);
        }
        if (p[i] == nullptr)
        {
            ++bad;
            break;
        }
        n[i] = want;
        std::memset(p[i], v, want);
    }
    for (auto *q : p)
        std::free(q);
    return nullptr;
}
int main()
{
    wt::big_heap_open();
    wt::big_heap_probe();
    pthread_t t[8];
    for (std::size_t i = 0; i < 8; ++i)
        pthread_create(&t[i], nullptr, work, reinterpret_cast<void *>(i + 1));
    for (pthread_t x : t)
        pthread_join(x, nullptr);
    wt::big_heap_report();
    std::printf("%s (%d wrong)\n", bad == 0 ? "memory tests passed" : "FAIL memory tests", bad.load());
    return bad != 0;
}
