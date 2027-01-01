/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "gfx.hpp"

#include "platform.hpp"
#include "util.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <emmintrin.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "third_party/stb_truetype.h"
#pragma clang diagnostic pop

namespace wt
{
namespace
{
struct Letter
{
    std::uint32_t key = 0; // code point, size and weight; 0 = empty slot
    short x = 0, y = 0, w = 0, h = 0;
    float advance = 0;
    unsigned char *pixels = nullptr;
};

struct Font
{
    std::string file;
    stbtt_fontinfo info{};
};
Font fonts[2];
bool fonts_ready = false;
constexpr unsigned slots = 4096;
Letter letters[slots];
unsigned letter_count = 0;

const Letter *letter(std::uint32_t cp, int size, bool bold)
{
    if (!fonts_ready || cp > 0x1FFFF || size > 127)
        return nullptr;
    const std::uint32_t key = 1U << 31 | cp | static_cast<std::uint32_t>(size) << 17 |
                              static_cast<std::uint32_t>(bold) << 24;
    unsigned at = key * 2654435761U >> 20;
    while (letters[at].key != 0 && letters[at].key != key)
        at = (at + 1) % slots;
    Letter &l = letters[at];
    if (l.key == key)
        return &l;
    if (letter_count > slots * 3 / 4)
        return nullptr;
    const stbtt_fontinfo &f = fonts[bold ? 1 : 0].info;
    const int index = stbtt_FindGlyphIndex(&f, static_cast<int>(cp));
    ++letter_count;
    l.key = key;
    if (index == 0)
        return &l; // not in the font: takes no room
    const float scale = stbtt_ScaleForPixelHeight(&f, static_cast<float>(size) * 1.21F);
    int advance = 0, bearing = 0, w = 0, h = 0, x = 0, y = 0;
    stbtt_GetGlyphHMetrics(&f, index, &advance, &bearing);
    l.pixels = stbtt_GetGlyphBitmap(&f, scale, scale, index, &w, &h, &x, &y);
    l.advance = static_cast<float>(advance) * scale;
    l.x = static_cast<short>(x);
    l.y = static_cast<short>(y);
    l.w = static_cast<short>(w);
    l.h = static_cast<short>(h);
    return &l;
}

float width_of(std::string_view s, int size, bool bold)
{
    float w = 0;
    for (std::size_t i = 0; i < s.size();)
        if (const Letter *l = letter(next_char(s, i), size, bold))
            w += l->advance;
    return w;
}

int clamp(int v, int low, int high) noexcept
{
    return v < low ? low : v > high ? high : v;
}
} // namespace

bool load_fonts()
{
    if (fonts_ready)
        return true;
    const char *names[2] = {"Inter-Regular.ttf", "Inter-Bold.ttf"};
    for (int i = 0; i < 2; ++i)
        if (!read_file(asset_path(names[i]), fonts[i].file, 2 * 1024 * 1024) ||
            stbtt_InitFont(&fonts[i].info,
                           reinterpret_cast<const unsigned char *>(fonts[i].file.data()), 0) == 0)
            return false;
    fonts_ready = true;
    return true;
}

int text_width(std::string_view s, int size, bool bold)
{
    return static_cast<int>(width_of(s, size, bold) + 0.5F);
}

void Canvas::blend(int x, int y, Rgba c, unsigned coverage) noexcept
{
    x += dx_;
    y += dy_;
    const unsigned a = (c >> 24) * coverage * alpha_ / 65025;
    if (a == 0 || x < 0 || y < 0 || x >= screen_w || y >= screen_h)
        return;
    std::uint32_t &d = p_[y * screen_w + x];
    if (a >= 255)
    {
        d = c | 0xFF000000U;
        return;
    }
    const unsigned k = a + (a >> 7), n = 256 - k;
    const std::uint32_t rb = ((d & 0xFF00FFU) * n + (c & 0xFF00FFU) * k) >> 8 & 0xFF00FFU;
    const std::uint32_t g = ((d & 0xFF00U) * n + (c & 0xFF00U) * k) >> 8 & 0xFF00U;
    d = 0xFF000000U | rb | g;
}

void Canvas::clear(Rgba c) noexcept
{
    for (int i = 0; i < screen_w * screen_h; ++i)
        p_[i] = c;
}

void Canvas::picture(const std::uint32_t *source) noexcept
{
    std::memcpy(p_, source, static_cast<std::size_t>(screen_w) * screen_h * 4);
}

void Canvas::span(int x, int y, int n, Rgba c) noexcept
{
    x += dx_;
    y += dy_;
    if (y < 0 || y >= screen_h)
        return;
    const int right = clamp(x + n, 0, screen_w);
    x = clamp(x, 0, screen_w);
    const unsigned a = (c >> 24) * alpha_ / 255;
    if (a == 0)
        return;
    std::uint32_t *d = p_ + y * screen_w + x;
    std::uint32_t *const end = p_ + y * screen_w + right;
    if (a >= 255)
    {
        for (; d < end; ++d)
            *d = c;
        return;
    }
    const unsigned k = a + (a >> 7);
    const __m128i zero = _mm_setzero_si128(), keep = _mm_set1_epi16(static_cast<short>(256 - k));
    const __m128i add = _mm_mullo_epi16(
        _mm_unpacklo_epi8(_mm_set1_epi32(static_cast<int>(c)), zero),
        _mm_set1_epi16(static_cast<short>(k)));
    const __m128i solid = _mm_set1_epi32(static_cast<int>(0xFF000000U));
    for (; d + 4 <= end; d += 4)
    {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(d));
        const __m128i low = _mm_srli_epi16(
            _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(v, zero), keep), add), 8);
        const __m128i high = _mm_srli_epi16(
            _mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(v, zero), keep), add), 8);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(d),
                         _mm_or_si128(_mm_packus_epi16(low, high), solid));
    }
    for (int i = static_cast<int>(d - p_) - y * screen_w; d < end; ++d, ++i)
        blend(i - dx_, y - dy_, c, 255);
}

void Canvas::rect(int x, int y, int w, int h, Rgba c) noexcept
{
    for (int row = 0; row < h; ++row)
        span(x, y + row, w, c);
}
namespace
{
// How much of pixel (i, j) a rounded box of w x h covers, 0..255. Only near corners is it work.
unsigned cover(int i, int j, int w, int h, int r) noexcept
{
    const int cx = i < r ? r - i : i >= w - r ? i - (w - r) + 1 : 0;
    const int cy = j < r ? r - j : j >= h - r ? j - (h - r) + 1 : 0;
    if (cx == 0 || cy == 0)
        return 255;
    const float dx = static_cast<float>(cx) - 0.5F, dy = static_cast<float>(cy) - 0.5F;
    const float in = static_cast<float>(r) - std::sqrt(dx * dx + dy * dy) + 0.5F;
    return in <= 0 ? 0 : in >= 1 ? 255 : static_cast<unsigned>(in * 255);
}
Rgba between(Rgba a, Rgba b, int at, int of) noexcept
{
    Rgba out = 0;
    for (int s = 0; s < 32; s += 8)
    {
        const int u = static_cast<int>(a >> s & 255), v = static_cast<int>(b >> s & 255);
        out |= static_cast<Rgba>(u + (v - u) * at / (of > 0 ? of : 1)) << s;
    }
    return out;
}
// Steps smaller than one shade, so slow fades show no bands.
int grain(int x, int y) noexcept // 0..127
{
    auto n = static_cast<unsigned>(x * 374761393 + y * 668265263);
    n = (n ^ n >> 13) * 1274126177U;
    return static_cast<int>(n >> 25);
}

// A small picture, 1/8 of the size, with 4 extra bits per colour.
constexpr int small_w = screen_w / 8 + 2, small_h = screen_h / 8 + 2;
struct Small
{
    int w = 0, h = 0;
    alignas(16) std::uint16_t px[small_w * small_h * 4];
};

void soften(Small &s, int reach) noexcept
{
    static std::uint16_t line[small_w * 4];
    const int size = reach * 2 + 1;
    for (int pass = 0; pass < 2; ++pass)
    {
        const bool across = pass == 0;
        const int n = across ? s.w : s.h, lines = across ? s.h : s.w;
        const int step = across ? 4 : s.w * 4;
        for (int l = 0; l < lines; ++l)
        {
            std::uint16_t *at = s.px + (across ? l * s.w * 4 : l * 4);
            for (int k = 0; k < 4; ++k)
            {
                int sum = 0;
                for (int i = -reach; i <= reach; ++i)
                    sum += at[clamp(i, 0, n - 1) * step + k];
                for (int i = 0; i < n; ++i)
                {
                    line[i] = static_cast<std::uint16_t>(sum / size);
                    sum += at[clamp(i + reach + 1, 0, n - 1) * step + k] -
                           at[clamp(i - reach, 0, n - 1) * step + k];
                }
                for (int i = 0; i < n; ++i)
                    at[i * step + k] = line[i];
            }
        }
    }
}

// One full-size row, `across` pixels from the left edge of `s`, smoothly enlarged 8 times.
void enlarge_row(const Small &s, int row, std::uint32_t *out, int count, int seed_y) noexcept
{
    static __m128i mixed[small_w];
    static __m128i noise[64][4];
    static bool noise_ready = false;
    if (!noise_ready)
    {
        noise_ready = true;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 4; ++x)
            {
                alignas(16) short v[8];
                for (int i = 0; i < 2; ++i)
                {
                    const auto g = static_cast<short>(grain(x * 2 + i, y));
                    for (int k = 0; k < 4; ++k)
                        v[i * 4 + k] = g;
                }
                noise[y][x] = _mm_load_si128(reinterpret_cast<const __m128i *>(v));
            }
    }
    const int y0 = clamp(row / 8, 0, s.h - 1), y1 = clamp(y0 + 1, 0, s.h - 1);
    const auto f = static_cast<short>(row & 7);
    const __m128i wa = _mm_set1_epi16(static_cast<short>(8 - f)), wb = _mm_set1_epi16(f);
    for (int x = 0; x < s.w; x += 1)
    {
        const __m128i a = _mm_loadl_epi64(
            reinterpret_cast<const __m128i *>(s.px + (y0 * s.w + x) * 4));
        const __m128i b = _mm_loadl_epi64(
            reinterpret_cast<const __m128i *>(s.px + (y1 * s.w + x) * 4));
        const __m128i m =
            _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(a, wa), _mm_mullo_epi16(b, wb)), 3);
        mixed[x] = _mm_unpacklo_epi64(m, m);
    }
    static const short left[4][8] = {{8, 8, 8, 8, 7, 7, 7, 7},
                                     {6, 6, 6, 6, 5, 5, 5, 5},
                                     {4, 4, 4, 4, 3, 3, 3, 3},
                                     {2, 2, 2, 2, 1, 1, 1, 1}};
    const __m128i eight = _mm_set1_epi16(8), solid = _mm_set1_epi32(static_cast<int>(0xFF000000U));
    const __m128i *dither = noise[seed_y & 63];
    alignas(16) std::uint32_t cell[8];
    for (int x = 0; x * 8 < count; ++x)
    {
        const __m128i a = mixed[clamp(x, 0, s.w - 1)], b = mixed[clamp(x + 1, 0, s.w - 1)];
        __m128i four[4];
        for (int i = 0; i < 4; ++i)
        {
            const __m128i w = _mm_loadu_si128(reinterpret_cast<const __m128i *>(left[i]));
            four[i] = _mm_srli_epi16(
                _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(a, w),
                                            _mm_mullo_epi16(b, _mm_sub_epi16(eight, w))),
                              dither[(i + x) & 3]),
                7);
        }
        const __m128i p = _mm_or_si128(_mm_packus_epi16(four[0], four[1]), solid);
        const __m128i q = _mm_or_si128(_mm_packus_epi16(four[2], four[3]), solid);
        if (x * 8 + 8 <= count)
        {
            _mm_storeu_si128(reinterpret_cast<__m128i *>(out + x * 8), p);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(out + x * 8 + 4), q);
        }
        else
        {
            _mm_store_si128(reinterpret_cast<__m128i *>(cell), p);
            _mm_store_si128(reinterpret_cast<__m128i *>(cell + 4), q);
            std::memcpy(out + x * 8, cell, static_cast<std::size_t>(count - x * 8) * 4);
        }
    }
}
Small small; // only the drawing thread uses it
} // namespace

void Canvas::fill(int x, int y, int w, int h, int r, Rgba top, Rgba bottom) noexcept
{
    r = clamp(r, 0, (w < h ? w : h) / 2);
    for (int j = 0; j < h; ++j)
    {
        const Rgba c = top == bottom ? top : between(top, bottom, j, h - 1);
        if (j >= r && j < h - r)
        {
            span(x, y + j, w, c);
            continue;
        }
        for (int i = 0; i < r; ++i)
            if (const unsigned a = cover(i, j, w, h, r); a != 0)
            {
                blend(x + i, y + j, c, a);
                blend(x + w - 1 - i, y + j, c, a);
            }
        span(x + r, y + j, w - 2 * r, c);
    }
}

void Canvas::round(int x, int y, int w, int h, int radius, Rgba c) noexcept
{
    fill(x, y, w, h, radius, c, c);
}

void Canvas::glow(int x, int y, int w, int h, int r, int spread, Rgba c, int drop) noexcept
{
    // The light comes from a box `drop` lower than the one at x, y, and never falls on that one.
    r = clamp(r, 0, (w < h ? w : h) / 2);
    const float reach = static_cast<float>(spread);
    const auto put = [&](int i, int j, float k) {
        if (k <= 0)
            return;
        unsigned a = static_cast<unsigned>(k * k * 255);
        if (i >= 0 && i < w && j >= 0 && j < h)
            a = a * (255 - cover(i, j, w, h, r)) / 255;
        blend(x + i, y + j, c, a);
    };
    for (int j = drop - spread; j < h + drop + spread; ++j)
    {
        if (y + dy_ + j < 0 || y + dy_ + j >= screen_h)
            continue;
        const int v = j - drop; // within the lower box
        const int cy = v < r ? r - v : v >= h - r ? v - (h - r) + 1 : 0;
        for (int i = -spread; i < r; ++i)
        {
            const float dx = static_cast<float>(r - i) - 0.5F;
            const float dy = cy == 0 ? 0 : static_cast<float>(cy) - 0.5F;
            const float out = std::sqrt(dx * dx + dy * dy) - static_cast<float>(r);
            if (out >= reach)
                continue;
            const float k = 1 - (out < 0 ? 0 : out) / reach;
            put(i, j, k);
            if (w - 1 - i >= r) // not twice where the halves meet
                put(w - 1 - i, j, k);
        }
        if (j >= 0 && j < h)
            continue; // the middle of the upper box
        const float out = static_cast<float>(cy - r) - 0.5F;
        if (out < reach)
        {
            const float k = 1 - (out < 0 ? 0 : out) / reach;
            const auto a = static_cast<unsigned>(k * k * static_cast<float>(c >> 24));
            span(x + r, y + j, w - 2 * r, (c & 0xFFFFFFU) | a << 24);
        }
    }
}

void Canvas::frost(int x, int y, int w, int h, int r, Rgba tint) noexcept
{
    const int left = clamp(x + dx_, 0, screen_w), right = clamp(x + dx_ + w, 0, screen_w);
    const int top = clamp(y + dy_, 0, screen_h), bottom = clamp(y + dy_ + h, 0, screen_h);
    if (right - left < 8 || bottom - top < 8)
        return;
    small.w = (right - left + 7) / 8 + 1;
    small.h = (bottom - top + 7) / 8 + 1;
    for (int j = 0; j < small.h; ++j)
        for (int i = 0; i < small.w; ++i)
        {
            unsigned sum[3] = {};
            for (int v = 0; v < 2; ++v)
                for (int u = 0; u < 2; ++u)
                {
                    const std::uint32_t p =
                        p_[clamp(top + j * 8 + v * 4, 0, screen_h - 1) * screen_w +
                           clamp(left + i * 8 + u * 4, 0, screen_w - 1)];
                    for (int k = 0; k < 3; ++k)
                        sum[k] += p >> (k * 8) & 255;
                }
            for (int k = 0; k < 3; ++k)
                small.px[(j * small.w + i) * 4 + k] = static_cast<std::uint16_t>(sum[k] * 4);
            small.px[(j * small.w + i) * 4 + 3] = 0;
        }
    soften(small, 3);
    soften(small, 3);
    r = clamp(r, 0, (w < h ? w : h) / 2);
    static std::uint32_t line[screen_w];
    for (int j = top; j < bottom; ++j)
    {
        const int by = j - dy_ - y;
        enlarge_row(small, j - top, line, right - left, j);
        std::uint32_t *to = p_ + j * screen_w + left;
        const bool plain = alpha_ == 255 && by >= r && by < h - r;
        if (plain)
            std::memcpy(to, line, static_cast<std::size_t>(right - left) * 4);
        else
            for (int i = left; i < right; ++i)
            {
                const int bx = i - dx_ - x;
                blend(bx + x, by + y, line[i - left], cover(bx, by, w, h, r));
            }
    }
    if (tint >> 24 != 0)
        fill(x, y, w, h, r, tint, tint);
}

void Canvas::photo(int x, int y, int w, int h, int r, const std::uint32_t *source, int sw,
                   int sh) noexcept
{
    r = clamp(r, 0, (w < h ? w : h) / 2);
    for (int j = 0; j < h; ++j)
    {
        if (y + dy_ + j < 0 || y + dy_ + j >= screen_h)
            continue;
        const int fy = clamp((j * 2 + 1) * sh * 128 / h - 128, 0, (sh - 1) * 256 - 1);
        const std::uint32_t *a = source + static_cast<std::ptrdiff_t>(fy >> 8) * sw;
        const std::uint32_t *b = a + sw;
        const auto v = static_cast<unsigned>(fy & 255);
        const bool edge = j < r || j >= h - r;
        if (w == sw && h == sh) // as it is
        {
            const std::uint32_t *row = source + static_cast<std::ptrdiff_t>(j) * sw;
            const int left = clamp(-(x + dx_), 0, w), right = clamp(screen_w - x - dx_, left, w);
            if (!edge && alpha_ == 255)
                std::memcpy(p_ + static_cast<std::ptrdiff_t>(y + dy_ + j) * screen_w + x + dx_ + left,
                            row + left, static_cast<std::size_t>(right - left) * 4);
            else
                for (int i = left; i < right; ++i)
                    blend(x + i, y + j, row[i] | 0xFF000000U, edge ? cover(i, j, w, h, r) : 255);
            continue;
        }
        for (int i = 0; i < w; ++i)
        {
            const int fx = clamp((i * 2 + 1) * sw * 128 / w - 128, 0, (sw - 1) * 256 - 1);
            const int at = fx >> 8;
            const auto u = static_cast<unsigned>(fx & 255);
            const auto mix = [](std::uint32_t p, std::uint32_t q, unsigned k) {
                return (((p & 0xFF00FFU) * (256 - k) + (q & 0xFF00FFU) * k) >> 8 & 0xFF00FFU) |
                       (((p & 0xFF00U) * (256 - k) + (q & 0xFF00U) * k) >> 8 & 0xFF00U);
            };
            const std::uint32_t c = mix(mix(a[at], a[at + 1], u), mix(b[at], b[at + 1], u), v);
            const unsigned k = edge ? cover(i, j, w, h, r) : 255;
            blend(x + i, y + j, c | 0xFF000000U, k);
        }
    }
}

void Canvas::spark(float x, float y, float radius, Rgba c) noexcept
{
    for (int j = static_cast<int>(y - radius); j <= static_cast<int>(y + radius); ++j)
        for (int i = static_cast<int>(x - radius); i <= static_cast<int>(x + radius); ++i)
        {
            const float dx = static_cast<float>(i) - x, dy = static_cast<float>(j) - y;
            const float k = 1 - (dx * dx + dy * dy) / (radius * radius);
            if (k > 0)
                blend(i, j, c, static_cast<unsigned>(k * k * 255));
        }
}

void Canvas::triangle(float x0, float y0, float x1, float y1, float x2, float y2, Rgba c) noexcept
{
    const float px[3] = {x0, x1, x2}, py[3] = {y0, y1, y2};
    float low_x = x0, high_x = x0, low_y = y0, high_y = y0;
    for (int i = 1; i < 3; ++i)
    {
        low_x = px[i] < low_x ? px[i] : low_x;
        high_x = px[i] > high_x ? px[i] : high_x;
        low_y = py[i] < low_y ? py[i] : low_y;
        high_y = py[i] > high_y ? py[i] : high_y;
    }
    const float turn = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0) < 0 ? -1.0F : 1.0F;
    for (int j = static_cast<int>(low_y) - 1; j <= static_cast<int>(high_y) + 1; ++j)
        for (int i = static_cast<int>(low_x) - 1; i <= static_cast<int>(high_x) + 1; ++i)
        {
            float in = 1;
            for (int k = 0; k < 3; ++k)
            {
                const int n = (k + 1) % 3;
                const float ex = px[n] - px[k], ey = py[n] - py[k];
                const float away = turn *
                                       (ex * (static_cast<float>(j) + 0.5F - py[k]) -
                                        ey * (static_cast<float>(i) + 0.5F - px[k])) /
                                       std::sqrt(ex * ex + ey * ey + 0.0001F) +
                                   0.5F;
                in = away < in ? away : in;
            }
            if (in > 0)
                blend(i, j, c, static_cast<unsigned>(in * 255));
        }
}

void Canvas::outline(int x, int y, int w, int h, int r, int thick, Rgba c) noexcept
{
    r = clamp(r, 0, (w < h ? w : h) / 2);
    rect(x + r, y, w - 2 * r, thick, c);
    rect(x + r, y + h - thick, w - 2 * r, thick, c);
    rect(x, y + r, thick, h - 2 * r, c);
    rect(x + w - thick, y + r, thick, h - 2 * r, c);
    for (int j = 0; j < r; ++j)
        for (int i = 0; i < r; ++i)
        {
            const float dx = static_cast<float>(r) - static_cast<float>(i) - 0.5F;
            const float dy = static_cast<float>(r) - static_cast<float>(j) - 0.5F;
            const float in = static_cast<float>(r) - std::sqrt(dx * dx + dy * dy) + 0.5F;
            float a = in < 1 ? in : static_cast<float>(thick) + 1 - in;
            if (a <= 0)
                continue;
            a = a > 1 ? 1 : a;
            const auto k = static_cast<unsigned>(a * 255);
            blend(x + i, y + j, c, k);
            blend(x + w - 1 - i, y + j, c, k);
            blend(x + i, y + h - 1 - j, c, k);
            blend(x + w - 1 - i, y + h - 1 - j, c, k);
        }
}

void Canvas::neon(int x, int y, int w, int h, int r, int thick, int spread, Rgba from, Rgba to,
                  float light) noexcept
{
    r = clamp(r, 1, (w < h ? w : h) / 2);
    const int in = spread / 2 + thick, deep = in > r ? in : r;
    const auto t = static_cast<float>(thick);
    for (int j = -spread; j < h + spread; ++j)
    {
        if (y + dy_ + j < 0 || y + dy_ + j >= screen_h)
            continue;
        const float cy = j < r ? static_cast<float>(r - j) - 0.5F
                         : j >= h - r ? static_cast<float>(j - (h - r)) + 0.5F
                                      : 0;
        for (int i = -spread; i < w + spread; ++i)
        {
            if (j >= deep && j < h - deep && i == deep && w > 2 * deep)
                i = w - deep; // nothing in the middle
            const float cx = i < r ? static_cast<float>(r - i) - 0.5F
                             : i >= w - r ? static_cast<float>(i - (w - r)) + 0.5F
                                          : 0;
            // How far outside the edge; negative inside.
            const float d = (cx > 0 && cy > 0 ? std::sqrt(cx * cx + cy * cy) : cx > cy ? cx : cy);
            float out;
            if (cx > 0 || cy > 0)
                out = d - static_cast<float>(r);
            else
            {
                const int a = i < w - 1 - i ? i : w - 1 - i, b = j < h - 1 - j ? j : h - 1 - j;
                out = -static_cast<float>(a < b ? a : b) - 0.5F;
            }
            float k = out > 0 ? 1 - out / static_cast<float>(spread)
                              : 1 - (-out - t) / (static_cast<float>(spread) / 2);
            k = k > 1 ? 1 : k;
            if (k <= 0)
                continue;
            const int mix = clamp((i * 128 / w) + (j * 128 / h), 0, 256);
            Rgba c = 0xFF000000U;
            for (int s = 0; s < 24; s += 8)
                c |= ((from >> s & 255) * static_cast<unsigned>(256 - mix) +
                      (to >> s & 255) * static_cast<unsigned>(mix)) >> 8 << s;
            blend(x + i, y + j, c, static_cast<unsigned>(k * k * light * 255));
            float edge = t / 2 + 0.5F - std::fabs(out + t / 2);
            if (edge > 0)
            {
                edge = edge > 1 ? 1 : edge;
                Rgba bright = 0xFF000000U; // the tube itself is lighter
                for (int s = 0; s < 24; s += 8)
                    bright |= ((c >> s & 255) * 5 + 255 * 3) / 8 << s;
                blend(x + i, y + j, bright, static_cast<unsigned>(edge * 255));
            }
        }
    }
}

void Canvas::stencil(int x, int y, int size, const std::uint32_t *source, int stride, Rgba c) noexcept
{
    for (int j = 0; j < size; ++j)
        for (int i = 0; i < size; ++i)
            if (const unsigned k = source[j * stride + i] & 255; k > 8)
                blend(x + i, y + j, c, k);
}

void Canvas::line(float x0, float y0, float x1, float y1, float thick, Rgba c) noexcept
{
    const float half = thick / 2;
    const float vx = x1 - x0, vy = y1 - y0;
    const float len = vx * vx + vy * vy;
    const int left = static_cast<int>((x0 < x1 ? x0 : x1) - half - 1);
    const int right = static_cast<int>((x0 > x1 ? x0 : x1) + half + 2);
    const int top = static_cast<int>((y0 < y1 ? y0 : y1) - half - 1);
    const int bottom = static_cast<int>((y0 > y1 ? y0 : y1) + half + 2);
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x)
        {
            const float px = static_cast<float>(x) + 0.5F - x0;
            const float py = static_cast<float>(y) + 0.5F - y0;
            float t = len > 0 ? (px * vx + py * vy) / len : 0;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            const float dx = px - t * vx, dy = py - t * vy;
            const float in = half - std::sqrt(dx * dx + dy * dy) + 0.5F;
            if (in > 0)
                blend(x, y, c, in >= 1 ? 255 : static_cast<unsigned>(in * 255));
        }
}

void Canvas::ring(float cx, float cy, float radius, float thick, Rgba c) noexcept
{
    const int reach = static_cast<int>(radius + thick) + 1;
    for (int y = static_cast<int>(cy) - reach; y <= static_cast<int>(cy) + reach; ++y)
        for (int x = static_cast<int>(cx) - reach; x <= static_cast<int>(cx) + reach; ++x)
        {
            const float dx = static_cast<float>(x) + 0.5F - cx;
            const float dy = static_cast<float>(y) + 0.5F - cy;
            const float off = std::sqrt(dx * dx + dy * dy) - radius;
            const float in = thick / 2 - (off < 0 ? -off : off) + 0.5F;
            if (in > 0)
                blend(x, y, c, in >= 1 ? 255 : static_cast<unsigned>(in * 255));
        }
}

void Canvas::shade(int x, int y, int w, int h, int alpha) noexcept
{
    for (int row = 0; row < h; ++row)
    {
        // Starts and ends gently, so that no edge shows over a bright picture.
        const float t = static_cast<float>(row) / static_cast<float>(h);
        rect(x, y + row, w, 1,
             rgba(0, 0, 0, static_cast<unsigned>(static_cast<float>(alpha) * t * t * (3 - 2 * t))));
    }
}

int Canvas::text(int x, int y, std::string_view s, int size, Rgba c, bool bold, int max_width)
{
    constexpr std::string_view dots = "\xE2\x80\xA6";
    std::string cut;
    if (width_of(s, size, bold) > static_cast<float>(max_width) + 0.5F)
    {
        const float room = static_cast<float>(max_width) - width_of(dots, size, bold);
        float used = 0;
        for (std::size_t i = 0; i < s.size();)
        {
            const std::size_t from = i;
            const Letter *l = letter(next_char(s, i), size, bold);
            used += l != nullptr ? l->advance : 0;
            if (used > room)
                break;
            cut.append(s.substr(from, i - from));
        }
        while (!cut.empty() && cut.back() == ' ')
            cut.pop_back();
        cut += dots;
        s = cut;
    }
    float pen = 0;
    for (std::size_t i = 0; i < s.size();)
    {
        const Letter *l = letter(next_char(s, i), size, bold);
        if (l == nullptr)
            continue;
        const int left = x + static_cast<int>(pen + 0.5F) + l->x;
        const int top = y + size + l->y;
        for (int j = 0; j < l->h; ++j)
            for (int k = 0; k < l->w; ++k)
                if (const unsigned a = l->pixels[j * l->w + k]; a != 0)
                    blend(left + k, top + j, c, a);
        pen += l->advance;
    }
    return static_cast<int>(pen + 0.5F);
}

int Canvas::paragraph(int x, int y, int w, std::string_view s, int size, Rgba c, int max_lines,
                      bool bold)
{
    const int step = size * 135 / 100;
    int lines = 0;
    while (!s.empty() && lines < max_lines)
    {
        std::size_t fit = 0;
        for (std::size_t i = 0; i <= s.size(); ++i)
            if (i == s.size() || s[i] == ' ')
            {
                if (width_of(s.substr(0, i), size, bold) > static_cast<float>(w) && fit > 0)
                    break;
                fit = i;
                if (width_of(s.substr(0, i), size, bold) > static_cast<float>(w))
                    break; // one word wider than the box: text() cuts it
            }
        const bool last = lines + 1 == max_lines;
        text(x, y + lines * step, last ? s : s.substr(0, fit), size, c, bold, w);
        s.remove_prefix(fit < s.size() ? fit + 1 : s.size());
        ++lines;
    }
    return lines * step;
}

void make_backdrop(std::uint32_t *out, const std::uint32_t *photo, int pw, int ph) noexcept
{
    small.w = screen_w / 8 + 1;
    small.h = screen_h / 8 + 1;
    const auto each = [](auto work) {
        for (int j = 0; j < small.h; ++j)
            for (int i = 0; i < small.w; ++i)
                work(i, j, small.px + (j * small.w + i) * 4);
    };
    if (photo != nullptr)
    {
        each([&](int i, int j, std::uint16_t *p) {
            const std::uint32_t c = photo[clamp(j * ph / small.h, 0, ph - 1) * pw +
                                          clamp(i * pw / small.w, 0, pw - 1)];
            for (int k = 0; k < 3; ++k)
                p[k] = static_cast<std::uint16_t>((c >> (k * 8) & 255) * 16);
            p[3] = 0;
        });
        for (int i = 0; i < 3; ++i)
            soften(small, 14);
    }
    each([&](int i, int j, std::uint16_t *p) {
        const float x = static_cast<float>(i) / static_cast<float>(small.w);
        const float y = static_cast<float>(j) / static_cast<float>(small.h);
        const auto light = [&](float cx, float cy, float reach) {
            const float dx = (x - cx) * 1.78F, dy = y - cy;
            const float k = 1 - (dx * dx + dy * dy) / (reach * reach);
            return k > 0 ? k * k : 0.0F;
        };
        const float blue = light(0.86F, 0.02F, 1.25F), warm = light(0.02F, 1.02F, 0.95F);
        const float base[3] = {8 + 6 * y + 22 * blue + 58 * warm, 10 + 5 * y + 44 * blue + 14 * warm,
                               20 + 10 * y + 98 * blue + 46 * warm};
        const float dim = 0.62F - 0.26F * (1 - x) - 0.16F * y; // darker where the words are
        for (int k = 0; k < 3; ++k)
        {
            const float v = photo == nullptr
                                ? base[k]
                                : base[k] * 0.35F + static_cast<float>(p[k]) / 16 * dim;
            p[k] = static_cast<std::uint16_t>(v < 0 ? 0 : v > 255 ? 4080 : v * 16);
        }
        p[3] = 0;
    });
    for (int j = 0; j < screen_h; ++j)
        enlarge_row(small, j, out + static_cast<std::ptrdiff_t>(j) * screen_w, screen_w, j);
}

void mix_pictures(std::uint32_t *out, const std::uint32_t *from, const std::uint32_t *to,
                  int mix) noexcept
{
    const __m128i zero = _mm_setzero_si128(), b = _mm_set1_epi16(static_cast<short>(mix)),
                  a = _mm_set1_epi16(static_cast<short>(256 - mix));
    for (int i = 0; i < screen_w * screen_h; i += 4)
    {
        const __m128i u = _mm_loadu_si128(reinterpret_cast<const __m128i *>(from + i));
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(to + i));
        const __m128i low =
            _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(u, zero), a),
                                         _mm_mullo_epi16(_mm_unpacklo_epi8(v, zero), b)),
                           8);
        const __m128i high =
            _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(u, zero), a),
                                         _mm_mullo_epi16(_mm_unpackhi_epi8(v, zero), b)),
                           8);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(out + i),
                         _mm_or_si128(_mm_packus_epi16(low, high),
                                      _mm_set1_epi32(static_cast<int>(0xFF000000U))));
    }
}

void Canvas::glyph(int x, int y, int size, Glyph g) noexcept
{
    const auto s = static_cast<float>(size);
    const float cx = static_cast<float>(x) + s / 2, cy = static_cast<float>(y) + s / 2;
    fill(x, y, size, size, size / 2, rgba(58, 58, 84, 215), rgba(30, 30, 50, 215));
    outline(x, y, size, size, size / 2, 2, rgba(190, 180, 255, 120));
    const float r = s * 0.22F, t = s * 0.085F;
    const Rgba c = g == Glyph::cross    ? rgba(150, 196, 255)
                   : g == Glyph::circle ? rgba(255, 92, 104)
                   : g == Glyph::square ? rgba(246, 130, 232)
                                        : rgba(96, 226, 190);
    switch (g)
    {
    case Glyph::cross:
        line(cx - r, cy - r, cx + r, cy + r, t, c);
        line(cx - r, cy + r, cx + r, cy - r, t, c);
        break;
    case Glyph::circle:
        ring(cx, cy, r * 1.15F, t, c);
        break;
    case Glyph::square:
        outline(static_cast<int>(cx - r), static_cast<int>(cy - r), static_cast<int>(r * 2 + 1),
                static_cast<int>(r * 2 + 1), 1, static_cast<int>(t + 0.7F), c);
        break;
    case Glyph::triangle: {
        const float top = cy - r * 1.25F, bottom = cy + r * 0.8F, half = r * 1.2F;
        line(cx, top, cx - half, bottom, t, c);
        line(cx, top, cx + half, bottom, t, c);
        line(cx - half, bottom, cx + half, bottom, t, c);
        break;
    }
    }
}

int Canvas::label_width(int h, std::string_view s)
{
    return text_width(s, h * 48 / 100, true) + h * 7 / 10;
}

void Canvas::label(int x, int y, int h, std::string_view s)
{
    fill(x, y, label_width(h, s), h, h / 2, rgba(58, 58, 84, 215), rgba(30, 30, 50, 215));
    outline(x, y, label_width(h, s), h, h / 2, 2, rgba(190, 180, 255, 120));
    text(x + h * 35 / 100, y + h * 21 / 100, s, h * 48 / 100, rgba(238, 241, 245), true);
}
} // namespace wt
