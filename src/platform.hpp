/*
 * Watch Together - everything the app needs from the machine it runs on.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * platform_ps5.cpp is the console; tests/platform_host.cpp stands in for it on
 * a PC, so the same app code can be run and looked at without a console.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace wt
{
std::string asset_path(const char *name); // read-only files shipped with the app
std::string data_path(const char *name);  // settings and logs
bool read_file(const std::string &path, std::string &out, std::size_t max_bytes);
bool write_file(const std::string &path, const std::string &text);
std::string user_name();
std::string user_picture(); // the file with this console user's own picture, or empty

// 48 kHz stereo S16. audio_write takes exactly audio_grain frames and blocks
// until the device wants more, which is what paces playback.
constexpr int audio_rate = 48000;
constexpr int audio_grain = 256;
constexpr std::int64_t audio_latency_us = 2LL * audio_grain * 1000000 / audio_rate;
int audio_open();
void audio_write(int port, const std::int16_t *samples);
void audio_close(int port);
// Large long-lived buffers (video frames, stream windows). Never freed.
void *big_alloc(std::size_t bytes);
std::size_t big_free_space(); // the largest piece big_alloc can still give
void keep_awake(); // no dimming or rest mode while a video plays
} // namespace wt
