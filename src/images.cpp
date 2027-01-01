/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "images.hpp"

#include "platform.hpp"
#include "youtube_net.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

#include <cstdlib>
#include <cstring>

namespace wt
{
namespace
{
AVCodecID kind_of(const std::string &file)
{
    if (file.compare(0, 2, "\xFF\xD8") == 0)
        return AV_CODEC_ID_MJPEG;
    if (file.compare(0, 4, "\x89PNG") == 0)
        return AV_CODEC_ID_PNG;
    if (file.compare(0, 4, "RIFF") == 0 && file.size() > 12 && file.compare(8, 4, "WEBP") == 0)
        return AV_CODEC_ID_WEBP;
    return AV_CODEC_ID_NONE;
}

// Decodes a picture and stretches it to w x h, or, with `middle`, fills w x h with its middle.
bool decode_picture(const std::string &file, std::uint32_t *out, int w, int h, int most,
                    bool middle)
{
    const AVCodecID id = kind_of(file);
    const AVCodec *codec = id != AV_CODEC_ID_NONE ? avcodec_find_decoder(id) : nullptr;
    AVCodecContext *context = codec != nullptr ? avcodec_alloc_context3(codec) : nullptr;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    bool ok = false;
    if (context != nullptr && packet != nullptr && frame != nullptr)
    {
        context->thread_count = 1;
        context->max_pixels = static_cast<std::int64_t>(most) * most;
        if (avcodec_open2(context, codec, nullptr) >= 0 &&
            av_new_packet(packet, static_cast<int>(file.size())) >= 0)
        {
            std::memcpy(packet->data, file.data(), file.size());
            if (avcodec_send_packet(context, packet) >= 0 &&
                (avcodec_receive_frame(context, frame) >= 0 ||
                 (avcodec_send_packet(context, nullptr) >= 0 &&
                  avcodec_receive_frame(context, frame) >= 0)) &&
                frame->width > 0 && frame->height > 0)
            {
                int tw = w, th = h;
                if (middle && static_cast<std::int64_t>(frame->width) * h >
                                  static_cast<std::int64_t>(frame->height) * w)
                    tw = static_cast<int>(static_cast<std::int64_t>(frame->width) * h /
                                          frame->height);
                else if (middle)
                    th = static_cast<int>(static_cast<std::int64_t>(frame->height) * w /
                                          frame->width);
                // A strip much longer than wide is not a picture of anybody.
                SwsContext *sws =
                    tw > 16 * w || th > 16 * h
                        ? nullptr
                        : sws_getContext(frame->width, frame->height,
                                         static_cast<AVPixelFormat>(frame->format), tw, th,
                                         AV_PIX_FMT_RGBA, middle ? SWS_AREA : SWS_BILINEAR,
                                         nullptr, nullptr, nullptr);
                if (sws != nullptr)
                {
                    const int row = (tw + 15) & ~15;
                    std::vector<std::uint32_t> whole;
                    if (middle)
                        whole.resize(static_cast<std::size_t>(row) * static_cast<std::size_t>(th + 1));
                    std::uint8_t *data[4] = {
                        reinterpret_cast<std::uint8_t *>(middle ? whole.data() : out)};
                    const int lines[4] = {(middle ? row : tw) * 4};
                    sws_scale(sws, frame->data, frame->linesize, 0, frame->height, data, lines);
                    sws_freeContext(sws);
                    for (int y = 0; middle && y < h; ++y)
                        std::memcpy(out + y * w,
                                    whole.data() + (y + (th - h) / 2) * row + (tw - w) / 2,
                                    static_cast<std::size_t>(w) * 4);
                    ok = true;
                }
            }
        }
    }
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    return ok;
}
} // namespace

void Thumbnails::start(bool verify_tls)
{
    stop();
    verify_ = verify_tls;
    stop_.store(false);
    thread_.start(entry, this, 1024 * 1024);
}

void Thumbnails::stop()
{
    stop_.store(true);
    thread_.join();
}

const std::uint32_t *Thumbnails::get(const std::string &id)
{
    if (id.size() != 11)
        return nullptr;
    Lock lock{lock_};
    const std::int64_t now = mono_ms();
    Entry *oldest = nullptr;
    for (Entry &e : entries_)
    {
        if (e.id == id)
        {
            e.used = now;
            return e.step == Step::ready ? e.pixels : nullptr;
        }
        // Never one drawn this instant, nor the one being filled in.
        if (e.step != Step::loading && now - e.used > 200 &&
            (oldest == nullptr || e.used < oldest->used))
            oldest = &e;
    }
    if (oldest != nullptr)
    {
        oldest->id = id;
        oldest->step = Step::wanted;
        oldest->used = now;
    }
    return nullptr;
}

void *Thumbnails::entry(void *self)
{
    static_cast<Thumbnails *>(self)->run();
    return nullptr;
}

void Thumbnails::run()
{
    while (!stop_.load())
    {
        Entry *next = nullptr;
        std::string id;
        {
            Lock lock{lock_};
            for (Entry &e : entries_) // the most recently asked for is on screen now
                if (e.step == Step::wanted && (next == nullptr || e.used > next->used))
                    next = &e;
            if (next != nullptr)
            {
                next->step = Step::loading;
                id = next->id;
                if (next->pixels == nullptr)
                    next->pixels = static_cast<std::uint32_t *>(std::malloc(width * height * 4));
            }
        }
        if (next == nullptr)
        {
            sleep_ms(30);
            continue;
        }
        std::string file;
        const bool ok = next->pixels != nullptr &&
                        yt::download("https://i.ytimg.com/vi/" + id + "/mqdefault.jpg", file,
                                     256 * 1024, verify_) &&
                        decode_picture(file, next->pixels, width, height, 4096, false);
        Lock lock{lock_};
        next->step = ok ? Step::ready : Step::failed;
        version_.fetch_add(1);
    }
}

bool load_picture(const char *asset, std::uint32_t *out, int w, int h)
{
    std::string file;
    return read_file(asset_path(asset), file, 2 * 1024 * 1024) &&
           decode_picture(file, out, w, h, 4096, false);
}

// ---- people -----------------------------------------------------------------

// Half as wide and high, for drawing small without a rough edge.
void Faces::shrink(Face &f)
{
    constexpr int half = side / 2;
    f.small.resize(half * half);
    for (int y = 0; y < half; ++y)
        for (int x = 0; x < half; ++x)
        {
            const std::uint32_t *p = f.large.data() + y * 2 * side + x * 2;
            std::uint32_t c = 0xFF000000U;
            for (int k = 0; k < 24; k += 8)
                c |= ((p[0] >> k & 255) + (p[1] >> k & 255) + (p[side] >> k & 255) +
                      (p[side + 1] >> k & 255) + 2) / 4 << k;
            f.small[static_cast<std::size_t>(y * half + x)] = c;
        }
}

bool Faces::load(const std::string &file)
{
    constexpr int across = 6, down = gallery_size / across;
    std::vector<std::uint32_t> sheet(static_cast<std::size_t>(across * side * down * side));
    if (!decode_picture(file, sheet.data(), across * side, down * side, 2048, false))
        return false;
    for (int i = 0; i < gallery_size; ++i)
    {
        Face f;
        f.pic = "g" + num(i);
        f.large.resize(side * side);
        for (int y = 0; y < side; ++y)
            std::memcpy(f.large.data() + y * side,
                        sheet.data() + (i / across * side + y) * across * side + i % across * side,
                        side * 4);
        shrink(f);
        faces_.push_back(std::move(f));
    }
    return true;
}

const Faces::Face *Faces::find(const std::string &pic) const
{
    for (const Face &f : faces_)
        if (f.pic == pic)
            return &f;
    return nullptr;
}

const std::uint32_t *Faces::get(const std::string &pic, int size, int &out_side) const
{
    const Face *f = pic.empty() ? nullptr : find(pic);
    if (f == nullptr || f->large.empty())
        return nullptr;
    out_side = size > side / 2 ? side : side / 2;
    return size > side / 2 ? f->large.data() : f->small.data();
}

bool Faces::has(const std::string &pic) const
{
    return find(pic) != nullptr;
}

bool Faces::put(const std::string &pic, const std::string &file, int most)
{
    Face f;
    f.pic = pic;
    f.large.resize(side * side);
    const bool ok = decode_picture(file, f.large.data(), side, side, most, true);
    if (ok)
        shrink(f);
    else
        f.large.clear(); // remembered as not usable
    for (std::size_t i = 0; i < faces_.size(); ++i)
        if (faces_[i].pic == pic)
        {
            faces_[i] = std::move(f);
            return ok;
        }
    faces_.push_back(std::move(f));
    return ok;
}

void Faces::forget_photos()
{
    for (std::size_t i = faces_.size(); i-- > 0;)
        if (photo_number(faces_[i].pic) > 0)
            faces_.erase(faces_.begin() + static_cast<std::ptrdiff_t>(i));
}

std::string Faces::jpeg(const std::string &pic) const
{
    const Face *f = find(pic);
    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (f == nullptr || f->large.empty() || codec == nullptr)
        return {};
    std::string out;
    // Finer first; a busy picture may need a coarser go to stay small enough to send.
    for (int coarse = 3; coarse <= 15 && out.empty(); coarse += 4)
    {
        AVCodecContext *context = avcodec_alloc_context3(codec);
        AVPacket *packet = av_packet_alloc();
        AVFrame *frame = av_frame_alloc();
        if (context != nullptr && packet != nullptr && frame != nullptr)
        {
            context->width = context->height = frame->width = frame->height = side;
            context->pix_fmt = AV_PIX_FMT_YUVJ420P;
            context->color_range = AVCOL_RANGE_JPEG;
            context->time_base = {1, 25};
            context->thread_count = 1;
            context->flags |= AV_CODEC_FLAG_QSCALE;
            context->global_quality = coarse * FF_QP2LAMBDA;
            frame->format = AV_PIX_FMT_YUVJ420P;
            frame->color_range = AVCOL_RANGE_JPEG;
            frame->quality = context->global_quality;
            SwsContext *sws = sws_getContext(side, side, AV_PIX_FMT_RGBA, side, side,
                                             AV_PIX_FMT_YUVJ420P, SWS_BILINEAR, nullptr, nullptr,
                                             nullptr);
            if (sws != nullptr && av_frame_get_buffer(frame, 0) >= 0 &&
                avcodec_open2(context, codec, nullptr) >= 0)
            {
                const std::uint8_t *from[4] = {
                    reinterpret_cast<const std::uint8_t *>(f->large.data())};
                const int lines[4] = {side * 4};
                sws_scale(sws, from, lines, 0, side, frame->data, frame->linesize);
                if (avcodec_send_frame(context, frame) >= 0 &&
                    avcodec_receive_packet(context, packet) >= 0)
                    out.assign(reinterpret_cast<const char *>(packet->data),
                               static_cast<std::size_t>(packet->size));
            }
            sws_freeContext(sws);
        }
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&context);
        if (!small_jpeg(out))
            out.clear();
    }
    return out;
}
} // namespace wt
