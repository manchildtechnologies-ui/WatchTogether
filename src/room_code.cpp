/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "room_code.hpp"

#include "util.hpp"

#include <cstdio>

namespace wt
{
namespace
{
constexpr char alphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"; // Crockford base 32

int value_of(char c) noexcept
{
    if (c >= 'a' && c <= 'z')
        c = static_cast<char>(c - 32);
    if (c == 'O')
        c = '0';
    if (c == 'I' || c == 'L')
        c = '1';
    for (int i = 0; i < 32; ++i)
        if (alphabet[i] == c)
            return i;
    return -1;
}
} // namespace

std::string make_room_key()
{
    unsigned char raw[4];
    if (!random_bytes(raw, sizeof raw))
        return {};
    std::string out;
    for (const unsigned char b : raw)
        out.push_back(alphabet[b & 31]);
    return out;
}

std::string clean_room_key(std::string_view text)
{
    std::string out;
    for (const char c : text)
        if (const int v = value_of(c); v >= 0)
            out.push_back(alphabet[v]);
    return out.size() == 4 ? out : std::string{};
}

std::string encode_room_code(const RoomAddress &a)
{
    const int offset = a.port - port_base;
    if (offset < 0 || offset > 255 || clean_room_key(a.key).empty() || a.ip == 0)
        return {};
    // Mix the key into the address so codes from one home do not all look alike.
    std::uint64_t key = 0;
    for (const char c : a.key)
        key = key << 5 | static_cast<unsigned>(value_of(c));
    const std::uint64_t place = (static_cast<std::uint64_t>(a.ip) << 8 |
                                 static_cast<unsigned>(offset)) ^
                                (key * 0x9E3779B1ULL & 0xFFFFFFFFFFULL);
    std::string out;
    for (int i = 7; i >= 0; --i)
        out.push_back(alphabet[place >> (i * 5) & 31]);
    out.insert(4, "-");
    return out + "-" + a.key;
}

bool decode_room_code(std::string_view text, RoomAddress &out)
{
    std::uint64_t place = 0, key = 0;
    int count = 0;
    std::string key_text;
    for (const char c : text)
    {
        if (c == '-' || c == ' ')
            continue;
        const int v = value_of(c);
        if (v < 0 || count >= 12)
            return false;
        if (count < 8)
            place = place << 5 | static_cast<unsigned>(v);
        else
        {
            key = key << 5 | static_cast<unsigned>(v);
            key_text.push_back(alphabet[v]);
        }
        ++count;
    }
    if (count != 12)
        return false;
    place ^= key * 0x9E3779B1ULL & 0xFFFFFFFFFFULL;
    out.ip = static_cast<std::uint32_t>(place >> 8);
    out.port = port_base + static_cast<int>(place & 255);
    out.key = key_text;
    return out.ip != 0;
}

std::string ip_text(std::uint32_t ip)
{
    char text[20];
    std::snprintf(text, sizeof text, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255,
                  ip & 255);
    return text;
}

bool parse_ip(std::string_view text, std::uint32_t &ip)
{
    std::uint32_t value = 0;
    unsigned part = 0;
    int digits = 0, dots = 0;
    for (const char c : text)
    {
        if (c >= '0' && c <= '9' && digits < 3)
        {
            part = part * 10 + static_cast<unsigned>(c - '0');
            ++digits;
        }
        else if (c == '.' && digits > 0 && part < 256 && dots < 3)
        {
            value = value << 8 | part;
            part = 0;
            digits = 0;
            ++dots;
        }
        else
            return false;
    }
    if (dots != 3 || digits == 0 || part > 255)
        return false;
    ip = value << 8 | part;
    return true;
}

bool is_private_ip(std::uint32_t ip) noexcept
{
    const unsigned a = ip >> 24, b = ip >> 16 & 255;
    return a == 0 || a == 10 || a == 127 || a >= 224 || (a == 172 && b >= 16 && b < 32) ||
           (a == 192 && b == 168) || (a == 169 && b == 254) || (a == 100 && b >= 64 && b < 128);
}
} // namespace wt
