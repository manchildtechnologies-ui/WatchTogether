/*
 * Watch Together - copies a plain picture into the console's tiled screen memory.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The tile formula is the one from ps5-native-app-boilerplate's renderer
 * ((C) 2026 BlackBearReloaded, GPL-3.0-or-later). Its x and y parts only meet
 * in an exclusive-or, and four neighbouring pixels stay neighbours, so two
 * small tables and 16-byte copies replace working it out for every pixel.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <emmintrin.h>

namespace wt
{
constexpr unsigned tile_offset(unsigned x, unsigned y) noexcept // in bytes, inside a 64 KiB block
{
    return ((y << 4) & 0x70U) ^ ((y << 5) & 0xf00U) ^ ((y << 9) & 0x1000U) ^
           ((y << 8) & 0x4000U) ^ ((x << 2) & 0xcU) ^ ((x << 5) & 0x380U) ^
           ((x << 4) & 0x400U) ^ ((x << 6) & 0x800U) ^ ((x << 9) & 0xa000U);
}

// The reference: slow, one pixel at a time. The test compares against it.
constexpr std::size_t tiled_place(unsigned x, unsigned y) noexcept
{
    const std::size_t block = (y >> 7) * ((1920 + 127) >> 7) + (x >> 7);
    return (block << 16) + tile_offset(x, y);
}

class Tiler
{
  public:
    Tiler() noexcept
    {
        for (unsigned x = 0; x < 1920; x += 4)
            across_[x / 4] = static_cast<std::uint32_t>((x >> 7) << 16 | tile_offset(x & 127, 0));
        for (unsigned y = 0; y < 128; ++y)
            down_[y] = tile_offset(0, y);
    }
    // Rows first..last-1. The screen is write-combined, so it is only written.
    void copy(const std::uint32_t *source, std::uint8_t *screen, unsigned first,
              unsigned last) const noexcept
    {
        for (unsigned y = first; y < last; ++y)
        {
            std::uint8_t *row = screen + (static_cast<std::size_t>((y >> 7) * 15) << 16);
            const std::uint32_t *from = source + static_cast<std::size_t>(y) * 1920;
            const std::uint32_t down = down_[y & 127];
            for (unsigned i = 0; i < 480; ++i)
                _mm_store_si128(
                    reinterpret_cast<__m128i *>(row + (across_[i] ^ down)),
                    _mm_loadu_si128(reinterpret_cast<const __m128i *>(from + i * 4)));
        }
    }

  private:
    std::uint32_t across_[480];
    std::uint32_t down_[128];
};
} // namespace wt
