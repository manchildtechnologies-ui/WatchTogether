// Reads saved YouTube answers: test_search <file>... prints what the app would list.
// Without files it checks both result formats from short samples.
#include "../src/platform.hpp"
#include "../src/youtube.hpp"

#include <cstdio>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i)
    {
        std::string text;
        if (!wt::read_file(argv[i], text, 8 * 1024 * 1024))
            return 1;
        int live = 0, unknown = 0, nobody = 0;
        const auto found = yt::parse_search(text, 40);
        for (const yt::Result &r : found)
        {
            live += r.live;
            unknown += !r.live && r.length.empty();
            nobody += r.channel.empty();
        }
        std::printf("%zu found, %d live, %d without a length, %d without a channel; first: %s | %s | %s\n",
                    found.size(), live, unknown, nobody, found.empty() ? "" : found[0].title.c_str(),
                    found.empty() ? "" : found[0].channel.c_str(),
                    found.empty() ? "" : found[0].length.c_str());
    }
    if (argc > 1)
        return 0;
    const auto r = yt::parse_search(R"({"a":[
{"videoRenderer":{"videoId":"aaaaaaaaaaa","title":{"runs":[{"text":"Old"}]},"lengthText":{"simpleText":"3:45"},"ownerText":{"runs":[{"text":"Ann"}]}}},
{"videoRenderer":{"videoId":"bbbbbbbbbbb","title":{"runs":[{"text":"Old live"}]},"badges":[{"metadataBadgeRenderer":{"style":"BADGE_STYLE_TYPE_LIVE_NOW"}}]}},
{"lockupViewModel":{"contentImage":{"thumbnailViewModel":{"overlays":[{"x":{"badges":[{"thumbnailBadgeViewModel":{"text":"1:02:03","badgeStyle":"THUMBNAIL_OVERLAY_BADGE_STYLE_DEFAULT"}}]}}]}},"metadata":{"lockupMetadataViewModel":{"title":{"content":"New"},"metadata":{"contentMetadataViewModel":{"metadataRows":[{"metadataParts":[{"text":{"content":"Bob"}}]}]}}}},"contentId":"ccccccccccc","contentType":"LOCKUP_CONTENT_TYPE_VIDEO"}},
{"lockupViewModel":{"contentImage":{"thumbnailBadgeViewModel":{"text":"LIVE","badgeStyle":"THUMBNAIL_OVERLAY_BADGE_STYLE_LIVE"}},"contentId":"ddddddddddd","contentType":"LOCKUP_CONTENT_TYPE_VIDEO"}},
{"lockupViewModel":{"contentImage":{"thumbnailBadgeViewModel":{"text":"66 videos"}},"contentId":"eeeeeeeeeee","contentType":"LOCKUP_CONTENT_TYPE_PLAYLIST"}},
{"videoRenderer":{"videoId":"fffffffffff","title":{"runs":[{"text":"No length"}]}}}]})", 20);
    const bool ok = r.size() == 5 && r[0].length == "3:45" && !r[0].live && r[0].channel == "Ann" &&
                    r[1].live && r[2].length == "1:02:03" && r[2].channel == "Bob" && !r[2].live &&
                    r[3].live && !r[4].live && r[4].length.empty();
    std::printf("%s\n", ok ? "search formats ok" : "FAIL search formats");
    return ok ? 0 : 1;
}
