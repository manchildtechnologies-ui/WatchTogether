/*
 * Watch Together (from Stackfall) - step log for console runs: /data/watch-together/log.txt
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Truncated at each launch. Each line is written straight to the file (no
 * buffering) so the last line survives a crash. Thread-safe.
 */

#pragma once

#ifdef __cplusplus
extern "C"
{
#endif
    void trace_open(void);
    void trace(const char *format, ...) __attribute__((format(printf, 1, 2)));
#ifdef __cplusplus
}
#endif
