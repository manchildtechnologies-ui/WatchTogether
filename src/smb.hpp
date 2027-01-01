/*
 * Watch Together - reads files from shared folders (SMB 2 and 3), with libsmb2.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "media.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct smb2_context;
struct smb2fh;

namespace wt
{
struct SmbEntry
{
    std::string name;
    bool folder = false;
    std::int64_t size = 0;
};

// One connection. Every call waits, but gives up as soon as `stop` is set.
class SmbClient
{
  public:
    SmbClient() = default;
    SmbClient(const SmbClient &) = delete;
    SmbClient &operator=(const SmbClient &) = delete;
    ~SmbClient()
    {
        close();
    }
    // What is in "share/folder", or the shares themselves for "". Folders first, by name.
    bool list(const SmbPlace &place, const std::string &path, std::vector<SmbEntry> &out,
              const std::atomic<bool> &stop, std::string &error);
    bool open(const SmbPlace &place, const std::string &path, std::int64_t &size,
              const std::atomic<bool> &stop, std::string &error);
    bool read(std::int64_t offset, std::uint8_t *out, int bytes, const std::atomic<bool> &stop,
              std::string &error);
    bool is_open() const
    {
        return file_ != nullptr;
    }
    void close();
    bool login_refused() const // the last failure was about the name or password
    {
        return login_refused_;
    }

  private:
    struct Reply;
    static void answered(smb2_context *smb, int status, void *data, void *reply);
    bool connect(const SmbPlace &place, const std::string &share, const std::atomic<bool> &stop,
                 std::string &error);
    bool wait(Reply &reply, int queued, const std::atomic<bool> &stop, std::string &error,
              int seconds);
    bool fail(std::string &error, const char *step);
    smb2_context *smb_ = nullptr;
    smb2fh *file_ = nullptr;
    int max_read_ = 0;
    std::string why_; // the library's words for the last failure
    bool login_refused_ = false;
};

// "smb://nas/films/new", "\\nas\films" or "192.168.1.20" -> server and path.
bool parse_smb_address(std::string_view text, SmbPlace &out);
} // namespace wt
