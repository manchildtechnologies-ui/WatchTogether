/*
 * Watch Together - the room, served from the host's PS5 over HTTP.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 *   GET  /                       the page for phones and PCs
 *   POST /api/join               {"key","name","kind","pic","photo"} -> {"token", "state"}
 *   GET  /api/state?t=&since=    answers when the room changes, or after 15 s
 *   POST /api/cmd?t=             one command (see Room::command)
 *   GET  /over.jpg               shown when the host closes the room
 *   GET  /avatars.jpg            the gallery of pictures to choose from
 *   GET  /photo/<number>?t=      a friend's own picture
 *   GET  /api/time?t=            the room clock
 *   GET  /api/search?t=&q=       YouTube search, done by the host's PS5
 *   POST /api/open?t=           {"url"}: a link to a video file -> {"id","title","by","size"}
 *   GET  /media/<number>?t=     that file, or one from the host's network folders (ranges)
 *   POST /api/leave?t=
 *
 * On a PS5 an app may not accept connections itself; there friends arrive
 * through helper/gateway.c, over connections this server opens to it.
 *
 * One thread owns the room and every socket, so the room needs no locking.
 * Searches run on a second thread because they wait on the internet.
 */
#pragma once

#include "gateway.hpp"
#include "room.hpp"
#include "util.hpp"

#include <atomic>
#include <string>
#include <vector>

namespace wt
{
class RoomServer
{
  public:
    // Returns a JSON array of results, or empty with an error.
    using Search = std::string (*)(const std::string &query, std::string &error);

    ~RoomServer()
    {
        stop();
    }
    // Tries port_base upwards. `page` is the HTML for browsers.
    bool start(std::string key, std::string page, Search search,
               bool loopback_only = false);
    void stop();
    void set_gallery(std::string jpeg) // before start()
    {
        gallery_ = std::move(jpeg);
    }
    void set_over(std::string jpeg) // before start()
    {
        over_ = std::move(jpeg);
    }
    // Why start() failed, or empty.
    const std::string &problem() const
    {
        return gateway_.problem();
    }
    int port() const
    {
        return port_;
    }
    // Only the host's own app gets this; it is what makes a member the host.
    const std::string &host_secret() const
    {
        return host_secret_;
    }

  private:
    struct Conn
    {
        int fd = -1;
        std::string in;
        std::string out;
        std::size_t sent = 0;
        std::int64_t opened = 0;
        std::int64_t deadline = 0; // for a waiting /api/state
        int waiting_member = 0;
        int since = 0;
        int search = 0; // id of the search it waits for
        int file = 0;   // the file it is being sent
        std::int64_t at = 0, end = 0; // what is left of that
        std::int64_t moved = 0;       // when bytes last went out
        bool spare = false; // to the gateway, no friend on it yet
        bool done = false; // reply ready; close once it is sent
    };
    struct SearchJob
    {
        int id = 0;
        std::string query;
        std::string reply;
        int status = 0; // 0 while running
        bool link = false;    // query is a link to open
        bool trusted = false; // and from the host, so it may lead into the home
    };

    static void *thread_entry(void *self);
    static void *search_entry(void *self);
    void run();
    void run_search();
    bool open_listener(int port);
    void keep_spares(std::int64_t now);
    void handle(Conn &c);
    void send_file(Conn &c, std::string_view head, int number, std::int64_t now);
    void pump(Conn &c, std::int64_t now);
    void respond(Conn &c, int status, std::string_view type, std::string_view body,
                 bool keep = false); // keep: browsers may hold on to it
    void json(Conn &c, int status, std::string_view body)
    {
        respond(c, status, "application/json", body);
    }

    Room room_;
    std::string key_;
    std::string page_;
    std::string gallery_, over_;
    std::string host_secret_;
    Search search_ = nullptr;
    int listen_fd_ = -1;
    Gateway gateway_;
    bool use_gateway_ = false;
    std::int64_t retry_spare_ = 0;
    int port_ = 0;
    bool loopback_ = false;
    std::vector<Conn> conns_;
    std::int64_t fail_window_ = 0;
    int fails_ = 0;
    std::atomic<bool> stop_{false};
    Thread thread_;
    Thread search_thread_;
    Mutex search_lock_;
    std::vector<SearchJob> searches_;
    int next_search_ = 1;
};
} // namespace wt
