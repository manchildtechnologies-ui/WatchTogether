/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "stream_source.hpp"

#include "media.hpp"
#include "platform.hpp"
#include "trace.hpp"

#include <cstdlib>

#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace wt
{
namespace
{
// A file shipped with the app, open for as long as one reader needs it.
class AssetFile
{
  public:
    explicit AssetFile(const std::string &name)
        : fd_(name.empty() ? -1 : ::open(asset_path(name.c_str()).c_str(), O_RDONLY))
    {
    }
    ~AssetFile()
    {
        if (fd_ >= 0)
            ::close(fd_);
    }
    AssetFile(const AssetFile &) = delete;
    AssetFile &operator=(const AssetFile &) = delete;
    std::int64_t size() const
    {
        return fd_ < 0 ? -1 : static_cast<std::int64_t>(::lseek(fd_, 0, SEEK_END));
    }
    bool read(std::int64_t at, std::uint8_t *out, std::size_t length) const
    {
        if (fd_ < 0 || ::lseek(fd_, static_cast<off_t>(at), SEEK_SET) < 0)
            return false;
        while (length > 0)
        {
            const auto n = ::read(fd_, out, length);
            if (n <= 0)
                return false;
            out += n;
            length -= static_cast<std::size_t>(n);
        }
        return true;
    }

  private:
    int fd_;
};
} // namespace

std::int64_t asset_size(const std::string &name)
{
    return AssetFile{name}.size();
}

bool StreamSource::open(std::string url, std::string agent, bool verify, std::int64_t size,
                        std::uint8_t *memory, int blocks)
{
    close();
    url_ = std::move(url);
    file_ = url_.compare(0, 5, "room:") == 0 ? std::atoi(url_.c_str() + 5) : 0;
    asset_ = url_.compare(0, 6, "asset:") == 0 ? url_.substr(6) : std::string{};
    agent_ = std::move(agent);
    verify_ = verify;
    size_ = size;
    cursor_ = offset_ = 0;
    failed_.store(false);
    error_.clear();
    const std::int64_t needed = (size + block - 1) / block;
    if (blocks > needed)
        blocks = static_cast<int>(needed);
    for (int i = 0; i < blocks; ++i)
        slots_.push_back({-1, false, memory + i * block});
    stop_.store(false);
    return thread_.start(entry, this);
}

void StreamSource::close()
{
    stop_.store(true);
    thread_.join();
    slots_.clear();
}

StreamSource::Slot *StreamSource::find(std::int64_t index)
{
    for (Slot &s : slots_)
        if (s.index == index)
            return &s;
    return nullptr;
}

std::string StreamSource::error()
{
    Lock lock{lock_};
    return error_;
}

std::int64_t StreamSource::buffered()
{
    Lock lock{lock_};
    std::int64_t end = offset_;
    for (std::int64_t i = offset_ / block;; ++i)
    {
        const Slot *s = find(i);
        if (s == nullptr || !s->ready)
            break;
        end = (i + 1) * block;
    }
    if (end > size_)
        end = size_;
    return end - offset_;
}

int StreamSource::read(std::int64_t offset, std::uint8_t *out, int bytes)
{
    if (offset >= size_ || bytes <= 0)
        return 0;
    const std::int64_t index = offset / block;
    const std::int64_t inside = offset % block;
    std::int64_t take = block - inside;
    if (take > bytes)
        take = bytes;
    if (take > size_ - offset)
        take = size_ - offset;
    for (;;)
    {
        if (stop_.load())
            return -1;
        {
            Lock lock{lock_};
            cursor_ = index;
            offset_ = offset;
            const Slot *s = find(index);
            if (s != nullptr && s->ready)
            {
                std::memcpy(out, s->data + inside, static_cast<std::size_t>(take));
                offset_ = offset + take;
                return static_cast<int>(take);
            }
        }
        if (failed_.load())
            return -1;
        sleep_ms(4);
    }
}

void *StreamSource::entry(void *self)
{
    static_cast<StreamSource *>(self)->run();
    return nullptr;
}

void StreamSource::run()
{
    yt::RangeFetcher fetcher;
    if (agent_ == yt::link_agent)
        fetcher.for_link(false, false);
    const AssetFile asset{asset_};
    const std::int64_t count = (size_ + block - 1) / block;
    int tries = 0;
    while (!stop_.load())
    {
        Slot *slot = nullptr;
        std::int64_t want = -1;
        {
            Lock lock{lock_};
            // Keep up to two blocks behind the reader; the rest looks ahead.
            const std::int64_t total = static_cast<std::int64_t>(slots_.size());
            std::int64_t first = cursor_ - (total >= 8 ? 2 : 0);
            if (first > count - total)
                first = count - total;
            if (first < 0)
                first = 0;
            for (std::int64_t i = cursor_; i < first + total && i < count; ++i)
                if (find(i) == nullptr)
                {
                    want = i;
                    break;
                }
            if (want >= 0)
                for (Slot &s : slots_)
                    if (s.index < first || s.index >= first + total)
                    {
                        slot = &s;
                        break;
                    }
            if (slot != nullptr)
            {
                slot->ready = false;
                slot->index = want;
            }
        }
        if (slot == nullptr)
        {
            sleep_ms(10);
            continue;
        }
        const std::int64_t at = want * block;
        const std::int64_t bytes = size_ - at < block ? size_ - at : block;
        std::string why;
        const auto length = static_cast<std::size_t>(bytes);
        const long status =
            !asset_.empty() ? (asset.read(at, slot->data, length) ? 206 : 403)
            : file_ != 0    ? (media().fetch(file_, at, slot->data, length, stop_, why) ? 206 : 403)
                            : fetcher.fetch(url_, agent_, verify_, at, slot->data, length, stop_, why);
        {
            Lock lock{lock_};
            if (status == 206)
                slot->ready = true;
            else
                slot->index = -1;
            if (!why.empty())
                error_ = why;
        }
        if (status == 206)
            tries = 0;
        else if (!stop_.load())
        {
            // 403/410 mean the link expired: only a new one helps.
            if (status == 403 || status == 410 || ++tries >= 6)
            {
                failed_.store(true);
                return;
            }
            sleep_ms(tries * 400);
        }
    }
}
} // namespace wt
