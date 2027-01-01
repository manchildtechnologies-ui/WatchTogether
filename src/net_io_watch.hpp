/*
 * Watch Together (from Stackfall) - a breadcrumb of the most recent low-level network syscall.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * v10 on console: search hangs with no further step log line, meaning the
 * search thread is blocked inside a system call and can never log anything
 * itself. net_compat.cpp's read()/write()/close() wrappers record the last
 * such call here (lock-free, no syscalls beyond clock_gettime); main.cpp's
 * draw() — which keeps running on the render thread even while the search
 * thread is stuck — reads it and logs a "WATCHDOG" line periodically. That
 * reveals exactly which call the thread is frozen inside.
 */

#pragma once

#include <atomic>
#include <cstdint>

namespace netio
{
extern std::atomic<const char *> step; // a string literal naming the last call; never freed
extern std::atomic<std::int64_t> time_us; // CLOCK_MONOTONIC time it was recorded

void mark(const char *name) noexcept;
} // namespace netio
