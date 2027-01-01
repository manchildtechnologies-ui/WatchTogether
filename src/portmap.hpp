/*
 * Watch Together - asks the home router to let friends outside in (UPnP).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Only ever runs when the host turns it on. The opening is for one TCP port,
 * expires by itself after four hours, and is removed when the room closes.
 */
#pragma once

#include "util.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace wt
{
class PortMap
{
  public:
    enum class State : int
    {
        off,
        opening,
        open,
        failed,
    };
    ~PortMap()
    {
        close();
    }
    void open(int port);
    void close(); // waits for the router, up to a few seconds
    State state() const
    {
        return static_cast<State>(state_.load());
    }
    std::uint32_t public_ip() const // host byte order
    {
        return ip_.load();
    }
    std::string problem();

  private:
    static void *entry(void *self);
    void run();
    int port_ = 0;
    std::atomic<int> state_{0};
    std::atomic<std::uint32_t> ip_{0};
    std::atomic<bool> stop_{true};
    Mutex lock_;
    std::string problem_;
    Thread thread_;
};
} // namespace wt
