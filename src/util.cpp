/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util.hpp"

#include <cstdio>
#include <cstdlib>

#ifdef __linux__ // the PC build
extern "C" void arc4random_buf(void *buffer, std::size_t size);
#else
extern "C" int kernel_random(void *buffer, std::size_t size); // net_compat.cpp
#endif

namespace wt
{
std::string num(std::int64_t value)
{
    char text[32];
    std::snprintf(text, sizeof text, "%lld", static_cast<long long>(value));
    return text;
}

std::string json_quote(std::string_view text)
{
    std::string out = "\"";
    for (const char ch : text)
    {
        const auto u = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\')
        {
            out.push_back('\\');
            out.push_back(ch);
        }
        else if (u < 0x20)
        {
            char esc[8];
            std::snprintf(esc, sizeof esc, "\\u%04x", u);
            out += esc;
        }
        else
            out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

namespace
{
int hex(char c) noexcept
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}
bool id_char(char c) noexcept
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           c == '-' || c == '_';
}
} // namespace

std::string url_decode(std::string_view text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '+')
            out.push_back(' ');
        else if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 &&
                 hex(text[i + 2]) >= 0)
        {
            out.push_back(static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2])));
            i += 2;
        }
        else
            out.push_back(text[i]);
    }
    return out;
}

std::string url_encode(std::string_view text)
{
    std::string out;
    for (const char c : text)
    {
        if (id_char(c) || c == '.')
            out.push_back(c);
        else
        {
            char esc[4];
            std::snprintf(esc, sizeof esc, "%%%02X", static_cast<unsigned char>(c));
            out += esc;
        }
    }
    return out;
}

std::uint32_t next_char(std::string_view s, std::size_t &i) noexcept
{
    const auto b = static_cast<unsigned char>(s[i++]);
    if (b < 0x80)
        return b;
    const int extra = b >= 0xF0 && b < 0xF8 ? 3 : b >= 0xE0 && b < 0xF0 ? 2
                                              : b >= 0xC2 && b < 0xE0   ? 1
                                                                        : 0;
    if (extra == 0 || i + static_cast<std::size_t>(extra) > s.size())
        return 0xFFFD;
    std::uint32_t cp = b & (0x3FU >> extra);
    for (int k = 0; k < extra; ++k)
    {
        const auto c = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
        if ((c & 0xC0) != 0x80)
            return 0xFFFD;
        cp = (cp << 6) | (c & 0x3FU);
    }
    i += static_cast<std::size_t>(extra);
    return cp;
}

std::string clean_text(std::string_view s, std::size_t max_chars)
{
    std::string out;
    std::size_t count = 0;
    bool space = false;
    for (std::size_t i = 0; i < s.size() && count < max_chars;)
    {
        const std::size_t from = i;
        const std::uint32_t cp = next_char(s, i);
        // Controls, broken input, and the invisible marks that flip or join text.
        if (cp == 0xFFFD || cp == 0x7F || (cp >= 0x80 && cp < 0xA0) ||
            (cp >= 0x200B && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) ||
            (cp >= 0x2066 && cp <= 0x2069) || cp == 0xFEFF)
            continue;
        if (cp <= 0x20 || cp == 0xA0)
        {
            space = !out.empty();
            continue;
        }
        if (space)
        {
            out.push_back(' ');
            ++count;
            space = false;
        }
        out.append(s.substr(from, i - from));
        ++count;
    }
    return out;
}

bool random_bytes(void *out, std::size_t size) noexcept
{
#ifdef __linux__
    arc4random_buf(out, size);
    return true;
#else
    return kernel_random(out, size) != 0;
#endif
}

std::string clock_text(std::int64_t ms)
{
    const long total = static_cast<long>(ms < 0 ? 0 : ms / 1000);
    char text[32];
    if (total >= 3600)
        std::snprintf(text, sizeof text, "%ld:%02ld:%02ld", total / 3600, total / 60 % 60,
                      total % 60);
    else
        std::snprintf(text, sizeof text, "%ld:%02ld", total / 60, total % 60);
    return text;
}

std::string video_id_from(std::string_view text)
{
    while (!text.empty() && static_cast<unsigned char>(text.front()) <= ' ')
        text.remove_prefix(1);
    while (!text.empty() && static_cast<unsigned char>(text.back()) <= ' ')
        text.remove_suffix(1);
    auto take = [&](std::size_t at) -> std::string {
        std::size_t n = 0;
        while (at + n < text.size() && id_char(text[at + n]))
            ++n;
        return n == 11 ? std::string(text.substr(at, 11)) : std::string{};
    };
    if (text.size() == 11)
        return take(0);
    if (text.find("youtu") == std::string_view::npos)
        return {};
    for (const std::string_view mark : {"?v=", "&v=", "youtu.be/", "/shorts/", "/embed/", "/live/"})
    {
        const std::size_t at = text.find(mark);
        if (at != std::string_view::npos)
        {
            const std::string id = take(at + mark.size());
            if (!id.empty())
                return id;
        }
    }
    return {};
}

std::string base64(std::string_view in)
{
    static const char *const digits =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(in.size() * 4 / 3 + 4);
    for (std::size_t i = 0; i < in.size(); i += 3)
    {
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 3; ++k)
            v = v << 8 | (i + k < in.size() ? static_cast<unsigned char>(in[i + k]) : 0U);
        for (std::size_t k = 0; k < 4; ++k)
            out += i + k <= in.size() ? digits[v >> (18 - 6 * k) & 63] : '=';
    }
    return out;
}

std::string from_base64(std::string_view in)
{
    while (!in.empty() && in.back() == '=')
        in.remove_suffix(1);
    std::string out;
    out.reserve(in.size() * 3 / 4 + 3);
    std::uint32_t v = 0;
    int bits = 0;
    for (const char c : in)
    {
        const int d = c >= 'A' && c <= 'Z'   ? c - 'A'
                      : c >= 'a' && c <= 'z' ? c - 'a' + 26
                      : c >= '0' && c <= '9' ? c - '0' + 52
                      : c == '+'             ? 62
                      : c == '/'             ? 63
                                             : -1;
        if (d < 0)
            return {};
        v = v << 6 | static_cast<std::uint32_t>(d);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out += static_cast<char>(v >> bits & 255);
        }
    }
    return out;
}

namespace
{
int number_after(char letter, std::string_view pic)
{
    if (pic.size() < 2 || pic.size() > 8 || pic[0] != letter)
        return -1;
    int n = 0;
    for (const char c : pic.substr(1))
    {
        if (c < '0' || c > '9')
            return -1;
        n = n * 10 + (c - '0');
    }
    return n;
}
} // namespace

int photo_number(std::string_view pic)
{
    const int n = number_after('p', pic);
    return n > 0 ? n : 0;
}

int gallery_number(std::string_view pic)
{
    const int n = number_after('g', pic);
    return n < gallery_size ? n : -1;
}

bool small_jpeg(std::string_view b)
{
    const auto at = [&](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(b[i])); };
    if (b.size() < 100 || b.size() > photo_bytes || at(0) != 0xFF || at(1) != 0xD8)
        return false;
    // Walk the parts up to the one that holds the picture's size.
    for (std::size_t i = 2; i + 9 < b.size();)
    {
        const unsigned kind = at(i + 1);
        if (at(i) != 0xFF || kind < 0xC0)
            return false;
        if (kind == 0xC0 || kind == 0xC1 || kind == 0xC2)
        {
            const unsigned h = at(i + 5) << 8 | at(i + 6), w = at(i + 7) << 8 | at(i + 8);
            return w >= 16 && h >= 16 && w <= 512 && h <= 512;
        }
        i += 2 + (at(i + 2) << 8 | at(i + 3));
    }
    return false;
}
} // namespace wt
