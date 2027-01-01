/*
 * Watch Together - room codes.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The host's PS5 is the server, so a code has to say where that PS5 is. Twelve
 * characters (XXXX-XXXX-XXXX) hold its IPv4 address, a port and a 20-bit room
 * key. The last four characters are the key alone: phones get the address from
 * the link and carry just the key.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace wt
{
constexpr int port_base = 41780; // the code stores the distance from this (0-255)

struct RoomAddress
{
    std::uint32_t ip = 0; // host byte order
    int port = port_base;
    std::string key; // four code characters
};

std::string make_room_key();
std::string encode_room_code(const RoomAddress &address); // empty if it cannot be encoded
// Ignores dashes, spaces and case; reads O as 0 and I/L as 1.
bool decode_room_code(std::string_view text, RoomAddress &out);
std::string clean_room_key(std::string_view text);
std::string ip_text(std::uint32_t ip);
bool parse_ip(std::string_view text, std::uint32_t &ip);
// Home, carrier-shared, loopback and similar addresses that the internet cannot reach.
bool is_private_ip(std::uint32_t ip) noexcept;
} // namespace wt
