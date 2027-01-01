/*
 * Watch Together - the front door of a room.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A PS5 app may not accept network connections, but a program started by the
 * payload loader may. The app sends this program to the loader (loopback port
 * 9021), which starts it with that connection as standard input and output:
 *
 *   app:  WT1 <first port> <how many ports to try> <secret: 32 characters>\n
 *   here: WT1 OK <port for friends> <port for the app>\n   or   WT1 ERR <errno>\n
 *
 * The app keeps a few connections open to its port (this PS5 only, secret
 * first). Each friend who connects is joined to one of them and the bytes are
 * passed on unread. When the app closes its end, or stops for any reason, this
 * program ends. It touches no files and nothing else on the console.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum
{
    max_pairs = 56,
    max_spare = 24, /* the app's connections nobody uses yet */
    max_friends_waiting = 24,
    secret_size = 32,
    block = 16384,
};

typedef struct
{
    int from, to; /* set by the pair */
    int size, sent;
    char data[block];
} Way;

typedef struct
{
    int friend_fd, app_fd;
    Way to_app, to_friend;
} Pair;

typedef struct
{
    int fd;
    long since;
    int have; /* bytes of the secret read so far */
    char secret[secret_size];
} Waiting;

static Pair pairs[max_pairs];
static Waiting spare[max_spare], friends[max_friends_waiting];
static char secret[secret_size + 1];

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void quick(int fd)
{
    const int on = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

static int listen_on(unsigned address, int port)
{
    struct sockaddr_in at;
    const int on = 1;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    int why;
    if (fd < 0)
        return -1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    memset(&at, 0, sizeof at);
    at.sin_family = AF_INET;
    at.sin_port = htons((unsigned short)port);
    at.sin_addr.s_addr = htonl(address);
    if (bind(fd, (struct sockaddr *)&at, sizeof at) != 0 || listen(fd, 16) != 0)
    {
        why = errno;
        close(fd);
        errno = why;
        return -1;
    }
    quick(fd);
    return fd;
}

static int port_of(int fd)
{
    struct sockaddr_in at;
    socklen_t size = sizeof at;
    return getsockname(fd, (struct sockaddr *)&at, &size) == 0 ? ntohs(at.sin_port) : 0;
}

static void say(const char *text)
{
    (void)!write(STDOUT_FILENO, text, strlen(text));
}

static int again(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

/* Moves what can be moved. Returns 0 when the connection is over. */
static int move(Way *w)
{
    for (;;)
    {
        ssize_t n;
        if (w->sent < w->size)
        {
            n = send(w->to, w->data + w->sent, (size_t)(w->size - w->sent), 0);
            if (n < 0)
                return again();
            w->sent += (int)n;
            if (w->sent < w->size)
                return 1;
        }
        w->size = w->sent = 0;
        n = recv(w->from, w->data, block, 0);
        if (n < 0)
            return again();
        if (n == 0)
            return 0;
        w->size = (int)n;
    }
}

static void end_pair(Pair *p)
{
    close(p->friend_fd);
    close(p->app_fd);
    p->friend_fd = p->app_fd = -1;
}

static void take_all(int listener, Waiting *list, int count, long now)
{
    for (;;)
    {
        int i = 0;
        const int fd = accept(listener, NULL, NULL);
        if (fd < 0)
            return;
        while (i < count && list[i].fd >= 0)
            ++i;
        if (i == count)
        {
            close(fd);
            continue;
        }
        quick(fd);
        list[i].fd = fd;
        list[i].since = now;
        list[i].have = 0;
    }
}

/* Reads the secret of one of the app's connections. */
static void check_secret(Waiting *s, long now)
{
    char extra;
    ssize_t n;
    if (s->have < secret_size)
    {
        n = recv(s->fd, s->secret + s->have, (size_t)(secret_size - s->have), 0);
        if (n > 0)
            s->have += (int)n;
        if (n == 0 || (n < 0 && !again()) || (s->have < secret_size && now - s->since > 5000) ||
            (s->have == secret_size && memcmp(s->secret, secret, secret_size) != 0))
        {
            close(s->fd);
            s->fd = -1;
        }
        return;
    }
    n = recv(s->fd, &extra, 1, MSG_PEEK); /* has the app hung up? */
    if (n == 0 || (n < 0 && !again()))
    {
        close(s->fd);
        s->fd = -1;
    }
}

static void join_friends(long now)
{
    int f, s, p;
    for (;;)
    {
        for (f = -1, s = 0; s < max_friends_waiting; ++s) /* longest waiting first */
            if (friends[s].fd >= 0 && (f < 0 || friends[s].since < friends[f].since))
                f = s;
        if (f < 0)
            return;
        if (now - friends[f].since > 10000)
        {
            close(friends[f].fd);
            friends[f].fd = -1;
            continue;
        }
        for (s = 0; s < max_spare && (spare[s].fd < 0 || spare[s].have < secret_size); ++s)
            ;
        for (p = 0; p < max_pairs && pairs[p].friend_fd >= 0; ++p)
            ;
        if (s == max_spare || p == max_pairs)
            return;
        pairs[p].friend_fd = pairs[p].to_app.from = pairs[p].to_friend.to = friends[f].fd;
        pairs[p].app_fd = pairs[p].to_app.to = pairs[p].to_friend.from = spare[s].fd;
        pairs[p].to_app.size = pairs[p].to_app.sent = 0;
        pairs[p].to_friend.size = pairs[p].to_friend.sent = 0;
        friends[f].fd = spare[s].fd = -1;
    }
}

static int read_order(int *first, int *count)
{
    char line[96];
    size_t n = 0;
    const long until = now_ms() + 10000;
    struct pollfd p = {STDIN_FILENO, POLLIN, 0};
    while (now_ms() < until)
    {
        if (poll(&p, 1, 200) <= 0)
            continue;
        if (read(STDIN_FILENO, line + n, 1) != 1)
            return 0;
        if (line[n] == '\n')
        {
            line[n] = 0;
            return sscanf(line, "WT1 %d %d %32s", first, count, secret) == 3 &&
                   strlen(secret) == secret_size && *first > 1023 && *count > 0 && *count <= 64 &&
                   *first + *count <= 65536;
        }
        if (++n == sizeof line)
            return 0;
    }
    return 0;
}

int main(void)
{
    static struct pollfd polls[3 + max_spare + max_friends_waiting + max_pairs * 2];
    char text[64];
    int first = 0, count = 0, lan = -1, app = -1, i, port;
    long end_at = 0, retry = 0;

    signal(SIGPIPE, SIG_IGN);
    for (i = 0; i < max_pairs; ++i)
        pairs[i].friend_fd = pairs[i].app_fd = -1;
    for (i = 0; i < max_spare; ++i)
        spare[i].fd = -1;
    for (i = 0; i < max_friends_waiting; ++i)
        friends[i].fd = -1;

    if (!read_order(&first, &count))
        return 1;
    app = listen_on(INADDR_LOOPBACK, 0);
    for (i = 0; app >= 0 && i < count && lan < 0; ++i)
        lan = listen_on(INADDR_ANY, first + i);
    if (lan < 0)
    {
        snprintf(text, sizeof text, "WT1 ERR %d\n", errno);
        say(text);
        return 1;
    }
    port = port_of(lan);
    snprintf(text, sizeof text, "WT1 OK %d %d\n", port, port_of(app));
    say(text);
    quick(STDIN_FILENO);

    for (;;)
    {
        int n = 0, busy = 0;
        long now = now_ms();
        if (end_at != 0 && now > end_at)
            break;
        if (lan < 0 && now >= retry)
        {
            lan = listen_on(INADDR_ANY, port); /* rest mode closes it */
            retry = now + 1000;
        }
#define WATCH(FD, EVENTS)                                                                          \
    (polls[n].fd = (FD), polls[n].events = (short)(EVENTS), polls[n].revents = 0, ++n)
        WATCH(end_at == 0 ? STDIN_FILENO : -1, POLLIN);
        WATCH(lan, POLLIN);
        WATCH(app, POLLIN);
        for (i = 0; i < max_spare; ++i)
            if (spare[i].fd >= 0)
                WATCH(spare[i].fd, POLLIN);
        for (i = 0; i < max_pairs; ++i)
            if (pairs[i].friend_fd >= 0)
            {
                const Way *a = &pairs[i].to_app, *f = &pairs[i].to_friend;
                busy = 1;
                WATCH(pairs[i].friend_fd, (a->size == 0 ? POLLIN : 0) | (f->size > 0 ? POLLOUT : 0));
                WATCH(pairs[i].app_fd, (f->size == 0 ? POLLIN : 0) | (a->size > 0 ? POLLOUT : 0));
            }
        if (end_at != 0 && !busy)
            break;
        if (poll(polls, (nfds_t)n, 50) < 0 && errno != EINTR)
            break;
        now = now_ms();

        if (polls[0].revents != 0)
        {
            const ssize_t got = read(STDIN_FILENO, text, sizeof text);
            if (got == 0 || (got < 0 && !again()))
                end_at = now + 1000; /* let last answers reach friends */
        }
        if (polls[1].revents & (POLLERR | POLLHUP | POLLNVAL))
        {
            close(lan);
            lan = -1;
        }
        else if (lan >= 0 && end_at == 0)
            take_all(lan, friends, max_friends_waiting, now);
        if (polls[2].revents & (POLLERR | POLLHUP | POLLNVAL))
            break; /* the app starts a new one */
        take_all(app, spare, max_spare, now);
        for (i = 0; i < max_spare; ++i)
            if (spare[i].fd >= 0)
                check_secret(&spare[i], now);
        join_friends(now);
        for (i = 0; i < max_pairs; ++i)
            if (pairs[i].friend_fd >= 0)
            {
                /* The app hanging up ends the pair once its answer is sent. */
                if (!move(&pairs[i].to_friend) || !move(&pairs[i].to_app))
                    end_pair(&pairs[i]);
            }
    }
    return 0; /* the system closes every connection */
}
