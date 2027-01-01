// A real room server on the PC, for trying the join page in a browser.
#include "../src/platform.hpp"
#include "../src/room_code.hpp"
#include "../src/room_server.hpp"
#include "../src/youtube_net.hpp"

#include <cstdio>
#include <cstdlib>

static yt::Config config;
static std::string search(const std::string &q, std::string &error)
{
    std::vector<yt::Result> found;
    if (!yt::search(config, q, found, error))
        return {};
    std::string out = "[";
    for (const yt::Result &r : found)
        out += (out.size() > 1 ? ",{\"id\":" : "{\"id\":") + wt::json_quote(r.id) +
               ",\"title\":" + wt::json_quote(r.title) + ",\"by\":" + wt::json_quote(r.channel) +
               ",\"length\":" + wt::json_quote(r.length) + "}";
    return out + "]";
}

int main(int argc, char **argv)
{
    yt::net_init();
    std::string page, source, error;
    if (!wt::read_file(wt::asset_path("web/index.html"), page, 256 * 1024) ||
        !yt::load_config(config, source, error))
        return 1;
    wt::RoomServer server;
    std::string gallery;
    if (wt::read_file(wt::asset_path("avatars.jpg"), gallery, 1024 * 1024))
        server.set_gallery(gallery);
    if (wt::read_file(wt::asset_path("over.jpg"), gallery, 2 * 1024 * 1024))
        server.set_over(gallery);
    if (!server.start("7K2M", page, search))
        return 1;
    std::printf("http://127.0.0.1:%d/#7K2M host=%s\n", server.port(), server.host_secret().c_str());
    std::fflush(stdout);
    wt::sleep_ms((argc > 1 ? std::atoi(argv[1]) : 60) * 1000);
}
