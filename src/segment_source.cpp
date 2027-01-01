/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "segment_source.hpp"

#include <cstring>

namespace wt
{
bool SegmentSource::open(yt::SharedList list, std::string agent, bool verify,
                         std::uint8_t *memory, std::int64_t capacity)
{
    close();
    list_ = std::move(list);
    agent_ = std::move(agent);
    verify_ = verify;
    memory_ = memory;
    capacity_ = capacity;
    next_ = 0;
    write_ = read_ = 0;
    ++round_;
    error_.clear();
    failed_.store(false);
    stop_.store(false);
    return thread_.start(entry, this);
}

void SegmentSource::close()
{
    stop_.store(true);
    thread_.join();
    parts_.clear();
    list_ = {};
}

SegmentSource::Part *SegmentSource::find(int index)
{
    for (Part &p : parts_)
        if (p.index == index)
            return &p;
    return nullptr;
}

std::string SegmentSource::error()
{
    Lock lock{lock_};
    return error_;
}

std::int64_t SegmentSource::buffered()
{
    Lock lock{lock_};
    return write_ - read_;
}

int SegmentSource::read(int index, std::int64_t offset, std::uint8_t *out, int bytes)
{
    if (index < 0 || index >= list_->count() || bytes <= 0)
        return 0;
    for (;;)
    {
        if (stop_.load())
            return -1;
        {
            Lock lock{lock_};
            if (Part *p = find(index); p != nullptr)
            {
                parts_.erase(parts_.begin(), parts_.begin() + (p - parts_.data())); // read before
                p = &parts_.front();
                read_ = p->start + offset;
                std::int64_t n = p->length - offset;
                if (n > 0)
                {
                    const std::int64_t at = read_ % capacity_;
                    n = n > bytes ? bytes : n;
                    n = n > capacity_ - at ? capacity_ - at : n;
                    std::memcpy(out, memory_ + at, static_cast<std::size_t>(n));
                    read_ += n;
                    return static_cast<int>(n);
                }
                if (p->done)
                    return 0;
            }
            else if (next_ != index)
            {
                ++round_; // whatever is on its way is no longer wanted
                parts_.clear();
                next_ = index;
                write_ = read_ = 0;
            }
        }
        if (failed_.load())
            return -1;
        sleep_ms(3);
    }
}

void *SegmentSource::entry(void *self)
{
    static_cast<SegmentSource *>(self)->run();
    return nullptr;
}

// Data as it arrives. False ends the transfer.
bool SegmentSource::take(void *self, const char *data, std::size_t bytes)
{
    auto *s = static_cast<SegmentSource *>(self);
    if (s->skip_ > 0)
    {
        const std::size_t known =
            static_cast<std::int64_t>(bytes) < s->skip_ ? bytes : static_cast<std::size_t>(s->skip_);
        s->skip_ -= static_cast<std::int64_t>(known);
        data += known;
        bytes -= known;
    }
    while (bytes > 0)
    {
        if (s->stop_.load())
            return false;
        {
            Lock lock{s->lock_};
            Part *p = s->round_ == s->job_round_ ? s->find(s->job_) : nullptr;
            if (p == nullptr)
                return false;
            const std::int64_t at = s->write_ % s->capacity_;
            std::int64_t n = s->capacity_ - (s->write_ - s->parts_.front().start);
            n = n > s->capacity_ - at ? s->capacity_ - at : n;
            n = n > static_cast<std::int64_t>(bytes) ? static_cast<std::int64_t>(bytes) : n;
            if (n > 0)
            {
                std::memcpy(s->memory_ + at, data, static_cast<std::size_t>(n));
                s->write_ += n;
                p->length += n;
                data += n;
                bytes -= static_cast<std::size_t>(n);
                continue;
            }
        }
        sleep_ms(5); // full: the reader has to catch up
    }
    return true;
}

void SegmentSource::run()
{
    yt::RangeFetcher fetcher;
    int tries = 0;
    while (!stop_.load())
    {
        bool work = false;
        {
            Lock lock{lock_};
            const std::int64_t kept = parts_.empty() ? 0 : write_ - parts_.front().start;
            if (tries > 0 && job_round_ == round_ && find(job_) != nullptr)
            {
                skip_ = find(job_)->length;
                work = true;
            }
            else if (next_ < list_->count() && kept <= capacity_ * 3 / 4) // room for a whole one
            {
                job_ = next_++;
                job_round_ = round_;
                skip_ = 0;
                tries = 0;
                parts_.push_back({job_, write_, 0, false});
                work = true;
            }
        }
        if (!work)
        {
            sleep_ms(10);
            continue;
        }
        std::string why;
        const long status =
            fetcher.whole(list_->url(job_), agent_, verify_, take, this, stop_, why);
        {
            Lock lock{lock_};
            if (job_round_ != round_ || stop_.load())
            {
                tries = 0;
                continue;
            }
            if (status == 200)
            {
                tries = 0;
                if (Part *p = find(job_); p != nullptr)
                    p->done = true;
                continue;
            }
            if (!why.empty())
                error_ = why;
            // 403/410 mean the link expired: only a new one helps.
            if (status == 403 || status == 410 || ++tries >= 6)
            {
                failed_.store(true);
                return;
            }
        }
        sleep_ms(tries * 200);
    }
}
} // namespace wt
