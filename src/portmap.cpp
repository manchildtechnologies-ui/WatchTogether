/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "portmap.hpp"

#include "room_code.hpp"
#include "trace.hpp"

#ifndef WT_NO_UPNP
#include <miniupnpc/miniupnpc.h>
#include <miniupnpc/upnpcommands.h>

// Small things miniupnpc wants that are missing on the console, or not known to
// be there. A missing one would keep the whole app from starting. Only IPv4 is used.
#include <netinet/in.h>
#undef isxdigit
const in6_addr in6addr_any = {};
extern "C"
{
    char *if_indextoname(unsigned, char *)
    {
        return nullptr;
    }
    int isxdigit(int c)
    {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }
    void perror(const char *what)
    {
        trace("upnp: %s failed", what);
    }
}
#endif

namespace wt
{
void PortMap::open(int port)
{
    close();
    port_ = port;
    ip_.store(0);
    stop_.store(false);
    state_.store(static_cast<int>(State::opening));
    if (!thread_.start(entry, this, 1024 * 1024))
        state_.store(static_cast<int>(State::failed));
}

void PortMap::close()
{
    stop_.store(true);
    thread_.join();
    state_.store(static_cast<int>(State::off));
}

std::string PortMap::problem()
{
    Lock lock{lock_};
    return problem_;
}

void *PortMap::entry(void *self)
{
    static_cast<PortMap *>(self)->run();
    return nullptr;
}

void PortMap::run()
{
    std::string why = "Your router did not answer. UPnP may be turned off in its settings.";
#ifndef WT_NO_UPNP
    int error = 0;
    UPNPDev *devices = upnpDiscover(2500, nullptr, nullptr, UPNP_LOCAL_PORT_ANY, 0, 2, &error);
    UPNPUrls urls{};
    IGDdatas data{};
    char lan[64] = {};
    const int found =
        devices != nullptr ? UPNP_GetValidIGD(devices, &urls, &data, lan, sizeof lan) : 0;
    trace("upnp: discover error=%d router=%d lan=%s", error, found, lan);
    if (devices != nullptr)
        freeUPNPDevlist(devices);
    if (found == 1)
    {
        const std::string port = num(port_);
        char outside[40] = {};
        std::uint32_t ip = 0;
        const int ip_rc =
            UPNP_GetExternalIPAddress(urls.controlURL, data.first.servicetype, outside);
        if (ip_rc != UPNPCOMMAND_SUCCESS || !parse_ip(outside, ip))
            why = "Your router would not say what its internet address is.";
        else if (is_private_ip(ip))
            why = "Your internet provider shares one address between homes, so friends outside "
                  "cannot connect to you. A friend could host instead.";
        else
        {
            const char *lease = "14400";
            auto map = [&] {
                return UPNP_AddPortMapping(urls.controlURL, data.first.servicetype, port.c_str(),
                                           port.c_str(), lan, "Watch Together", "TCP", nullptr,
                                           lease);
            };
            int rc = map();
            if (rc == 725) // this router only knows openings without an end
            {
                lease = "0";
                rc = map();
            }
            trace("upnp: open port %s rc=%d", port.c_str(), rc);
            if (rc != UPNPCOMMAND_SUCCESS)
                why = "Your router refused to open port " + port + ".";
            else
            {
                ip_.store(ip);
                state_.store(static_cast<int>(State::open));
                std::int64_t renew = mono_ms() + 2 * 3600 * 1000;
                while (!stop_.load())
                {
                    sleep_ms(50);
                    if (mono_ms() > renew)
                    {
                        (void)map();
                        renew = mono_ms() + 2 * 3600 * 1000;
                    }
                }
                rc = UPNP_DeletePortMapping(urls.controlURL, data.first.servicetype, port.c_str(),
                                            "TCP", nullptr);
                trace("upnp: closed port %s rc=%d", port.c_str(), rc);
                FreeUPNPUrls(&urls);
                return;
            }
        }
    }
    if (found != 0)
        FreeUPNPUrls(&urls);
#endif
    {
        Lock lock{lock_};
        problem_ = why;
    }
    state_.store(static_cast<int>(State::failed));
}
} // namespace wt
