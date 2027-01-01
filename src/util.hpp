/*
 * Watch Together - small helpers shared by every module.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * std::thread, std::mutex and std::to_string live in the libc++ runtime, which
 * the PS5 build does not link, so these wrap pthreads and snprintf instead.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <pthread.h>
#include <string>
#include <string_view>
#include <time.h>

namespace wt
{
inline std::int64_t mono_us() noexcept
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}
inline std::int64_t mono_ms() noexcept
{
    return mono_us() / 1000;
}
inline void sleep_ms(int ms) noexcept
{
    timespec ts{ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, nullptr);
}

class Mutex
{
  public:
    Mutex() noexcept
    {
        pthread_mutex_init(&m_, nullptr);
    }
    ~Mutex()
    {
        pthread_mutex_destroy(&m_);
    }
    Mutex(const Mutex &) = delete;
    Mutex &operator=(const Mutex &) = delete;
    void lock() noexcept
    {
        pthread_mutex_lock(&m_);
    }
    void unlock() noexcept
    {
        pthread_mutex_unlock(&m_);
    }

  private:
    pthread_mutex_t m_;
};

class Lock
{
  public:
    explicit Lock(Mutex &m) noexcept : m_{m}
    {
        m_.lock();
    }
    ~Lock()
    {
        m_.unlock();
    }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;

  private:
    Mutex &m_;
};

// The PS5's default thread stack is 64 KiB, too small for TLS, JSON or
// decoders, so the size is always explicit.
class Thread
{
  public:
    Thread() = default;
    ~Thread()
    {
        join();
    }
    Thread(const Thread &) = delete;
    Thread &operator=(const Thread &) = delete;
    bool start(void *(*entry)(void *), void *arg, std::size_t stack = 1024 * 1024) noexcept
    {
        join();
        pthread_attr_t attr;
        if (pthread_attr_init(&attr) != 0)
            return false;
        pthread_attr_setstacksize(&attr, stack);
        running_ = pthread_create(&t_, &attr, entry, arg) == 0;
        pthread_attr_destroy(&attr);
        return running_;
    }
    void join() noexcept
    {
        if (running_)
            pthread_join(t_, nullptr);
        running_ = false;
    }
    bool running() const noexcept
    {
        return running_;
    }

  private:
    pthread_t t_{};
    bool running_ = false;
};

std::string num(std::int64_t value);
std::string json_quote(std::string_view text); // with the surrounding quotes
std::string url_decode(std::string_view text);
std::string url_encode(std::string_view text);
// Drops control characters and broken UTF-8, trims, and cuts at max_chars characters.
std::string clean_text(std::string_view utf8, std::size_t max_chars);
// Decodes the character at i and moves i past it (0xFFFD for broken input).
std::uint32_t next_char(std::string_view utf8, std::size_t &i) noexcept;
[[nodiscard]] bool random_bytes(void *out, std::size_t size) noexcept; // false: no secure source
std::string clock_text(std::int64_t ms); // 3:05 or 1:02:03
std::string base64(std::string_view bytes);
std::string from_base64(std::string_view text); // empty when it is not base64
// Someone's picture: "g<0..41>" from the gallery, or "p<number>", a photo the host keeps.
constexpr int gallery_first = 24; // drawn ones; after them come the ones with a tile of their own
constexpr int gallery_size = 42;
constexpr std::size_t photo_bytes = 24 * 1024; // largest photo a friend may send
int photo_number(std::string_view pic); // of "p<number>", else 0
int gallery_number(std::string_view pic); // of "g<number>", else -1
// Whether these bytes are a JPEG no larger than a photo of a face has to be.
bool small_jpeg(std::string_view bytes);
// The 11-character video id from a YouTube link or a bare id; empty when neither.
std::string video_id_from(std::string_view text);
} // namespace wt
