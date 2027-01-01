/*
 * Watch Together - video files from a link or a network folder, passed on to everyone.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The host's PS5 opens the file and holds the parts being watched in one shared
 * window of 1 MiB blocks, so the file is read about once however many watch. The host's
 * own player takes blocks from here directly; everyone else gets them from
 * RoomServer as /media/<number>, which behaves like a file on a web server.
 */
#pragma once

#include "util.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wt
{
struct SmbPlace // a computer or disk station with shared folders
{
    std::string server;
    std::string path; // where browsing starts: "" or "share/folder"
    std::string user; // empty: guest
    std::string password;
    bool remember = false; // keep the password in the settings
};

struct MediaFile
{
    std::string title;
    std::string from;   // "example.com" or "Folder on NAS"
    std::string url;    // of a link, after redirects; empty for a network folder
    std::string link;   // as it was given
    bool public_only = false; // came from a friend: may not lead into the host's home
    SmbPlace place;
    std::string path; // share/folder/file
    std::int64_t size = 0;
};

class Media
{
  public:
    static constexpr std::int64_t block = 1024 * 1024;

    ~Media()
    {
        stop();
    }
    bool start(); // when a room opens
    void stop();  // forgets every file
    int add(const MediaFile &file); // its number, 0 when there are too many
    bool get(int number, MediaFile &out);

    enum class Got
    {
        some,
        wait, // on its way, ask again
        bad,
    };
    // Copies what is there without waiting, and starts fetching what follows.
    Got copy(int number, std::int64_t offset, char *out, std::size_t max, std::size_t &got);
    // One piece within a block, waiting for it. For the host's own player.
    bool fetch(int number, std::int64_t offset, std::uint8_t *out, std::size_t bytes,
               const std::atomic<bool> &stop, std::string &error);

  private:
    enum class Step
    {
        empty,
        wanted,
        loading,
        ready,
        failed,
    };
    struct Slot
    {
        int file = 0;
        std::int64_t index = 0;
        Step step = Step::empty;
        std::int64_t used = 0; // when someone last wanted it
        std::int64_t asked = 0;
        int tries = 0;
        std::uint8_t *data = nullptr;
    };
    static void *entry(void *self);
    void run();
    Slot *want(int file, std::int64_t index, std::int64_t now); // lock held
    std::vector<MediaFile> files_;
    std::vector<Slot> slots_;
    std::uint8_t *memory_ = nullptr;
    std::string error_;
    int first_ = 1; // number of files_[0]; never used twice, so old links stay dead
    Mutex lock_;
    std::atomic<bool> stop_{true};
    Thread threads_[3];
};

Media &media(); // the one of this room

// "file:12" <-> 12; 0 for anything else.
int media_number(std::string_view id);
std::string media_id(int number);
std::string size_text(std::int64_t bytes); // 1.4 GB
bool is_video_file(std::string_view name);
const char *media_type(std::string_view name); // for browsers
} // namespace wt
