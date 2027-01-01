/*
 * Watch Together - memory for large blocks.
 *
 * The console's own malloc is shared with the system libraries and looks too small for HD video,
 * so blocks of 32 KB and more come from one area the app owns. The linker sends every malloc
 * call here (--wrap); small blocks, and large ones when the area is full, still use the console's.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "big_heap.hpp"

#include "platform.hpp"
#include "trace.hpp"
#include "util.hpp"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>

extern "C"
{
    void *__real_malloc(std::size_t);
    void *__real_calloc(std::size_t, std::size_t);
    void *__real_realloc(void *, std::size_t);
    int __real_posix_memalign(void **, std::size_t, std::size_t);
    void __real_free(void *);
}

namespace wt
{
namespace
{
constexpr std::size_t page = 16 * 1024;
constexpr std::size_t most_pages = 512 * 1024 * 1024 / page; // enough for 4K files
constexpr std::size_t fewest_pages = 192 * 1024 * 1024 / page;
std::size_t pages = 0;
constexpr std::size_t large = 32 * 1024;

std::uint8_t *area = nullptr; // set once, before any thread starts
std::uint16_t length[most_pages];  // at the first page of a used block: how many pages it has
std::atomic_flag busy = ATOMIC_FLAG_INIT;
std::size_t next_page = 0, used = 0, most = 0;
std::atomic<int> refused{0};

struct Hold
{
    Hold()
    {
        while (busy.test_and_set(std::memory_order_acquire))
            sleep_ms(0);
    }
    ~Hold()
    {
        busy.clear(std::memory_order_release);
    }
};

bool ours(const void *p)
{
    const auto *b = static_cast<const std::uint8_t *>(p);
    return area != nullptr && b >= area && b < area + pages * page;
}
std::size_t index_of(const void *p)
{
    return static_cast<std::size_t>(static_cast<const std::uint8_t *>(p) - area) / page;
}

void *search(std::size_t from, std::size_t to, std::size_t want)
{
    std::size_t run = 0;
    for (std::size_t i = from; i < to;)
    {
        if (length[i] != 0)
        {
            i += length[i];
            run = 0;
            continue;
        }
        ++i;
        if (++run == want)
        {
            const std::size_t first = i - want;
            length[first] = static_cast<std::uint16_t>(want);
            used += want;
            most = used > most ? used : most;
            next_page = i;
            return area + first * page;
        }
    }
    return nullptr;
}

void *take(std::size_t bytes)
{
    if (area == nullptr || bytes < large || bytes > pages * page)
        return nullptr;
    const std::size_t want = (bytes + page - 1) / page;
    Hold hold;
    void *p = search(next_page, pages, want);
    return p != nullptr ? p : search(0, pages, want);
}

void give(void *p)
{
    Hold hold;
    const std::size_t i = index_of(p);
    used -= length[i];
    length[i] = 0;
    if (i < next_page)
        next_page = i; // always the start of a block or a free page
}

void *checked(void *p, std::size_t bytes)
{
    if (p == nullptr && bytes != 0)
        refused.fetch_add(1);
    return p;
}
} // namespace

void big_heap_open()
{
    // What the pictures, the video window and the shared files will need after this.
    constexpr std::size_t others = 280 * 1024 * 1024 / page;
    const std::size_t space = big_free_space() / page;
    for (std::size_t n = most_pages; n >= fewest_pages && area == nullptr; n -= 64 * 1024 * 1024 / page)
    {
        if (n > fewest_pages && n + others > space)
            continue;
        auto *got = static_cast<std::uint8_t *>(big_alloc(n * page));
        pages = got != nullptr ? n : 0;
        area = got;
    }
}

void big_heap_probe()
{
    // How much the console's own malloc gives out. Only at the start, before other threads.
    constexpr int most_blocks = 64;
    void *held[most_blocks];
    int n = 0;
    while (n < most_blocks && (held[n] = __real_malloc(1024 * 1024)) != nullptr)
        ++n;
    for (int i = 0; i < n; ++i)
        __real_free(held[i]);
    trace("memory: own area of %zu MB, %zu MB left, the console's malloc gave %d%s MB", pages * page / 1024 / 1024,
          big_free_space() / 1024 / 1024,
          n, n == most_blocks ? "+" : "");
}

void big_heap_report()
{
    std::size_t now, peak;
    {
        Hold hold;
        now = used;
        peak = most;
    }
    trace("memory: %zu KB of large blocks in use, %zu KB at most, %d requests refused",
          now * page / 1024, peak * page / 1024, refused.load());
}
} // namespace wt

extern "C"
{
    void *__wrap_malloc(std::size_t n)
    {
        void *p = wt::take(n);
        return p != nullptr ? p : wt::checked(__real_malloc(n), n);
    }
    void *__wrap_calloc(std::size_t count, std::size_t size)
    {
        std::size_t n = 0;
        if (__builtin_mul_overflow(count, size, &n))
        {
            errno = ENOMEM;
            return nullptr;
        }
        if (void *p = wt::take(n))
            return std::memset(p, 0, n);
        return wt::checked(__real_calloc(count, size), n);
    }
    int __wrap_posix_memalign(void **out, std::size_t alignment, std::size_t n)
    {
        void *p = alignment <= wt::page ? wt::take(n) : nullptr;
        if (p != nullptr)
        {
            *out = p;
            return 0;
        }
        const int rc = __real_posix_memalign(out, alignment, n);
        if (rc != 0)
            wt::refused.fetch_add(1);
        return rc;
    }
    void __wrap_free(void *p)
    {
        if (wt::ours(p))
            wt::give(p);
        else
            __real_free(p);
    }
    void *__wrap_realloc(void *p, std::size_t n)
    {
        if (p == nullptr)
            return __wrap_malloc(n);
        // The size of a console block is unknown here, so those stay where they are.
        if (!wt::ours(p))
            return wt::checked(__real_realloc(p, n), n);
        if (n == 0)
        {
            wt::give(p);
            return nullptr;
        }
        const std::size_t room = wt::length[wt::index_of(p)] * wt::page;
        if (n <= room)
            return p;
        void *q = __wrap_malloc(n);
        if (q == nullptr)
            return nullptr;
        std::memcpy(q, p, room);
        wt::give(p);
        return q;
    }
}
