/*
 * Watch Together (from Stackfall) - small JSON reader for YouTube API responses and the config file.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Parses into a flat node list in document order. Nodes keep raw spans into
 * the source text; strings are decoded (including \uXXXX surrogate pairs) only
 * when asked. No exceptions. Parsing uses an explicit, heap-allocated stack of
 * open containers rather than native recursion, so nesting depth is bounded
 * by max_depth, not by the calling thread's stack size: a real YouTube
 * response nests far deeper than the hand-written fixtures in
 * tests/test_youtube.cpp, and this parser previously ran out of a 1 MB job
 * thread's stack on one (silently: no crash screen, the search just never
 * finished). See Docs or STACKFALL.md "v7 search hang" for the console report.
 * The parsed text is NOT copied: it must outlive the Document.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mini_json
{
enum class Type : std::uint8_t
{
    null_value,
    boolean,
    number,
    string,
    array,
    object,
};

struct Node
{
    Type type = Type::null_value;
    std::uint32_t begin = 0; // raw value span; for strings, inside the quotes
    std::uint32_t end = 0;
    std::uint32_t key_begin = 0; // raw member key (inside quotes) when in an object
    std::uint32_t key_end = 0;
    std::int32_t first_child = -1;
    std::int32_t next_sibling = -1;
    std::int32_t child_count = 0;
    double number = 0;
    bool truth = false;
};

class Document
{
  public:
    // A sanity bound against a pathological/malicious document, not a stack
    // limit: each level costs one small Frame on the heap. 4096 is far beyond
    // anything a real API reply nests, so it can be generous.
    static constexpr int max_depth = 4096;

    bool parse(std::string_view text)
    {
        src_ = text;
        nodes_.clear();
        nodes_.reserve(text.size() / 12 + 16);
        pos_ = 0;
        ok_ = true;
        skip_ws();
        if (!parse_iterative())
            ok_ = false;
        else
        {
            skip_ws();
            if (pos_ != src_.size())
                ok_ = false;
        }
        return ok_;
    }

    bool ok() const noexcept
    {
        return ok_;
    }
    std::size_t size() const noexcept
    {
        return nodes_.size();
    }
    int root() const noexcept
    {
        return nodes_.empty() || !ok_ ? -1 : 0;
    }
    const Node &node(int index) const noexcept
    {
        return nodes_[static_cast<std::size_t>(index)];
    }
    Type type(int n) const noexcept
    {
        return n < 0 ? Type::null_value : node(n).type;
    }
    bool is(int n, Type t) const noexcept
    {
        return n >= 0 && node(n).type == t;
    }

    std::string_view key(int n) const noexcept
    {
        if (n < 0)
            return {};
        const Node &x = node(n);
        return src_.substr(x.key_begin, x.key_end - x.key_begin);
    }
    // Whole value text, including quotes/brackets.
    std::string_view raw(int n) const noexcept
    {
        if (n < 0)
            return {};
        const Node &x = node(n);
        if (x.type == Type::string)
            return src_.substr(x.begin - 1, x.end - x.begin + 2);
        return src_.substr(x.begin, x.end - x.begin);
    }

    int first(int n) const noexcept
    {
        return n < 0 ? -1 : node(n).first_child;
    }
    int next(int n) const noexcept
    {
        return n < 0 ? -1 : node(n).next_sibling;
    }

    // Object member by key (keys compared raw; API keys contain no escapes).
    int get(int obj, std::string_view name) const noexcept
    {
        if (!is(obj, Type::object))
            return -1;
        for (int c = first(obj); c >= 0; c = next(c))
            if (key(c) == name)
                return c;
        return -1;
    }
    int at(int arr, std::size_t index) const noexcept
    {
        if (!is(arr, Type::array))
            return -1;
        int c = first(arr);
        for (std::size_t i = 0; c >= 0 && i < index; ++i)
            c = next(c);
        return c;
    }

    double num(int n, double fallback = 0) const noexcept
    {
        if (is(n, Type::number))
            return node(n).number;
        if (is(n, Type::string)) // YouTube sends some numbers as strings
        {
            const std::string s = str(n);
            double v = 0;
            bool any = false;
            for (char ch : s)
            {
                if (ch < '0' || ch > '9')
                    break;
                v = v * 10 + (ch - '0');
                any = true;
            }
            return any ? v : fallback;
        }
        return fallback;
    }
    bool truthy(int n) const noexcept
    {
        return is(n, Type::boolean) && node(n).truth;
    }

    // Decoded string value; empty for non-strings.
    std::string str(int n) const
    {
        std::string out;
        if (!is(n, Type::string))
            return out;
        const Node &x = node(n);
        out.reserve(x.end - x.begin);
        for (std::uint32_t i = x.begin; i < x.end; ++i)
        {
            const char ch = src_[i];
            if (ch != '\\' || i + 1 >= x.end)
            {
                out.push_back(ch);
                continue;
            }
            const char e = src_[++i];
            switch (e)
            {
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!hex4(i + 1, x.end, cp))
                    break;
                i += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < x.end && src_[i + 1] == '\\' &&
                    src_[i + 2] == 'u')
                {
                    std::uint32_t lo = 0;
                    if (hex4(i + 3, x.end, lo) && lo >= 0xDC00 && lo <= 0xDFFF)
                    {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        i += 6;
                    }
                }
                append_utf8(out, cp);
                break;
            }
            default: // \" \\ \/ and anything unexpected
                out.push_back(e);
                break;
            }
        }
        return out;
    }

    static void append_utf8(std::string &out, std::uint32_t cp)
    {
        if (cp < 0x80)
            out.push_back(static_cast<char>(cp));
        else if (cp < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

  private:
    bool hex4(std::uint32_t at, std::uint32_t end, std::uint32_t &out) const noexcept
    {
        if (at + 4 > end)
            return false;
        out = 0;
        for (std::uint32_t k = 0; k < 4; ++k)
        {
            const char h = src_[at + k];
            out <<= 4;
            if (h >= '0' && h <= '9')
                out |= static_cast<std::uint32_t>(h - '0');
            else if (h >= 'a' && h <= 'f')
                out |= static_cast<std::uint32_t>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F')
                out |= static_cast<std::uint32_t>(h - 'A' + 10);
            else
                return false;
        }
        return true;
    }

    void skip_ws() noexcept
    {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\n' || src_[pos_] == '\r' || src_[pos_] == '\t'))
            ++pos_;
    }

    int fail() noexcept
    {
        ok_ = false;
        return -1;
    }
    bool fail_bool() noexcept
    {
        ok_ = false;
        return false;
    }

    int add(Type t)
    {
        Node n;
        n.type = t;
        n.begin = static_cast<std::uint32_t>(pos_);
        nodes_.push_back(n);
        return static_cast<int>(nodes_.size() - 1);
    }

    bool scan_string(std::uint32_t &begin, std::uint32_t &end) noexcept
    {
        if (pos_ >= src_.size() || src_[pos_] != '"')
            return false;
        begin = static_cast<std::uint32_t>(++pos_);
        while (pos_ < src_.size())
        {
            const char ch = src_[pos_];
            if (ch == '\\')
                pos_ += 2;
            else if (ch == '"')
            {
                end = static_cast<std::uint32_t>(pos_++);
                return true;
            }
            else
                ++pos_;
        }
        return false;
    }

    bool literal(std::string_view word) noexcept
    {
        if (src_.substr(pos_, word.size()) != word)
            return false;
        pos_ += word.size();
        return true;
    }

    // Parses one scalar, or opens a container and returns its (still-open)
    // node. Does not recurse: the caller decides whether to descend.
    bool begin_value(int &out_node, bool &out_is_container) noexcept
    {
        if (pos_ >= src_.size())
            return false;
        const char ch = src_[pos_];
        if (ch == '{' || ch == '[')
        {
            out_node = add(ch == '{' ? Type::object : Type::array);
            ++pos_;
            out_is_container = true;
            return true;
        }
        out_is_container = false;
        if (ch == '"')
        {
            out_node = add(Type::string);
            std::uint32_t b = 0, e = 0;
            if (!scan_string(b, e))
                return false;
            nodes_[static_cast<std::size_t>(out_node)].begin = b;
            nodes_[static_cast<std::size_t>(out_node)].end = e;
            return true;
        }
        if (ch == 't' || ch == 'f')
        {
            out_node = add(Type::boolean);
            const bool t = ch == 't';
            if (!literal(t ? "true" : "false"))
                return false;
            nodes_[static_cast<std::size_t>(out_node)].truth = t;
            nodes_[static_cast<std::size_t>(out_node)].end = static_cast<std::uint32_t>(pos_);
            return true;
        }
        if (ch == 'n')
        {
            out_node = add(Type::null_value);
            if (!literal("null"))
                return false;
            nodes_[static_cast<std::size_t>(out_node)].end = static_cast<std::uint32_t>(pos_);
            return true;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9'))
        {
            out_node = number_value();
            return out_node >= 0;
        }
        return false;
    }

    int number_value()
    {
        const int n = add(Type::number);
        bool negative = false;
        if (src_[pos_] == '-')
        {
            negative = true;
            ++pos_;
        }
        double v = 0;
        bool digits = false;
        while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
        {
            v = v * 10 + (src_[pos_++] - '0');
            digits = true;
        }
        if (pos_ < src_.size() && src_[pos_] == '.')
        {
            ++pos_;
            double scale = 0.1;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
            {
                v += (src_[pos_++] - '0') * scale;
                scale *= 0.1;
                digits = true;
            }
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E'))
        {
            ++pos_;
            bool neg_exp = false;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-'))
                neg_exp = src_[pos_++] == '-';
            int exp = 0;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9' && exp < 400)
                exp = exp * 10 + (src_[pos_++] - '0');
            for (int k = 0; k < exp; ++k)
                v = neg_exp ? v / 10 : v * 10;
        }
        if (!digits)
            return fail();
        Node &x = nodes_[static_cast<std::size_t>(n)];
        x.number = negative ? -v : v;
        x.end = static_cast<std::uint32_t>(pos_);
        return n;
    }

    struct Frame
    {
        int node;
        bool object;
        int last_child = -1;
        bool awaiting_value = true; // true: read a (key+)value next; false: read ',' or close next
    };

    void attach_child(Frame &top, int child) noexcept
    {
        if (top.last_child < 0)
            nodes_[static_cast<std::size_t>(top.node)].first_child = child;
        else
            nodes_[static_cast<std::size_t>(top.last_child)].next_sibling = child;
        top.last_child = child;
        ++nodes_[static_cast<std::size_t>(top.node)].child_count;
    }

    void close_container(int node) noexcept
    {
        nodes_[static_cast<std::size_t>(node)].end = static_cast<std::uint32_t>(pos_);
    }

    // Opens node as a container frame on stack, unless it is immediately
    // empty (closed on the spot) or the depth cap is hit (ok_ cleared).
    // Returns true only when a frame was pushed. A caller holding a Frame
    // reference from before this call must not use it afterward: push_back
    // may reallocate the vector.
    bool open_or_close(int node, std::vector<Frame> &stack) noexcept
    {
        skip_ws();
        Frame f{node, nodes_[static_cast<std::size_t>(node)].type == Type::object};
        const char close = f.object ? '}' : ']';
        if (pos_ < src_.size() && src_[pos_] == close)
        {
            ++pos_;
            close_container(node);
            return false; // nothing pushed; already complete
        }
        if (static_cast<int>(stack.size()) >= max_depth)
            return fail_bool();
        stack.push_back(f);
        return true;
    }

    bool parse_iterative()
    {
        std::vector<Frame> stack;
        for (;;)
        {
            if (stack.empty())
            {
                // The very first value is the whole document; once its frame
                // (if any) is popped below, we are done.
                if (!nodes_.empty())
                    return ok_; // root fully parsed on an earlier iteration
                int node = 0;
                bool is_container = false;
                if (!begin_value(node, is_container))
                    return fail_bool();
                if (!is_container)
                    return true; // scalar document; parse() checks trailing input
                if (!open_or_close(node, stack))
                    return ok_; // empty container was the whole document
                continue;
            }

            Frame &top = stack.back();
            const char close = top.object ? '}' : ']';

            if (top.awaiting_value)
            {
                skip_ws();
                std::uint32_t kb = 0, ke = 0;
                if (top.object)
                {
                    if (!scan_string(kb, ke))
                        return fail_bool();
                    skip_ws();
                    if (pos_ >= src_.size() || src_[pos_] != ':')
                        return fail_bool();
                    ++pos_;
                    skip_ws();
                }
                int node = 0;
                bool is_container = false;
                if (!begin_value(node, is_container))
                    return fail_bool();
                nodes_[static_cast<std::size_t>(node)].key_begin = kb;
                nodes_[static_cast<std::size_t>(node)].key_end = ke;
                attach_child(top, node); // must happen before any push_back below
                if (is_container)
                {
                    if (open_or_close(node, stack))
                        continue; // new frame pushed; it is now stack.back()
                    if (!ok_)
                        return false; // open_or_close hit the depth cap
                    top.awaiting_value = false; // closed immediately; no push happened above
                }
                else
                    top.awaiting_value = false; // top is still valid: no push happened
                skip_ws();
                continue;
            }

            if (pos_ >= src_.size())
                return fail_bool();
            if (src_[pos_] == ',')
            {
                ++pos_;
                skip_ws();
                top.awaiting_value = true;
                continue;
            }
            if (src_[pos_] != close)
                return fail_bool();
            ++pos_;
            close_container(top.node);
            stack.pop_back();
            skip_ws();
            if (stack.empty())
                return true;
            stack.back().awaiting_value = false; // the popped container was a value
        }
    }

    std::string_view src_;
    std::vector<Node> nodes_;
    std::size_t pos_ = 0;
    bool ok_ = false;
};
} // namespace mini_json
