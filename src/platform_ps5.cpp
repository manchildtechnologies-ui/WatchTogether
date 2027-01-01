/*
 * Watch Together - the PS5 side: screen, controller, sound, memory, main().
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The VideoOut set-up follows ps5-native-app-boilerplate's renderer
 * ((C) 2026 BlackBearReloaded, GPL-3.0-or-later).
 */
#include "app.hpp"
#include "http.hpp"
#include "big_heap.hpp"
#include "platform.hpp"
#include "screen_tile.hpp"
#include "trace.hpp"
#include "util.hpp"

#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace
{
struct VideoBuffer
{
    void *data, *metadata, *reserved0, *reserved1;
};
struct VideoAttribute
{
    std::uint8_t reserved[80];
};
struct PadSample
{
    std::uint8_t bytes[120]; // buttons are the first 32 bits
};
struct NotificationRequest
{
    std::uint8_t reserved[45];
    char message[3075];
};
} // namespace

extern "C"
{
    int sceNetInit(void);
    int kernel_random(void *buffer, std::size_t size); // net_compat.cpp
    int sceUserServiceInitialize(const void *params);
    int sceUserServiceGetInitialUser(int *user_id);
    int sceUserServiceGetLoginUserIdList(void *list);
    int sceUserServiceGetUserName(int user_id, char *name, std::size_t size);
    int scePadInit(void);
    int scePadOpen(int user_id, int type, int index, const void *param);
    int scePadClose(int handle);
    int scePadRead(int handle, void *data, int count);
    int sceAudioOutInit(void);
    int sceAudioOutOpen(int user_id, int type, int index, unsigned length, unsigned frequency,
                        unsigned format);
    int sceAudioOutOutput(int handle, const void *samples);
    int sceAudioOutClose(int handle);
    int sceSystemServiceHideSplashScreen(void);
    int sceSystemServicePowerTick(void);
    std::size_t sceKernelGetDirectMemorySize(void);
    int sceKernelAvailableDirectMemorySize(std::int64_t start, std::int64_t end, std::size_t alignment,
                                           std::int64_t *at, std::size_t *size);
    int sceKernelAllocateDirectMemory(std::int64_t start, std::int64_t end, std::size_t length,
                                      std::size_t alignment, int type, std::int64_t *physical);
    int sceKernelMapDirectMemory(void **address, std::size_t length, int protection, int flags,
                                 std::int64_t physical, std::size_t alignment);
    int sceKernelReleaseDirectMemory(std::int64_t start, std::size_t length);
    int sceKernelSendNotificationRequest(std::uint32_t device, void *request, std::size_t size,
                                         int blocking);
    int sceVideoOutOpen(std::int32_t user, std::int32_t bus, std::int32_t index,
                        const void *param);
    int sceVideoOutSetFlipRate(std::int32_t handle, std::int32_t rate);
    int sceVideoOutSubmitFlip(std::int32_t handle, std::int32_t buffer, std::uint32_t mode,
                              std::int64_t argument);
    int sceVideoOutWaitVblank(std::int32_t handle);
    void sceVideoOutSetBufferAttribute2(VideoAttribute *attribute, std::uint64_t format,
                                        std::uint32_t tiling, std::uint32_t width,
                                        std::uint32_t height, std::uint64_t option,
                                        std::uint32_t dcc_control, std::uint64_t dcc_clear);
    int sceVideoOutRegisterBuffers2(std::int32_t handle, std::int32_t set, std::int32_t first,
                                    VideoBuffer *buffers, std::int32_t count,
                                    VideoAttribute *attribute, std::int32_t category,
                                    void *option);
}

namespace wt
{
namespace
{
constexpr std::size_t frame_bytes = 0x1000000;
std::uint32_t canvas_pixels[screen_w * screen_h];
NotificationRequest notification;
int main_user = -1;

// Returning from main or calling exit crashes this launch context.
[[noreturn]] void halt(const char *why)
{
    trace("halt: %s", why);
    std::strncpy(notification.message, why, sizeof notification.message - 1);
    (void)sceKernelSendNotificationRequest(0, &notification, sizeof notification, 0);
    for (;;)
        sleep_ms(1000);
}

void *direct_memory(std::size_t bytes, std::size_t alignment, int type)
{
    std::int64_t physical = 0;
    int rc = sceKernelAllocateDirectMemory(
        0, static_cast<std::int64_t>(sceKernelGetDirectMemorySize()), bytes, alignment, type,
        &physical);
    void *address = nullptr;
    if (rc >= 0)
    {
        rc = sceKernelMapDirectMemory(&address, bytes, 0x33, 0, physical, alignment);
        if (rc < 0)
            (void)sceKernelReleaseDirectMemory(physical, bytes);
    }
    trace("direct memory: %zu KiB type %d rc=0x%08x", bytes / 1024, type,
          static_cast<unsigned>(rc));
    return rc < 0 ? nullptr : address;
}

// Every signed-in controller can steer.
class Pads
{
  public:
    std::uint32_t read()
    {
        if (mono_ms() >= scan_at_)
            scan();
        std::uint32_t held = 0;
        for (Pad &p : pads_)
        {
            if (p.handle < 0)
                continue;
            PadSample samples[16];
            const int count = scePadRead(p.handle, samples, 16);
            if (count < 0)
            {
                (void)scePadClose(p.handle);
                p = {};
                continue;
            }
            std::uint32_t any = 0;
            for (int i = 0; i < count; ++i)
            {
                std::uint32_t buttons = 0;
                std::memcpy(&buttons, samples[i].bytes, sizeof buttons);
                any |= buttons; // so a very quick tap is not lost
                p.held = buttons;
            }
            held |= count > 0 ? any : p.held;
        }
        return held & 0x10FFFFU; // the buttons and the touch pad's click
    }

  private:
    struct Pad
    {
        int handle = -1;
        int user = -1;
        std::uint32_t held = 0;
    };
    void scan()
    {
        scan_at_ = mono_ms() + 1000;
        int users[16];
        for (int &u : users)
            u = -1;
        (void)sceUserServiceGetLoginUserIdList(users);
        for (int i = -1; i < 4; ++i)
        {
            const int user = i < 0 ? main_user : users[i];
            Pad *empty = nullptr;
            bool known = user < 0;
            for (Pad &p : pads_)
            {
                known = known || (p.handle >= 0 && p.user == user);
                if (p.handle < 0 && empty == nullptr)
                    empty = &p;
            }
            if (known || empty == nullptr)
                continue;
            const int handle = scePadOpen(user, 0, 0, nullptr);
            if (handle >= 0)
            {
                *empty = {handle, user, 0};
                trace(i < 0 ? "controller opened (main user)" : "controller opened (user %d)", i);
            }
        }
    }
    Pad pads_[4];
    std::int64_t scan_at_ = 0;
};
} // namespace

std::string asset_path(const char *name)
{
    return std::string("/app0/assets/") + name;
}
std::string data_path(const char *name)
{
    return std::string("/data/watch-together/") + name;
}

bool read_file(const std::string &path, std::string &out, std::size_t max_bytes)
{
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0)
        return false;
    out.clear();
    char block[4096];
    long n = 0;
    while (out.size() <= max_bytes && (n = read(fd, block, sizeof block)) > 0)
        out.append(block, static_cast<std::size_t>(n));
    close(fd);
    return n >= 0 && !out.empty() && out.size() <= max_bytes;
}

bool write_file(const std::string &path, const std::string &text)
{
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return false;
    const bool ok = write(fd, text.data(), text.size()) == static_cast<long>(text.size());
    return close(fd) == 0 && ok;
}

std::string user_name()
{
    char name[64] = {};
    const int rc = main_user < 0 ? -1 : sceUserServiceGetUserName(main_user, name, sizeof name);
    name[sizeof name - 1] = '\0';
    return rc < 0 ? std::string{} : std::string{name};
}

std::string user_picture()
{
    if (main_user < 0)
        return {};
    char path[80];
    std::snprintf(path, sizeof path, "/system_data/priv/cache/profile/0x%08X/avatar.png",
                  static_cast<unsigned>(main_user));
    return path;
}

int audio_open()
{
    const int port = sceAudioOutOpen(0xff, 0, 0, audio_grain, audio_rate, 1);
    trace("audio: port=0x%08x", static_cast<unsigned>(port));
    return port;
}
void audio_write(int port, const std::int16_t *samples)
{
    // Playback is paced by this call blocking, so never return at once on an error.
    if (sceAudioOutOutput(port, samples) < 0)
        sleep_ms(5);
}
void audio_close(int port)
{
    (void)sceAudioOutClose(port);
}

std::size_t big_free_space()
{
    std::int64_t at = 0;
    std::size_t size = 0;
    const std::int64_t all = static_cast<std::int64_t>(sceKernelGetDirectMemorySize());
    return sceKernelAvailableDirectMemorySize(0, all, 0x4000, &at, &size) == 0 ? size : 0;
}

void *big_alloc(std::size_t bytes)
{
    bytes = (bytes + 0x3FFF) & ~std::size_t{0x3FFF};
    if (void *p = direct_memory(bytes, 0x4000, 12)) // ordinary cached memory
        return p;
    return std::malloc(bytes);
}

void keep_awake()
{
    static std::int64_t next = 0;
    const std::int64_t now = mono_ms();
    if (now < next)
        return;
    next = now + 10000;
    (void)sceSystemServicePowerTick();
}

namespace
{
// Logs whether a receive with nothing to receive really returns at once.
void probe_sockets()
{
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    const timeval most{0, 200000};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &most, sizeof most);
    char byte = 0;
    long took[3] = {};
    for (int i = 0; i < 3; ++i)
    {
        if (i == 2)
            (void)set_nonblocking(fd);
        const std::int64_t t = mono_us();
        (void)recv(fd, &byte, 1, i == 1 ? MSG_DONTWAIT : 0);
        took[i] = static_cast<long>(mono_us() - t);
    }
    trace("sockets: empty receive took %ld us plain, %ld us don't-wait, %ld us non-blocking",
          took[0], took[1], took[2]);
    close(fd);
}

[[noreturn]] void run()
{
    trace_open();
    trace("watch-together 1.7.3 start");
    big_heap_open();
    big_heap_probe();
    trace("sceNetInit rc=0x%08x", static_cast<unsigned>(sceNetInit()));
    unsigned char sample[16];
    trace("random numbers: source %d (0 = none)", kernel_random(sample, sizeof sample));
    probe_sockets();
    (void)sceUserServiceInitialize(nullptr);
    (void)sceUserServiceGetInitialUser(&main_user);
    (void)scePadInit();
    trace("sceAudioOutInit rc=0x%08x", static_cast<unsigned>(sceAudioOutInit()));

    (void)sceSystemServiceHideSplashScreen();
    const int video = sceVideoOutOpen(0xff, 0, 0, nullptr);
    if (video < 0)
        halt("Watch Together: the screen could not be opened");
    auto *screen = static_cast<std::uint8_t *>(direct_memory(frame_bytes * 2, 0x200000, 3));
    if (screen == nullptr)
        halt("Watch Together: not enough memory for the screen");

    App &app = *new App; // lives as long as the program, off this small stack
    if (!app.start(true))
        halt("Watch Together: the app's files are damaged. Copy the app folder again.");

    const Tiler &tiler = *new Tiler;
    Pads &pads = *new Pads;
    Canvas canvas{canvas_pixels};
    auto show = [&](int buffer) {
        std::uint8_t *to = screen + frame_bytes * static_cast<std::size_t>(buffer);
        tiler.copy(canvas_pixels, to, 0, screen_h);
        for (std::uint8_t *at = to; at < to + frame_bytes; at += 64)
            __asm__ volatile("clflush (%0)" : : "r"(at) : "memory");
        __asm__ volatile("mfence" ::: "memory");
    };
    (void)app.draw(canvas);
    show(0);
    show(1);

    VideoBuffer buffers[2] = {{screen, nullptr, nullptr, nullptr},
                              {screen + frame_bytes, nullptr, nullptr, nullptr}};
    VideoAttribute attribute{};
    (void)sceVideoOutSetFlipRate(video, 0);
    sceVideoOutSetBufferAttribute2(&attribute, 0x8000000022000000ULL, 0, screen_w, screen_h, 0, 0,
                                   0);
    if (sceVideoOutRegisterBuffers2(video, 0, 0, buffers, 2, &attribute, 0, nullptr) < 0)
        halt("Watch Together: the screen could not be set up");
    if (sceVideoOutSubmitFlip(video, 0, 1, 1) < 0)
        halt("Watch Together: the first picture could not be shown");
    (void)sceVideoOutWaitVblank(video);

    int back = 1;
    std::int64_t shown = 1, report_at = mono_ms() + 10000, busy = 0;
    int count = 0;
    for (;;)
    {
        app.update(pads.read());
        const std::int64_t t = mono_us();
        if (app.draw(canvas))
        {
            show(back);
            busy += mono_us() - t;
            ++count;
            ++shown;
            // Refused while the last flip is still waiting for its turn.
            for (int i = 0; i < 5 && sceVideoOutSubmitFlip(video, back, 1, shown) < 0; ++i)
                sleep_ms(4);
            back ^= 1;
        }
        (void)sceVideoOutWaitVblank(video);
        if (mono_ms() >= report_at)
        {
            if (count > 0)
                trace("screen: %d pictures in 10 s, %lld us each", count,
                      static_cast<long long>(busy / count));
            report_at = mono_ms() + 10000;
            busy = 0;
            count = 0;
        }
    }
}
} // namespace
} // namespace wt

int main()
{
    wt::run();
}
