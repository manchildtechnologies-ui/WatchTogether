/*
 * Watch Together (from Stackfall) - C library functions that PacBrew's FFmpeg, libcurl, OpenSSL and
 * libiconv reference but the boilerplate runtime shim does not export.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every caller found at link time sits on a path Stackfall does not use
 * (FFmpeg DASH/HLS muxers and ASF demuxer, iconv locale probing, curl .netrc
 * and IPv6 zone ids, OpenSSL DTLS/async/DSO). The implementations are either
 * correct (time conversion, pipe2) or fail cleanly with ENOSYS-style results.
 */

#include "trace.hpp"

#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <string>
#include <unistd.h>

// libc++'s documented, user-overridable hook for hardening failures (normally
// supplied by the libc++ runtime library, which this project does not link).
// Logs the message so a console run shows exactly which check failed.
[[noreturn]] void std::__libcpp_verbose_abort(const char *format, ...)
{
    char message[400];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof message, format, args);
    va_end(args);
    trace("STOPPED: libc++ check failed: %s", message);
    for (;;)
        (void)::sleep(1);
}

// libc++ declares std::string's members `extern template` and expects them
// from its runtime library. Instantiate them here instead; the version script
// keeps them local to the executable.
template class std::basic_string<char>;
template std::string std::operator+
    <char, std::char_traits<char>, std::allocator<char>>(const char *, const std::string &);

extern "C"
{
    int sceKernelUsleep(unsigned microseconds);

    // ---- time (UTC only; the console's local zone is not consulted) --------
    struct tm *gmtime_r(const time_t *clock, struct tm *out)
    {
        if (clock == nullptr || out == nullptr)
            return nullptr;
        std::int64_t t = static_cast<std::int64_t>(*clock);
        std::int64_t days = t / 86400;
        std::int64_t rem = t % 86400;
        if (rem < 0)
        {
            rem += 86400;
            --days;
        }
        out->tm_hour = static_cast<int>(rem / 3600);
        out->tm_min = static_cast<int>(rem % 3600 / 60);
        out->tm_sec = static_cast<int>(rem % 60);
        out->tm_wday = static_cast<int>(((days % 7) + 11) % 7); // 1970-01-01 was a Thursday
        // Civil-from-days (Howard Hinnant's algorithm).
        const std::int64_t z = days + 719468;
        const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        const std::int64_t doe = z - era * 146097;
        const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        std::int64_t year = yoe + era * 400;
        const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const std::int64_t mp = (5 * doy + 2) / 153;
        const std::int64_t mday = doy - (153 * mp + 2) / 5 + 1;
        const std::int64_t month = mp < 10 ? mp + 3 : mp - 9;
        if (month <= 2)
            ++year;
        out->tm_year = static_cast<int>(year - 1900);
        out->tm_mon = static_cast<int>(month - 1);
        out->tm_mday = static_cast<int>(mday);
        const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        static const int before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
        out->tm_yday = before[month - 1] + static_cast<int>(mday) - 1 + (leap && month > 2 ? 1 : 0);
        out->tm_isdst = 0;
        return out;
    }

    struct tm *localtime_r(const time_t *clock, struct tm *out)
    {
        return gmtime_r(clock, out);
    }

    // ---- pipes ---------------------------------------------------------------
    int pipe2(int fds[2], int flags)
    {
        if (pipe(fds) != 0)
            return -1;
        for (int i = 0; i < 2; ++i)
        {
            if (flags & O_NONBLOCK)
            {
                const int fl = fcntl(fds[i], F_GETFL, 0);
                if (fl >= 0)
                    (void)fcntl(fds[i], F_SETFL, fl | O_NONBLOCK);
            }
            if (flags & O_CLOEXEC)
                (void)fcntl(fds[i], F_SETFD, FD_CLOEXEC);
        }
        return 0;
    }

    // ---- unsupported networking extras -----------------------------------------
    unsigned int if_nametoindex(const char *)
    {
        return 0;
    }
    int sendmmsg(int, void *, unsigned int, int)
    {
        errno = ENOSYS;
        return -1;
    }
    int recvmmsg(int, void *, unsigned int, int, void *)
    {
        errno = ENOSYS;
        return -1;
    }

    // ---- users, locales, dynamic loading -----------------------------------------
    int getpwuid_r(unsigned int, void *, char *, std::size_t, void **result)
    {
        if (result != nullptr)
            *result = nullptr;
        return ENOENT;
    }
    char *nl_langinfo(int)
    {
        static char codeset[] = "US-ASCII";
        return codeset;
    }
    int ___mb_cur_max(void)
    {
        return 1;
    }
    int dladdr(const void *, void *)
    {
        return 0;
    }

    // ---- zstd tracing hooks (weak in zstd; the SELF converter needs them defined) --
    unsigned long long ZSTD_trace_compress_begin(const void *)
    {
        return 0; // 0 = tracing disabled for this call
    }
    void ZSTD_trace_compress_end(unsigned long long, const void *)
    {
    }
    unsigned long long ZSTD_trace_decompress_begin(const void *)
    {
        return 0;
    }
    void ZSTD_trace_decompress_end(unsigned long long, const void *)
    {
    }

    // ---- traps for paths that must never run -------------------------------------
    [[noreturn]] static void stop_here() noexcept
    {
        for (;;)
            (void)sceKernelUsleep(1000000);
    }
    [[noreturn]] void __assert(const char *function, const char *file, int line,
                               const char *condition)
    {
        trace("STOPPED: assertion failed: %s (%s:%d) \"%s\"", function ? function : "?",
              file ? file : "?", line, condition ? condition : "?");
        stop_here();
    }
    // OpenSSL's async fibres only; Stackfall never starts an async job.
    int _setjmp(void *)
    {
        return 0;
    }
    [[noreturn]] void _longjmp(void *, int)
    {
        trace("STOPPED: OpenSSL async fibre longjmp (should never run)");
        stop_here();
    }
}
