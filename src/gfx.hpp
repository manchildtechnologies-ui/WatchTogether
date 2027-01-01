/*
 * Watch Together - drawing into an ordinary 1920x1080 RGBA picture in memory.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <cstdint>
#include <string_view>

namespace wt
{
using Rgba = std::uint32_t; // red in the lowest byte, as the display wants it
constexpr Rgba rgba(unsigned r, unsigned g, unsigned b, unsigned a = 255) noexcept
{
    return a << 24 | b << 16 | g << 8 | r;
}

constexpr int screen_w = 1920;
constexpr int screen_h = 1080;

enum class Glyph
{
    cross,
    circle,
    square,
    triangle,
};

// Loads Inter from the app's files. Text is not drawn before this succeeds.
bool load_fonts();
int text_width(std::string_view text, int size, bool bold = false);

class Canvas
{
  public:
    explicit Canvas(std::uint32_t *pixels) noexcept : p_{pixels}
    {
    }
    // Everything drawn after these is moved, or let through, by this much.
    void origin(int dx, int dy) noexcept
    {
        dx_ = dx;
        dy_ = dy;
    }
    void alpha(float a) noexcept
    {
        alpha_ = a <= 0 ? 0U : a >= 1 ? 255U : static_cast<unsigned>(a * 255);
    }
    std::uint32_t *pixels() noexcept
    {
        return p_;
    }
    void clear(Rgba c) noexcept;
    void picture(const std::uint32_t *full_screen) noexcept;
    void rect(int x, int y, int w, int h, Rgba c) noexcept;
    void round(int x, int y, int w, int h, int radius, Rgba c) noexcept;
    // A rounded box that fades from one colour at the top to another at the bottom.
    void fill(int x, int y, int w, int h, int radius, Rgba top, Rgba bottom) noexcept;
    // Soft light (or shadow) around a rounded box, `spread` pixels wide.
    void glow(int x, int y, int w, int h, int radius, int spread, Rgba c,
              int drop = 0) noexcept;
    // Frosted glass: blurs what is already there and tints it.
    void frost(int x, int y, int w, int h, int radius, Rgba tint) noexcept;
    // A picture with rounded corners, smoothly scaled.
    void photo(int x, int y, int w, int h, int radius, const std::uint32_t *source, int sw,
               int sh) noexcept;
    void spark(float x, float y, float radius, Rgba c) noexcept; // a soft point of light
    void triangle(float x0, float y0, float x1, float y1, float x2, float y2, Rgba c) noexcept;
    void outline(int x, int y, int w, int h, int radius, int thick, Rgba c) noexcept;
    // A bright edge with light on both sides, from one colour at the top left to another.
    void neon(int x, int y, int w, int h, int radius, int thick, int spread, Rgba from, Rgba to,
              float light = 0.55F) noexcept;
    // Fills with `c` where a size x size piece of a picture is light.
    void stencil(int x, int y, int size, const std::uint32_t *source, int stride, Rgba c) noexcept;
    void line(float x0, float y0, float x1, float y1, float thick, Rgba c) noexcept;
    void ring(float x, float y, float radius, float thick, Rgba c) noexcept;
    // Darkens downwards from clear at the top to `alpha` at the bottom.
    void shade(int x, int y, int w, int h, int alpha) noexcept;
    // y is the top of the line. Cut with "…" at max_width. Returns the width used.
    int text(int x, int y, std::string_view text, int size, Rgba c, bool bold = false,
             int max_width = screen_w);
    // Wraps at spaces; returns the height used.
    int paragraph(int x, int y, int w, std::string_view text, int size, Rgba c, int max_lines,
                  bool bold = false);
    void glyph(int x, int y, int size, Glyph g) noexcept; // a controller button
    void label(int x, int y, int h, std::string_view text); // a named button, e.g. OPTIONS
    int label_width(int h, std::string_view text);

  private:
    void blend(int x, int y, Rgba c, unsigned coverage) noexcept;
    void span(int x, int y, int n, Rgba c) noexcept;
    std::uint32_t *p_;
    int dx_ = 0, dy_ = 0;
    unsigned alpha_ = 255;
};

// The light behind the pages: a full-screen picture made from a strongly blurred thumbnail (or
// none), without visible steps between dark shades.
void make_backdrop(std::uint32_t *out, const std::uint32_t *photo, int pw, int ph) noexcept;
// out = from + (to - from) * mix / 256
void mix_pictures(std::uint32_t *out, const std::uint32_t *from, const std::uint32_t *to,
                  int mix) noexcept;
} // namespace wt
