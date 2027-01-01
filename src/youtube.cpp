/*
 * Watch Together - YouTube search and stream selection (pure logic).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "youtube.hpp"

#include "json.hpp"
#include "util.hpp"

#include <cstdint>

namespace yt
{
namespace
{
using mini_json::Document;
using mini_json::Type;

std::string member_string(const Document &d, int obj, std::string_view key)
{
    return d.str(d.get(obj, key));
}

// Text from {"simpleText": ...} or {"runs": [{"text": ...}, ...]} or {"content": ...}.
std::string text_of(const Document &d, int n)
{
    if (n < 0)
        return {};
    if (d.is(n, Type::string))
        return d.str(n);
    const int simple = d.get(n, "simpleText");
    if (simple >= 0)
        return d.str(simple);
    const int content = d.get(n, "content");
    if (content >= 0)
        return d.str(content);
    std::string out;
    const int runs = d.get(n, "runs");
    for (int r = d.first(runs); r >= 0; r = d.next(r))
        out += member_string(d, r, "text");
    return out;
}

bool parse_client(const Document &d, int obj, Client &c, std::string &error)
{
    if (!d.is(obj, Type::object))
    {
        error = "client entry is not an object";
        return false;
    }
    c.name = member_string(d, obj, "name");
    c.url = member_string(d, obj, "url");
    c.user_agent = member_string(d, obj, "userAgent");
    c.client_id = member_string(d, obj, "clientId");
    c.client_version = member_string(d, obj, "clientVersion");
    const int context = d.get(obj, "context");
    if (c.url.empty() || !d.is(context, Type::object))
    {
        error = "client " + c.name + " needs url and context";
        return false;
    }
    c.context_json = std::string(d.raw(context));
    const int extra = d.get(obj, "extra");
    if (d.is(extra, Type::object) && d.node(extra).child_count > 0)
    {
        const std::string_view raw = d.raw(extra);
        c.extra_members = std::string(raw.substr(1, raw.size() - 2)); // strip { }
    }
    return true;
}

bool contains(std::string_view haystack, std::string_view needle)
{
    return haystack.find(needle) != std::string_view::npos;
}

bool starts(std::string_view s, std::string_view prefix)
{
    return s.substr(0, prefix.size()) == prefix;
}

Format read_format(const Document &d, int f)
{
    Format out;
    out.itag = static_cast<int>(d.num(d.get(f, "itag")));
    out.url = member_string(d, f, "url");
    out.mime = member_string(d, f, "mimeType");
    out.width = static_cast<int>(d.num(d.get(f, "width")));
    out.height = static_cast<int>(d.num(d.get(f, "height")));
    out.bitrate = static_cast<long>(d.num(d.get(f, "bitrate")));
    out.fps = static_cast<int>(d.num(d.get(f, "fps")));
    out.size = static_cast<std::int64_t>(d.num(d.get(f, "contentLength")));
    out.duration_ms = static_cast<std::int64_t>(d.num(d.get(f, "approxDurationMs")));
    const int track = d.get(f, "audioTrack");
    out.original_audio = track < 0 || d.truthy(d.get(track, "audioIsDefault"));
    out.ciphered = d.get(f, "signatureCipher") >= 0 || d.get(f, "cipher") >= 0;
    return out;
}

bool usable(const Format &f)
{
    return !f.ciphered && starts(f.url, "https://");
}

const Format *best_video(const std::vector<Format> &list, int max_height)
{
    const Format *best = nullptr;
    for (const Format &f : list)
    {
        if (!usable(f) || f.size <= 0 || !starts(f.mime, "video/mp4") ||
            !contains(f.mime, "avc1") || f.height <= 0)
            continue;
        // Judge by the short side, so vertical videos are not cut down to a strip.
        const int size = f.width > 0 && f.width < f.height ? f.width : f.height;
        if (size > max_height)
            continue;
        if (best == nullptr || f.height > best->height ||
            (f.height == best->height && f.bitrate > best->bitrate))
            best = &f;
    }
    return best;
}

const Format *best_audio(const std::vector<Format> &list)
{
    const Format *best = nullptr;
    for (const Format &f : list)
    {
        if (!usable(f) || f.size <= 0 || !starts(f.mime, "audio/mp4") ||
            !contains(f.mime, "mp4a"))
            continue;
        if (best == nullptr || (f.original_audio && !best->original_audio) ||
            (f.original_audio == best->original_audio && f.bitrate > best->bitrate))
            best = &f;
    }
    return best;
}
} // namespace

bool parse_config(std::string_view json, Config &out, std::string &error)
{
    Document d;
    if (!d.parse(json))
    {
        error = "config is not valid JSON";
        return false;
    }
    const int root = d.root();
    Config c;
    if (!parse_client(d, d.get(root, "search"), c.search, error))
        return false;
    c.search_params = member_string(d, d.get(root, "search"), "params");
    const int players = d.get(root, "players");
    for (int p = d.first(players); p >= 0; p = d.next(p))
    {
        Client client;
        if (!parse_client(d, p, client, error))
            return false;
        c.players.push_back(client);
    }
    if (c.players.empty())
    {
        error = "config lists no player clients";
        return false;
    }
    const int height = d.get(root, "maxHeight");
    if (height >= 0)
        c.max_height = static_cast<int>(d.num(height, 480));
    if (c.max_height < 144)
        c.max_height = 144;
    const int verify = d.get(root, "verifyTls");
    if (d.is(verify, Type::boolean))
        c.verify_tls = d.truthy(verify);
    const std::string origin = member_string(d, root, "origin");
    if (!origin.empty())
        c.origin = origin;
    out = c;
    return true;
}

std::string json_escape(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 8);
    for (const char ch : text)
    {
        const auto u = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\')
        {
            out.push_back('\\');
            out.push_back(ch);
        }
        else if (u < 0x20)
        {
            static const char hex[] = "0123456789abcdef";
            out += "\\u00";
            out.push_back(hex[u >> 4]);
            out.push_back(hex[u & 15]);
        }
        else
            out.push_back(ch);
    }
    return out;
}

std::string search_body(const Config &config, std::string_view query)
{
    std::string body = "{\"context\":" + config.search.context_json + ",\"query\":\"" +
                       json_escape(query) + "\"";
    if (!config.search_params.empty())
        body += ",\"params\":\"" + json_escape(config.search_params) + "\"";
    if (!config.search.extra_members.empty())
        body += "," + config.search.extra_members;
    body += "}";
    return body;
}

std::string player_body(const Client &client, std::string_view video_id,
                        std::string_view visitor_data)
{
    std::string ctx = client.context_json;
    if (!visitor_data.empty())
    {
        // context_json is {"client":{...}} — inject visitorData into the client object.
        // Find the closing } of the client object (second-to-last } in the string).
        const std::size_t outer = ctx.rfind('}');
        if (outer != std::string::npos && outer > 0)
        {
            const std::size_t inner = ctx.rfind('}', outer - 1);
            if (inner != std::string::npos)
            {
                // If the previous non-whitespace char is '{' the object is empty: no comma.
                std::size_t p = inner;
                while (p > 0 && (ctx[p - 1] == ' ' || ctx[p - 1] == '\t' ||
                                  ctx[p - 1] == '\n' || ctx[p - 1] == '\r'))
                    --p;
                const bool empty_obj = p > 0 && ctx[p - 1] == '{';
                const std::string kv = "\"visitorData\":\"" + json_escape(visitor_data) + "\"";
                ctx.insert(inner, empty_obj ? kv : ("," + kv));
            }
        }
    }
    std::string body = "{\"context\":" + ctx + ",\"videoId\":\"" +
                       json_escape(video_id) + "\",\"contentCheckOk\":true,\"racyCheckOk\":true";
    if (!client.extra_members.empty())
        body += "," + client.extra_members;
    body += "}";
    return body;
}

std::string parse_visitor_data(std::string_view json)
{
    Document d;
    if (!d.parse(json))
        return {};
    return member_string(d, d.get(d.root(), "responseContext"), "visitorData");
}

namespace
{
bool looks_like_length(std::string_view text)
{
    bool colon = false;
    for (const char c : text)
    {
        if (c != ':' && (c < '0' || c > '9'))
            return false;
        colon = colon || c == ':';
    }
    return colon;
}

// Reads the marks YouTube puts on a thumbnail anywhere inside node n.
void read_badges(const Document &d, int n, Result &r)
{
    const std::string_view all = d.raw(n);
    for (int i = n + 1; i < static_cast<int>(d.size()); ++i)
    {
        const std::string_view part = d.raw(i);
        if (part.data() >= all.data() + all.size())
            break;
        const std::string_view key = d.key(i);
        std::string style;
        if (key == "thumbnailBadgeViewModel")
        {
            style = member_string(d, i, "badgeStyle");
            const std::string text = member_string(d, i, "text");
            if (r.length.empty() && looks_like_length(text))
                r.length = text;
        }
        else if (key == "metadataBadgeRenderer" || key == "thumbnailOverlayTimeStatusRenderer")
            style = member_string(d, i, "style");
        else if (key == "upcomingEventData")
            r.live = true;
        if (style == "BADGE_STYLE_TYPE_LIVE_NOW" || style == "LIVE" || style == "UPCOMING" ||
            style == "THUMBNAIL_OVERLAY_BADGE_STYLE_LIVE")
            r.live = true;
    }
}
} // namespace

std::vector<Result> parse_search(std::string_view json, std::size_t max_results)
{
    std::vector<Result> out;
    Document d;
    if (!d.parse(json))
        return out;
    // Nodes are in document order, so a linear scan finds every renderer in order.
    for (std::size_t i = 0; i < d.size() && out.size() < max_results; ++i)
    {
        const int n = static_cast<int>(i);
        if (!d.is(n, Type::object))
            continue;
        const std::string_view key = d.key(n);
        Result r;
        if (key == "videoRenderer" || key == "compactVideoRenderer")
        {
            r.id = member_string(d, n, "videoId");
            r.title = text_of(d, d.get(n, "title"));
            r.length = text_of(d, d.get(n, "lengthText"));
            r.channel = text_of(d, d.get(n, "ownerText"));
            if (r.channel.empty())
                r.channel = text_of(d, d.get(n, "longBylineText"));
        }
        else if (key == "lockupViewModel")
        {
            const std::string type = member_string(d, n, "contentType");
            if (!type.empty() && type != "LOCKUP_CONTENT_TYPE_VIDEO")
                continue;
            r.id = member_string(d, n, "contentId");
            const int meta = d.get(d.get(n, "metadata"), "lockupMetadataViewModel");
            r.title = text_of(d, d.get(meta, "title"));
            const int rows = d.get(d.get(d.get(meta, "metadata"), "contentMetadataViewModel"),
                                   "metadataRows");
            r.channel = text_of(
                d, d.get(d.first(d.get(d.first(rows), "metadataParts")), "text"));
        }
        else
            continue;
        if (r.id.size() != 11)
            continue; // YouTube video ids are 11 characters
        bool duplicate = false;
        for (const Result &existing : out)
            duplicate = duplicate || existing.id == r.id;
        if (duplicate)
            continue;
        r.title = wt::clean_text(r.title, 100);
        r.channel = wt::clean_text(r.channel, 60);
        r.length = wt::clean_text(r.length, 10);
        if (r.title.empty())
            r.title = r.id;
        read_badges(d, n, r);
        out.push_back(r);
    }
    return out;
}

bool parse_player(std::string_view json, PlayerInfo &out)
{
    out = PlayerInfo{};
    Document d;
    if (!d.parse(json))
    {
        out.reason = "player response is not valid JSON";
        return false;
    }
    const int root = d.root();
    const int status = d.get(root, "playabilityStatus");
    out.status = member_string(d, status, "status");
    out.reason = member_string(d, status, "reason");
    out.title = member_string(d, d.get(root, "videoDetails"), "title");
    out.channel = member_string(d, d.get(root, "videoDetails"), "author");
    out.duration_ms = static_cast<std::int64_t>(
        d.num(d.get(d.get(root, "videoDetails"), "lengthSeconds")) * 1000);
    const int streaming = d.get(root, "streamingData");
    out.hls = member_string(d, streaming, "hlsManifestUrl");
    for (int f = d.first(d.get(streaming, "formats")); f >= 0; f = d.next(f))
        out.muxed.push_back(read_format(d, f));
    for (int f = d.first(d.get(streaming, "adaptiveFormats")); f >= 0; f = d.next(f))
        out.adaptive.push_back(read_format(d, f));
    return true;
}

namespace
{
// A value from a line like #EXT-X-MEDIA:TYPE=AUDIO,URI="...". Quoted ones may hold commas.
std::string_view attribute(std::string_view line, std::string_view name)
{
    std::size_t at = line.find(':');
    while (at != std::string_view::npos && ++at < line.size())
    {
        const std::size_t eq = line.find('=', at);
        if (eq == std::string_view::npos)
            break;
        const bool quoted = eq + 1 < line.size() && line[eq + 1] == '"';
        const std::size_t from = eq + (quoted ? 2 : 1);
        std::size_t end = line.find(quoted ? '"' : ',', from);
        if (end == std::string_view::npos)
            end = line.size();
        if (line.substr(at, eq - at) == name)
            return line.substr(from, end - from);
        at = line.find(',', end);
    }
    return {};
}

int number(std::string_view s)
{
    int n = 0;
    for (const char c : s)
    {
        if (c < '0' || c > '9' || n > 100000000)
            break;
        n = n * 10 + (c - '0');
    }
    return n;
}

// Takes the next line off the text, without its ending.
std::string_view next_line(std::string_view &rest)
{
    const std::size_t end = rest.find('\n');
    std::string_view line = rest.substr(0, end);
    rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
    if (!line.empty() && line.back() == '\r')
        line.remove_suffix(1);
    return line;
}
} // namespace

bool Playlist::parse(std::string text, const char *extension)
{
    text_ = std::move(text);
    local_ = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-PLAYLIST-TYPE:VOD\n";
    parts_.clear();
    std::string_view rest = text_, length;
    bool ended = false;
    while (!rest.empty())
    {
        const std::string_view line = next_line(rest);
        if (starts(line, "#EXTINF:"))
            length = line;
        else if (starts(line, "#EXT-X-TARGETDURATION:"))
            local_.append(line).append("\n");
        else if (starts(line, "#EXT-X-ENDLIST"))
            ended = true;
        else if (starts(line, "#EXT-X-MAP") || starts(line, "#EXT-X-KEY") ||
                 starts(line, "#EXT-X-BYTERANGE") || starts(line, "#EXT-X-DISCONTINUITY"))
            return false;
        else if (!line.empty() && line[0] != '#')
        {
            if (length.empty() || !starts(line, "https://"))
                return false;
            local_.append(length).append("\n") += wt::num(count());
            local_.append(extension).append("\n");
            parts_.push_back({static_cast<std::size_t>(line.data() - text_.data()), line.size()});
            length = {};
        }
    }
    local_ += "#EXT-X-ENDLIST\n";
    return ended && !parts_.empty();
}

bool pick_hls(std::string_view manifest, int max_height, std::string &video_url,
              std::string &audio_url, int &height)
{
    std::string_view rest = manifest, group;
    int best_size = 0, best_rate = 0;
    while (!rest.empty())
    {
        const std::string_view line = next_line(rest);
        if (!starts(line, "#EXT-X-STREAM-INF:"))
            continue;
        const std::string_view url = next_line(rest);
        const std::string_view shape = attribute(line, "RESOLUTION"),
                               sound = attribute(line, "AUDIO");
        const std::size_t cross = shape.find('x');
        if (cross == std::string_view::npos || sound.empty() || !starts(url, "https://") ||
            !contains(attribute(line, "CODECS"), "avc1") ||
            !contains(attribute(line, "CODECS"), "mp4a"))
            continue;
        const int w = number(shape), h = number(shape.substr(cross + 1));
        const int size = w < h ? w : h, rate = number(attribute(line, "BANDWIDTH"));
        if (size <= 0 || size > max_height ||
            (size < best_size || (size == best_size && rate <= best_rate)))
            continue;
        best_size = size;
        best_rate = rate;
        height = h;
        group = sound;
        video_url = url;
    }
    audio_url.clear();
    rest = manifest;
    int best = -1;
    while (best_size > 0 && !rest.empty())
    {
        const std::string_view line = next_line(rest);
        if (!starts(line, "#EXT-X-MEDIA:") || attribute(line, "TYPE") != "AUDIO" ||
            attribute(line, "GROUP-ID") != group || attribute(line, "URI").empty())
            continue;
        // Dubbed versions are listed too, often first. The original is the default one, or
        // carries this name and number when YouTube leaves the choice open.
        const std::string_view name = attribute(line, "NAME"),
                               id = attribute(line, "YT-EXT-AUDIO-CONTENT-ID");
        const int score = (contains(name, "- original") || (id.size() > 2 && id.substr(id.size() - 2) == ".4") ? 2 : 0) +
                          (attribute(line, "DEFAULT") == "YES" ? 1 : 0);
        if (score > best)
        {
            best = score;
            audio_url = attribute(line, "URI");
        }
    }
    return starts(audio_url, "https://");
}

Choice choose(const PlayerInfo &info, int max_height)
{
    Choice c;
    c.title = wt::clean_text(info.title, 100);
    c.channel = wt::clean_text(info.channel, 60);
    if (info.status != "OK")
    {
        c.why = info.reason.empty() ? "YouTube says this video cannot be played"
                                    : wt::clean_text(info.reason, 120);
        return c;
    }
    const Format *v = best_video(info.adaptive, max_height);
    const Format *a = best_audio(info.adaptive);
    if (v == nullptr || a == nullptr)
    {
        c.why = !info.hls.empty() && info.duration_ms == 0
                    ? "Live streams are not supported yet"
                    : "YouTube offered no format this app can play";
        return c;
    }
    c.ok = true;
    c.video_url = v->url;
    c.audio_url = a->url;
    c.video_size = v->size;
    c.audio_size = a->size;
    c.duration_ms = v->duration_ms > 0 ? v->duration_ms : info.duration_ms;
    c.height = v->height;
    for (const std::string_view mark : {"?ip=", "&ip="})
    {
        const std::size_t at = v->url.find(mark);
        if (at != std::string::npos)
            c.public_ip = v->url.substr(at + 4, v->url.find('&', at + 4) - at - 4);
    }
    return c;
}
} // namespace yt
