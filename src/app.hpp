/*
 * Watch Together - the screens, the controller, and the glue between them.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "gfx.hpp"
#include "images.hpp"
#include "player.hpp"
#include "portmap.hpp"
#include "room_client.hpp"
#include "room_server.hpp"
#include "smb.hpp"
#include "youtube_net.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace wt
{
// The pad's own button bits.
namespace pad
{
constexpr std::uint32_t options = 0x0008, up = 0x0010, right = 0x0020, down = 0x0040,
                        left = 0x0080, l2 = 0x0100, r2 = 0x0200, l1 = 0x0400, r1 = 0x0800,
                        triangle = 0x1000, circle = 0x2000, cross = 0x4000, square = 0x8000;
constexpr std::uint32_t repeats = up | right | down | left;
} // namespace pad

struct SavedSettings
{
    std::string name;
    std::string last_code;
    std::string pic; // "g<number>", "account" (the console's), "file" (put there by hand) or empty
    int volume = 80;
    int quality = 720;
    std::vector<std::string> favorites; // pictures, like `pic`
    int message_size = 1; // of the messages that pop up, with their pictures: 0, 1 or 2
};

class App
{
  public:
    ~App();
    // Loads fonts and settings, starts the background threads, and the opening film if wanted.
    bool start(bool with_intro = false);
    // `held` is the buttons down right now; presses and repeats are worked out here.
    void update(std::uint32_t held);
    // False when nothing changed since the last drawing.
    bool draw(Canvas &c);

    // For the PC test.
    const RoomState &room() const
    {
        return room_;
    }
    Player &player()
    {
        return player_;
    }
    std::string code_for_test() const
    {
        return encode_room_code(address_);
    }
    std::size_t results_for_test() const
    {
        return tabs_[0].rows.size();
    }
    bool has_face_for_test(const std::string &pic) const
    {
        return faces_.has(pic);
    }
    void toast_for_test(const std::string &text)
    {
        toast(text);
    }
    bool sharing_for_test() const
    {
        return sharing_;
    }
    std::size_t favorites_for_test() const
    {
        return settings_.favorites.size();
    }
    bool settings_for_test() const
    {
        return screen_ == Screen::panel && !in_room_;
    }
    bool over_for_test() const
    {
        return screen_ == Screen::over && over_loaded_;
    }
    bool chat_typing_for_test() const
    {
        return chat_typing_;
    }
    int message_size_for_test() const
    {
        return settings_.message_size;
    }
    const std::string &picture_for_test() const
    {
        return settings_.pic;
    }
    const std::string &typed_for_test() const
    {
        return typed_;
    }
    void settle_for_test()
    {
        settle_ = true;
    }
    bool intro_for_test() const
    {
        return intro_;
    }
    bool in_room_for_test() const
    {
        return in_room_;
    }

  private:
    enum class Screen
    {
        home,
        profile, // name and picture
        keyboard, // name or room code
        room,
        search,
        chat,
        panel,
        over, // the host closed the room
    };
    enum class Entry
    {
        name,
        code,
        chat,
        smb_address,
        smb_user,
        smb_password,
    };
    struct Row // one line of what "Find" shows
    {
        enum class Kind
        {
            video,  // on YouTube, or a link that was opened
            file,   // in a network folder
            folder,
            up,
            place,  // a computer added before
            add,
        } kind = Kind::video;
        yt::Result v;
        int place = 0;
    };
    struct Tab
    {
        std::string typed;
        std::vector<Row> rows;
        std::string problem;
        int pick = 0;
        bool in_rows = false; // the highlight is on the rows, not the keyboard
        bool busy = false;
        bool fresh = true; // new rows: start at the top
        float scroll = 0;
    };
    enum TabName
    {
        youtube_tab,
        link_tab,
        folder_tab,
        tab_count,
    };
    struct Toast
    {
        std::string text;
        std::int64_t until = 0;
        bool bad = false;
        std::string who; // whose face goes with it
        std::string pic;
        bool chat = false; // somebody wrote it: has the size chosen in the settings
        float shown = 0;
    };
    struct Item // one line of the room panel
    {
        enum class Kind
        {
            outside,
            host_only,
            quality,
            message_size,
            next,
            queued,
            leave,
        } kind;
        int id = 0;
    };

    void begin_intro();
    void update_intro(std::uint32_t held);
    void press(std::uint32_t b);
    void press_home(std::uint32_t b);
    void press_profile(std::uint32_t b);
    void open_profile();
    void show_pics(int tab);
    bool favorite(const std::string &pic) const;
    bool load_own_picture(const std::string &pic); // "account" or "file"
    std::string own_photo() const; // what friends get of it
    void press_keyboard(std::uint32_t b);
    void press_room(std::uint32_t b);
    void press_search(std::uint32_t b);
    void press_row(Row row, bool queue);
    void show_tab(int tab);
    void show_places();
    void browse(int place, const std::string &path);
    void begin_job(int tab);
    void save_places();
    void load_places();
    const char *const *keys(bool code) const;
    void press_chat(std::uint32_t b);
    void press_panel(std::uint32_t b);
    bool type(std::uint32_t b, std::string &text, std::size_t max, bool code); // true when done
    void open_entry(Entry e);
    void finish_entry();
    void go(Screen s);

    void host_room();
    void join_code(const std::string &code);
    void enter_room();
    void leave_room(const std::string &why);
    void follow_room();   // the room's video -> the player
    void begin_stream();  // look up the current video and play it
    void toast(const std::string &text, bool bad = false, int ms = 5000);
    void next_message_size();
    void party_over(const std::string &why);
    void press_over(std::uint32_t b);
    void draw_over(Canvas &c);
    static const char *size_name(int size);
    void save();
    bool can_control() const;
    bool is_host() const;
    std::vector<Item> panel_items() const;
    std::string home_code() const;
    std::string outside_code() const;

    struct Box
    {
        int x, y, w, h;
    };
    struct Glide // a highlight on its way to a new place
    {
        float v[4] = {};
        bool placed = false;
    };
    bool ease(float &v, float to, float speed);
    Box glide(Glide &g, int x, int y, int w, int h);
    void draw_backdrop(Canvas &c, const std::string &photo); // photo: a video id or nothing
    void draw_dust(Canvas &c);
    struct Art // a picture that comes with the app
    {
        std::uint32_t *px = nullptr;
        int w = 0, h = 0;
    };
    enum Icon // in assets/ui/icons.jpg
    {
        icon_screen, icon_globe, icon_link, icon_phone, icon_invite, icon_share, icon_person,
        icon_pad, icon_picture, icon_star, icon_pencil, icon_crown, icon_count,
    };
    void load_art();
    void draw_page(Canvas &c, const Art &page);
    void icon(Canvas &c, Icon which, int cx, int cy, Rgba colour);
    void name_tag(Canvas &c, int right, int cy, int face);
    int cue(Canvas &c, int x, int cy, Glyph g, std::string_view text);
    int cue(Canvas &c, int x, int cy, std::string_view button, std::string_view text);
    void lobby_button(Canvas &c, int i, int x, int y, int w, int h);
    void draw_share(Canvas &c);
    void press_lobby(std::uint32_t b);
    std::string web_link(std::uint32_t ip) const;
    void draw_side(Canvas &c);
    void draw_home(Canvas &c);
    void draw_profile(Canvas &c);
    void draw_face(Canvas &c, int x, int y, int size, const std::string &name,
                   const std::string &pic);
    void draw_keyboard(Canvas &c, int x, int y, bool code, bool small = false);
    void draw_entry(Canvas &c);
    void draw_room(Canvas &c);
    void draw_lobby(Canvas &c);
    void draw_search(Canvas &c);
    void draw_chat(Canvas &c);
    void draw_panel(Canvas &c);
    void draw_toasts(Canvas &c);
    int hint(Canvas &c, int x, int y, Glyph g, std::string_view text);
    int hint(Canvas &c, int x, int y, std::string_view button, std::string_view text);
    void field(Canvas &c, int x, int y, int w, const std::string &text, std::string_view empty);

    static void *search_entry(void *self);
    static void *resolve_entry(void *self);
    void run_search();
    void run_resolve();

    SavedSettings settings_;
    Screen screen_ = Screen::home;
    Entry entry_ = Entry::name;
    std::string typed_;
    int key_row_ = 0, key_col_ = 0;
    int key_layer_ = 0; // 0 small letters, 1 capitals, 2 symbols
    int home_pick_ = 0;
    bool dirty_ = true;
    std::uint32_t held_ = 0;
    std::int64_t repeat_at_ = 0;
    std::int64_t input_at_ = 0;
    std::int64_t drawn_at_ = 0;
    bool overlay_shown_ = false;
    // Movement. Values go smoothly towards where they should be, a bit with every picture.
    bool moving_ = false;    // something is still on its way
    bool settle_ = false;    // skip to the end (test pictures)
    bool calm_ = false;      // drawing is slow here: no idle movement
    float step_ = 0.016F;    // seconds since the last picture
    float draw_us_ = 0;
    float enter_ = 1, overlay_ = 0, side_ = 0, pause_mark_ = 0, volume_mark_ = 0;
    float home_grow_[3] = {1, 0, 0};
    float switch_[2] = {};
    Faces faces_;
    std::vector<std::string> pics_; // what can be chosen; empty: the first letter
    int pic_pick_ = 0;
    int pic_tab_ = 0; // avatars, icons, custom, favorites
    Art art_home_, art_back_, art_lobby_, art_profile_, art_portrait_, art_gear_, art_icons_;
    Art art_card_[3][2]; // large, and at rest
    std::vector<std::uint32_t> tiles_[gallery_size - gallery_first];
    const std::uint32_t *page_now_ = nullptr, *page_from_ = nullptr;
    float page_mix_ = 1;
    int lobby_pick_ = 0;
    float lobby_grow_[3] = {1, 0, 0};
    bool sharing_ = false; // the code fills the screen
    int photos_seen_ = 0;
    Glide pic_glide_, tab_glide_, key_glide_, row_glide_, side_glide_;
    Screen drawn_screen_ = Screen::home;
    Screen last_side_ = Screen::chat;
    std::uint32_t *back_[2] = {};
    std::string back_id_, back_wanted_;
    float back_mix_ = 1;
    std::int64_t back_since_ = 0;
    std::string problem_;
    std::uint32_t *over_ = nullptr; // room for the picture for that, kept once taken
    bool over_loaded_ = false;
    std::string over_why_;
    std::int64_t over_at_ = 0;
    std::vector<Toast> toasts_;

    // room
    RoomServer server_;
    RoomClient client_;
    PortMap portmap_;
    RoomState room_;
    RoomAddress address_; // how friends at home reach this room
    bool hosting_ = false;
    bool in_room_ = false;
    bool leaving_ = false;
    bool leave_drawn_ = false;
    bool leave_armed_ = false;
    int chat_seen_ = -1;
    int panel_pick_ = 0;
    int chat_pick_ = 0;
    bool chat_typing_ = false; // the keyboard is where the ready-made messages were
    std::int64_t seek_target_ = -1; // while the arrow keys are collecting jumps
    std::int64_t seek_send_at_ = 0;
    std::int64_t volume_shown_until_ = 0;
    RoomClient::Status last_status_ = RoomClient::Status::idle;
    PortMap::State last_map_ = PortMap::State::off;

    // The film shown while the app opens; any button skips it.
    bool intro_ = false;
    bool intro_runs_ = false;
    std::int64_t intro_at_ = 0;

    // video
    Player player_;
    Thumbnails thumbnails_;
    int thumb_version_ = 0;
    int stream_load_ = 0;     // which room video the player is on
    bool stream_ready_ = false;
    bool stream_bad_ = false; // given up on this video
    int stream_tries_ = 0;
    int serial_ = -1;
    int drawn_serial_ = -1;
    std::string stream_why_;

    // search
    Tab tabs_[tab_count];
    int tab_ = 0;
    std::vector<SmbPlace> places_;
    SmbPlace adding_;          // while its address, user and password are being typed
    int login_for_ = -1;       // the place that needs a password again
    int place_ = -1;           // where the network tab is; -1: the list of places
    std::string folder_;       // share/folder there
    std::string came_from_;    // the folder just left, chosen again in the list

    // handed to and from the background threads
    std::atomic<bool> quit_{false};
    Mutex jobs_;
    int search_job_ = 0, search_done_ = 0;
    int search_tab_ = 0;
    std::string search_text_; // words, a link, or share/folder
    SmbPlace search_place_;
    int search_place_number_ = 0;
    std::vector<Row> search_found_;
    std::string search_error_;
    bool search_login_ = false; // the user name or password was refused
    yt::Choice resolve_file_;   // set when the video is a file: nothing to look up
    int resolve_job_ = 0, resolve_done_ = 0;
    std::string resolve_id_;
    yt::Choice resolved_;
    std::string resolved_agent_;
    std::string public_ip_; // as YouTube saw it
    Thread search_thread_;
    Thread resolve_thread_;
};
} // namespace wt
