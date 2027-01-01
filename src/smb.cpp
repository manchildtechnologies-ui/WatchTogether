/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "smb.hpp"

#include "http.hpp"
#include "room_code.hpp"
#include "trace.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

extern "C"
{
// clang-format off
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>
#ifndef WT_SMB_FROM_SOURCE
#include <smb2/libsmb2-dcerpc.h>
#include <smb2/libsmb2-raw.h>
#include <smb2/libsmb2-dcerpc-srvsvc.h>
#endif
// clang-format on
}

namespace wt
{
namespace
{
constexpr int seconds = 12;

// The PC tests use a server on another port.
#ifdef WT_SMB_FROM_SOURCE
constexpr int smb_port = 44545;
#else
constexpr int smb_port = 445;
#endif

// Finds the computer and sees whether it answers at all, so that a wrong address is told apart
// from a wrong password, and quickly.
bool reach(const std::string &server, std::string &ip, const std::atomic<bool> &stop,
           std::string &error)
{
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *found = nullptr;
    if (getaddrinfo(server.c_str(), nullptr, &hints, &found) != 0 || found == nullptr)
    {
        error = "Could not find “" + server + "”. Try its IP address, such as 192.168.1.20.";
        return false;
    }
    sockaddr_in to = *reinterpret_cast<const sockaddr_in *>(found->ai_addr);
    freeaddrinfo(found);
    to.sin_port = htons(static_cast<std::uint16_t>(smb_port));
    ip = ip_text(ntohl(to.sin_addr.s_addr));
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        error = "No connection could be opened";
        return false;
    }
    set_nonblocking(fd);
    bool ok = ::connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) == 0;
    if (!ok && (errno == EINPROGRESS || errno == EWOULDBLOCK || errno == EAGAIN))
        for (int i = 0; i < 50 && !ok && !stop.load(); ++i)
        {
            pollfd p{fd, POLLOUT, 0};
            if (poll(&p, 1, 100) > 0)
            {
                int why = 0;
                socklen_t size = sizeof why;
                ok = getsockopt(fd, SOL_SOCKET, SO_ERROR, &why, &size) == 0 && why == 0;
                break;
            }
        }
    ::close(fd);
    if (!ok)
        error = "“" + server + "” does not answer. Is it on, and does it share folders?";
    return ok;
}

bool less(const std::string &a, const std::string &b)
{
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? c + 32 : static_cast<int>(static_cast<unsigned char>(c)); };
    std::size_t i = 0, k = 0;
    while (i < a.size() && k < b.size())
    {
        // Episode 2 before episode 10.
        if (a[i] >= '0' && a[i] <= '9' && b[k] >= '0' && b[k] <= '9')
        {
            std::uint64_t x = 0, y = 0;
            for (; i < a.size() && a[i] >= '0' && a[i] <= '9'; ++i)
                x = x * 10 + static_cast<std::uint64_t>(a[i] - '0');
            for (; k < b.size() && b[k] >= '0' && b[k] <= '9'; ++k)
                y = y * 10 + static_cast<std::uint64_t>(b[k] - '0');
            if (x != y)
                return x < y;
            continue;
        }
        if (low(a[i]) != low(b[k]))
            return low(a[i]) < low(b[k]);
        ++i;
        ++k;
    }
    return a.size() - i < b.size() - k;
}

void split(const std::string &path, std::string &share, std::string &rest)
{
    const std::size_t at = path.find('/');
    share = path.substr(0, at);
    rest = at == std::string::npos ? std::string{} : path.substr(at + 1);
}
} // namespace

bool parse_smb_address(std::string_view text, SmbPlace &out)
{
    std::string s;
    for (const char c : text)
        s += c == '\\' ? '/' : c;
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    if (const std::size_t at = s.find("://"); at != std::string::npos)
        s.erase(0, at + 3);
    std::string clean;
    for (const char c : s) // no doubled or outer slashes
        if (c != '/' || (!clean.empty() && clean.back() != '/'))
            clean += c;
    while (!clean.empty() && clean.back() == '/')
        clean.pop_back();
    const std::size_t at = clean.find('/');
    out.server = clean.substr(0, at);
    out.path = at == std::string::npos ? std::string{} : clean.substr(at + 1);
    return !out.server.empty() && out.server.find(' ') == std::string::npos;
}

struct SmbClient::Reply
{
    bool done = false;
    int status = 0;
    void *data = nullptr;
    std::string *why = nullptr;
};

void SmbClient::answered(smb2_context *smb, int status, void *data, void *reply)
{
    auto *r = static_cast<Reply *>(reply);
    r->done = true;
    r->status = status;
    r->data = data;
    if (status != 0 && r->why != nullptr) // later calls may overwrite it
        *r->why = smb2_get_error(smb);
}

bool SmbClient::fail(std::string &error, const char *step)
{
    const std::string why = !why_.empty() ? why_ : smb_ != nullptr ? smb2_get_error(smb_) : "";
    why_.clear();
    trace("smb: %s failed: %s", step, why.c_str());
    const auto has = [&](const char *word) { return why.find(word) != std::string::npos; };
    login_refused_ = has("LOGON_FAILURE") || has("ACCOUNT_RESTRICTION") || has("ACCOUNT_DISABLED") ||
                     has("PASSWORD_EXPIRED") || has("WRONG_PASSWORD");
    if (login_refused_)
        error = "The user name or password is not right";
    else if (has("ACCESS_DENIED"))
        error = "This user may not open that folder";
    else if (has("BAD_NETWORK_NAME"))
        error = "There is no shared folder with that name";
    else if (has("NOT_FOUND") || has("NO_SUCH_FILE"))
        error = "It is not there any more";
    else
        error = "The connection to the shared folder failed";
    // A context that failed in the middle of something must not be used again.
    close();
    return false;
}

bool SmbClient::wait(Reply &reply, int queued, const std::atomic<bool> &stop, std::string &error,
                     int most)
{
    if (queued < 0)
        return fail(error, "asking");
    why_.clear();
    reply.why = &why_;
    const std::int64_t end = mono_ms() + most * 1000;
    int prepared = -1;
    while (!reply.done)
    {
        const int fd = static_cast<int>(smb2_get_fd(smb_));
        if (fd >= 0 && fd != prepared)
        {
            set_nonblocking(fd); // the library's own try does nothing in a PS5 app
            prepared = fd;
        }
        if (stop.load() || mono_ms() > end || fd < 0)
        {
            const bool wanted = stop.load();
            if (!wanted)
                trace("smb: no answer");
            close(); // calls answered() for what is still open, while `reply` exists
            error = wanted ? "" : "The shared folder did not answer";
            return false;
        }
        pollfd p{fd, static_cast<short>(smb2_which_events(smb_)), 0};
        if (poll(&p, 1, 50) < 0 && errno != EINTR)
            return fail(error, "waiting");
        if (p.revents != 0 && smb2_service(smb_, p.revents) < 0 && !reply.done)
            return fail(error, "talking");
    }
    return true;
}

void SmbClient::close()
{
    // Without goodbyes: they would mean waiting, and closing the connection says enough.
    if (smb_ != nullptr)
    {
        smb2_context *old = smb_;
        smb2fh *file = file_;
        smb_ = nullptr;
        file_ = nullptr;
        smb2_destroy_context(old); // frees the open file too
        (void)file;
    }
}

bool SmbClient::connect(const SmbPlace &place, const std::string &share,
                        const std::atomic<bool> &stop, std::string &error)
{
    close();
    login_refused_ = false;
    std::string ip;
    if (!reach(place.server, ip, stop, error))
        return false;
    smb_ = smb2_init_context();
    if (smb_ == nullptr)
    {
        error = "Out of memory";
        return false;
    }
    smb2_set_timeout(smb_, seconds);
    smb2_set_version(smb_, SMB2_VERSION_ANY);
    smb2_set_security_mode(smb_, SMB2_NEGOTIATE_SIGNING_ENABLED);
    std::string user = place.user.empty() ? "Guest" : place.user;
    // DOMAIN\user
    if (const std::size_t at = user.find('\\'); at != std::string::npos)
    {
        smb2_set_domain(smb_, user.substr(0, at).c_str());
        user.erase(0, at + 1);
    }
    smb2_set_user(smb_, user.c_str());
    smb2_set_password(smb_, place.password.c_str());
#ifdef WT_SMB_FROM_SOURCE
    ip += ":" + num(smb_port);
#endif
    Reply r;
    if (!wait(r, smb2_connect_share_async(smb_, ip.c_str(), share.c_str(), user.c_str(), answered, &r),
              stop, error, seconds))
        return false;
    if (r.status < 0)
        return fail(error, "connecting");
    max_read_ = static_cast<int>(smb2_get_max_read_size(smb_));
    if (max_read_ < 4096 || max_read_ > 1024 * 1024)
        max_read_ = max_read_ < 4096 ? 65536 : 1024 * 1024;
    trace("smb: connected, reads of %d KB", max_read_ / 1024);
    return true;
}

bool SmbClient::list(const SmbPlace &place, const std::string &path, std::vector<SmbEntry> &out,
                     const std::atomic<bool> &stop, std::string &error)
{
    out.clear();
    std::string share, folder;
    split(path, share, folder);
    if (!connect(place, share.empty() ? "IPC$" : share, stop, error))
        return false;
    Reply r;
    if (share.empty())
    {
#ifndef WT_SMB_FROM_SOURCE
        const bool asked =
            wait(r, smb2_share_enum_async(smb_, SHARE_INFO_1, answered, &r), stop, error, seconds);
        if (!asked || r.status != 0 || r.data == nullptr)
        {
            if (asked)
                (void)fail(error, "listing the shares");
            // Guests are often not told, though they may open a folder they can name.
            error = "This computer did not list its folders. Add it with the folder's name, such as " +
                    place.server + "/films";
            return false;
        }
        auto *reply = static_cast<srvsvc_NetrShareEnum_rep *>(r.data);
        const srvsvc_SHARE_INFO_1_CONTAINER &all = reply->ses.ShareInfo.Level1;
        for (std::uint32_t i = 0; all.Buffer != nullptr && i < all.EntriesRead; ++i)
        {
            const srvsvc_SHARE_INFO_1 &s = all.Buffer->share_info_1[i];
            // Real folders only, and not the hidden ones such as C$.
            if ((s.type & 3) == 0 && (s.type & 0x80000000U) == 0 && s.netname.utf8 != nullptr)
                out.push_back({s.netname.utf8, true, 0});
        }
        smb2_free_data(smb_, r.data);
#else
        error = "Not in the PC test";
        return false;
#endif
    }
    else
    {
        if (!wait(r, smb2_opendir_async(smb_, folder.c_str(), answered, &r), stop, error, seconds))
            return false;
        auto *dir = static_cast<smb2dir *>(r.data);
        if (r.status < 0 || dir == nullptr)
            return fail(error, "opening the folder");
        while (const smb2dirent *e = smb2_readdir(smb_, dir))
        {
            const std::string name = e->name != nullptr ? e->name : "";
            const bool is_folder = e->st.smb2_type == SMB2_TYPE_DIRECTORY;
            if (name.empty() || name[0] == '.' || name[0] == '$' || name == "System Volume Information" ||
                (!is_folder && !is_video_file(name)) || out.size() >= 3000)
                continue;
            out.push_back({name, is_folder, static_cast<std::int64_t>(e->st.smb2_size)});
        }
        smb2_closedir(smb_, dir);
    }
    close();
    std::sort(out.begin(), out.end(), [](const SmbEntry &a, const SmbEntry &b) {
        return a.folder != b.folder ? a.folder : less(a.name, b.name);
    });
    return true;
}

bool SmbClient::open(const SmbPlace &place, const std::string &path, std::int64_t &size,
                     const std::atomic<bool> &stop, std::string &error)
{
    std::string share, file;
    split(path, share, file);
    if (!connect(place, share, stop, error))
        return false;
    Reply r;
    if (!wait(r, smb2_open_async(smb_, file.c_str(), O_RDONLY, answered, &r), stop, error, seconds))
        return false;
    if (r.status < 0 || r.data == nullptr)
        return fail(error, "opening the file");
    file_ = static_cast<smb2fh *>(r.data);
    smb2_stat_64 st{};
    Reply s;
    if (!wait(s, smb2_fstat_async(smb_, file_, &st, answered, &s), stop, error, seconds))
        return false;
    if (s.status < 0)
        return fail(error, "reading the size");
    size = static_cast<std::int64_t>(st.smb2_size);
    return true;
}

bool SmbClient::read(std::int64_t offset, std::uint8_t *out, int bytes, const std::atomic<bool> &stop,
                     std::string &error)
{
    while (bytes > 0)
    {
        if (file_ == nullptr)
            return false;
        Reply r;
        const int want = bytes < max_read_ ? bytes : max_read_;
        if (!wait(r,
                  smb2_pread_async(smb_, file_, out, static_cast<std::uint32_t>(want),
                                   static_cast<std::uint64_t>(offset), answered, &r),
                  stop, error, seconds))
            return false;
        if (r.status <= 0)
            return fail(error, "reading");
        out += r.status;
        offset += r.status;
        bytes -= r.status;
    }
    return true;
}
} // namespace wt
