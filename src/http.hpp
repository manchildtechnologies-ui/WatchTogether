/*
 * Watch Together - the little HTTP needed between friends (plain sockets).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

namespace wt
{
struct HttpReply
{
    int status = 0; // 0: no answer at all
    std::string body;
};

// One request to a numeric address. timeout_ms covers the wait for the answer;
// `stop` (may be null) ends the wait early.
HttpReply http_request(std::uint32_t ip, int port, std::string_view method, std::string_view path,
                       std::string_view body, int timeout_ms,
                       const std::atomic<bool> *stop = nullptr);

bool set_nonblocking(int fd) noexcept;
// This device's address on the home network, 0 when offline. Sends nothing.
std::uint32_t local_ip() noexcept;
} // namespace wt
