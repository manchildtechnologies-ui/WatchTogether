/*
 * Watch Together - starts helper/gateway.c, which lets friends connect.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <string>

namespace wt
{
class Gateway
{
  public:
    ~Gateway()
    {
        close();
    }
    // Waits a few seconds at most. False: problem() says why.
    bool open(int first_port, int ports);
    void close();
    bool running(); // false once the helper has gone
    int port() const
    {
        return port_;
    }
    int connect_spare() const; // one connection for a friend to use, or -1
    const std::string &problem() const
    {
        return problem_;
    }

  private:
    bool fail(const char *why);
    int control_ = -1;
    int port_ = 0;
    int app_port_ = 0;
    std::string secret_;
    std::string problem_;
};
} // namespace wt
