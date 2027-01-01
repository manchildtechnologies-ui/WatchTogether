/*
 * Watch Together - how every screen looks and moves.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app.hpp"
#include "platform.hpp"
#include "qr.hpp"
#include "trace.hpp"
#include "ui.hpp"

#include <cmath>
#include <cstring>

namespace wt
{
namespace
{
constexpr Rgba white = rgba(255, 255, 255);
constexpr Rgba ink = white; // on a chosen row
constexpr Rgba text_color = rgba(245, 247, 250);
constexpr Rgba soft_color = rgba(255, 255, 255, 165);
constexpr Rgba faint_color = rgba(255, 255, 255, 105);
constexpr Rgba soft_ink = rgba(255, 255, 255, 205);
constexpr Rgba warm = rgba(84, 92, 255);
constexpr Rgba warm_end = rgba(190, 62, 250);
constexpr Rgba neon_blue = rgba(36, 142, 255);
constexpr Rgba neon_pink = rgba(222, 66, 250);
constexpr Rgba good_color = rgba(92, 220, 150);
constexpr Rgba bad_color = rgba(255, 158, 142);
constexpr Rgba shadow = rgba(0, 0, 0, 120);
constexpr Rgba glass_tint = rgba(12, 12, 36, 172);
constexpr int margin = 96;
constexpr int side_w = 660;

int whole(float v)
{
    return static_cast<int>(std::lround(v));
}
Rgba faded(Rgba c, float k)
{
    return (c & 0xFFFFFFU) | static_cast<Rgba>(static_cast<float>(c >> 24) * k) << 24;
}
// Slow start, slow end.
float smooth(float t)
{
    return t * t * (3 - 2 * t);
}

// Places in the designs, which are 1672 pixels wide.
constexpr int u(int v)
{
    return (v * 1920 + 836) / 1672;
}

void button(Canvas &c, int x, int y, int w, int h, int r) // what is chosen
{
    c.fill(x, y, w, h, r, rgba(84, 70, 236), rgba(98, 34, 178));
    c.neon(x, y, w, h, r, 3, 18, neon_blue, neon_pink, 0.5F);
}

void glass(Canvas &c, int x, int y, int w, int h, int r)
{
    c.glow(x, y, w, h, r, 40, rgba(0, 0, 0, 90), 14);
    c.fill(x, y, w, h, r, rgba(22, 24, 58, 205), rgba(12, 11, 32, 215));
    c.outline(x, y, w, h, r, 2, rgba(150, 140, 255, 110));
}

struct Pair
{
    Rgba a, b;
};
Pair colours(const std::string &name)
{
    static constexpr Pair all[] = {{rgba(255, 122, 89), rgba(236, 64, 122)},
                                   {rgba(86, 156, 255), rgba(94, 92, 230)},
                                   {rgba(64, 210, 160), rgba(22, 140, 160)},
                                   {rgba(255, 196, 84), rgba(240, 120, 50)},
                                   {rgba(190, 120, 255), rgba(120, 70, 220)},
                                   {rgba(90, 210, 240), rgba(40, 120, 220)}};
    // In the order they are first seen, so that people in one room differ.
    static std::vector<std::string> seen;
    std::size_t n = 0;
    while (n < seen.size() && seen[n] != name)
        ++n;
    if (n == seen.size() && n < 200)
        seen.push_back(name);
    return all[n % (sizeof all / sizeof all[0])];
}
void avatar(Canvas &c, int x, int y, int size, const std::string &name)
{
    const Pair p = colours(name);
    c.fill(x, y, size, size, size / 2, p.a, p.b);
    std::size_t end = 0;
    if (!name.empty())
        (void)next_char(name, end);
    std::string first = name.substr(0, end);
    if (first.size() == 1 && first[0] >= 'a' && first[0] <= 'z')
        first[0] = static_cast<char>(first[0] - 32);
    const int letter = size > 260 ? 120 : size * 46 / 100; // 127 is the largest there is
    c.text(x + (size - text_width(first, letter, true)) / 2, y + (size - letter * 5 / 4) / 2, first,
           letter, white, true);
}

void spinner(Canvas &c, int cx, int cy, int r)
{
    const float turn = static_cast<float>(mono_ms() % 1000) / 1000;
    for (int i = 0; i < 10; ++i)
    {
        const float at = static_cast<float>(i) / 10;
        float age = turn - at;
        age = age < 0 ? age + 1 : age;
        const float a = at * 6.2832F;
        const float size = static_cast<float>(r) * (0.15F + 0.10F * (1 - age));
        const int d = whole(size * 2);
        c.round(cx + whole(std::sin(a) * static_cast<float>(r)) - d / 2,
                cy - whole(std::cos(a) * static_cast<float>(r)) - d / 2, d, d, d / 2,
                faded(white, 0.2F + 0.8F * (1 - age)));
    }
}

void play_icon(Canvas &c, float cx, float cy, float r, Rgba colour)
{
    c.triangle(cx - r * 0.55F, cy - r * 0.85F, cx - r * 0.55F, cy + r * 0.85F, cx + r * 0.95F, cy,
               colour);
}
void pause_icon(Canvas &c, float cx, float cy, float r, Rgba colour)
{
    const int w = whole(r * 0.48F), h = whole(r * 1.7F);
    c.round(whole(cx - r * 0.72F), whole(cy) - h / 2, w, h, w / 3, colour);
    c.round(whole(cx + r * 0.72F) - w, whole(cy) - h / 2, w, h, w / 3, colour);
}
void home_icon(Canvas &c, int which, float cx, float cy, float s)
{
    if (which == 0) // a screen with a play mark
    {
        const int w = whole(s * 2.3F), h = whole(s * 1.5F);
        c.outline(whole(cx) - w / 2, whole(cy - s * 0.2F) - h / 2, w, h, whole(s * 0.26F),
                  whole(s * 0.13F), white);
        play_icon(c, cx, cy - s * 0.2F, s * 0.40F, white);
        c.line(cx - s * 0.5F, cy + s * 0.88F, cx + s * 0.5F, cy + s * 0.88F, s * 0.13F, white);
    }
    else if (which == 1) // a keypad
    {
        for (int i = 0; i < 9; ++i)
        {
            const int d = whole(s * 0.40F);
            c.round(whole(cx + static_cast<float>(i % 3 - 1) * s * 0.68F) - d / 2,
                    whole(cy + static_cast<float>(i / 3 - 1) * s * 0.68F) - d / 2, d, d, d / 3,
                    white);
        }
    }
    else // a person
    {
        const int d = whole(s * 0.92F);
        c.round(whole(cx) - d / 2, whole(cy - s * 0.92F), d, d, d / 2, white);
        const int w = whole(s * 1.8F), h = whole(s * 0.82F);
        c.fill(whole(cx) - w / 2, whole(cy + s * 0.18F), w, h, h / 2 + 4, white, white);
    }
}

constexpr int card_w[3][2] = {{653, 609}, {583, 544}, {558, 521}}, card_h[2] = {586, 547};
constexpr int tile_w = 166, tile_h = 138;

// Stands where a thumbnail would be: a film, a folder, a computer...
void row_picture(Canvas &c, int x, int y, int kind)
{
    static constexpr Pair fills[] = {
        {rgba(255, 112, 88), rgba(214, 38, 110)},  {rgba(255, 112, 88), rgba(214, 38, 110)},
        {rgba(92, 164, 255), rgba(74, 62, 214)},   {rgba(120, 130, 150), rgba(60, 68, 86)},
        {rgba(60, 214, 178), rgba(12, 116, 150)},  {rgba(120, 130, 150), rgba(60, 68, 86)}};
    constexpr int w = 224, h = 126;
    c.fill(x, y, w, h, 16, fills[kind].a, fills[kind].b);
    c.fill(x + 1, y + 1, w - 2, h / 2, 15, rgba(255, 255, 255, 56), rgba(255, 255, 255, 0));
    const int cx = x + w / 2, cy = y + h / 2;
    const float fx = static_cast<float>(cx), fy = static_cast<float>(cy);
    if (kind == 2) // a folder
    {
        c.round(cx - 36, cy - 30, 34, 20, 6, rgba(255, 255, 255, 190));
        c.fill(cx - 36, cy - 22, 72, 50, 8, white, rgba(218, 228, 246));
    }
    else if (kind == 3) // back
    {
        c.line(fx - 22, fy, fx + 26, fy, 7, white);
        c.line(fx - 22, fy, fx - 4, fy - 18, 7, white);
        c.line(fx - 22, fy, fx - 4, fy + 18, 7, white);
    }
    else if (kind == 4) // a computer
    {
        c.outline(cx - 38, cy - 32, 76, 48, 8, 6, white);
        c.line(fx, fy + 16, fx, fy + 30, 7, white);
        c.line(fx - 20, fy + 30, fx + 20, fy + 30, 6, white);
    }
    else if (kind == 5) // add
    {
        c.line(fx - 24, fy, fx + 24, fy, 7, white);
        c.line(fx, fy - 24, fx, fy + 24, 7, white);
    }
    else
        play_icon(c, fx, fy, 30, white);
}
} // namespace

// ---- movement ---------------------------------------------------------------

bool App::ease(float &v, float to, float speed)
{
    const float left = to - v;
    if (settle_ || (left < 0.004F && left > -0.004F))
    {
        v = to;
        return false;
    }
    v += left * (1 - std::exp(-speed * step_));
    moving_ = true;
    return true;
}

App::Box App::glide(Glide &g, int x, int y, int w, int h)
{
    const float to[4] = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
                         static_cast<float>(h)};
    for (int i = 0; i < 4; ++i)
        if (!g.placed || settle_)
            g.v[i] = to[i];
        else if (std::fabs(to[i] - g.v[i]) < 0.4F)
            g.v[i] = to[i];
        else
            (void)ease(g.v[i], to[i], 24);
    g.placed = true;
    return {whole(g.v[0]), whole(g.v[1]), whole(g.v[2]), whole(g.v[3])};
}

// ---- the light behind the pages ---------------------------------------------

void App::draw_backdrop(Canvas &c, const std::string &wanted)
{
    const std::string photo = wanted.size() == 11 ? wanted : std::string{}; // YouTube only
    constexpr std::size_t bytes = static_cast<std::size_t>(screen_w) * screen_h * 4;
    const auto plain_back = [this](std::uint32_t *out) {
        if (art_back_.px != nullptr)
            std::memcpy(out, art_back_.px, bytes);
        else
            make_backdrop(out, nullptr, 0, 0);
    };
    if (back_[0] == nullptr)
    {
        for (std::uint32_t *&b : back_)
            b = static_cast<std::uint32_t *>(big_alloc(bytes));
        if (back_[0] == nullptr || back_[1] == nullptr)
        {
            back_[0] = nullptr;
            c.clear(rgba(12, 15, 28));
            return;
        }
        plain_back(back_[1]);
        back_id_.clear();
        back_mix_ = 1;
    }
    const std::int64_t now = mono_ms();
    if (photo != back_wanted_)
    {
        back_wanted_ = photo;
        back_since_ = now;
    }
    // Wait until the choice rests, and until one change is over before the next.
    if (back_wanted_ != back_id_ && back_mix_ >= 1)
    {
        const std::uint32_t *source = photo.empty() ? nullptr : thumbnails_.get(photo);
        if ((now - back_since_ > 220 || settle_) && (photo.empty() || source != nullptr))
        {
            std::uint32_t *spare = back_[0];
            back_[0] = back_[1];
            back_[1] = spare;
            if (source != nullptr)
                make_backdrop(spare, source, Thumbnails::width, Thumbnails::height);
            else
                plain_back(spare);
            back_id_ = photo;
            back_mix_ = 0;
        }
        else if (now - back_since_ < 400)
            moving_ = true;
    }
    if (back_mix_ < 1)
    {
        back_mix_ += step_ / 0.5F;
        if (back_mix_ > 1 || settle_)
            back_mix_ = 1;
        moving_ = true;
    }
    c.origin(0, 0);
    c.alpha(1);
    if (back_mix_ >= 1)
        c.picture(back_[1]);
    else
        mix_pictures(c.pixels(), back_[0], back_[1], whole(smooth(back_mix_) * 256));
    page_now_ = back_[1];
    draw_dust(c);
    // The page itself comes in with a small rise.
    (void)ease(enter_, 1, 11);
    c.alpha(enter_);
    c.origin(0, whole((1 - enter_) * 34));
}

void App::load_art()
{
    const auto get = [](const char *name, int w, int h) {
        Art a;
        a.px = static_cast<std::uint32_t *>(big_alloc(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4));
        if (a.px == nullptr || !load_picture(name, a.px, w, h))
        {
            trace("art: %s could not be read", name);
            return Art{};
        }
        a.w = w;
        a.h = h;
        return a;
    };
    const std::int64_t began = mono_ms();
    art_home_ = get("ui/home.jpg", screen_w, screen_h);
    art_back_ = get("ui/back.jpg", screen_w, screen_h);
    art_lobby_ = get("ui/lobby.jpg", screen_w, screen_h);
    art_profile_ = get("ui/profile.jpg", screen_w, screen_h);
    art_portrait_ = get("ui/portrait.jpg", 543, 589);
    art_gear_ = get("ui/gear.jpg", 92, 92);
    art_icons_ = get("ui/icons.jpg", 64 * icon_count, 64);
    static constexpr const char *cards[3] = {"ui/card0.jpg", "ui/card1.jpg", "ui/card2.jpg"};
    for (int i = 0; i < 3; ++i)
    {
        art_card_[i][0] = get(cards[i], card_w[i][0], card_h[0]);
        art_card_[i][1] = get(cards[i], card_w[i][1], card_h[1]);
    }
    constexpr int across = 6, sheet_w = across * tile_w;
    std::vector<std::uint32_t> sheet(static_cast<std::size_t>(sheet_w * 3 * tile_h));
    if (load_picture("ui/tiles.jpg", sheet.data(), sheet_w, 3 * tile_h))
        for (int i = 0; i < gallery_size - gallery_first; ++i)
        {
            tiles_[i].resize(tile_w * tile_h);
            for (int y = 0; y < tile_h; ++y)
                std::memcpy(tiles_[i].data() + y * tile_w,
                            sheet.data() + (i / across * tile_h + y) * sheet_w + i % across * tile_w,
                            tile_w * 4);
        }
    trace("art: ready after %lld ms", static_cast<long long>(mono_ms() - began));
}

// One of the designed pages; what is on it comes in with a small rise.
void App::draw_page(Canvas &c, const Art &page)
{
    if (page.px == nullptr)
        return draw_backdrop(c, {});
    if (page.px != page_now_)
    {
        page_from_ = page_now_;
        page_now_ = page.px;
        page_mix_ = page_from_ == nullptr ? 1.0F : 0.0F;
    }
    c.origin(0, 0);
    c.alpha(1);
    if (page_mix_ < 1)
    {
        page_mix_ += step_ / 0.3F;
        page_mix_ = page_mix_ > 1 || settle_ ? 1 : page_mix_;
        moving_ = true;
    }
    if (page_mix_ >= 1)
        c.picture(page.px);
    else
        mix_pictures(c.pixels(), page_from_, page.px, whole(smooth(page_mix_) * 256));
    draw_dust(c);
    (void)ease(enter_, 1, 11);
    c.alpha(enter_);
    c.origin(0, whole((1 - enter_) * 26));
}

void App::icon(Canvas &c, Icon which, int cx, int cy, Rgba colour)
{
    if (art_icons_.px != nullptr)
        c.stencil(cx - 32, cy - 32, 64, art_icons_.px + which * 64, art_icons_.w, colour);
}

// The user's name and picture at the top right.
void App::name_tag(Canvas &c, int right, int cy, int face)
{
    draw_face(c, right - face, cy - face / 2, face, settings_.name, settings_.pic);
    c.neon(right - face - 3, cy - face / 2 - 3, face + 6, face + 6, face / 2 + 3, 3, 12, neon_blue,
           neon_pink, 0.4F);
    c.round(right - 22, cy + face / 2 - 24, 28, 28, 14, rgba(6, 8, 20));
    c.round(right - 18, cy + face / 2 - 20, 20, 20, 10, rgba(30, 214, 96));
    c.text(right - face - 20 - text_width(settings_.name, 29, true), cy - 18, settings_.name, 29,
           text_color, true);
}

int App::cue(Canvas &c, int x, int cy, Glyph g, std::string_view text)
{
    c.glyph(x, cy - 25, 50, g);
    return x + 64 + c.text(x + 64, cy - 17, text, 27, text_color) + 44;
}

int App::cue(Canvas &c, int x, int cy, std::string_view name, std::string_view text)
{
    c.label(x, cy - 23, 46, name);
    const int w = c.label_width(46, name) + 14;
    return x + w + c.text(x + w, cy - 17, text, 27, text_color) + 44;
}

void App::draw_dust(Canvas &c)
{
    // Slow specks of light. Left out where drawing takes too long for 60 pictures a second.
    if (calm_)
        return;
    moving_ = true;
    const float t = static_cast<float>(mono_ms() % 36000000) / 1000;
    for (int i = 0; i < 34; ++i)
    {
        const auto pick = [i](unsigned salt) {
            unsigned n = (static_cast<unsigned>(i) * 374761393U + salt) * 668265263U;
            n = (n ^ n >> 13) * 1274126177U;
            return static_cast<float>((n ^ n >> 16) & 1023) / 1023;
        };
        const float a = pick(1), b = pick(77), d = pick(1234);
        const float speed = 7 + 15 * b;
        const float x = d * 2000 - 40 + std::sin(t * (0.10F + 0.12F * b) + a * 40) * 60;
        const float rise = b * 1200 - t * speed;
        const float y = rise - std::floor(rise / 1200) * 1200 - 60;
        const float shine = 0.55F + 0.45F * std::sin(t * (0.5F + a) + b * 30);
        const float size = 3 + 11 * a * a;
        c.spark(x, y, size, rgba(200, 180, 255, static_cast<unsigned>(shine * (85 - 50 * a))));
    }
}

// ---- pieces -----------------------------------------------------------------

int App::hint(Canvas &c, int x, int y, Glyph g, std::string_view text)
{
    c.glyph(x, y, 42, g);
    return x + 54 + c.text(x + 54, y + 7, text, 24, soft_color) + 38;
}

int App::hint(Canvas &c, int x, int y, std::string_view name, std::string_view text)
{
    c.label(x, y, 42, name);
    const int w = c.label_width(42, name) + 12;
    return x + w + c.text(x + w, y + 7, text, 24, soft_color) + 38;
}

void App::field(Canvas &c, int x, int y, int w, const std::string &text, std::string_view empty)
{
    c.fill(x, y, w, 84, 42, rgba(0, 0, 0, 95), rgba(0, 0, 0, 60));
    c.outline(x, y, w, 84, 42, 2, rgba(255, 255, 255, 60));
    const bool lit = mono_ms() % 1060 < 620;
    moving_ = moving_ || !calm_;
    if (text.empty())
    {
        c.text(x + 40, y + 22, empty, 32, faint_color);
        if (lit)
            c.round(x + 34, y + 20, 3, 44, 1, warm);
        return;
    }
    // Long text shows its end, where the typing happens.
    std::string_view view = text;
    while (text_width(view, 32) > w - 90)
    {
        std::size_t i = 0;
        (void)next_char(view, i);
        view.remove_prefix(i);
    }
    const int used = c.text(x + 40, y + 22, view, 32, text_color);
    if (lit)
        c.round(x + 44 + used, y + 20, 3, 44, 1, warm);
}

void App::draw_keyboard(Canvas &c, int x, int y, bool code, bool small)
{
    const int w = small ? 52 : 72, h = small ? 56 : 72, gap = small ? 6 : 8;
    const int letter = small ? 28 : 32, word = small ? 24 : 28;
    const int corner = small ? 14 : 18;
    const char *const *keys = this->keys(code);
    const bool focus = !(screen_ == Screen::search && tabs_[tab_].in_rows);
    const int from[4] = {0, 4, 7, 10};
    const auto key_back = [&](int kx, int ky, int kw) {
        c.fill(kx, ky, kw, h, corner, rgba(255, 255, 255, 36), rgba(255, 255, 255, 18));
    };
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < key_cols; ++col)
            if (keys[row][col] != ' ')
                key_back(x + col * (w + gap), y + row * (h + gap), w);
    for (int i = 0; i < 3; ++i)
        key_back(x + from[i] * (w + gap), y + 4 * (h + gap), (from[i + 1] - from[i]) * (w + gap) - gap);

    if (focus)
    {
        int fx = x + key_col_ * (w + gap), fw = w;
        if (key_row_ == 4)
            for (int i = 0; i < 3; ++i)
                if (key_col_ >= from[i] && key_col_ < from[i + 1])
                {
                    fx = x + from[i] * (w + gap);
                    fw = (from[i + 1] - from[i]) * (w + gap) - gap;
                }
        const Box b = glide(key_glide_, fx - 5, y + key_row_ * (h + gap) - 5, fw + 10, h + 10);
        button(c, b.x, b.y, b.w, b.h, corner + 4);
    }
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < key_cols; ++col)
        {
            if (keys[row][col] == ' ')
                continue;
            const bool on = focus && key_row_ == row && key_col_ == col;
            const std::string_view s{&keys[row][col], 1};
            c.text(x + col * (w + gap) + (w - text_width(s, letter, true)) / 2,
                   y + row * (h + gap) + (h - letter * 5 / 4) / 2, s, letter, on ? ink : text_color, true);
        }
    const char *names[3] = {code ? "Clear" : "Space", "Delete",
                            screen_ == Screen::search ? (tab_ == link_tab ? "Open" : "Search")
                            : code                    ? "Join"
                            : chat_typing_            ? "Send"
                            : entry_ == Entry::smb_address || entry_ == Entry::smb_user ? "Next"
                            : entry_ == Entry::smb_password ? "Connect"
                                                      : "Save"};
    for (int i = 0; i < 3; ++i)
    {
        const bool on = focus && key_row_ == 4 && key_col_ >= from[i] && key_col_ < from[i + 1];
        const int kw = (from[i + 1] - from[i]) * (w + gap) - gap;
        c.text(x + from[i] * (w + gap) + (kw - text_width(names[i], word, true)) / 2,
               y + 4 * (h + gap) + (h - word * 5 / 4) / 2, names[i], word, on ? ink : text_color, true);
    }
}

// ---- pages ------------------------------------------------------------------

void App::draw_home(Canvas &c)
{
    draw_page(c, art_home_);
    name_tag(c, u(1613), u(74), 94);
    constexpr int gap = 30, middle = u(452), corner = 42;
    int x = u(69);
    int lit_x = 0;
    for (int i = 0; i < 3; ++i)
    {
        (void)ease(home_grow_[i], i == home_pick_ ? 1 : 0, 15);
        const float k = home_grow_[i];
        const int w = card_w[i][1] + whole(static_cast<float>(card_w[i][0] - card_w[i][1]) * k);
        const int h = card_h[1] + whole(static_cast<float>(card_h[0] - card_h[1]) * k);
        const int y = middle - h / 2;
        const Art &art = art_card_[i][w == card_w[i][1] ? 1 : 0];
        if (art.px != nullptr)
            c.photo(x, y, w, h, corner, art.px, art.w, art.h);
        else
            c.fill(x, y, w, h, corner, rgba(26, 22, 64), rgba(12, 11, 32));
        if (i == 2) // the user's own picture, inside the ring on the card
        {
            const int d = h * 249 / 476, cx = x + w * 497 / 1000, cy = y + h * 334 / 1000;
            draw_face(c, cx - d / 2, cy - d / 2, d, settings_.name, settings_.pic);
            const int g = h * 72 / 476, gx = x + w * 704 / 1000, gy = y + h / 2;
            if (art_gear_.px != nullptr)
                c.photo(gx - g / 2, gy - g / 2, g, g, g / 2, art_gear_.px, art_gear_.w, art_gear_.h);
        }
        c.outline(x, y, w, h, corner, 2, rgba(150, 130, 255, 100));
        if (i == home_pick_)
            lit_x = x;
        x += w + gap;
    }
    {
        const float k = home_grow_[home_pick_];
        const int i = home_pick_;
        const int w = card_w[i][1] + whole(static_cast<float>(card_w[i][0] - card_w[i][1]) * k);
        const int h = card_h[1] + whole(static_cast<float>(card_h[0] - card_h[1]) * k);
        c.neon(lit_x, middle - h / 2, w, h, corner, 5, 34, neon_blue, neon_pink, 0.3F + 0.4F * k);
    }
    if (!problem_.empty())
    {
        const int full = text_width(problem_, 28), w = full > 1500 ? 1500 : full;
        const int lines = full > 1500 ? 2 : 1, left = (screen_w - w) / 2;
        c.fill(left - 34, 836, w + 68, lines * 38 + 36, 30, rgba(120, 20, 50, 225), rgba(80, 10, 40, 225));
        c.outline(left - 34, 836, w + 68, lines * 38 + 36, 30, 2, rgba(255, 90, 130, 150));
        c.paragraph(left, 853, w + 8, problem_, 28, rgba(255, 214, 222), lines);
    }
    cue(c, u(70), u(857), Glyph::cross, "Select");
    cue(c, u(1341), u(857), "OPTIONS", "App Settings");
}

// Someone's picture, or the first letter of the name while there is none.
void App::draw_face(Canvas &c, int x, int y, int size, const std::string &name,
                    const std::string &pic)
{
    if (const int number = photo_number(pic); number > 0 && in_room_ && !faces_.has(pic))
        if (std::string file; client_.photo(number, file))
            (void)faces_.put(pic, file, 512);
    int side = 0;
    const std::uint32_t *pixels = faces_.get(pic, size, side);
    if (pixels == nullptr)
        return avatar(c, x, y, size, name);
    c.photo(x, y, size, size, size / 2, pixels, side, side);
    c.outline(x, y, size, size, size / 2, size > 100 ? 3 : 2, rgba(255, 255, 255, 90));
}

void App::draw_profile(Canvas &c)
{
    draw_page(c, art_profile_);
    name_tag(c, u(1622), u(60), 66);
    const int count = static_cast<int>(pics_.size());
    if (pic_pick_ >= count)
        pic_pick_ = count > 0 ? count - 1 : 0;
    // The large card shows the picture the highlight is on.
    const std::string shown =
        count > 0 ? pics_[static_cast<std::size_t>(pic_pick_)] : settings_.pic;
    constexpr int left = u(69), card = u(554) - left, middle = left + card / 2;
    if (gallery_number(shown) == gallery_first && art_portrait_.px != nullptr)
    {
        c.photo(left + 7, u(276), art_portrait_.w, art_portrait_.h, 34, art_portrait_.px,
                art_portrait_.w, art_portrait_.h);
    }
    else
    {
        constexpr int big = 336;
        draw_face(c, middle - big / 2, u(484) - big / 2, big, settings_.name, shown);
    }
    c.neon(left, u(270), card, u(795) - u(270), 42, 4, 22, neon_blue, rgba(255, 60, 130), 0.4F);
    int size = 46;
    while (size > 24 && text_width(settings_.name, size, true) > card - 130)
        size -= 2;
    const int nw = text_width(settings_.name, size, true);
    const int nx = middle - (nw + 80) / 2;
    c.text(nx, u(737) - size * 5 / 8, settings_.name, size, text_color, true);
    c.fill(nx + nw + 20, u(737) - 30, 60, 60, 30, rgba(120, 50, 210), rgba(84, 28, 160));
    c.outline(nx + nw + 20, u(737) - 30, 60, 60, 30, 2, rgba(200, 150, 255, 150));
    icon(c, icon_pencil, nx + nw + 50, u(737), white);

    static constexpr int tab_x[4] = {u(643), u(878), u(1112), u(1350)};
    static constexpr int tab_w[4] = {u(860) - u(643), u(1095) - u(878), u(1333) - u(1112),
                                     u(1579) - u(1350)};
    static constexpr const char *names[4] = {"Avatars", "Icons", "Custom", "Favorites"};
    static constexpr Icon marks[4] = {icon_person, icon_pad, icon_picture, icon_star};
    constexpr int tab_y = u(262), tab_h = u(321) - tab_y;
    for (int i = 0; i < 4; ++i)
    {
        c.fill(tab_x[i], tab_y, tab_w[i], tab_h, tab_h / 2, rgba(30, 30, 54, 190), rgba(20, 20, 40, 190));
        c.outline(tab_x[i], tab_y, tab_w[i], tab_h, tab_h / 2, 2, rgba(150, 140, 255, 60));
    }
    const Box lit = glide(tab_glide_, tab_x[pic_tab_], tab_y, tab_w[pic_tab_], tab_h);
    c.fill(lit.x, lit.y, lit.w, lit.h, lit.h / 2, rgba(72, 84, 255), rgba(150, 60, 250));
    c.neon(lit.x, lit.y, lit.w, lit.h, lit.h / 2, 2, 18, neon_blue, neon_pink, 0.45F);
    for (int i = 0; i < 4; ++i)
    {
        const int tw = text_width(names[i], 27, i == pic_tab_), at = tab_x[i] + (tab_w[i] - tw - 48) / 2;
        icon(c, marks[i], at + 14, tab_y + tab_h / 2, rgba(238, 238, 255));
        c.text(at + 46, tab_y + tab_h / 2 - 17, names[i], 27, text_color, i == pic_tab_);
    }
    c.label(tab_x[0] - 66, tab_y + 14, 40, "L1");
    c.label(tab_x[3] + tab_w[3] + 12, tab_y + 14, 40, "R1");

    constexpr int grid = u(639), top = 406, step_x = 185, step_y = 160, corner = 26;
    const int page = pic_pick_ / pic_page, pages = count == 0 ? 1 : (count - 1) / pic_page + 1;
    for (int i = page * pic_page; i < count && i < (page + 1) * pic_page; ++i)
    {
        const std::string &pic = pics_[static_cast<std::size_t>(i)];
        const int x = grid + i % pic_cols * step_x, y = top + i % pic_page / pic_cols * step_y;
        const int number = gallery_number(pic) - gallery_first;
        if (number >= 0 && !tiles_[number].empty())
            c.photo(x, y, tile_w, tile_h, corner, tiles_[number].data(), tile_w, tile_h);
        else
        {
            c.fill(x, y, tile_w, tile_h, corner, rgba(30, 32, 84), rgba(16, 14, 44));
            draw_face(c, x + (tile_w - 112) / 2, y + (tile_h - 112) / 2, 112, settings_.name, pic);
        }
        c.outline(x, y, tile_w, tile_h, corner, 2, rgba(130, 120, 220, 130));
        if (favorite(pic))
        {
            c.round(x + 8, y + 8, 40, 40, 20, rgba(8, 8, 28, 190));
            icon(c, icon_star, x + 28, y + 28, rgba(255, 206, 84));
        }
    }
    if (count > 0)
    {
        const Box ring = glide(pic_glide_, grid + pic_pick_ % pic_cols * step_x - 6,
                               top + pic_pick_ % pic_page / pic_cols * step_y - 6, tile_w + 12, tile_h + 12);
        c.neon(ring.x, ring.y, ring.w, ring.h, corner + 6, 5, 24, rgba(255, 90, 130), rgba(255, 60, 220), 0.6F);
    }
    for (int i = page * pic_page; i < count && i < (page + 1) * pic_page; ++i)
        if (pics_[static_cast<std::size_t>(i)] == settings_.pic) // a tick on the one in use
        {
            const int x = grid + i % pic_cols * step_x + tile_w - 40;
            const int y = top + i % pic_page / pic_cols * step_y + tile_h - 40;
            c.fill(x, y, 50, 50, 25, rgba(255, 74, 176), rgba(214, 40, 170));
            c.outline(x, y, 50, 50, 25, 3, white);
            const float tx = static_cast<float>(x + 25), ty = static_cast<float>(y + 25);
            c.line(tx - 10, ty + 1, tx - 3, ty + 8, 5, white);
            c.line(tx - 3, ty + 8, tx + 10, ty - 7, 5, white);
        }
    if (pic_tab_ == 2 || count == 0)
        c.paragraph(grid, count == 0 ? top + 20 : top + tile_h + 34, 1060,
                    count == 0 ? "No favorites yet. Press OPTIONS on an avatar or icon to keep it here."
                               : "To add your own, copy avatar.jpg or avatar.png to "
                                 "/data/watch-together on this PS5, then open this page again.",
                    27, soft_color, 3);
    if (pages > 1)
    {
        const auto arrow = [&](int x, float way, bool on) {
            const float fx = static_cast<float>(x), fy = static_cast<float>(top + step_y + tile_h / 2);
            const Rgba shade = on ? rgba(170, 160, 240) : rgba(170, 160, 240, 60);
            c.line(fx - way * 10, fy - 24, fx + way * 12, fy, 6, shade);
            c.line(fx + way * 12, fy, fx - way * 10, fy + 24, 6, shade);
        };
        arrow(grid - 46, -1, page > 0);
        arrow(grid + 5 * step_x + tile_w + 42, 1, page + 1 < pages);
        int dx = grid + (5 * step_x + tile_w) / 2 - (pages - 1) * 17;
        for (int i = 0; i < pages; ++i, dx += 34)
        {
            if (i == page)
                c.glow(dx - 9, 896, 18, 18, 9, 14, rgba(80, 140, 255, 200));
            c.round(dx - 9, 896, 18, 18, 9, i == page ? white : rgba(120, 120, 170, 130));
        }
    }
    int at = cue(c, u(82), u(880), Glyph::cross, "Use This Picture");
    at = cue(c, at, u(880), Glyph::triangle, "Change Name");
    at = cue(c, at, u(880), Glyph::square,
             std::string("Chat Message Size: ") + size_name(settings_.message_size));
    if (gallery_number(shown) >= 0)
        at = cue(c, at, u(880), "OPTIONS", favorite(shown) ? "Remove Favorite" : "Favorite");
    cue(c, at, u(880), Glyph::circle, "Back");
}

void App::draw_entry(Canvas &c)
{
    const bool code = entry_ == Entry::code;
    draw_backdrop(c, room_.phase == Phase::empty ? std::string{} : room_.video.id);
    const char *title = "", *about = "", *empty = "";
    switch (entry_)
    {
    case Entry::code:
        title = "Type the room code";
        about = "The host sees it on their screen, for example 7K2M-4QXD-91TB.";
        empty = "XXXX-XXXX-XXXX";
        break;
    case Entry::name:
        title = "Your name";
        about = "Friends see this in the room.";
        break;
    case Entry::chat:
        break; // typed in the chat panel
    case Entry::smb_address:
        title = "Add a computer";
        about = "Its address, with a shared folder if you know it.";
        empty = "192.168.1.20/films";
        break;
    case Entry::smb_user:
        title = "User name";
        about = "As on that computer. Leave it empty to connect as a guest.";
        empty = "Guest";
        break;
    case Entry::smb_password:
        title = "Password";
        about = adding_.remember ? "Will be kept on this PS5, in a file that is not encrypted."
                                 : "Only kept until you close the app.";
        break;
    }
    const int x = (screen_w - 792) / 2;
    glass(c, x - 64, 96, 792 + 128, 860, 44);
    c.text(x, 144, title, 50, text_color, true);
    c.text(x, 212, about, 26, soft_color);
    std::string shown = code ? dashed(typed_) : typed_;
    if (entry_ == Entry::smb_password) // only the last character can be read
        for (std::size_t i = 0; i + 1 < shown.size(); ++i)
            shown[i] = '*';
    field(c, x, 276, 792, shown, empty);
    draw_keyboard(c, x, 400, code);
    int at = hint(c, x, 836, Glyph::cross, "Type");
    at = hint(c, at, 836, Glyph::square, "Delete");
    if (code)
    {
        hint(c, at, 836, Glyph::circle, "Back");
        return;
    }
    at = hint(c, at, 836, Glyph::triangle, "Space");
    hint(c, at, 836, Glyph::circle, "Back");
    at = hint(c, x, 890, "L2", "ABC");
    at = hint(c, at, 890, "R2", "#+=");
    if (entry_ == Entry::smb_password)
        hint(c, at, 890, "L1", adding_.remember ? "Remember: on" : "Remember: off");
}

void App::lobby_button(Canvas &c, int i, int x, int y, int w, int h)
{
    (void)ease(lobby_grow_[i], i == lobby_pick_ ? 1 : 0, 18);
    const float k = lobby_grow_[i];
    c.fill(x, y, w, h, 22, rgba(40, 42, 84, 190), rgba(26, 24, 58, 190));
    c.outline(x, y, w, h, 22, 2, rgba(130, 120, 220, 120));
    if (k > 0.02F)
    {
        c.fill(x, y, w, h, 22, faded(rgba(66, 26, 160, 235), k), faded(rgba(44, 14, 116, 235), k));
        c.neon(x, y, w, h, 22, 4, 24, rgba(150, 70, 255), neon_pink, 0.6F * k);
    }
    const std::string text = i == 0   ? (can_control() ? "Find a Video" : "Suggest a Video")
                             : i == 2 ? "Share Code"
                             : hosting_ ? "Invite Friends"
                                        : "Chat";
    const int tw = text_width(text, 28, true), at = x + (w - tw - 58) / 2, cy = y + h / 2;
    const auto fx = static_cast<float>(at + 20), fy = static_cast<float>(cy);
    if (i == 0) // a magnifying glass
    {
        c.ring(fx - 3, fy - 3, 12, 4.5F, white);
        c.line(fx + 6, fy + 6, fx + 16, fy + 16, 5, white);
    }
    else if (i == 1 && !hosting_) // a speech bubble
    {
        c.round(at + 2, cy - 17, 38, 28, 10, white);
        c.triangle(fx - 10, fy + 8, fx + 2, fy + 8, fx - 10, fy + 20, white);
    }
    else
        icon(c, i == 1 ? icon_invite : icon_share, at + 20, cy, white);
    c.text(at + 58, cy - 18, text, 28, text_color, true);
}

namespace
{
// White, with the quiet edge that phones need. Returns its size.
int qr_code(Canvas &c, int x, int y, int cell, const std::string &link)
{
    bool cells[qr_size][qr_size];
    const int quiet = 4 * cell, size = qr_size * cell + quiet * 2;
    c.round(x, y, size, size, 26, white);
    if (make_qr(link, cells))
        for (int j = 0; j < qr_size; ++j)
            for (int i = 0; i < qr_size; ++i)
                if (cells[j][i])
                    c.rect(x + quiet + i * cell, y + quiet + j * cell, cell, cell, rgba(0, 0, 0));
    return size;
}
} // namespace

void App::draw_lobby(Canvas &c)
{
    if (room_.seq == 0)
    {
        draw_backdrop(c, {});
        spinner(c, screen_w / 2, 450, 44);
        moving_ = true;
        const std::string title = "Joining the room…";
        c.text((screen_w - text_width(title, 48, true)) / 2, 540, title, 48, text_color, true);
        const std::string more = "This can take a few seconds.";
        c.text((screen_w - text_width(more, 28)) / 2, 612, more, 28, soft_color);
        cue(c, margin, 1000, "OPTIONS", "Leave");
        return;
    }
    if (sharing_)
        return draw_share(c);
    draw_page(c, art_lobby_);
    c.text(u(338), u(275), hosting_        ? "Your room is open. Invite friends and watch together!"
                           : can_control() ? "You are in! Find a video when everyone is here."
                                           : "You are in! The host will choose a video.",
           26, soft_color);

    const std::string link = web_link(address_.ip), outside = outside_code();
    constexpr int frame = u(241), frame_y = u(332), frame_w = u(557) - frame;
    c.fill(frame, frame_y, frame_w, frame_w, 36, rgba(22, 60, 190), rgba(36, 30, 170));
    constexpr int cell = 9, qr = (qr_size + 8) * cell, qx = frame + (frame_w - qr) / 2;
    (void)qr_code(c, qx, frame_y + (frame_w - qr) / 2, cell, link);
    c.neon(frame, frame_y, frame_w, frame_w, 36, 4, 26, neon_blue, rgba(80, 90, 255), 0.5F);
    const std::string scan = "Scan to Join";
    const int sw = text_width(scan, 28, true), sx = frame + (frame_w - sw - 44) / 2;
    icon(c, icon_phone, sx + 12, u(669), rgba(222, 220, 255));
    c.text(sx + 44, u(669) - 18, scan, 28, text_color, true);
    c.rect(u(585), u(345), 1, u(620) - u(345), rgba(160, 150, 255, 46));

    constexpr int col = u(612), words = u(668), wide = u(1106) - col;
    icon(c, icon_screen, col + 23, u(364), rgba(222, 220, 255));
    const int used = c.text(words, u(364) - 18, "Room Code", 28, text_color, true);
    c.text(words + used + 12, u(364) - 15, hosting_ ? "(PS5 at Home)" : "(PS5)", 24, soft_color);
    constexpr int box = u(393), box_h = u(459) - box;
    c.fill(col, box, wide, box_h, 18, rgba(14, 14, 50, 230), rgba(24, 12, 60, 230));
    c.neon(col, box, wide, box_h, 18, 3, 20, neon_blue, neon_pink, 0.45F);
    const std::string code = home_code();
    c.text(col + (wide - text_width(code, 48, true)) / 2, box + box_h / 2 - 30, code, 48, white, true);

    icon(c, icon_globe, col + 23, u(500), rgba(222, 220, 255));
    c.text(words, u(500) - 18, "Phone or PC", 28, text_color, true);
    c.text(words, u(528), hosting_ ? "On your Wi-Fi, scan the code or open this link:"
                                   : "Friends can scan the code or open this link:",
           24, soft_color, false, u(1140) - words);
    constexpr int line = u(562), line_h = u(612) - line, line_w = u(1124) - col;
    c.fill(col, line, line_w, line_h, 18, rgba(40, 40, 84, 190), rgba(38, 26, 70, 190));
    c.outline(col, line, line_w, line_h, 18, 2, rgba(140, 130, 230, 140));
    icon(c, icon_link, col + 34, line + line_h / 2, rgba(222, 220, 255));
    c.text(words, line + line_h / 2 - 17, link, 27, text_color, true, u(1112) - words);
    if (hosting_) // friends who are not in this home
    {
        constexpr int y = u(628);
        const PortMap::State s = portmap_.state();
        if (s == PortMap::State::open)
        {
            const int tw = c.text(col + 6, y + 6, "Friends elsewhere:", 24, soft_color);
            c.text(col + 20 + tw, y + 1, outside, 31, white, true);
        }
        else if (s == PortMap::State::opening)
        {
            spinner(c, col + 20, y + 22, 12);
            moving_ = true;
            c.text(col + 48, y + 6, "Asking your router to let friends in…", 24, text_color);
        }
        else if (s == PortMap::State::failed)
            c.paragraph(col + 6, y - 4, line_w - 10, portmap_.problem(), 21, bad_color, 3);
        else
            c.text(col + 6, y + 6, "Friends elsewhere? Choose Invite Friends.", 24, soft_color);
    }
    constexpr int by = u(703), bh = u(764) - by;
    lobby_button(c, 0, u(235), by, u(539) - u(235), bh);
    lobby_button(c, 1, u(563), by, u(850) - u(563), bh);
    lobby_button(c, 2, u(870), by, u(1135) - u(870), bh);

    // Who is here
    const int people = static_cast<int>(room_.members.size());
    const std::string count = "(" + num(people) + ")";
    const int cw = text_width(count, 25, true) + 32;
    c.fill(u(1477), u(284) - 21, cw, 42, 21, rgba(112, 40, 214), rgba(84, 24, 170));
    c.text(u(1477) + 16, u(284) - 16, count, 25, white, true);
    constexpr int px = u(1205), pw = u(1613) - px;
    const bool tight = people > 4;
    const int step = tight ? 66 : 113, tall = tight ? 60 : 104, face = tight ? 46 : 80;
    int y = u(331), row = 0;
    const int rows = tight ? 7 : 4;
    for (const Member &m : room_.members)
    {
        if (tight && row == rows - 1 && people > rows)
        {
            c.text(px + 24, y + 14, "and " + num(people - row) + " more", 26, soft_color);
            ++row;
            break;
        }
        c.fill(px, y, pw, tall, tight ? 18 : 24, rgba(30, 32, 70, 150), rgba(20, 18, 48, 150));
        c.outline(px, y, pw, tall, tight ? 18 : 24, 2, rgba(140, 130, 220, 90));
        draw_face(c, px + 18, y + (tall - face) / 2, face, m.name, m.pic);
        int nx = px + face + 36;
        const int ny = tight ? y + 13 : y + 18;
        if (m.host)
        {
            icon(c, icon_crown, nx + 16, ny + 17, rgba(255, 190, 40));
            nx += 42;
        }
        c.text(nx, ny, m.name + (m.id == room_.you ? " (You)" : ""), 27, text_color, true,
               px + pw - 50 - nx);
        if (!tight)
            c.text(px + face + 36, y + 56, m.host ? "Host" : m.kind == "ps5" ? "PS5" : "Phone or PC", 23,
                   soft_color);
        c.round(px + pw - 36, y + tall / 2 - 9, 18, 18, 9, rgba(52, 224, 90));
        y += step;
        ++row;
    }
    const float beat = 0.45F + 0.25F * std::sin(static_cast<float>(mono_ms() % 6283) / 500);
    for (; row < 4 && !tight; ++row, y += step)
    {
        const int d = 68, cx = px + 24 + d / 2, cy = y + tall / 2;
        c.outline(cx - d / 2, cy - d / 2, d, d, d / 2, 2, rgba(150, 146, 200, 150));
        c.line(static_cast<float>(cx - 13), static_cast<float>(cy), static_cast<float>(cx + 13),
               static_cast<float>(cy), 3, rgba(220, 220, 245));
        c.line(static_cast<float>(cx), static_cast<float>(cy - 13), static_cast<float>(cx),
               static_cast<float>(cy + 13), 3, rgba(220, 220, 245));
        c.text(cx + d / 2 + 22, cy - 16, "Waiting for friends…", 25,
               faded(white, calm_ ? 0.6F : beat));
        moving_ = moving_ || !calm_;
        if (row < 3)
            for (int dash = px + 10; dash < px + pw - 14; dash += 14)
                c.rect(dash, y + step - 5, 7, 1, rgba(160, 150, 220, 90));
    }
    int at = cue(c, u(99), u(878), Glyph::cross,
                 lobby_pick_ == 0   ? (can_control() ? "Find a Video" : "Suggest a Video")
                 : lobby_pick_ == 2 ? "Share Code"
                 : hosting_         ? "Invite Friends"
                                    : "Chat");
    at = cue(c, at, u(878), Glyph::square, "Chat");
    at = cue(c, at, u(878), "OPTIONS", "Room Settings");
    cue(c, at, u(878), Glyph::circle, hosting_ ? "Close Room" : "Leave Room");
}

// The codes as large as they go, for friends across the room.
void App::draw_share(Canvas &c)
{
    draw_backdrop(c, {});
    constexpr int cell = 22, size = (qr_size + 8) * cell, x = 110, y = 120;
    (void)qr_code(c, x, y, cell, web_link(address_.ip));
    c.neon(x - 14, y - 14, size + 28, size + 28, 40, 5, 40, neon_blue, neon_pink, 0.6F);
    constexpr int tx = x + size + 80, tw = screen_w - tx - 70;
    c.text(tx, 150, "Join the watch party", 54, white, true, tw);
    c.text(tx, 268, "On a PS5, type this room code", 28, soft_color);
    c.text(tx, 306, home_code(), 74, white, true, tw);
    c.text(tx, 442, "On a phone or PC, scan the code or open", 28, soft_color);
    c.text(tx, 484, web_link(address_.ip), 38, white, true, tw);
    if (const std::string outside = outside_code(); !outside.empty())
    {
        c.rect(tx, 584, tw, 1, rgba(160, 150, 255, 80));
        c.text(tx, 618, "Friends who are not in your home: PS5 code", 28, soft_color);
        c.text(tx, 656, outside, 60, white, true, tw);
        c.text(tx, 756, "or in a browser", 28, soft_color);
        c.text(tx, 794, web_link(portmap_.public_ip()), 32, white, true, tw);
    }
    cue(c, x, 1010, Glyph::circle, "Back");
}

void App::draw_room(Canvas &c)
{
    if (room_.phase == Phase::empty)
        return draw_lobby(c);
    c.origin(0, 0);
    c.alpha(1);
    int serial = serial_;
    const std::uint32_t *frame = player_.frame(serial);
    serial_ = serial;
    if (frame != nullptr)
        c.picture(frame);
    else
        draw_backdrop(c, room_.video.id);
    c.origin(0, 0);
    c.alpha(1);

    const std::int64_t now = mono_ms();
    const std::int64_t pos = seek_target_ >= 0 ? seek_target_ : room_.position(client_.room_now());
    std::string status;
    int waiting = 0;
    for (const Member &m : room_.members)
        waiting += m.ready ? 0 : 1;
    if (stream_bad_)
        status = "This video cannot be played here";
    else if (last_status_ == RoomClient::Status::reconnecting)
        status = "Lost the host. Trying again…";
    else if (player_.state() != Player::State::ready)
        status = "Loading the video…";
    else if (room_.phase == Phase::loading)
        status = waiting == 1 ? "Waiting for 1 friend…" : "Waiting for " + num(waiting) + " friends…";
    else if (player_.buffering())
        status = "Buffering…";
    if (!status.empty())
    {
        const int tw = text_width(status, 32, true);
        const int w = tw + (stream_bad_ ? 88 : 150), x = (screen_w - w) / 2;
        c.frost(x, 488, w, 92, 46, glass_tint);
        c.outline(x, 488, w, 92, 46, 1, rgba(255, 255, 255, 46));
        if (!stream_bad_)
        {
            spinner(c, x + 56, 534, 20);
            moving_ = true;
        }
        c.text(x + (stream_bad_ ? 44 : 100), 513, status, 32, text_color, true);
        if (stream_bad_)
            c.paragraph(460, 608, 1000, stream_why_, 28, soft_color, 3);
    }
    // A large mark while everyone waits for someone to press play.
    const bool still = status.empty() && (room_.phase == Phase::paused || room_.phase == Phase::ended);
    (void)ease(pause_mark_, still ? 1 : 0, 14);
    if (pause_mark_ > 0.01F)
    {
        const int s = 150 + whole((1 - pause_mark_) * 40);
        c.alpha(pause_mark_);
        c.frost((screen_w - s) / 2, (screen_h - s) / 2, s, s, s / 2, rgba(14, 18, 30, 110));
        c.outline((screen_w - s) / 2, (screen_h - s) / 2, s, s, s / 2, 2, rgba(255, 255, 255, 80));
        if (room_.phase == Phase::paused)
            pause_icon(c, screen_w / 2.0F, screen_h / 2.0F, 36, white);
        else
            play_icon(c, screen_w / 2.0F, screen_h / 2.0F, 38, white);
        c.alpha(1);
    }
    (void)ease(volume_mark_, now < volume_shown_until_ ? 1 : 0, 16);
    if (volume_mark_ > 0.01F)
    {
        const int x = screen_w - margin - 340 + whole((1 - volume_mark_) * 40);
        c.alpha(volume_mark_);
        c.frost(x, 60, 340, 72, 36, glass_tint);
        c.text(x + 30, 78, "Volume", 26, text_color, true);
        c.round(x + 146, 92, 160, 8, 4, rgba(255, 255, 255, 70));
        c.round(x + 146, 92, settings_.volume * 160 / 100, 8, 4, white);
        c.alpha(1);
    }
    overlay_shown_ = screen_ == Screen::room &&
                     (now - input_at_ < 4500 || room_.phase != Phase::playing || stream_bad_);
    (void)ease(overlay_, overlay_shown_ ? 1 : 0, overlay_shown_ ? 14.0F : 8.0F);
    if (overlay_ < 0.01F)
        return;
    c.alpha(overlay_);
    c.shade(0, 560, screen_w, 520, 238);
    c.origin(0, whole((1 - overlay_) * 46));
    c.text(margin, 780, room_.video.title.empty() ? "Video" : room_.video.title, 50,
           text_color, true, 1330);
    if (!room_.video.by.empty())
        c.text(margin, 848, room_.video.by, 28, soft_color, false, 1000);
    // Who is here, as overlapping faces.
    int ax = screen_w - margin - 60;
    int more = static_cast<int>(room_.members.size()) - 6;
    if (more > 0)
    {
        const std::string rest = "+" + num(more);
        ax += 60 - text_width(rest, 28, true);
        c.text(ax, 834, rest, 28, text_color, true);
        ax -= 72;
    }
    const int faces = more > 0 ? 6 : static_cast<int>(room_.members.size());
    for (int i = faces - 1; i >= 0; --i, ax -= 46)
    {
        c.round(ax - 4, 818, 68, 68, 34, rgba(10, 12, 20));
        const Member &m = room_.members[static_cast<std::size_t>(i)];
        draw_face(c, ax, 822, 60, m.name, m.pic);
    }
    constexpr int bar = screen_w - 2 * margin;
    c.round(margin, 914, bar, 8, 4, rgba(255, 255, 255, 62));
    if (room_.duration > 0)
    {
        const std::int64_t p = pos > room_.duration ? room_.duration : pos;
        const int w = static_cast<int>(bar * p / room_.duration);
        c.glow(margin, 914, w < 8 ? 8 : w, 8, 4, 14, faded(warm, 0.55F));
        c.round(margin, 914, w < 8 ? 8 : w, 8, 4, warm);
        c.glow(margin + w - 13, 905, 26, 26, 13, 14, shadow);
        c.round(margin + w - 13, 905, 26, 26, 13, white);
    }
    c.text(margin, 940, clock_text(pos), 26, text_color, true);
    const std::string total = clock_text(room_.duration);
    c.text(screen_w - margin - text_width(total, 26), 940, total, 26, soft_color);
    int x = hint(c, margin, 996, Glyph::cross,
                 room_.phase == Phase::playing ? "Pause"
                 : room_.phase == Phase::ended ? "Watch again"
                                               : "Play");
    x = hint(c, x, 996, "LEFT / RIGHT", "10 s");
    if (!room_.queue.empty())
        x = hint(c, x, 996, "R1", "Next");
    x = hint(c, x, 996, Glyph::triangle, "Find");
    x = hint(c, x, 996, Glyph::square, "Chat");
    hint(c, x, 996, "OPTIONS", "Room");
    c.origin(0, 0);
    c.alpha(1);
}

void App::draw_search(Canvas &c)
{
    Tab &t = tabs_[tab_];
    const int count = static_cast<int>(t.rows.size());
    if (t.pick >= count)
        t.pick = count > 0 ? count - 1 : 0;
    const std::string lit = t.in_rows && t.pick < count
                                ? t.rows[static_cast<std::size_t>(t.pick)].v.id
                            : room_.phase != Phase::empty ? room_.video.id
                                                          : std::string{};
    draw_backdrop(c, lit);
    c.text(margin, 66, "Find a video", 58, text_color, true);

    constexpr int rx = 960, rw = screen_w - margin - rx, step = 172, top = 172, shown = 5;
    // YouTube | Link | Network, with a highlight that slides between them.
    static constexpr const char *names[tab_count] = {"YouTube", "Link", "Network folder"};
    c.label(rx, 84, 42, "L1");
    const int tx = rx + c.label_width(42, "L1") + 16;
    int left[tab_count + 1] = {tx + 6};
    for (int i = 0; i < tab_count; ++i)
        left[i + 1] = left[i] + text_width(names[i], 26, true) + 56;
    c.round(tx, 74, left[tab_count] - tx + 6, 62, 31, rgba(0, 0, 0, 80));
    const Box chosen = glide(tab_glide_, left[tab_], 80, left[tab_ + 1] - left[tab_], 50);
    button(c, chosen.x, chosen.y, chosen.w, chosen.h, 25);
    for (int i = 0; i < tab_count; ++i)
        c.text(left[i] + 28, 89, names[i], 26, i == tab_ ? ink : text_color, true);
    c.label(left[tab_count] + 22, 84, 42, "R1");

    int x = 0;
    if (tab_ == folder_tab)
    {
        glass(c, margin, 172, 792, 520, 40);
        home_icon(c, 0, margin + 104, 290, 44);
        const bool inside = place_ >= 0 && place_ < static_cast<int>(places_.size());
        const std::string server = inside ? places_[static_cast<std::size_t>(place_)].server : "";
        c.text(margin + 200, 236, inside ? server : "Network folders", 44, text_color, true, 550);
        if (inside)
            c.paragraph(margin + 200, 300, 550, folder_.empty() ? "Shared folders" : folder_, 28,
                        soft_color, 3);
        else
            c.paragraph(margin + 200, 300, 550,
                        "Watch your own films from a PC, Mac or disk station at home.", 28, soft_color,
                        3);
        c.paragraph(margin + 48, 460, 700,
                    "This PS5 passes the film on to everyone in the room. PS5s play most files. Phones "
                    "and browsers are pickier: MP4 works best there.",
                    26, soft_color, 5);
    }
    else
    {
        field(c, margin, 172, 792, t.typed,
              tab_ == link_tab ? "https://…  a video file or YouTube link" : "Search YouTube");
        draw_keyboard(c, margin, 292, false);
        x = hint(c, margin, 716, "L2", "ABC");
        hint(c, x, 716, "R2", "#+=");
        if (tab_ == link_tab)
        {
            glass(c, margin, 790, 792, 150, 30);
            c.text(margin + 32, 812, "Easier: paste it from a phone", 28, text_color, true);
            c.paragraph(margin + 32, 852, 730,
                        "Open this room on your phone, choose Find and paste the link there.", 25,
                        soft_color, 2);
        }
    }
    const Row::Kind kind = t.pick < count ? t.rows[static_cast<std::size_t>(t.pick)].kind : Row::Kind::add;
    if (t.in_rows)
    {
        const bool plays = kind == Row::Kind::video || kind == Row::Kind::file;
        x = hint(c, margin, 984, Glyph::cross, plays ? "Play for everyone" : "Open");
        if (plays)
            x = hint(c, x, 984, Glyph::square, "Queue");
        else if (kind == Row::Kind::place)
            x = hint(c, x, 984, Glyph::square, "Forget it");
        if (tab_ != folder_tab)
            x = hint(c, x, 984, "LEFT", "Keys");
    }
    else
    {
        x = hint(c, margin, 984, Glyph::square, "Delete");
        x = hint(c, x, 984, Glyph::triangle, "Space");
        x = hint(c, x, 984, "OPTIONS", tab_ == link_tab ? "Open" : "Search");
    }
    hint(c, x, 984, Glyph::circle, "Back");

    if (t.busy)
    {
        // Empty rows with light passing over them, where the results will be.
        moving_ = true;
        const int at = static_cast<int>(mono_ms() % 1300);
        for (int i = 0; i < shown; ++i)
        {
            const float wave = std::sin(static_cast<float>(at - i * 130) / 1300 * 6.2832F);
            const auto a = static_cast<unsigned>(22 + 12 * wave);
            const int y = top + i * step;
            c.round(rx, y, rw, step - 18, 26, rgba(255, 255, 255, a));
            c.round(rx + 14, y + 14, 224, 126, 16, rgba(255, 255, 255, a));
            c.round(rx + 266, y + 28, 430, 24, 12, rgba(255, 255, 255, a));
            c.round(rx + 266, y + 72, 270, 20, 10, rgba(255, 255, 255, a));
        }
        return;
    }
    if (!t.problem.empty())
    {
        // Below the "Back" row of a folder, if there is one.
        const int y = top + (count > 0 ? step : 0);
        c.fill(rx, y, rw, 150, 26, rgba(120, 24, 30, 150), rgba(80, 14, 24, 150));
        c.paragraph(rx + 32, y + 28, rw - 64, t.problem, 28, bad_color, 3);
    }
    if (count == 0)
        return;
    int first = t.pick - shown / 2;
    first = first > count - shown ? count - shown : first;
    first = first < 0 ? 0 : first;
    const float goal = static_cast<float>(first * step);
    if (t.fresh || std::fabs(goal - t.scroll) < 0.6F)
        t.scroll = goal;
    else
        (void)ease(t.scroll, goal, 14);
    if (t.fresh)
        row_glide_.placed = false;
    t.fresh = false;
    const int offset = whole(t.scroll);
    if (t.in_rows)
    {
        const Box b = glide(row_glide_, rx - 10, t.pick * step - 8, rw + 20, step - 2);
        const int y = top + b.y - offset;
        c.glow(b.x, y, b.w, b.h, 34, 34, shadow, 12);
        c.fill(b.x, y, b.w, b.h, 34, rgba(255, 255, 255, 62), rgba(255, 255, 255, 34));
        c.outline(b.x, y, b.w, b.h, 34, 4, white);
    }
    else
        row_glide_.placed = false;
    for (int i = offset / step > 1 ? offset / step - 1 : 0; i < count; ++i)
    {
        const int y = top + i * step - offset;
        if (y >= screen_h)
            break;
        // Rows fade towards the edges of the list.
        const float over = y < top ? static_cast<float>(top - y) / step
                           : y > top + (shown - 1) * step
                               ? static_cast<float>(y - top - (shown - 1) * step) / step
                               : 0;
        const float seen = 1 - over * 1.6F;
        if (seen <= 0)
            continue;
        c.alpha(enter_ * seen);
        const Row &row = t.rows[static_cast<std::size_t>(i)];
        const yt::Result &r = row.v;
        const bool on = t.in_rows && i == t.pick;
        if (!on)
            c.fill(rx, y, rw, step - 18, 26, rgba(255, 255, 255, 24), rgba(255, 255, 255, 12));
        const bool tube = row.kind == Row::Kind::video && r.size == 0;
        const std::uint32_t *picture = tube ? thumbnails_.get(r.id) : nullptr;
        if (picture != nullptr)
            c.photo(rx + 14, y + 14, 224, 126, 16, picture, Thumbnails::width, Thumbnails::height);
        else if (tube)
            c.round(rx + 14, y + 14, 224, 126, 16, rgba(255, 255, 255, 22));
        else
            row_picture(c, rx + 14, y + 14, static_cast<int>(row.kind));
        if (tube)
        {
            const std::string length = r.live ? "LIVE" : r.length.empty() ? "Video" : r.length;
            const int lw = text_width(length, 20, true) + 20;
            c.round(rx + 230 - lw, y + 104, lw, 30, 10, r.live ? warm : rgba(0, 0, 0, 200));
            c.text(rx + 240 - lw, y + 108, length, 20, white, true);
        }
        c.paragraph(rx + 262, y + 18, rw - 290, r.title, 27, text_color, 2, true);
        c.text(rx + 262, y + 104, r.channel, 23, soft_color, false, rw - 290);
    }
    c.alpha(enter_);
}

void App::draw_over(Canvas &c)
{
    if (over_loaded_)
        c.picture(over_);
    else
    {
        draw_backdrop(c, {});
        const std::string title = "Watch party is over!";
        c.text((screen_w - text_width(title, 84, true)) / 2, 440, title, 84, text_color, true);
    }
    const int tw = text_width(over_why_, 28), hint_w = 54 + text_width("Home", 24);
    const int w = tw + hint_w + 128, x = (screen_w - w) / 2, y = 968;
    c.fill(x, y, w, 76, 38, rgba(8, 11, 20, 215), rgba(8, 11, 20, 215));
    c.outline(x, y, w, 76, 38, 1, rgba(255, 255, 255, 60));
    c.text(x + 40, y + 20, over_why_, 28, text_color);
    hint(c, x + 88 + tw, y + 17, Glyph::cross, "Home");
}

// ---- the panels that slide in from the right --------------------------------

void App::draw_side(Canvas &c)
{
    const bool open = screen_ == Screen::chat || screen_ == Screen::panel;
    if (open && last_side_ != screen_)
    {
        last_side_ = screen_;
        side_glide_.placed = false;
    }
    (void)ease(side_, open ? 1 : 0, 16);
    if (side_ < 0.01F)
        return;
    c.origin(whole((1 - side_) * side_w), 0);
    c.alpha(1);
    constexpr int x = screen_w - side_w;
    c.glow(x, -60, side_w + 90, screen_h + 120, 0, 50, rgba(0, 0, 0, 110));
    c.frost(x, 0, side_w, screen_h, 0, glass_tint);
    c.rect(x, 0, 1, screen_h, rgba(255, 255, 255, 40));
    if (last_side_ == Screen::chat)
        draw_chat(c);
    else
        draw_panel(c);
    c.origin(0, 0);
}

void App::draw_chat(Canvas &c)
{
    constexpr int x = screen_w - side_w, w = side_w;
    c.text(x + 40, 52, "Chat", 46, text_color, true);
    // Newest at the bottom, just above the choices.
    constexpr int bottom = 496, size = 26, step = 35;
    int y = bottom;
    const std::string me = [&] {
        for (const Member &m : room_.members)
            if (m.id == room_.you)
                return m.name;
        return std::string{};
    }();
    for (std::size_t i = room_.chat.size(); i-- > 0;)
    {
        const Chat &m = room_.chat[i];
        const int width = text_width(m.text, size);
        if (m.from.empty())
        {
            y -= 38;
            if (y < 126)
                break;
            const int lw = width > w - 80 ? w - 80 : width;
            c.text(x + (w - lw) / 2, y, m.text, 22, faint_color, false, w - 80);
            continue;
        }
        const bool mine = m.from == me;
        constexpr int most = 430;
        int lines = width <= most ? 1 : 2 + width / most;
        lines = lines > 4 ? 4 : lines;
        // Wrapping leaves gaps, so measure with the real thing, off the screen.
        if (lines > 1)
        {
            c.alpha(0);
            lines = c.paragraph(x, 0, most, m.text, size, 0, 4) / step;
            c.alpha(1);
        }
        const int bw = (lines == 1 ? width : most) + 44, bh = lines * step + 22;
        const int name_h = mine ? 0 : 28;
        y -= bh + name_h + 12;
        if (y < 126)
            break;
        if (mine)
            c.fill(x + w - 40 - bw, y, bw, bh, 26, warm, warm_end);
        else
        {
            draw_face(c, x + 36, y + name_h + bh - 48, 48, m.from, m.pic);
            c.text(x + 104, y, m.from, 20, soft_color, true, 400);
            c.fill(x + 98, y + name_h, bw, bh, 26, rgba(255, 255, 255, 46), rgba(255, 255, 255, 34));
        }
        c.paragraph(mine ? x + w - 18 - bw : x + 120, y + name_h + 9, most, m.text, size, text_color,
                    lines);
    }
    if (room_.chat.empty())
        c.text(x + 40, 140, "No messages yet.", 26, soft_color);
    c.rect(x + 40, 508, w - 80, 1, rgba(255, 255, 255, 34));
    if (chat_typing_)
    {
        field(c, x + 40, 522, w - 80, typed_, "Type a message");
        draw_keyboard(c, x + 43, 622, false, true);
        int at = hint(c, x + 40, 944, Glyph::cross, "Type");
        at = hint(c, at, 944, Glyph::square, "Delete");
        hint(c, at, 944, Glyph::triangle, "Space");
        at = hint(c, x + 40, 1004, Glyph::circle, "Back");
        at = hint(c, at, 1004, "L2", "ABC");
        hint(c, at, 1004, "R2", "#+=");
        side_glide_.placed = false;
        return;
    }
    const Box b = glide(side_glide_, x + 32, 524 + chat_pick_ * 57, w - 64, 52);
    button(c, b.x, b.y, b.w, b.h, 26);
    for (int i = 0; i <= quick_count; ++i)
        c.text(x + 60, 534 + i * 57, i == 0 ? "Type a message…" : quick_chat[i - 1], 26,
               i == chat_pick_ ? ink : text_color, i == 0 || i == chat_pick_);
    const int at = hint(c, x + 40, 1006, Glyph::cross, "Send");
    hint(c, at, 1006, Glyph::circle, "Close");
}

void App::draw_panel(Canvas &c)
{
    constexpr int x = screen_w - side_w, w = side_w;
    c.text(x + 40, 48, in_room_ ? "Room" : "App Settings", 46, text_color, true);
    if (in_room_)
    {
        c.text(x + 40, 122, hosting_ ? "Code at home" : "Room code", 22, soft_color);
        c.text(x + 40, 150, home_code(), 38, text_color, true);
    }
    int y = in_room_ ? 210 : 70;
    if (hosting_)
    {
        c.text(x + 40, y, "Phone or PC: " + web_link(address_.ip), 22, soft_color, false, w - 80);
        y += 36;
        if (const std::string outside = outside_code(); !outside.empty())
        {
            const int used = c.text(x + 40, y + 2, "Friends elsewhere: ", 22, soft_color);
            c.text(x + 44 + used, y - 2, outside, 27, text_color, true);
            y += 40;
        }
    }
    int ax = x + 40;
    for (const Member &m : room_.members)
    {
        const std::string name = m.name + (m.host ? " (host)" : "");
        const int cw = text_width(name, 22) + 66;
        if (ax + cw > x + w - 36)
            break;
        c.round(ax, y + 8, cw, 44, 22, rgba(255, 255, 255, 30));
        draw_face(c, ax + 4, y + 12, 36, m.name, m.pic);
        c.text(ax + 50, y + 16, name, 22, text_color);
        ax += cw + 10;
    }
    y += 78;

    const std::vector<Item> items = panel_items();
    const int count = static_cast<int>(items.size());
    if (panel_pick_ >= count)
        panel_pick_ = count - 1;
    constexpr int step = 68;
    const int shown = (976 - y) / step;
    int first = panel_pick_ - shown / 2;
    first = first > count - shown ? count - shown : first;
    first = first < 0 ? 0 : first;
    for (int i = first; i < count && i < first + shown; ++i)
        c.fill(x + 32, y + (i - first) * step, w - 64, 60, 30, rgba(255, 255, 255, 26),
               rgba(255, 255, 255, 16));
    const Box b = glide(side_glide_, x + 28, y + (panel_pick_ - first) * step - 3, w - 56, 66);
    button(c, b.x, b.y, b.w, b.h, 33);
    for (int i = first; i < count && i < first + shown; ++i, y += step)
    {
        const Item &item = items[static_cast<std::size_t>(i)];
        const bool on = i == panel_pick_;
        std::string left, right;
        int toggle = -1; // 0 or 1: draw a switch
        switch (item.kind)
        {
        case Item::Kind::outside:
            left = "Friends outside my home";
            if (portmap_.state() == PortMap::State::opening)
                right = "Working…";
            else if (portmap_.state() == PortMap::State::failed)
                right = "Failed, retry";
            else
                toggle = portmap_.state() == PortMap::State::open ? 1 : 0;
            break;
        case Item::Kind::host_only:
            left = "Only I can control the video";
            toggle = room_.host_only ? 1 : 0;
            break;
        case Item::Kind::quality:
            left = "Best picture on this PS5";
            right = num(settings_.quality) + "p";
            break;
        case Item::Kind::message_size:
            left = "Chat message size";
            right = size_name(settings_.message_size);
            break;
        case Item::Kind::next:
            left = "Play the next video now";
            break;
        case Item::Kind::queued:
            for (const QueueItem &q : room_.queue)
                if (q.id == item.id)
                {
                    left = q.video.title.empty() ? "YouTube video" : q.video.title;
                    right = q.added_by;
                }
            break;
        case Item::Kind::leave:
            left = leave_armed_ ? "Press again to close it for everyone"
                   : hosting_   ? "Close the room"
                                : "Leave the room";
            break;
        }
        int used = 0;
        if (toggle >= 0)
        {
            float &k = switch_[item.kind == Item::Kind::outside ? 0 : 1];
            (void)ease(k, static_cast<float>(toggle), 16);
            const int sx = x + w - 60 - 72;
            c.round(sx, y + 12, 72, 36, 18, rgba(255, 255, 255, 52));
            c.round(sx, y + 12, 72, 36, 18, faded(good_color, k));
            c.round(sx + 4 + whole(36 * k), y + 16, 28, 28, 14, white);
            used = 92;
        }
        else if (!right.empty())
        {
            const int rw = text_width(right, 24);
            c.text(x + w - 60 - rw, y + 15, right, 24, on ? soft_ink : soft_color);
            used = rw + 20;
        }
        const Rgba ink_now = item.kind == Item::Kind::leave && !on ? bad_color
                             : on                                  ? ink
                                                                   : text_color;
        c.text(x + 60, y + 14, left, 26, ink_now, on, w - 120 - used);
    }
    int at = hint(c, x + 40, 1006, Glyph::cross, "Choose");
    if (panel_pick_ < count && items[static_cast<std::size_t>(panel_pick_)].kind == Item::Kind::queued)
        at = hint(c, at, 1006, Glyph::square, "Remove");
    hint(c, at, 1006, Glyph::circle, "Close");
}

void App::draw_toasts(Canvas &c)
{
    const std::int64_t now = mono_ms();
    const bool side = screen_ == Screen::chat || screen_ == Screen::panel;
    int y = 48;
    c.origin(0, 0);
    for (Toast &t : toasts_)
    {
        // The chosen size is for what people write; the rest stays as it is.
        static constexpr int percent[3] = {78, 100, 160};
        const int scale = t.chat ? percent[settings_.message_size] : 100;
        const auto z = [scale](int v) { return v * scale / 100; }; // everything grows together
        const int size = z(26), row = size * 135 / 100, round = z(30);
        const int icon = z(46), face = z(60);
        (void)ease(t.shown, now < t.until - 260 ? 1 : 0, 14);
        // Beside the open panel there is less room.
        const int room = (side ? screen_w - side_w - margin : screen_w - 2 * margin) - z(118) - 24;
        const int limit = z(640) < room ? z(640) : room, full = text_width(t.text, size);
        int lines = 1;
        if (full > limit)
        {
            c.alpha(0);
            lines = c.paragraph(0, 0, limit, t.text, size, 0, 4) / row;
        }
        const int w = (full > limit ? limit : full) + z(118), h = lines * row + z(42);
        const int hide = whole((1 - t.shown) * 90);
        const int x = side ? margin - hide : screen_w - 56 - w + hide;
        c.alpha(t.shown);
        c.glow(x, y, w, h, round, 34, shadow, 10);
        c.frost(x, y, w, h, round, rgba(24, 29, 44, 190));
        c.outline(x, y, w, h, round, 1, rgba(255, 255, 255, 44));
        const int cx = x + z(49), cy = y + h / 2;
        if (t.bad)
        {
            const int mark = z(30);
            c.round(cx - icon / 2, cy - icon / 2, icon, icon, icon / 2, rgba(230, 72, 72));
            c.text(cx - text_width("!", mark, true) / 2, cy - z(19), "!", mark, white, true);
        }
        else if (!t.who.empty())
            draw_face(c, cx - face / 2, cy - face / 2, face, t.who, t.pic);
        else
        {
            c.fill(cx - icon / 2, cy - icon / 2, icon, icon, icon / 2, warm, warm_end);
            play_icon(c, static_cast<float>(cx), static_cast<float>(cy),
                      static_cast<float>(z(11)), white);
        }
        c.paragraph(x + z(90), y + z(20), limit, t.text, size, text_color, lines);
        y += whole(static_cast<float>(h + 14) * t.shown);
        if (t.until - now < 300)
            moving_ = true;
    }
    c.alpha(1);
}

bool App::draw(Canvas &c)
{
    if (intro_)
    {
        int serial = drawn_serial_;
        const std::uint32_t *film = player_.frame(serial);
        if (serial == drawn_serial_ && !dirty_)
            return false;
        c.origin(0, 0);
        c.alpha(1);
        if (film != nullptr)
            c.picture(film);
        else
            c.clear(rgba(0, 0, 0));
        drawn_serial_ = serial;
        dirty_ = false;
        return true;
    }
    const std::int64_t now = mono_ms(), began = mono_us();
    const bool shows_video = in_room_ && room_.phase != Phase::empty &&
                             (screen_ == Screen::room || screen_ == Screen::chat ||
                              screen_ == Screen::panel);
    bool wanted = dirty_ || leaving_ || moving_ || settle_;
    if (shows_video)
    {
        int serial = serial_;
        (void)player_.frame(serial);
        const bool overlay = screen_ == Screen::room &&
                             (now - input_at_ < 4500 || room_.phase != Phase::playing ||
                              stream_bad_);
        // The clock, "buffering" and the volume note change without an event.
        wanted = wanted || serial != drawn_serial_ || overlay != overlay_shown_ ||
                 now - drawn_at_ > 250;
    }
    if (screen_ == Screen::search && thumbnails_.version() != thumb_version_)
        wanted = true;
    if (!toasts_.empty() || now - drawn_at_ > 500)
        wanted = true;
    if (!wanted)
        return false;
    // After a pause in drawing, movement starts as if the last picture was just now.
    const std::int64_t since = now - drawn_at_;
    step_ = since > 60 ? 0.016F : static_cast<float>(since < 1 ? 1 : since) / 1000;
    dirty_ = moving_ = false;
    drawn_at_ = now;
    thumb_version_ = thumbnails_.version();
    if (screen_ != drawn_screen_)
    {
        const auto page = [this](Screen s) {
            return s == Screen::chat || s == Screen::panel ? (in_room_ ? Screen::room : Screen::home) : s;
        };
        if (page(screen_) != page(drawn_screen_))
        {
            enter_ = 0;
            pic_glide_.placed = key_glide_.placed = row_glide_.placed = false;
        }
        drawn_screen_ = screen_;
    }
    if (leaving_)
    {
        enter_ = 1;
        draw_backdrop(c, {});
        spinner(c, screen_w / 2, 470, 44);
        const std::string text = hosting_ ? "Closing the room…" : "Leaving the room…";
        c.text((screen_w - text_width(text, 46, true)) / 2, 560, text, 46, text_color, true);
        leave_drawn_ = true;
        c.origin(0, 0);
        c.alpha(1);
        return true;
    }
    switch (screen_)
    {
    case Screen::home:
        draw_home(c);
        draw_side(c);
        break;
    case Screen::profile:
        draw_profile(c);
        break;
    case Screen::keyboard:
        draw_entry(c);
        break;
    case Screen::search:
        draw_search(c);
        break;
    case Screen::room:
    case Screen::chat:
    case Screen::panel:
        if (in_room_)
            draw_room(c);
        else
            draw_home(c);
        draw_side(c);
        break;
    case Screen::over:
        draw_over(c);
        break;
    }
    drawn_serial_ = serial_;
    draw_toasts(c);
    c.origin(0, 0);
    c.alpha(1);
    settle_ = false;
    // Too slow for 60 pictures a second with the screen copy on top? Then no idle movement.
    draw_us_ += (static_cast<float>(mono_us() - began) - draw_us_) * 0.05F;
    if (draw_us_ > 10500)
        calm_ = true;
    return true;
}
} // namespace wt
