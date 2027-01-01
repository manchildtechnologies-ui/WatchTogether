/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "gateway.hpp"

#include "http.hpp"
#include "platform.hpp"
#include "trace.hpp"
#include "util.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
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
namespace
{
constexpr int loader_port = 9021;

bool ready(int fd, short events, std::int64_t until)
{
    for (;;)
    {
        const std::int64_t left = until - mono_ms();
        if (left <= 0)
            return false;
        pollfd p{fd, events, 0};
        const int rc = poll(&p, 1, static_cast<int>(left > 25 ? 25 : left));
        if (rc > 0 || (rc == 0 && events == POLLIN)) // see wait_for in http.cpp
            return true;
        if (rc < 0 && errno != EINTR)
            return false;
    }
}

bool send_all(int fd, std::string_view data, std::int64_t until)
{
    while (!data.empty())
    {
        const auto n = send(fd, data.data(), data.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0)
            data.remove_prefix(static_cast<std::size_t>(n));
        else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) ||
                 !ready(fd, POLLOUT, until))
            return false;
    }
    return true;
}

int connect_here(int port, int timeout_ms)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    set_nonblocking(fd);
    const int on = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
#ifdef SO_NOSIGPIPE
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<std::uint16_t>(port));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int error = 0;
    socklen_t size = sizeof error;
    if (connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) != 0 &&
        ((errno != EINPROGRESS && errno != EINTR) ||
         !ready(fd, POLLOUT, mono_ms() + timeout_ms) ||
         getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error != 0))
    {
        const int why = error != 0 ? error : errno;
        ::close(fd);
        errno = why;
        return -1;
    }
    return fd;
}
} // namespace

bool Gateway::fail(const char *why)
{
    trace("gateway: %s (errno %d)", why, errno);
    problem_ = why;
    close();
    return false;
}

bool Gateway::open(int first_port, int ports)
{
    close();
    problem_.clear();
    unsigned char raw[16];
    if (!random_bytes(raw, sizeof raw))
        return fail("The room could not be opened on this PS5.");
    secret_.clear();
    for (const unsigned char b : raw)
    {
        secret_.push_back("0123456789abcdef"[b >> 4]);
        secret_.push_back("0123456789abcdef"[b & 15]);
    }
    std::string program;
    if (!read_file(asset_path("gateway.elf"), program, 4 * 1024 * 1024))
        return fail("Part of the app is missing. Copy the app folder to the PS5 again.");
    const std::int64_t until = mono_ms() + 6000;
    control_ = connect_here(loader_port, 2000);
    if (control_ < 0)
        return fail("Opening a room needs the ELF loader. Start it (port 9021) and try again.");
    const std::string order =
        "WT1 " + num(first_port) + " " + num(ports) + " " + secret_ + "\n";
    if (!send_all(control_, program, until) || !send_all(control_, order, until))
        return fail("The ELF loader did not take the room helper.");

    std::string answer;
    for (;;)
    {
        // The loader may say something of its own first.
        const std::size_t at = answer.find("WT1 ");
        const std::size_t end = at == std::string::npos ? at : answer.find('\n', at);
        if (end != std::string::npos)
        {
            answer = answer.substr(at, end - at);
            break;
        }
        char text[256];
        if (answer.size() > 8192 || !ready(control_, POLLIN, until))
            return fail("The room helper did not answer.");
        const auto n = recv(control_, text, sizeof text, MSG_DONTWAIT);
        if (n > 0)
            answer.append(text, static_cast<std::size_t>(n));
        else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
        {
            trace("gateway: loader said: %.200s", answer.c_str());
            return fail("The room helper could not start.");
        }
    }
    if (std::sscanf(answer.c_str(), "WT1 OK %d %d", &port_, &app_port_) != 2)
    {
        trace("gateway: %s", answer.c_str());
        return fail("The PS5 did not let the room helper accept friends.");
    }
    trace("gateway: friends on port %d, app on port %d", port_, app_port_);
    return true;
}

void Gateway::close()
{
    if (control_ >= 0)
        ::close(control_);
    control_ = -1;
}

bool Gateway::running()
{
    if (control_ < 0)
        return false;
    char text[256];
    for (;;)
    {
        const auto n = recv(control_, text, sizeof text, MSG_DONTWAIT);
        if (n > 0)
            continue;
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return true;
        trace("gateway: the helper has gone");
        close();
        return false;
    }
}

int Gateway::connect_spare() const
{
    const int fd = connect_here(app_port_, 200);
    if (fd >= 0 && !send_all(fd, secret_, mono_ms() + 200))
    {
        ::close(fd);
        return -1;
    }
    return fd;
}
} // namespace wt
