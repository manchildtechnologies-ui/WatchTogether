/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "http.hpp"

#include "util.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace wt
{
bool set_nonblocking(int fd) noexcept
{
#ifdef __linux__
    if (std::getenv("WT_BLOCKING") != nullptr) // tests: accept and ignore it, like a PS5
        return true;
#endif
    const int flags = fcntl(fd, F_GETFL, 0);
    const bool ok = fcntl(fd, F_SETFL, (flags < 0 ? 0 : flags) | O_NONBLOCK) >= 0;
#ifndef __linux__
    // In a PS5 app the line above succeeds and changes nothing: the first
    // receive then waits forever. This is the console's own option, SO_NBIO.
    const int on = 1;
    return setsockopt(fd, SOL_SOCKET, 0x1200, &on, sizeof on) == 0 || ok;
#else
    return ok;
#endif
}

std::uint32_t local_ip() noexcept
{
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return 0;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    to.sin_addr.s_addr = htonl(0x08080808U); // connect() on UDP only picks a route
    std::uint32_t ip = 0;
    if (connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) == 0)
    {
        sockaddr_in me{};
        socklen_t size = sizeof me;
        if (getsockname(fd, reinterpret_cast<sockaddr *>(&me), &size) == 0)
            ip = ntohl(me.sin_addr.s_addr);
    }
    close(fd);
    return ip;
}

namespace
{
// Waits in short steps so `stop` is noticed quickly.
bool wait_for(int fd, short events, std::int64_t deadline, const std::atomic<bool> *stop)
{
    for (;;)
    {
        if (stop != nullptr && stop->load())
            return false;
        const std::int64_t left = deadline - mono_ms();
        if (left <= 0)
            return false;
        pollfd p{fd, events, 0};
        const int step = events == POLLIN ? 25 : 100;
        const int rc = poll(&p, 1, static_cast<int>(left > step ? step : left));
        // poll() on a PS5 can miss data that is there, so for reading a step
        // without news also lets the caller look.
        if (rc > 0 || (rc == 0 && events == POLLIN))
            return true;
        if (rc < 0 && errno != EINTR)
            return false;
    }
}
} // namespace

HttpReply http_request(std::uint32_t ip, int port, std::string_view method, std::string_view path,
                       std::string_view body, int timeout_ms, const std::atomic<bool> *stop)
{
    HttpReply reply;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return reply;
    const int on = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
#ifdef SO_NOSIGPIPE
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    set_nonblocking(fd);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<std::uint16_t>(port));
    to.sin_addr.s_addr = htonl(ip);
    const std::int64_t start = mono_ms();
    const std::int64_t deadline = start + timeout_ms;
    const std::int64_t connect_by = start + (timeout_ms < 6000 ? timeout_ms : 6000);
    std::string raw;
    do
    {
        if (connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) != 0)
        {
            if (errno != EINPROGRESS || !wait_for(fd, POLLOUT, connect_by, stop))
                break;
            int error = 0;
            socklen_t size = sizeof error;
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error != 0)
                break;
        }
        std::string out = std::string(method) + " " + std::string(path) +
                          " HTTP/1.1\r\nHost: room\r\nConnection: close\r\nContent-Length: " +
                          num(static_cast<std::int64_t>(body.size())) + "\r\n\r\n";
        out += body;
        std::size_t sent = 0;
        bool ok = true;
        while (sent < out.size() && ok)
        {
            const auto n = send(fd, out.data() + sent, out.size() - sent, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (n > 0)
                sent += static_cast<std::size_t>(n);
            else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                ok = wait_for(fd, POLLOUT, deadline, stop);
            else
                ok = false;
        }
        if (!ok)
            break;
        char buffer[8192];
        while (raw.size() < 1024 * 1024)
        {
            const auto n = recv(fd, buffer, sizeof buffer, MSG_DONTWAIT);
            if (n > 0)
                raw.append(buffer, static_cast<std::size_t>(n));
            else if (n == 0)
                break;
            else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            {
                if (!wait_for(fd, POLLIN, deadline, stop))
                    break;
            }
            else
                break;
        }
    } while (false);
    close(fd);

    const std::size_t head = raw.find("\r\n\r\n");
    if (raw.compare(0, 7, "HTTP/1.") != 0 || raw.size() < 12 || head == std::string::npos)
        return reply;
    // A reply cut short must not be mistaken for a whole one.
    const std::size_t at = raw.find("Content-Length: ");
    std::size_t length = 0;
    if (at == std::string::npos || at > head)
        return reply;
    for (std::size_t i = at + 16; raw[i] >= '0' && raw[i] <= '9'; ++i)
        length = length * 10 + static_cast<std::size_t>(raw[i] - '0');
    if (raw.size() - head - 4 < length)
        return reply;
    reply.status = (raw[9] - '0') * 100 + (raw[10] - '0') * 10 + (raw[11] - '0');
    reply.body = raw.substr(head + 4, length);
    return reply;
}
} // namespace wt
