/*
 * Watch Together (from Stackfall) - replacements for functions that otherwise bind to
 * libScePosixForWebKit (the WebKit process's private POSIX layer), plus the
 * FreeBSD stdio flag __isthreaded.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * v5 crashed with a page fault on the first YouTube search. The link showed
 * nine imports (getaddrinfo, arc4random_buf, ...) whose only provider was
 * libScePosixForWebKit, and curl/OpenSSL file reading depended on a data
 * import of __isthreaded that the SDK stub declares as a function. Defining
 * them here keeps every one inside the executable: DNS uses the console's own
 * sceNetResolver (IPv4), randomness comes from the kernel
 * (libSceRandom is not usable in this app: calling it jumped to address 0).
 */

#include "net_io_watch.hpp"
#include "trace.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <fcntl.h>
#include <sys/filio.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>

extern "C"
{
    int sceNetPoolCreate(const char *name, int size, int flags);
    int sceNetPoolDestroy(int memid);
    int sceNetResolverCreate(const char *name, int memid, int flags);
    int sceNetResolverDestroy(int rid);
    int sceNetResolverStartNtoa(int rid, const char *hostname, std::uint32_t *addr, int timeout,
                                int retry, int flags);
    int sysctl(const int *name, unsigned int name_length, void *out, std::size_t *out_size,
               const void *in, std::size_t in_size);
    int _fcntl(int fd, int command, ...); // libkernel's own name for the fcntl syscall
    int ioctl(int fd, unsigned long request, ...);
    // libkernel's own names for these syscalls; see read()/write()/close() below.
    long _read(int fd, void *buffer, unsigned long count);
    long _write(int fd, const void *buffer, unsigned long count);
    int _close(int fd);

    // FreeBSD stdio macros (feof, getc, ...) test this before touching FILE
    // internals directly; 1 makes them always call the real libc functions.
    int __isthreaded = 1;
}

namespace netio
{
std::atomic<const char *> step{"idle"};
std::atomic<std::int64_t> time_us{0};

void mark(const char *name) noexcept
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    // Order matters for a reader on another thread: record the time first, so
    // it can never see a fresher step than the time it was recorded.
    time_us.store(static_cast<std::int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000,
                  std::memory_order_relaxed);
    step.store(name, std::memory_order_relaxed);
}
} // namespace netio

namespace
{
bool parse_ipv4(const char *text, std::uint32_t &out_network_order)
{
    unsigned parts[4] = {};
    int count = 0;
    const char *p = text;
    while (count < 4)
    {
        if (*p < '0' || *p > '9')
            return false;
        unsigned value = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9' && digits < 4)
        {
            value = value * 10 + static_cast<unsigned>(*p++ - '0');
            ++digits;
        }
        if (value > 255)
            return false;
        parts[count++] = value;
        if (count < 4)
        {
            if (*p != '.')
                return false;
            ++p;
        }
    }
    if (*p != '\0')
        return false;
    const std::uint32_t host = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    out_network_order = htonl(host);
    return true;
}

// Returns 0 on success, an EAI_* code otherwise.
int resolve_ipv4(const char *host, std::uint32_t &out_network_order)
{
    if (parse_ipv4(host, out_network_order))
        return 0;
    if (std::strcmp(host, "localhost") == 0)
    {
        out_network_order = htonl(INADDR_LOOPBACK);
        return 0;
    }
    const int pool = sceNetPoolCreate("watch_dns", 16 * 1024, 0);
    if (pool < 0)
    {
        trace("dns: sceNetPoolCreate failed 0x%08x", static_cast<unsigned>(pool));
        return EAI_FAIL;
    }
    const int rid = sceNetResolverCreate("watch_dns", pool, 0);
    if (rid < 0)
    {
        trace("dns: sceNetResolverCreate failed 0x%08x", static_cast<unsigned>(rid));
        sceNetPoolDestroy(pool);
        return EAI_FAIL;
    }
    std::uint32_t addr = 0;
    const int rc = sceNetResolverStartNtoa(rid, host, &addr, 0, 0, 0);
    sceNetResolverDestroy(rid);
    sceNetPoolDestroy(pool);
    if (rc < 0 || addr == 0)
    {
        trace("dns: %s failed 0x%08x", host, static_cast<unsigned>(rc));
        return EAI_NONAME;
    }
    out_network_order = addr; // already network byte order
    const unsigned char *b = reinterpret_cast<const unsigned char *>(&addr);
    trace("dns: %s -> %u.%u.%u.%u", host, b[0], b[1], b[2], b[3]);
    return 0;
}

bool parse_service(const char *service, std::uint16_t &port_host_order)
{
    if (service == nullptr || *service == '\0')
    {
        port_host_order = 0;
        return true;
    }
    if (std::strcmp(service, "https") == 0)
    {
        port_host_order = 443;
        return true;
    }
    if (std::strcmp(service, "http") == 0)
    {
        port_host_order = 80;
        return true;
    }
    unsigned value = 0;
    for (const char *p = service; *p != '\0'; ++p)
    {
        if (*p < '0' || *p > '9' || value > 65535)
            return false;
        value = value * 10 + static_cast<unsigned>(*p - '0');
    }
    if (value > 65535)
        return false;
    port_host_order = static_cast<std::uint16_t>(value);
    return true;
}

struct AddrBlock
{
    addrinfo info;
    sockaddr_in address;
    char canonical[256];
};
} // namespace

extern "C"
{
    int getaddrinfo(const char *node, const char *service, const addrinfo *hints,
                    addrinfo **result)
    {
        if (result == nullptr)
            return EAI_FAIL;
        *result = nullptr;
        const int family = hints != nullptr ? hints->ai_family : AF_UNSPEC;
        if (family != AF_UNSPEC && family != AF_INET)
            return EAI_FAMILY; // IPv4 only
        const int flags = hints != nullptr ? hints->ai_flags : 0;
        std::uint16_t port = 0;
        if (!parse_service(service, port))
            return EAI_SERVICE;
        std::uint32_t addr = 0;
        if (node == nullptr)
            addr = htonl((flags & AI_PASSIVE) ? INADDR_ANY : INADDR_LOOPBACK);
        else if (flags & AI_NUMERICHOST)
        {
            if (!parse_ipv4(node, addr))
                return EAI_NONAME;
        }
        else
        {
            const int rc = resolve_ipv4(node, addr);
            if (rc != 0)
                return rc;
        }
        auto *block = static_cast<AddrBlock *>(std::calloc(1, sizeof(AddrBlock)));
        if (block == nullptr)
            return EAI_MEMORY;
        block->address.sin_len = sizeof(sockaddr_in);
        block->address.sin_family = AF_INET;
        block->address.sin_port = htons(port);
        block->address.sin_addr.s_addr = addr;
        block->info.ai_flags = flags;
        block->info.ai_family = AF_INET;
        block->info.ai_socktype =
            hints != nullptr && hints->ai_socktype != 0 ? hints->ai_socktype : SOCK_STREAM;
        block->info.ai_protocol =
            hints != nullptr && hints->ai_protocol != 0
                ? hints->ai_protocol
                : (block->info.ai_socktype == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP);
        block->info.ai_addrlen = sizeof(sockaddr_in);
        block->info.ai_addr = reinterpret_cast<sockaddr *>(&block->address);
        if ((flags & AI_CANONNAME) && node != nullptr)
        {
            std::snprintf(block->canonical, sizeof block->canonical, "%s", node);
            block->info.ai_canonname = block->canonical;
        }
        *result = &block->info; // info is the first member: free(result) frees the block
        return 0;
    }

    void freeaddrinfo(addrinfo *list)
    {
        while (list != nullptr)
        {
            addrinfo *next = list->ai_next;
            std::free(list);
            list = next;
        }
    }

    const char *gai_strerror(int code)
    {
        switch (code)
        {
        case EAI_AGAIN:
            return "temporary failure in name resolution";
        case EAI_FAIL:
            return "name resolution failed";
        case EAI_FAMILY:
            return "address family not supported (IPv4 only)";
        case EAI_MEMORY:
            return "out of memory";
        case EAI_NONAME:
            return "host not found";
        case EAI_SERVICE:
            return "service not supported";
        default:
            return "name resolution error";
        }
    }

    int getnameinfo(const sockaddr *sa, socklen_t, char *host, std::size_t host_len, char *serv,
                    std::size_t serv_len, int)
    {
        if (sa == nullptr || sa->sa_family != AF_INET)
            return EAI_FAMILY;
        const auto *in = reinterpret_cast<const sockaddr_in *>(sa);
        const auto *b = reinterpret_cast<const unsigned char *>(&in->sin_addr.s_addr);
        if (host != nullptr && host_len > 0)
            std::snprintf(host, host_len, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
        if (serv != nullptr && serv_len > 0)
            std::snprintf(serv, serv_len, "%u", static_cast<unsigned>(ntohs(in->sin_port)));
        return 0;
    }

    hostent *gethostbyname(const char *name)
    {
        static hostent entry;
        static std::uint32_t address;
        static char *list[2];
        static char stored_name[256];
        if (name == nullptr || resolve_ipv4(name, address) != 0)
            return nullptr;
        std::snprintf(stored_name, sizeof stored_name, "%s", name);
        list[0] = reinterpret_cast<char *>(&address);
        list[1] = nullptr;
        entry.h_name = stored_name;
        entry.h_aliases = list + 1;
        entry.h_addrtype = AF_INET;
        entry.h_length = 4;
        entry.h_addr_list = list;
        return &entry;
    }

    // The kernel's random numbers, the way OpenSSL gets them here. Returns the
    // source used (1 sysctl, 2 /dev/urandom), or 0 when neither works.
    int kernel_random(void *buffer, std::size_t size)
    {
        auto *out = static_cast<unsigned char *>(buffer);
        std::size_t done = 0;
        const int name[2] = {1, 37}; // CTL_KERN, KERN_ARND
        while (done < size)
        {
            const std::size_t want = size - done > 64 ? 64 : size - done;
            std::size_t got = want;
            if (sysctl(name, 2, out + done, &got, nullptr, 0) != 0 || got == 0 || got > want)
                break;
            done += got;
        }
        if (done == size)
            return 1;
        const int fd = open("/dev/urandom", O_RDONLY);
        if (fd < 0)
            return 0;
        for (done = 0; done < size;)
        {
            const long got = _read(fd, out + done, size - done);
            if (got <= 0)
                break;
            done += static_cast<std::size_t>(got);
        }
        (void)_close(fd);
        return done == size ? 2 : 0;
    }

    // For libraries that only want variety (FFmpeg seeds); never for room keys.
    void arc4random_buf(void *buffer, std::size_t size)
    {
        auto *out = static_cast<unsigned char *>(buffer);
        while (size > 0)
        {
            const std::size_t chunk = size > 64 ? 64 : size;
            if (kernel_random(out, chunk) == 0)
            {
                // Should not happen; fall back to a clock-seeded xorshift.
                static std::uint64_t state = 0;
                if (state == 0)
                {
                    timespec ts{};
                    clock_gettime(CLOCK_MONOTONIC, &ts);
                    state = static_cast<std::uint64_t>(ts.tv_nsec) * 0x9E3779B97F4A7C15ULL | 1;
                }
                for (std::size_t i = 0; i < chunk; ++i)
                {
                    state ^= state << 13;
                    state ^= state >> 7;
                    state ^= state << 17;
                    out[i] = static_cast<unsigned char>(state >> 32);
                }
            }
            out += chunk;
            size -= chunk;
        }
    }

    // Shell-style matching for '*' and '?' (curl uses it for no_proxy and
    // certificate host patterns); flags are ignored.
    int fnmatch(const char *pattern, const char *text, int)
    {
        const char *star = nullptr;
        const char *resume = nullptr;
        while (*text != '\0')
        {
            if (*pattern == '?' || *pattern == *text)
            {
                ++pattern;
                ++text;
            }
            else if (*pattern == '*')
            {
                star = pattern++;
                resume = text;
            }
            else if (star != nullptr)
            {
                pattern = star + 1;
                text = ++resume;
            }
            else
                return 1; // FNM_NOMATCH
        }
        while (*pattern == '*')
            ++pattern;
        return *pattern == '\0' ? 0 : 1;
    }

    // v6 on console: curl failed with "fcntl set CLOEXEC: Invalid argument" -
    // the kernel rejects F_SETFD on sockets. A game never exec()s, so
    // close-on-exec is meaningless: treat that rejection as success. If
    // O_NONBLOCK via F_SETFL is rejected the same way, fall back to FIONBIO.
    int fcntl(int fd, int command, ...)
    {
        va_list args;
        va_start(args, command);
        const long argument = va_arg(args, long); // unused by commands without one
        va_end(args);
        const int result = _fcntl(fd, command, argument);
        if (result >= 0 || errno != EINVAL)
            return result;
        if (command == F_SETFD)
        {
            static bool logged = false;
            if (!logged)
            {
                trace("fcntl: F_SETFD rejected (EINVAL); ignoring close-on-exec");
                logged = true;
            }
            errno = 0;
            return 0;
        }
        if (command == F_SETFL)
        {
            int on = (argument & O_NONBLOCK) ? 1 : 0;
            if (ioctl(fd, FIONBIO, &on) == 0)
            {
                static bool logged = false;
                if (!logged)
                {
                    trace("fcntl: F_SETFL rejected (EINVAL); used FIONBIO=%d", on);
                    logged = true;
                }
                errno = 0;
                return 0;
            }
            trace("fcntl: F_SETFL and FIONBIO both failed errno=%d", errno);
            errno = EINVAL;
        }
        return result;
    }

    int isatty(int)
    {
        errno = ENOTTY;
        return 0;
    }

    int mkstemp(char *)
    {
        errno = ENOSYS; // curl cookie-jar saving only; unused
        return -1;
    }

    // v10 on console: search hung with no further step log line after the
    // reply arrived, meaning the job thread was stuck inside a system call
    // and could not log anything itself. These forward to the real syscalls
    // (libkernel's _read/_write/_close) but first update the netio breadcrumb
    // (see net_io_watch.hpp), which main.cpp's draw() watches from the render
    // thread — the one thread that is never the one stuck — to log exactly
    // which call the game is frozen inside. OpenSSL's POSIX socket BIO reads
    // and writes the connection through plain read()/write(), so this covers
    // the TLS handshake, the response body, and the closing exchange. errno
    // is preserved exactly as the real call left it.
    long read(int fd, void *buffer, unsigned long count)
    {
        const int before = errno;
        netio::mark("read:enter");
        errno = before;
        const long result = _read(fd, buffer, count);
        const int after = errno;
        netio::mark(result >= 0 ? "read:ok" : "read:error");
        errno = after;
        return result;
    }

    long write(int fd, const void *buffer, unsigned long count)
    {
        const int before = errno;
        netio::mark("write:enter");
        errno = before;
        const long result = _write(fd, buffer, count);
        const int after = errno;
        netio::mark(result >= 0 ? "write:ok" : "write:error");
        errno = after;
        return result;
    }

    int close(int fd)
    {
        const int before = errno;
        netio::mark("close:enter");
        errno = before;
        const int result = _close(fd);
        const int after = errno;
        netio::mark(result == 0 ? "close:ok" : "close:error");
        errno = after;
        return result;
    }

    // libsmb2 asks for the number of "tcp", to send small packets at once.
    protoent *getprotobyname(const char *name)
    {
        static char tcp[] = "tcp";
        static char *none[] = {nullptr};
        static protoent entry{tcp, none, IPPROTO_TCP};
        return name != nullptr && std::strcmp(name, tcp) == 0 ? &entry : nullptr;
    }
}
