/* Watch Together - video thumbnails, fetched in the background, and pictures of people. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "util.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace wt
{
class Thumbnails
{
  public:
    static constexpr int width = 320;
    static constexpr int height = 180;
    ~Thumbnails()
    {
        stop();
    }
    void start(bool verify_tls);
    void stop();
    // The picture, or null while it loads. Only the drawing thread may call this.
    const std::uint32_t *get(const std::string &video_id);
    // Goes up whenever another picture is ready to be drawn.
    int version() const
    {
        return version_.load();
    }

  private:
    enum class Step
    {
        empty,
        wanted,
        loading,
        ready,
        failed,
    };
    struct Entry
    {
        std::string id;
        Step step = Step::empty;
        std::int64_t used = 0;
        std::uint32_t *pixels = nullptr;
    };
    static constexpr int capacity = 40;
    static void *entry(void *self);
    void run();
    Entry entries_[capacity];
    Mutex lock_;
    bool verify_ = true;
    std::atomic<bool> stop_{true};
    std::atomic<int> version_{0};
    Thread thread_;
};

// Fills w x h pixels with a picture that comes with the app.
bool load_picture(const char *asset, std::uint32_t *out, int w, int h);

// The pictures people chose: the gallery that comes with the app, and photos. Used by the
// drawing thread only.
class Faces
{
  public:
    static constexpr int side = 192;
    bool load(const std::string &gallery_jpeg);
    // A picture for drawing at `size`, or null when it is not here. It is `out_side` wide and high.
    const std::uint32_t *get(const std::string &pic, int size, int &out_side) const;
    // Keeps the middle of a JPEG, PNG or WebP file under this name; false when it is none.
    // `most` is the widest and highest it may be.
    bool put(const std::string &pic, const std::string &file, int most);
    bool has(const std::string &pic) const;
    void forget_photos(); // of friends, when another room begins
    // One of them as a small JPEG for friends, or empty.
    std::string jpeg(const std::string &pic) const;

  private:
    struct Face
    {
        std::string pic;
        std::vector<std::uint32_t> large, small; // side, and half of it
    };
    static void shrink(Face &f);
    const Face *find(const std::string &pic) const;
    std::vector<Face> faces_;
};
} // namespace wt
