/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "media.hpp"

#include "platform.hpp"
#include "smb.hpp"
#include "trace.hpp"
#include "youtube_net.hpp"

#include <cstring>

namespace wt
{
namespace
{
constexpr int slot_count = 96;
constexpr int ahead = 6; // blocks fetched ahead of a friend

std::string ending(std::string_view name)
{
    const std::size_t dot = name.rfind('.');
    std::string out;
    if (dot != std::string_view::npos)
        for (const char c : name.substr(dot + 1))
            out += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    return out;
}
} // namespace

Media &media()
{
    static Media one;
    return one;
}

int media_number(std::string_view id)
{
    if (id.size() < 6 || id.size() > 13 || id.substr(0, 5) != "file:")
        return 0;
    int n = 0;
    for (const char c : id.substr(5))
    {
        if (c < '0' || c > '9')
            return 0;
        n = n * 10 + (c - '0');
    }
    return n;
}

std::string media_id(int number)
{
    return "file:" + num(number);
}

std::string size_text(std::int64_t bytes)
{
    const bool giga = bytes >= 1000000000;
    const std::int64_t tenths = bytes / (giga ? 100000000 : 100000);
    return num(tenths / 10) + (tenths < 1000 ? "." + num(tenths % 10) : std::string{}) +
           (giga ? " GB" : " MB");
}

bool is_video_file(std::string_view name)
{
    const std::string e = ending(name);
    for (const char *known : {"mp4", "m4v", "mov", "mkv", "webm", "avi", "ts", "m2ts", "mts", "mpg",
                              "mpeg", "vob", "wmv", "asf", "flv"})
        if (e == known)
            return true;
    return false;
}

const char *media_type(std::string_view name)
{
    const std::string e = ending(name);
    if (e == "webm")
        return "video/webm";
    if (e == "mkv")
        return "video/x-matroska";
    if (e == "avi")
        return "video/x-msvideo";
    if (e == "ts" || e == "m2ts" || e == "mts")
        return "video/mp2t";
    return "video/mp4"; // also for .mov, which browsers play under this name
}

bool Media::start()
{
    stop();
    if (memory_ == nullptr)
        memory_ = static_cast<std::uint8_t *>(big_alloc(slot_count * block));
    if (memory_ == nullptr)
        return false;
    for (int i = 0; i < slot_count; ++i)
    {
        Slot s;
        s.data = memory_ + i * block;
        slots_.push_back(s);
    }
    stop_.store(false);
    bool ok = true;
    for (Thread &t : threads_)
        ok = t.start(entry, this, 1024 * 1024) && ok;
    return ok;
}

void Media::stop()
{
    stop_.store(true);
    for (Thread &t : threads_)
        t.join();
    Lock lock{lock_};
    slots_.clear();
    first_ += static_cast<int>(files_.size());
    files_.clear();
}

int Media::add(const MediaFile &file)
{
    Lock lock{lock_};
    if (stop_.load() || files_.size() >= 500 || file.size <= 0)
        return 0;
    for (std::size_t i = 0; i < files_.size(); ++i)
        if (files_[i].link == file.link && files_[i].path == file.path &&
            files_[i].place.server == file.place.server && files_[i].size == file.size &&
            files_[i].public_only == file.public_only)
        {
            files_[i] = file; // perhaps with a fresher address
            return first_ + static_cast<int>(i);
        }
    files_.push_back(file);
    return first_ + static_cast<int>(files_.size()) - 1;
}

bool Media::get(int number, MediaFile &out)
{
    Lock lock{lock_};
    const int i = number - first_;
    if (i < 0 || i >= static_cast<int>(files_.size()))
        return false;
    out = files_[static_cast<std::size_t>(i)];
    return true;
}

Media::Slot *Media::want(int file, std::int64_t index, std::int64_t now)
{
    Slot *oldest = nullptr;
    for (Slot &s : slots_)
    {
        if (s.step != Step::empty && s.file == file && s.index == index)
        {
            s.used = now;
            return &s;
        }
        if (s.step != Step::loading && (oldest == nullptr || s.used < oldest->used))
            oldest = &s;
    }
    // Everything in use this very moment: wait rather than push out what others need.
    if (oldest == nullptr || (oldest->step != Step::empty && now - oldest->used < 300))
        return nullptr;
    oldest->file = file;
    oldest->index = index;
    oldest->step = Step::wanted;
    oldest->used = oldest->asked = now;
    oldest->tries = 0;
    return oldest;
}

Media::Got Media::copy(int number, std::int64_t offset, char *out, std::size_t max, std::size_t &got)
{
    got = 0;
    const std::int64_t now = mono_ms();
    Lock lock{lock_};
    const int i = number - first_;
    if (stop_.load() || i < 0 || i >= static_cast<int>(files_.size()))
        return Got::bad;
    const std::int64_t size = files_[static_cast<std::size_t>(i)].size;
    if (offset >= size)
        return Got::bad;
    const std::int64_t index = offset / block, last = (size - 1) / block;
    Slot *s = want(number, index, now);
    if (s != nullptr && s->step == Step::failed)
        return Got::bad;
    for (std::int64_t k = index + 1; k <= last && k <= index + ahead; ++k)
        (void)want(number, k, now);
    if (s == nullptr || s->step != Step::ready || s->file != number || s->index != index)
        return Got::wait;
    const std::int64_t end = (index + 1) * block < size ? (index + 1) * block : size;
    std::size_t n = static_cast<std::size_t>(end - offset);
    n = n < max ? n : max;
    std::memcpy(out, s->data + (offset - index * block), n);
    got = n;
    return Got::some;
}

bool Media::fetch(int number, std::int64_t offset, std::uint8_t *out, std::size_t bytes,
                  const std::atomic<bool> &stop, std::string &error)
{
    while (!stop.load())
    {
        {
            Lock lock{lock_};
            if (stop_.load())
                break;
            const Slot *s = want(number, offset / block, mono_ms());
            if (s != nullptr && s->step == Step::ready)
            {
                std::memcpy(out, s->data + offset % block, bytes);
                return true;
            }
            if (s != nullptr && s->step == Step::failed)
            {
                error = error_;
                return false;
            }
        }
        sleep_ms(4);
    }
    return false;
}

void *Media::entry(void *self)
{
    static_cast<Media *>(self)->run();
    return nullptr;
}

void Media::run()
{
    yt::RangeFetcher web;
    SmbClient smb;
    int smb_file = 0, web_file = 0; // which file the open connection is for
    while (!stop_.load())
    {
        Slot *job = nullptr;
        MediaFile file;
        int number = 0;
        std::int64_t index = 0;
        {
            const std::int64_t now = mono_ms();
            Lock lock{lock_};
            for (Slot &s : slots_)
            {
                // A failed block may be asked for again after a moment.
                if (s.step == Step::failed && now - s.asked > 3000)
                    s.step = Step::empty;
                if (s.step == Step::wanted && now >= s.asked &&
                    (job == nullptr || s.asked < job->asked ||
                     (s.asked == job->asked && s.index < job->index)))
                    job = &s;
            }
            if (job != nullptr)
            {
                job->step = Step::loading;
                number = job->file;
                index = job->index;
                const int i = number - first_;
                if (i < 0 || i >= static_cast<int>(files_.size()))
                {
                    job->step = Step::empty;
                    job = nullptr;
                }
                else
                    file = files_[static_cast<std::size_t>(i)];
            }
        }
        if (job == nullptr)
        {
            sleep_ms(8);
            continue;
        }
        const std::int64_t at = index * block;
        const std::int64_t bytes = file.size - at < block ? file.size - at : block;
        std::string why;
        bool good = false;
        long status = 0;
        if (!file.url.empty())
        {
            web.for_link(file.public_only, number != web_file);
            web_file = number;
            status = web.fetch(file.url, yt::link_agent, true, at, job->data,
                               static_cast<std::size_t>(bytes), stop_, why);
            good = status == 206;
        }
        else
        {
            std::int64_t size = 0;
            good = (smb_file == number && smb.is_open()) ||
                   (smb.open(file.place, file.path, size, stop_, why) && size == file.size);
            smb_file = number;
            good = good && smb.read(at, job->data, static_cast<int>(bytes), stop_, why);
            if (!good)
                smb.close(); // start again from a new connection
        }
        // Addresses behind some links expire; the link itself then gives a new one.
        if (!good && status >= 400 && !stop_.load())
        {
            yt::Link fresh;
            std::string ignored;
            if (yt::open_link(file.link, file.public_only, fresh, ignored, stop_) &&
                fresh.size == file.size)
            {
                Lock lock{lock_};
                const int i = number - first_;
                if (i >= 0 && i < static_cast<int>(files_.size()))
                    files_[static_cast<std::size_t>(i)].url = fresh.url;
            }
        }
        Lock lock{lock_};
        if (good)
            job->step = Step::ready;
        else
        {
            if (!why.empty())
                error_ = why;
            job->step = ++job->tries >= 4 ? Step::failed : Step::wanted;
            job->asked = mono_ms() + (job->step == Step::failed ? 0 : job->tries * 400);
            if (!stop_.load())
                trace("media: block %lld of file %d failed (try %d): %s",
                      static_cast<long long>(index), number, job->tries, why.c_str());
        }
    }
}
} // namespace wt
