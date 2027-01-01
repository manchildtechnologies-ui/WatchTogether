/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "player.hpp"

#include "big_heap.hpp"

#include "platform.hpp"
#include "trace.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <cstdlib>
#include <cstring>

namespace wt
{
namespace
{
constexpr int video_blocks = 56; // about three minutes ahead at 720p
constexpr int audio_blocks = 8;
constexpr int file_blocks = (video_blocks + audio_blocks) / 2; // both read the same file
constexpr std::size_t frame_bytes = static_cast<std::size_t>(Player::width) * Player::height * 4;
constexpr AVRational micros{1, 1000000};

constexpr std::int64_t ms(std::int64_t v)
{
    return v * 1000;
}
} // namespace

struct Player::Input
{
    AVFormatContext *format = nullptr;
    AVIOContext *io = nullptr;
    AVCodecContext *codec = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    AVStream *stream = nullptr;
    StreamSource *source = nullptr;
    SegmentSource *pieces = nullptr; // instead of `source`
    std::int64_t offset = 0;
    std::int64_t start_us = 0; // first timestamp in the file
    bool drained = false;

    ~Input()
    {
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        if (format != nullptr)
            avformat_close_input(&format);
        if (pieces != nullptr)
            close_piece(nullptr, io);
        else if (io != nullptr)
        {
            av_freep(&io->buffer);
            avio_context_free(&io);
        }
    }

    static int read(void *self, std::uint8_t *out, int bytes)
    {
        auto *in = static_cast<Input *>(self);
        const int n = in->source->read(in->offset, out, bytes);
        if (n <= 0)
            return n == 0 ? AVERROR_EOF : AVERROR_EXIT;
        in->offset += n;
        return n;
    }
    static std::int64_t seek(void *self, std::int64_t offset, int whence)
    {
        auto *in = static_cast<Input *>(self);
        if ((whence & AVSEEK_SIZE) != 0)
            return in->source->size();
        whence &= ~AVSEEK_FORCE;
        if (whence == SEEK_CUR)
            offset += in->offset;
        else if (whence == SEEK_END)
            offset += in->source->size();
        if (offset < 0)
            return AVERROR(EINVAL);
        in->offset = offset;
        return offset;
    }

    static int refuse(const char *step, int rc)
    {
        char why[80] = {};
        av_strerror(rc, why, sizeof why);
        trace("player: %s failed: %s (%d)", step, why, rc);
        big_heap_report();
        return rc;
    }

    // What FFmpeg's reader of such lists has open: the list itself or one piece.
    struct Piece
    {
        SegmentSource *from;
        int index; // -1: the list
        std::int64_t offset;
    };
    static int read_piece(void *self, std::uint8_t *out, int bytes)
    {
        auto *p = static_cast<Piece *>(self);
        int n = 0;
        if (p->index < 0)
        {
            const std::string &text = p->from->list()->local();
            const auto left = static_cast<std::int64_t>(text.size()) - p->offset;
            n = left < bytes ? static_cast<int>(left) : bytes;
            std::memcpy(out, text.data() + p->offset, static_cast<std::size_t>(n));
        }
        else
            n = p->from->read(p->index, p->offset, out, bytes);
        if (n <= 0)
            return n == 0 ? AVERROR_EOF : AVERROR_EXIT;
        p->offset += n;
        return n;
    }
    static int open_piece(AVFormatContext *s, AVIOContext **pb, const char *url, int flags,
                          AVDictionary **)
    {
        auto *in = static_cast<Input *>(s->opaque);
        const bool list = std::strcmp(url, "list.m3u8") == 0;
        if ((flags & AVIO_FLAG_WRITE) != 0 || (!list && (*url < '0' || *url > '9')))
            return AVERROR(EACCES);
        constexpr int buffer_size = 64 * 1024;
        auto *piece = new Piece{in->pieces, list ? -1 : std::atoi(url), 0};
        auto *buffer = static_cast<unsigned char *>(av_malloc(buffer_size));
        *pb = buffer != nullptr
                  ? avio_alloc_context(buffer, buffer_size, 0, piece, read_piece, nullptr, nullptr)
                  : nullptr;
        if (*pb != nullptr)
            return 0;
        delete piece;
        av_free(buffer);
        return AVERROR(ENOMEM);
    }
    static int close_piece(AVFormatContext *, AVIOContext *pb)
    {
        if (pb != nullptr)
        {
            delete static_cast<Piece *>(pb->opaque);
            av_freep(&pb->buffer);
            avio_context_free(&pb);
        }
        return 0;
    }
    static int ended(void *self)
    {
        return static_cast<Input *>(self)->pieces->ended() ? 1 : 0;
    }

    int open(StreamSource &from, SegmentSource &list, AVMediaType type, bool file)
    {
        if (list.list() != nullptr)
        {
            pieces = &list;
            format = avformat_alloc_context();
            if (format == nullptr)
                return AVERROR(ENOMEM);
            format->opaque = this;
            format->io_open = open_piece;
            format->io_close2 = close_piece;
            format->interrupt_callback = {ended, this};
            // Handed over open, because avformat would not close it our way.
            int rc = open_piece(format, &format->pb, "list.m3u8", AVIO_FLAG_READ, nullptr);
            io = format->pb;
            if (rc >= 0)
                rc = avformat_open_input(&format, "list.m3u8", av_find_input_format("hls"), nullptr);
            return rc < 0 ? refuse("reading the list", rc) : prepare(type, file);
        }
        source = &from;
        constexpr int buffer_size = 64 * 1024;
        auto *buffer = static_cast<unsigned char *>(av_malloc(buffer_size));
        io = avio_alloc_context(buffer, buffer_size, 0, this, read, nullptr, seek);
        format = avformat_alloc_context();
        if (io == nullptr || format == nullptr)
            return AVERROR(ENOMEM);
        format->pb = io;
        // Plain video files only: some formats are lists that make FFmpeg open other addresses.
        AVDictionary *options = nullptr;
        if (file)
            av_dict_set(&options, "format_whitelist",
                        "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,mpegts,mpeg,asf,flv", 0);
        int rc = avformat_open_input(&format, nullptr,
                                     file ? nullptr : av_find_input_format("mov"), &options);
        av_dict_free(&options);
        if (rc < 0)
            return refuse("reading the file", rc);
        return prepare(type, file);
    }

    int prepare(AVMediaType type, bool file)
    {
        int rc = avformat_find_stream_info(format, nullptr);
        if (rc < 0)
            return refuse("reading the stream", rc);
        const AVCodec *decoder = nullptr;
        const int index = av_find_best_stream(format, type, -1, -1, &decoder, 0);
        if (index < 0)
            return refuse("finding a decoder", index);
        stream = format->streams[index];
        for (unsigned i = 0; i < format->nb_streams; ++i) // do not collect what nobody reads
            if (static_cast<int>(i) != index)
                format->streams[i]->discard = AVDISCARD_ALL;
        codec = avcodec_alloc_context3(decoder);
        packet = av_packet_alloc();
        frame = av_frame_alloc();
        if (codec == nullptr || packet == nullptr || frame == nullptr)
            return AVERROR(ENOMEM);
        rc = avcodec_parameters_to_context(codec, stream->codecpar);
        if (rc < 0)
            return rc;
        codec->pkt_timebase = stream->time_base;
        // Files can be heavier than what YouTube sends. The threads get a proper stack from
        // thread_stacks.cpp; by default they would have 64 KiB on a PS5.
        codec->thread_count = file && type == AVMEDIA_TYPE_VIDEO ? 6 : 1;
        if (stream->start_time != AV_NOPTS_VALUE)
            start_us = av_rescale_q(stream->start_time, stream->time_base, micros);
        if (file) // picture and sound share one clock, which need not start at zero
            start_us = format->start_time != AV_NOPTS_VALUE ? format->start_time : 0;
        rc = avcodec_open2(codec, decoder, nullptr);
        return rc < 0 ? refuse("starting the decoder", rc) : rc;
    }

    // 1: frame filled. 0: end of the file. Negative: error.
    int next()
    {
        for (;;)
        {
            const int rc = avcodec_receive_frame(codec, frame);
            if (rc == 0)
                return 1;
            if (rc == AVERROR_EOF)
            {
                drained = true;
                return 0;
            }
            if (rc != AVERROR(EAGAIN))
                return rc;
            const int got = av_read_frame(format, packet);
            if (got == AVERROR_EOF && pieces != nullptr && pieces->ended())
                return AVERROR_EXIT; // it skips pieces it cannot get, up to the end
            if (got == AVERROR_EOF)
            {
                avcodec_send_packet(codec, nullptr);
                continue;
            }
            if (got < 0)
                return got;
            if (packet->stream_index == stream->index)
                (void)avcodec_send_packet(codec, packet); // a broken packet is skipped
            av_packet_unref(packet);
        }
    }

    std::int64_t pts_us() const
    {
        const std::int64_t t = frame->best_effort_timestamp;
        return t == AV_NOPTS_VALUE ? AV_NOPTS_VALUE
                                   : av_rescale_q(t, stream->time_base, micros) - start_us;
    }

    void jump(std::int64_t to_us)
    {
        const std::int64_t t =
            av_rescale_q((to_us < 0 ? 0 : to_us) + start_us, micros, stream->time_base);
        avcodec_flush_buffers(codec);
        drained = false;
        int rc = av_seek_frame(format, stream->index, t, AVSEEK_FLAG_BACKWARD);
        // In a list the jump goes by the lengths written there, which are rounded.
        // Recordings (.ts, .mpg) have no list of complete pictures, so the jump may land after
        // the last one before the moment. Go back further until there is one.
        if (codec->codec_type == AVMEDIA_TYPE_VIDEO &&
            (pieces != nullptr || std::strncmp(format->iformat->name, "mpeg", 4) == 0))
            for (const int back : {3, 8, 20, 0})
            {
                bool found = false;
                while (!found && av_read_frame(format, packet) >= 0)
                {
                    const std::int64_t at = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
                    found = packet->stream_index == stream->index && at != AV_NOPTS_VALUE &&
                            (packet->flags & AV_PKT_FLAG_KEY) != 0;
                    if (found && (at <= t || back == 0))
                    {
                        (void)avcodec_send_packet(codec, packet);
                        av_packet_unref(packet);
                        return;
                    }
                    av_packet_unref(packet);
                }
                if (back != 0)
                    rc = av_seek_frame(format, stream->index,
                                       t - av_rescale_q(back * 1000000LL, micros, stream->time_base),
                                       AVSEEK_FLAG_BACKWARD);
            }
        if (rc < 0)
            trace("player: seek to %lld ms failed (%d)", static_cast<long long>(to_us / 1000), rc);
    }
};

bool Player::start(const yt::Choice &choice, const std::string &agent, bool verify)
{
    stop();
    if (memory_ == nullptr)
    {
        memory_ = static_cast<std::uint8_t *>(
            big_alloc((video_blocks + audio_blocks) * StreamSource::block + 3 * frame_bytes));
        if (memory_ == nullptr)
        {
            fail("Not enough memory for video");
            return false;
        }
        for (std::size_t i = 0; i < 3; ++i)
            buffers_[i] = reinterpret_cast<std::uint32_t *>(memory_ + i * frame_bytes);
    }
    choice_ = choice;
    for (std::uint32_t *b : buffers_) // the bars around the picture stay as they are now
        for (std::size_t i = 0; i < frame_bytes / 4; ++i)
            b[i] = 0xFF000000U;
    std::uint8_t *stream_memory = memory_ + 3 * frame_bytes;
    {
        Lock lock{lock_};
        error_.clear();
        ready_ = reading_ = -1;
    }
    shown_pts_.store(-1);
    audio_open_.store(false);
    on_time_at_.store(mono_us());
    stop_.store(false);
    state_.store(static_cast<int>(State::starting));
    duration_.store(choice.duration_ms);
    const int first = choice.file ? file_blocks : video_blocks;
    const int second = choice.file ? file_blocks : audio_blocks;
    std::uint8_t *sound_memory = stream_memory + first * StreamSource::block;
    const bool opened =
        choice.video_list
            ? video_pieces_.open(choice.video_list, agent, verify, stream_memory,
                                 first * StreamSource::block) &&
                  audio_pieces_.open(choice.audio_list, agent, verify, sound_memory,
                                     second * StreamSource::block)
            : video_source_.open(choice.video_url, agent, verify, choice.video_size,
                                 stream_memory, first) &&
                  audio_source_.open(choice.audio_url, agent, verify, choice.audio_size,
                                     sound_memory, second);
    if (!opened ||
        !video_thread_.start(video_entry, this, 2 * 1024 * 1024) ||
        !audio_thread_.start(audio_entry, this, 2 * 1024 * 1024))
    {
        stop();
        fail("Could not start the player");
        return false;
    }
    return true;
}

void Player::stop()
{
    stop_.store(true);
    video_source_.interrupt();
    audio_source_.interrupt();
    video_pieces_.interrupt();
    audio_pieces_.interrupt();
    video_thread_.join();
    audio_thread_.join();
    video_source_.close();
    audio_source_.close();
    video_pieces_.close();
    audio_pieces_.close();
    {
        Lock lock{lock_};
        ready_ = reading_ = -1;
    }
    state_.store(static_cast<int>(State::idle));
}

void Player::fail(const std::string &why)
{
    trace("player: failed: %s", why.c_str());
    {
        Lock lock{lock_};
        if (error_.empty())
            error_ = why;
    }
    state_.store(static_cast<int>(State::failed));
}

std::string Player::error()
{
    Lock lock{lock_};
    return error_;
}

void Player::set_line(std::int64_t pos_us, std::int64_t at_us, bool playing)
{
    Lock lock{lock_};
    line_pos_ = pos_us;
    line_at_ = at_us;
    line_playing_ = playing;
}

std::int64_t Player::target_us(std::int64_t now)
{
    Lock lock{lock_};
    return line_pos_ + (line_playing_ && now > line_at_ ? now - line_at_ : 0);
}

bool Player::playing()
{
    Lock lock{lock_};
    return line_playing_;
}

const std::uint32_t *Player::frame(int &serial)
{
    Lock lock{lock_};
    if (ready_ >= 0)
        reading_ = ready_;
    serial = serial_;
    return reading_ >= 0 ? buffers_[reading_] : nullptr;
}

bool Player::buffering() const
{
    return state() == State::ready && mono_us() - on_time_at_.load() > ms(700);
}

int Player::free_buffer()
{
    Lock lock{lock_};
    int i = 0;
    while (i == ready_ || i == reading_)
        ++i;
    return i;
}

void Player::publish(int index, std::int64_t pts)
{
    {
        Lock lock{lock_};
        ready_ = index;
        ++serial_;
    }
    shown_pts_.store(pts);
}

void *Player::video_entry(void *self)
{
    static_cast<Player *>(self)->run_video();
    return nullptr;
}

void *Player::audio_entry(void *self)
{
    static_cast<Player *>(self)->run_audio();
    return nullptr;
}

// Scales the picture to fit 1920x1080, centred, in the right colours.
void Player::convert(const AVFrame *f, void *&context, std::uint32_t *out)
{
    AVRational shape = f->sample_aspect_ratio;
    if (shape.num <= 0 || shape.den <= 0)
        shape = {1, 1};
    const std::int64_t fw = static_cast<std::int64_t>(f->width) * shape.num;
    const std::int64_t fh = static_cast<std::int64_t>(f->height) * shape.den;
    int w = width, h = static_cast<int>(fh * width / fw);
    if (h > height)
    {
        h = height;
        w = static_cast<int>(fw * height / fh);
    }
    w = w < 16 ? 16 : w & ~15; // keeps rows aligned for the vector code
    h = h < 2 ? 2 : h & ~1;
    auto *old = static_cast<SwsContext *>(context);
    // Never the "fast bilinear" mode: it builds its scaler by copying its own machine code,
    // and a PS5 stops any app that reads its code (SYSTEM_XO_VIOLATION).
    SwsContext *sws = sws_getCachedContext(old, f->width, f->height,
                                           static_cast<AVPixelFormat>(f->format), w, h,
                                           AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr,
                                           nullptr);
    context = sws;
    if (sws == nullptr)
        return;
    if (sws != old)
    {
        const bool hd = f->colorspace == AVCOL_SPC_BT709 ||
                        (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720);
        const int *table = sws_getCoefficients(hd ? SWS_CS_ITU709 : SWS_CS_ITU601);
        sws_setColorspaceDetails(sws, table, f->color_range == AVCOL_RANGE_JPEG ? 1 : 0, table, 1,
                                 0, 1 << 16, 1 << 16);
        trace("player: picture %dx%d shown as %dx%d", f->width, f->height, w, h);
    }
    std::uint8_t *data[4] = {
        reinterpret_cast<std::uint8_t *>(out + (height - h) / 2 * width + (width - w) / 2)};
    const int lines[4] = {width * 4};
    sws_scale(sws, f->data, f->linesize, 0, f->height, data, lines);
}

void Player::run_video()
{
    Input in;
    const std::int64_t began = mono_us();
    const int rc = in.open(video_source_, video_pieces_, AVMEDIA_TYPE_VIDEO, choice_.file);
    if (rc < 0)
    {
        if (!stop_.load())
        {
            const std::string why = choice_.video_list ? video_pieces_.error() : video_source_.error();
            fail(!why.empty()    ? why
                 : choice_.file ? "This PS5 cannot play this kind of file"
                                : "Could not open the video");
        }
        return;
    }
    if (duration_.load() == 0 && in.format->duration > 0)
        duration_.store(in.format->duration / 1000);
    if (choice_.file)
        trace("player: file with %s, %s, %d threads", in.format->iformat->name, in.codec->codec->name,
              in.codec->thread_count);
    trace("player: video open in %lld ms", static_cast<long long>((mono_us() - began) / 1000));
    big_heap_report();

    void *sws = nullptr;
    int pending = -1; // converted buffer waiting for its moment
    std::int64_t pts = 0;
    bool jumped = false; // nothing shown since the last jump
    std::int64_t last_show = 0;
    int shown = 0, dropped = 0;
    std::int64_t work = 0, report = mono_us();

    while (!stop_.load())
    {
        const std::int64_t now = mono_us();
        const std::int64_t target = target_us(now);
        if (now - report > ms(10000))
        {
            const int total = shown + dropped;
            trace("player: %d pictures shown, %d dropped, %lld us each, %lld KB ahead, sound "
                  "%lld ms off",
                  shown, dropped, static_cast<long long>(total > 0 ? work / total : 0),
                  static_cast<long long>((choice_.video_list ? video_pieces_.buffered() : video_source_.buffered()) / 1024),
                  static_cast<long long>(audio_error_.load() / 1000));
            shown = dropped = 0;
            work = 0;
            report = now;
            big_heap_report();
        }

        if (pending < 0)
        {
            if (in.drained)
            {
                // The last picture stays up unless the room goes back.
                on_time_at_.store(now);
                if (target < pts - ms(1000))
                {
                    in.jump(target);
                    jumped = true;
                }
                else
                    sleep_ms(10);
                continue;
            }
            const std::int64_t t0 = mono_us();
            const int got = in.next();
            if (got < 0)
            {
                if (!stop_.load())
                {
                    const std::string why = choice_.video_list ? video_pieces_.error() : video_source_.error();
                    fail(why.empty() ? "The video stream broke" : why);
                }
                break;
            }
            if (got == 0)
                continue;
            const std::int64_t t = in.pts_us();
            pts = t == AV_NOPTS_VALUE ? pts + ms(33) : t;
            const std::int64_t fresh = target_us(mono_us());
            const std::int64_t early = pts - fresh;
            // Far off: jump, unless we just did and this is as close as it gets.
            if (!jumped && (early > ms(1000) || early < -ms(6000)))
            {
                in.jump(fresh);
                in.codec->skip_frame = AVDISCARD_DEFAULT;
                jumped = true;
                continue;
            }
            in.codec->skip_frame = early < -ms(400) ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
            // Late: skip it, but show something twice a second if we never catch up.
            const bool first = state() == State::starting;
            if (early < -ms(80) && !first && mono_us() - last_show < ms(500))
            {
                ++dropped;
                work += mono_us() - t0;
                continue;
            }
            pending = free_buffer();
            convert(in.frame, sws, buffers_[pending]);
            work += mono_us() - t0;
            continue;
        }

        const std::int64_t early = pts - target;
        const bool first = state() == State::starting;
        if (early > ms(1000) && !jumped && !first)
        {
            pending = -1; // the room went back while this one waited
            in.jump(target);
            jumped = true;
            continue;
        }
        // After a jump while paused, the first picture at the spot is wanted at once.
        const bool settle = jumped && !playing() && early >= -ms(80);
        if (early > ms(3) && !first && !settle)
        {
            if (!jumped)
                on_time_at_.store(now);
            sleep_ms(early > ms(10) ? 5 : 1);
            continue;
        }
        publish(pending, pts);
        pending = -1;
        ++shown;
        last_show = now;
        if (early > -ms(250))
        {
            on_time_at_.store(now);
            jumped = false;
        }
        if (first)
        {
            // Give the sound a moment, but do not hold everyone up over it.
            for (int i = 0; i < 300 && !audio_open_.load() && !stop_.load(); ++i)
                sleep_ms(10);
            trace("player: first picture after %lld ms",
                  static_cast<long long>((mono_us() - began) / 1000));
            on_time_at_.store(mono_us());
            if (!stop_.load() && state() == State::starting)
                state_.store(static_cast<int>(State::ready));
        }
    }
    sws_freeContext(static_cast<SwsContext *>(sws));
}

void Player::run_audio()
{
    Input in;
    const int rc = in.open(audio_source_, audio_pieces_, AVMEDIA_TYPE_AUDIO, choice_.file);
    if (choice_.file && (rc == AVERROR_STREAM_NOT_FOUND || rc == AVERROR_DECODER_NOT_FOUND))
    {
        trace("player: this file has no sound we can play");
        audio_open_.store(true);
        return;
    }
    if (rc < 0)
    {
        if (!stop_.load())
        {
            const std::string why = choice_.audio_list ? audio_pieces_.error() : audio_source_.error();
            fail(why.empty() ? "Could not open the sound" : why);
        }
        return;
    }
    const int port = audio_open();
    SwrContext *swr = nullptr;
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    if (port < 0 ||
        swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, audio_rate, &in.codec->ch_layout,
                            in.codec->sample_fmt, in.codec->sample_rate, 0, nullptr) < 0 ||
        av_opt_set_int(swr, "flags", SWR_FLAG_RESAMPLE, 0) < 0 || swr_init(swr) < 0)
    {
        trace("player: no sound output (port 0x%08x)", static_cast<unsigned>(port));
        swr_free(&swr);
        if (port >= 0)
            audio_close(port);
        audio_open_.store(true); // a silent picture beats none
        return;
    }
    audio_open_.store(true);

    alignas(16) std::int16_t grain[audio_grain * 2];
    alignas(16) const std::int16_t silence[audio_grain * 2] = {};
    constexpr int most = 16384; // some files have large pieces of sound
    std::int16_t converted[most * 2];
    int filled = 0;
    std::int64_t pts = 0;
    bool jumped = false;
    bool correcting = true; // line up exactly at the start, too

    while (!stop_.load())
    {
        if (in.drained)
        {
            if (target_us(mono_us()) < pts - ms(1000))
                in.jump(target_us(mono_us()));
            else
                sleep_ms(10);
            continue;
        }
        const int got = in.next();
        if (got < 0)
        {
            if (!stop_.load())
            {
                const std::string why = choice_.audio_list ? audio_pieces_.error() : audio_source_.error();
                fail(why.empty() ? "The sound stream broke" : why);
            }
            break;
        }
        if (got == 0)
            continue;
        const std::int64_t t = in.pts_us();
        if (t != AV_NOPTS_VALUE)
            pts = t;
        while (!stop_.load())
        {
            // Samples already converted but not yet written come out first.
            const std::int64_t held =
                swr_get_delay(swr, 1000000) + static_cast<std::int64_t>(filled) * 1000000 / audio_rate;
            const std::int64_t early = pts - held - target_us(mono_us()) - audio_latency_us;
            if (!jumped && (early > ms(1000) || early < -ms(2500)))
            {
                in.jump(target_us(mono_us()));
                jumped = true;
                filled = 0;
                break;
            }
            if (!playing())
            {
                sleep_ms(5);
                continue;
            }
            // Once a gap is big enough to fix by waiting or skipping, fix all of it.
            if (early > ms(correcting ? 6 : 30))
            {
                correcting = true;
                audio_write(port, silence);
                continue;
            }
            if (early < -ms(correcting ? 12 : 40))
            {
                correcting = true;
                break;
            }
            jumped = correcting = false;
            audio_error_.store(early);
            // Close small gaps by playing up to 1% faster or slower, which nobody hears.
            std::int64_t bend = early > -ms(8) && early < ms(8) ? 0 : early * audio_rate / 1000000;
            bend = bend > 480 ? 480 : bend < -480 ? -480 : bend;
            (void)swr_set_compensation(swr, static_cast<int>(bend), audio_rate);
            std::uint8_t *out[1] = {reinterpret_cast<std::uint8_t *>(converted)};
            const int count =
                swr_convert(swr, out, most, const_cast<const std::uint8_t **>(in.frame->extended_data),
                            in.frame->nb_samples);
            const int volume = volume_.load();
            for (int i = 0; i < count && !stop_.load(); ++i)
            {
                grain[filled * 2] = static_cast<std::int16_t>(converted[i * 2] * volume / 100);
                grain[filled * 2 + 1] =
                    static_cast<std::int16_t>(converted[i * 2 + 1] * volume / 100);
                if (++filled == audio_grain)
                {
                    audio_write(port, grain);
                    filled = 0;
                }
            }
            break;
        }
    }
    swr_free(&swr);
    audio_close(port);
}
} // namespace wt
