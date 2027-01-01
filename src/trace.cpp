/*
 * Watch Together (from Stackfall) - step log for console runs.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "trace.hpp"

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
int log_fd = -1;
pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
timespec start_time{};
} // namespace

extern "C" void trace_open(void)
{
    (void)mkdir("/data/watch-together", 0777);
    log_fd = open("/data/watch-together/log.txt", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    clock_gettime(CLOCK_MONOTONIC, &start_time);
}

extern "C" void trace(const char *format, ...)
{
    if (log_fd < 0)
        return;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const long ms = (now.tv_sec - start_time.tv_sec) * 1000 +
                    (now.tv_nsec - start_time.tv_nsec) / 1000000;
    char line[512];
    int n = std::snprintf(line, sizeof line, "[%7ld ms] ", ms);
    va_list args;
    va_start(args, format);
    const int body = std::vsnprintf(line + n, sizeof line - static_cast<std::size_t>(n) - 1,
                                    format, args);
    va_end(args);
    n = body < 0 ? n : n + body;
    if (n > static_cast<int>(sizeof line) - 2)
        n = static_cast<int>(sizeof line) - 2;
    line[n++] = '\n';
    pthread_mutex_lock(&log_lock);
    (void)write(log_fd, line, static_cast<std::size_t>(n));
    pthread_mutex_unlock(&log_lock);
}
