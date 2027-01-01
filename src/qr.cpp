/*
 * Watch Together - a QR encoder for exactly one kind of code: version 3, error
 * correction L, byte mode (ISO/IEC 18004). That is one block of 55 data and 15
 * check bytes, so the general machinery is not needed.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "qr.hpp"

#include <cstdint>

namespace wt
{
namespace
{
constexpr int data_bytes = 55;
constexpr int check_bytes = 15;

std::uint8_t multiply(std::uint8_t a, std::uint8_t b) noexcept // in GF(256), polynomial 0x11D
{
    unsigned r = 0;
    for (int i = 7; i >= 0; --i)
    {
        r = r << 1 ^ (r >> 7) * 0x11D;
        r ^= (b >> i & 1U) * a;
    }
    return static_cast<std::uint8_t>(r);
}

bool mask_bit(int mask, int x, int y) noexcept
{
    switch (mask)
    {
    case 0:
        return (x + y) % 2 == 0;
    case 1:
        return y % 2 == 0;
    case 2:
        return x % 3 == 0;
    case 3:
        return (x + y) % 3 == 0;
    case 4:
        return (x / 3 + y / 2) % 2 == 0;
    case 5:
        return x * y % 2 + x * y % 3 == 0;
    case 6:
        return (x * y % 2 + x * y % 3) % 2 == 0;
    default:
        return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

struct Grid
{
    bool dark[qr_size][qr_size]{};
    bool fixed[qr_size][qr_size]{};
    void set(int x, int y, bool on) noexcept
    {
        dark[y][x] = on;
        fixed[y][x] = true;
    }
    void finder(int cx, int cy) noexcept
    {
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx)
            {
                const int x = cx + dx, y = cy + dy;
                const int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
                const int far = ax > ay ? ax : ay;
                if (x >= 0 && y >= 0 && x < qr_size && y < qr_size)
                    set(x, y, far != 2 && far != 4);
            }
    }
    void format(int mask) noexcept
    {
        const int data = 1 << 3 | mask; // 01 = level L
        int rem = data;
        for (int i = 0; i < 10; ++i)
            rem = rem << 1 ^ (rem >> 9) * 0x537;
        const int bits = (data << 10 | rem) ^ 0x5412;
        auto bit = [&](int i) { return (bits >> i & 1) != 0; };
        for (int i = 0; i <= 5; ++i)
            set(8, i, bit(i));
        set(8, 7, bit(6));
        set(8, 8, bit(7));
        set(7, 8, bit(8));
        for (int i = 9; i < 15; ++i)
            set(14 - i, 8, bit(i));
        for (int i = 0; i < 8; ++i)
            set(qr_size - 1 - i, 8, bit(i));
        for (int i = 8; i < 15; ++i)
            set(8, qr_size - 15 + i, bit(i));
        set(8, qr_size - 8, true);
    }
    // How hard the pattern is to scan: long runs, solid blocks, uneven balance.
    int penalty() const noexcept
    {
        int score = 0, total = 0;
        for (int a = 0; a < qr_size; ++a)
            for (int axis = 0; axis < 2; ++axis)
            {
                int run = 0;
                bool last = false;
                for (int b = 0; b < qr_size; ++b)
                {
                    const bool v = axis == 0 ? dark[a][b] : dark[b][a];
                    run = b > 0 && v == last ? run + 1 : 1;
                    last = v;
                    score += run == 5 ? 3 : run > 5 ? 1 : 0;
                    total += axis == 0 && v ? 1 : 0;
                }
            }
        for (int y = 0; y + 1 < qr_size; ++y)
            for (int x = 0; x + 1 < qr_size; ++x)
                if (dark[y][x] == dark[y][x + 1] && dark[y][x] == dark[y + 1][x] &&
                    dark[y][x] == dark[y + 1][x + 1])
                    score += 3;
        // Look-alikes of the corner squares confuse scanners most.
        for (int a = 0; a < qr_size; ++a)
            for (int axis = 0; axis < 2; ++axis)
            {
                unsigned window = 0;
                for (int b = 0; b < qr_size; ++b)
                {
                    window = (window << 1 | (axis == 0 ? dark[a][b] : dark[b][a])) & 0x7FFU;
                    if (b >= 10 && (window == 0x05DU || window == 0x5D0U))
                        score += 40;
                }
            }
        const int percent = total * 100 / (qr_size * qr_size);
        return score + (percent > 50 ? percent - 50 : 50 - percent) / 5 * 10;
    }
};
} // namespace

bool make_qr(std::string_view text, bool (&cells)[qr_size][qr_size]) noexcept
{
    if (text.size() > data_bytes - 2)
        return false;
    std::uint8_t all[data_bytes + check_bytes] = {};
    int bits = 0;
    auto put = [&](unsigned value, int count) {
        for (int i = count - 1; i >= 0; --i, ++bits)
            all[bits / 8] = static_cast<std::uint8_t>(all[bits / 8] |
                                                      (value >> i & 1U) << (7 - bits % 8));
    };
    put(4, 4); // byte mode
    put(static_cast<unsigned>(text.size()), 8);
    for (const char c : text)
        put(static_cast<unsigned char>(c), 8);
    put(0, 4);
    for (int i = bits / 8, pad = 0xEC; i < data_bytes; ++i, pad ^= 0xEC ^ 0x11)
        all[i] = static_cast<std::uint8_t>(pad);

    std::uint8_t divisor[check_bytes] = {};
    divisor[check_bytes - 1] = 1;
    std::uint8_t root = 1;
    for (int i = 0; i < check_bytes; ++i)
    {
        for (int j = 0; j < check_bytes; ++j)
        {
            divisor[j] = multiply(divisor[j], root);
            if (j + 1 < check_bytes)
                divisor[j] ^= divisor[j + 1];
        }
        root = multiply(root, 2);
    }
    std::uint8_t *check = all + data_bytes;
    for (int i = 0; i < data_bytes; ++i)
    {
        const auto factor = static_cast<std::uint8_t>(all[i] ^ check[0]);
        for (int j = 0; j + 1 < check_bytes; ++j)
            check[j] = check[j + 1];
        check[check_bytes - 1] = 0;
        for (int j = 0; j < check_bytes; ++j)
            check[j] ^= multiply(divisor[j], factor);
    }

    Grid base;
    for (int i = 0; i < qr_size; ++i)
    {
        base.set(6, i, i % 2 == 0);
        base.set(i, 6, i % 2 == 0);
    }
    base.finder(3, 3);
    base.finder(qr_size - 4, 3);
    base.finder(3, qr_size - 4);
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx)
            base.set(22 + dx, 22 + dy, dx == -2 || dx == 2 || dy == -2 || dy == 2 || (dx == 0 && dy == 0));
    base.format(0);
    int at = 0;
    for (int right = qr_size - 1; right >= 1; right -= 2)
    {
        if (right == 6)
            right = 5;
        for (int v = 0; v < qr_size; ++v)
            for (int j = 0; j < 2; ++j)
            {
                const int x = right - j;
                const bool up = ((right + 1) & 2) == 0;
                const int y = up ? qr_size - 1 - v : v;
                if (base.fixed[y][x])
                    continue;
                if (at < (data_bytes + check_bytes) * 8)
                    base.dark[y][x] = (all[at / 8] >> (7 - at % 8) & 1) != 0;
                ++at;
            }
    }
    int best = -1;
    for (int mask = 0; mask < 8; ++mask)
    {
        Grid g = base;
        for (int y = 0; y < qr_size; ++y)
            for (int x = 0; x < qr_size; ++x)
                if (!g.fixed[y][x] && mask_bit(mask, x, y))
                    g.dark[y][x] = !g.dark[y][x];
        g.format(mask);
        const int score = g.penalty();
        if (best < 0 || score < best)
        {
            best = score;
            __builtin_memcpy(cells, g.dark, sizeof g.dark);
        }
    }
    return true;
}
} // namespace wt
