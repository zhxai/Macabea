#include "core/parse.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/model.h"
#include "core/textutil.h"

namespace macabea::core::parse::markdown {

namespace detail {
std::optional<std::vector<ImageItem>> image_only(std::string_view text);
}  // namespace detail

namespace {

// ---- local text helpers ---------------------------------------------------

bool unicode_ws(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

bool ascii_alpha_byte(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

bool is_control_char(char32_t c) { return c <= 0x1F || (c >= 0x7F && c <= 0x9F); }

std::string_view trim_unicode_start(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        if (!unicode_ws(c)) break;
        i += n;
    }
    return s.substr(i);
}

std::string_view trim_unicode(std::string_view s) {
    s = trim_unicode_start(s);
    size_t end = s.size();
    while (end > 0) {
        size_t p = utf8_prev_boundary(s, end);
        char32_t c = 0;
        utf8_decode(s, p, c);
        if (!unicode_ws(c)) break;
        end = p;
    }
    return s.substr(0, end);
}

std::vector<std::string_view> split_whitespace_unicode(std::string_view s) {
    std::vector<std::string_view> out;
    size_t i = 0, n = s.size();
    while (i < n) {
        while (i < n) {
            char32_t c = 0;
            size_t k = utf8_decode(s, i, c);
            if (!unicode_ws(c)) break;
            i += k;
        }
        if (i >= n) break;
        size_t start = i;
        while (i < n) {
            char32_t c = 0;
            size_t k = utf8_decode(s, i, c);
            if (unicode_ws(c)) break;
            i += k;
        }
        out.push_back(s.substr(start, i - start));
    }
    return out;
}

// ---- line scanners --------------------------------------------------------

struct FenceInfo {
    unsigned char ch = 0;
    uint8_t len = 0;
    uint8_t indent = 0;
    std::string info;
};

std::optional<FenceInfo> fence_open(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    std::string_view rest = line.substr(indent);
    if (rest.empty()) return std::nullopt;
    unsigned char ch = (unsigned char)rest[0];
    if (ch != '`' && ch != '~') return std::nullopt;
    size_t len = 0;
    while (len < rest.size() && (unsigned char)rest[len] == ch) ++len;
    if (len < 3 || indent > 3) return std::nullopt;
    std::string_view info = trim(rest.substr(len));
    if (ch == '`' && info.find('`') != std::string_view::npos) return std::nullopt;
    FenceInfo f;
    f.ch = ch;
    f.len = (uint8_t)std::min<size_t>(len, 255);
    f.indent = (uint8_t)indent;
    f.info = std::string(info);
    return f;
}

bool fence_close(std::string_view line, unsigned char ch, uint8_t min_len) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3) return false;
    std::string_view rest = line.substr(indent);
    size_t len = 0;
    while (len < rest.size() && (unsigned char)rest[len] == ch) ++len;
    return len >= (size_t)min_len && is_blank(rest.substr(len));
}

struct HeadingInfo {
    uint8_t level = 0;
    size_t hidden_start = 0;
    size_t hidden_end = 0;
};

std::string_view trim_end_ws(std::string_view s) {
    size_t end = s.size();
    while (end > 0 && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r')) --end;
    return s.substr(0, end);
}

std::optional<HeadingInfo> atx_heading(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3) return std::nullopt;
    std::string_view rest = line.substr(indent);
    size_t hashes = 0;
    while (hashes < rest.size() && rest[hashes] == '#') ++hashes;
    if (hashes == 0 || hashes > 6) return std::nullopt;
    std::string_view after = rest.substr(hashes);
    if (!after.empty() && after[0] != ' ' && after[0] != '\t') return std::nullopt;
    size_t hidden_start = indent + hashes;
    if (!after.empty()) hidden_start += 1;
    std::string_view content = trim_end_ws(line.substr(hidden_start));
    size_t trimmed_len = content.size();
    size_t closing = 0;
    while (closing < trimmed_len && content[trimmed_len - closing - 1] == '#') ++closing;
    size_t hidden_end = 0;
    if (closing > 0 && closing < trimmed_len &&
        content[trimmed_len - closing - 1] == ' ')
        hidden_end = closing;
    return HeadingInfo{(uint8_t)hashes, hidden_start, hidden_end};
}

bool is_thematic_break(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3) return false;
    std::string_view t = trim(line.substr(indent));
    if (t.empty()) return false;
    unsigned char first = (unsigned char)t[0];
    if (first != '-' && first != '*' && first != '_') return false;
    size_t count = 1;
    for (size_t k = 1; k < t.size(); ++k) {
        unsigned char c = (unsigned char)t[k];
        if (c == first) {
            ++count;
        } else if (c != ' ' && c != '\t') {
            return false;
        }
    }
    return count >= 3;
}

struct MarkerKind {
    bool ordered = false;
    unsigned char bullet = 0;
    uint32_t number = 0;
    unsigned char delim = 0;

    bool same_family(const MarkerKind& o) const {
        if (ordered != o.ordered) return false;
        if (!ordered) return bullet == o.bullet;
        return delim == o.delim;
    }
    std::optional<uint32_t> num() const {
        return ordered ? std::optional<uint32_t>(number) : std::nullopt;
    }
};

struct ListItemInfo {
    uint8_t indent = 0;
    MarkerKind kind;
    size_t content_start = 0;
};

std::optional<ListItemInfo> list_marker(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3 || (indent < line.size() && line[indent] == '\t')) return std::nullopt;
    std::string_view rest = line.substr(indent);
    if (rest.empty()) return std::nullopt;
    unsigned char c0 = (unsigned char)rest[0];
    MarkerKind kind;
    size_t marker_len = 0;
    if (c0 == '-' || c0 == '+' || c0 == '*') {
        if (is_thematic_break(line)) return std::nullopt;
        kind.ordered = false;
        kind.bullet = c0;
        marker_len = 1;
    } else if (c0 >= '0' && c0 <= '9') {
        size_t digits = 0;
        while (digits < rest.size() && rest[digits] >= '0' && rest[digits] <= '9') ++digits;
        if (digits > 9) return std::nullopt;
        if (digits >= rest.size() || (rest[digits] != '.' && rest[digits] != ')'))
            return std::nullopt;
        unsigned char delim = (unsigned char)rest[digits];
        uint64_t val = 0;
        for (size_t k = 0; k < digits; ++k) val = val * 10 + (uint64_t)(rest[k] - '0');
        if (val > 0xFFFFFFFFull) return std::nullopt;
        kind.ordered = true;
        kind.number = (uint32_t)val;
        kind.delim = delim;
        marker_len = digits + 1;
    } else {
        return std::nullopt;
    }
    std::string_view after = rest.substr(marker_len);
    if (!after.empty() && after[0] != ' ' && after[0] != '\t') return std::nullopt;
    size_t content_start = indent + marker_len;
    if (!after.empty()) {
        size_t spaces = skip_spaces(after, 5);
        content_start += spaces >= 5 ? 1 : spaces;
    } else {
        content_start += 1;
    }
    return ListItemInfo{(uint8_t)indent, kind, content_start};
}

std::optional<size_t> quote_strip(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3 || !(indent < line.size() && line[indent] == '>')) return std::nullopt;
    size_t n = indent + 1;
    if (n < line.size() && line[n] == ' ') n += 1;
    return n;
}

std::optional<uint8_t> setext_underline(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3) return std::nullopt;
    std::string_view rest = line.substr(indent);
    if (rest.empty()) return std::nullopt;
    unsigned char c = (unsigned char)rest[0];
    if (c != '=' && c != '-') return std::nullopt;
    size_t n = 0;
    while (n < rest.size() && (unsigned char)rest[n] == c) ++n;
    if (n >= 1 && is_blank(rest.substr(n))) return c == '=' ? (uint8_t)1 : (uint8_t)2;
    return std::nullopt;
}

std::vector<std::string> split_table_row(std::string_view line) {
    std::string_view t = trim(line);
    std::vector<std::string> cells;
    std::string cur;
    size_t i = 0, n = t.size();
    if (i < n && t[i] == '|') ++i;
    while (i < n) {
        unsigned char c = (unsigned char)t[i];
        if (c == '\\') {
            if (i + 1 < n && t[i + 1] == '|') {
                cur.push_back('|');
                i += 2;
            } else {
                cur.push_back('\\');
                ++i;
            }
        } else if (c == '|') {
            cells.push_back(std::string(trim(cur)));
            cur.clear();
            ++i;
        } else {
            cur.push_back(t[i]);
            ++i;
        }
    }
    bool ends_pipe = !t.empty() && t.back() == '|';
    bool ends_escaped_pipe =
        t.size() >= 2 && t[t.size() - 2] == '\\' && t[t.size() - 1] == '|';
    if (!(cur.empty() && ends_pipe && !ends_escaped_pipe)) {
        cells.push_back(std::string(trim(cur)));
    }
    return cells;
}

std::optional<std::vector<Align>> table_delimiter(std::string_view line) {
    std::string_view t = trim(line);
    if (t.find('-') == std::string_view::npos) return std::nullopt;
    std::vector<std::string> cells = split_table_row(t);
    std::vector<Align> aligns;
    aligns.reserve(cells.size());
    for (const auto& cell : cells) {
        std::string_view c = trim(cell);
        bool left = !c.empty() && c.front() == ':';
        bool right = !c.empty() && c.back() == ':';
        size_t start = left ? 1 : 0;
        size_t end = c.size() - (right ? 1 : 0);
        if (end <= start) return std::nullopt;
        std::string_view dashes = c.substr(start, end - start);
        for (char ch : dashes) {
            if (ch != '-') return std::nullopt;
        }
        if (left && right) {
            aligns.push_back(Align::Center);
        } else if (left) {
            aligns.push_back(Align::Left);
        } else if (right) {
            aligns.push_back(Align::Right);
        } else {
            aligns.push_back(Align::None);
        }
    }
    if (aligns.empty()) return std::nullopt;
    return aligns;
}

std::optional<std::string> parse_title_scan(std::string_view s) {
    if (s.empty()) return std::nullopt;
    char open = s[0];
    char close = 0;
    if (open == '"') close = '"';
    else if (open == '\'') close = '\'';
    else if (open == '(') close = ')';
    else return std::nullopt;
    std::string_view inner = s.substr(1);
    size_t end = inner.rfind(close);
    if (end == std::string_view::npos) return std::nullopt;
    std::string_view body = inner.substr(0, end);
    std::string out;
    out.reserve(body.size());
    for (size_t i = 0; i < body.size();) {
        if (body[i] == '\\' && i + 1 < body.size() && body[i + 1] == '"') {
            out.push_back('"');
            i += 2;
        } else {
            out.push_back(body[i]);
            ++i;
        }
    }
    return out;
}

std::optional<std::pair<std::string, std::string>> parse_destination_scan(std::string_view s) {
    if (s.empty()) return std::nullopt;
    std::string_view url;
    std::string_view rest;
    if (s.front() == '<') {
        std::string_view stripped = s.substr(1);
        size_t end = stripped.find('>');
        if (end == std::string_view::npos) return std::nullopt;
        url = stripped.substr(0, end);
        rest = stripped.substr(end + 1);
    } else {
        size_t end = s.size();
        size_t p = 0;
        while (p < s.size()) {
            char32_t c = 0;
            size_t n = utf8_decode(s, p, c);
            if (unicode_ws(c)) {
                end = p;
                break;
            }
            p += n;
        }
        url = s.substr(0, end);
        if (url.empty() || url.front() == '"' || url.front() == '\'' || url.front() == '(')
            return std::nullopt;
        rest = s.substr(end);
    }
    for (size_t p = 0; p < url.size();) {
        char32_t c = 0;
        size_t n = utf8_decode(url, p, c);
        if (is_control_char(c)) return std::nullopt;
        p += n;
    }
    rest = trim(rest);
    std::string title;
    if (!rest.empty()) {
        auto t = parse_title_scan(rest);
        if (!t) return std::nullopt;
        title = std::move(*t);
    }
    return std::make_pair(std::string(url), std::move(title));
}

struct LinkDefScan {
    std::string label;
    std::string url;
    std::string title;
};

std::optional<LinkDefScan> link_definition(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3 || !(indent < line.size() && line[indent] == '[')) return std::nullopt;
    std::string_view rest = line.substr(indent + 1);
    size_t close = rest.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    std::string_view label = rest.substr(0, close);
    if (label.empty() || label.size() > 999 || label.find('[') != std::string_view::npos ||
        label.find('\n') != std::string_view::npos)
        return std::nullopt;
    std::string_view after = rest.substr(close + 1);
    if (after.empty() || after[0] != ':') return std::nullopt;
    after = trim(after.substr(1));
    auto dest = parse_destination_scan(after);
    if (!dest) return std::nullopt;
    return LinkDefScan{unescape_markup(label), std::move(dest->first), std::move(dest->second)};
}

struct FootnoteScan {
    std::string label;
    size_t prefix = 0;
};

std::optional<FootnoteScan> footnote_definition(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3) return std::nullopt;
    if (!(indent + 1 < line.size() && line[indent] == '[' && line[indent + 1] == '^'))
        return std::nullopt;
    std::string_view rest = line.substr(indent + 2);
    size_t close = rest.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    std::string_view label = rest.substr(0, close);
    if (label.empty() || label.size() > 200) return std::nullopt;
    for (size_t p = 0; p < label.size();) {
        char32_t c = 0;
        size_t n = utf8_decode(label, p, c);
        if (unicode_ws(c) || c == '[' || c == ']' || c == '^') return std::nullopt;
        p += n;
    }
    std::string_view after = rest.substr(close + 1);
    if (after.empty() || after[0] != ':') return std::nullopt;
    size_t prefix = indent + 2 + close + 1;
    if (after.size() > 1 && after[1] == ' ') prefix += 1;
    return FootnoteScan{std::string(label), prefix};
}

bool html_block_start(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3) return false;
    std::string_view rest = line.substr(indent);
    if (rest.empty() || rest[0] != '<') return false;
    std::string_view after = rest.substr(1);
    if (starts_with(after, "!--") || starts_with(after, "?") || starts_with(after, "![CDATA["))
        return true;
    std::string_view after_tag = (!after.empty() && after[0] == '/') ? after.substr(1) : after;
    if (after_tag.empty()) return false;
    unsigned char c0 = (unsigned char)after_tag[0];
    if (ascii_alpha_byte(c0)) {
        size_t name_len = 0;
        while (name_len < after_tag.size()) {
            unsigned char c = (unsigned char)after_tag[name_len];
            if (is_ascii_alphanumeric((char32_t)c) || c == '-')
                ++name_len;
            else
                break;
        }
        bool ok = name_len >= after_tag.size() || after_tag[name_len] == ' ' ||
                  after_tag[name_len] == '\t' || after_tag[name_len] == '>';
        if (ok) return true;
        return starts_with(after_tag.substr(name_len), "/>");
    }
    if (c0 == '!') {
        return after_tag.size() >= 2 && ascii_alpha_byte((unsigned char)after_tag[1]);
    }
    return false;
}

std::optional<std::pair<MathDelim, size_t>> display_math_open(std::string_view line) {
    size_t indent = skip_spaces(line, 4);
    if (indent > 3) return std::nullopt;
    std::string_view rest = line.substr(indent);
    if (starts_with(rest, "$$")) return std::make_pair(MathDelim::DollarDollar, indent + 2);
    if (starts_with(rest, "\\[")) return std::make_pair(MathDelim::Bracket, indent + 2);
    return std::nullopt;
}

// ---- table cell helpers ----------------------------------------------------

std::string escape_cell(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0, n = s.size();
    while (i < n) {
        char c = s[i];
        if (c == '\\' && i + 1 < n && s[i + 1] == '|') {
            out += "\\|";
            i += 2;
        } else if (c == '|') {
            out += "\\|";
            ++i;
        } else if (c == '\n' || c == '\r') {
            out.push_back(' ');
            ++i;
        } else {
            out.push_back(c);
            ++i;
        }
    }
    return out;
}

size_t display_width(std::string_view s) {
    size_t w = 0;
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        w += is_cjk(c) ? 2 : 1;
        i += n;
    }
    return w;
}

// ---- block parser ---------------------------------------------------------

uint32_t after_closer(const Lines& lines, uint32_t line, size_t from, Ctx& ctx);
std::optional<uint32_t> math_block(const Lines& lines, uint32_t start, MathDelim delim,
                                   size_t open_len, Ctx& ctx);
bool is_block_start(std::string_view l);
uint32_t table_block(const Lines& lines, uint32_t start, std::vector<Align> aligns, Ctx& ctx);
uint32_t paragraph(const Lines& lines, uint32_t start, Ctx& ctx);

std::optional<size_t> find_closer(std::string_view l, MathDelim delim) {
    if (delim == MathDelim::DollarDollar) {
        size_t i = 0;
        while (true) {
            size_t at = l.find("$$", i);
            if (at == std::string_view::npos) return std::nullopt;
            bool before_ok = at == 0 || l[at - 1] != '$';
            size_t after = at + 2;
            bool after_ok = after >= l.size() || l[after] != '$';
            if (before_ok && after_ok) return at;
            i = at + 1;
        }
    }
    if (delim == MathDelim::Bracket) {
        size_t i = 0;
        while (true) {
            size_t at = l.find("\\]", i);
            if (at == std::string_view::npos) return std::nullopt;
            size_t backslashes = 0;
            size_t k = at;
            while (k > 0 && l[k - 1] == '\\') {
                ++backslashes;
                --k;
            }
            if (backslashes % 2 == 0) return at;
            i = at + 1;
        }
    }
    return std::nullopt;
}

std::optional<uint32_t> math_block(const Lines& lines, uint32_t start, MathDelim delim,
                                   size_t open_len, Ctx& ctx) {
    uint32_t n = lines.count();
    std::string_view t = lines.get(start);
    std::string_view rest = t.substr(std::min(open_len, t.size()));
    Element el = Element::with_data({start, start + 1}, MathEl{delim});
    std::string content;
    if (!trim(rest).empty()) {
        el.hidden_start[0] = (uint32_t)open_len;
        auto p = find_closer(rest, delim);
        if (p) {
            size_t pp = *p;
            if (trim(rest.substr(0, pp)).empty()) return std::nullopt;
            el.hidden_end[0] = (uint32_t)(rest.size() - pp);
            ctx.kind = TopKind::Math;
            ctx.push(std::move(el));
            return after_closer(lines, start, open_len + pp + 2, ctx);
        }
        content.append(rest);
        content.push_back('\n');
    } else {
        el.hidden_start[0] = (uint32_t)t.size();
    }

    uint32_t limit = std::min<uint32_t>(start + 400, n);
    uint32_t j = start + 1;
    uint32_t blank_run = 0;
    bool blank_inside = false;
    while (j < limit) {
        std::string_view l = lines.get(j);
        if (is_blank(l)) {
            ++blank_run;
            blank_inside = true;
            if (blank_run > 3) return std::nullopt;
            ++j;
            continue;
        }
        blank_run = 0;
        auto p = find_closer(l, delim);
        if (p) {
            size_t pp = *p;
            if (pp > 0) {
                content.append(l.substr(0, pp));
                content.push_back('\n');
            }
            if (trim(content).empty()) return std::nullopt;
            if (blank_inside && !looks_like_math(content)) return std::nullopt;
            el.lines = {start, j + 1};
            el.hidden_start.resize(el.lines.len(), 0);
            el.hidden_end.assign(el.lines.len(), 0);
            el.hidden_end[(size_t)j - start] = (uint32_t)(l.size() - pp);
            ctx.kind = TopKind::Math;
            ctx.push(std::move(el));
            return after_closer(lines, j, pp + 2, ctx);
        }
        content.append(l);
        content.push_back('\n');
        ++j;
    }
    return std::nullopt;
}

uint32_t after_closer(const Lines& lines, uint32_t line, size_t from, Ctx& ctx) {
    std::string_view l = lines.get(line);
    size_t f = std::min(from, l.size());
    std::string_view rest = l.substr(f);
    if (trim(rest).empty()) return line + 1;
    std::string_view rest_trimmed = trim_unicode_start(rest);
    size_t prefix = from + (rest.size() - rest_trimmed.size());
    uint32_t n = lines.count();
    uint32_t end = line + 1;
    std::optional<std::pair<uint8_t, uint32_t>> heading;
    while (end < n) {
        std::string_view next = lines.get(end);
        if (is_blank(next) || is_block_start(next) || footnote_definition(next).has_value() ||
            link_definition(next).has_value())
            break;
        auto level = setext_underline(next);
        if (level) {
            heading = std::make_pair(*level, (uint32_t)next.size());
            ++end;
            break;
        }
        ++end;
    }
    if (heading) {
        ctx.kind = TopKind::Heading;
        Element el = Element::text_with_prefix({line, end}, TextKind::heading(heading->first),
                                               (uint32_t)prefix);
        el.hide_line(end - 1 - line, heading->second);
        HeadingDef hd;
        hd.line = line;
        hd.level = heading->first;
        hd.style = 0;
        hd.text = std::string(trim(rest));
        ctx.defs.headings.push_back(std::move(hd));
        ctx.push(std::move(el));
    } else {
        ctx.push(Element::text_with_prefix({line, end}, TextKind::paragraph(), (uint32_t)prefix));
    }
    ctx.kind = TopKind::Math;
    return end;
}

uint32_t paragraph(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start + 1;
    while (end < n) {
        std::string_view l = lines.get(end);
        if (is_blank(l)) break;
        if (auto level = setext_underline(l)) {
            ctx.kind = TopKind::Heading;
            Element el = Element::text({start, end + 1}, TextKind::heading(*level));
            el.hide_line(end - start, (uint32_t)l.size());
            HeadingDef hd;
            hd.line = start;
            hd.level = *level;
            hd.style = 0;
            hd.text = std::string(trim(lines.get(start)));
            ctx.defs.headings.push_back(std::move(hd));
            ctx.push(std::move(el));
            return end + 1;
        }
        if (l.find('|') != std::string_view::npos && end + 1 < n) {
            if (table_delimiter(lines.get(end + 1))) {
                uint32_t header = end;
                if (header > start) {
                    ctx.kind = TopKind::Paragraph;
                    ctx.push(Element::text({start, header}, TextKind::paragraph()));
                }
                auto aligns = table_delimiter(lines.get(header + 1));
                std::vector<Align> a = aligns ? std::move(*aligns) : std::vector<Align>{};
                return table_block(lines, header, std::move(a), ctx);
            }
        }
        if (is_block_start(l)) {
            if (auto dm = display_math_open(l)) {
                if (end > start) ctx.push(Element::text({start, end}, TextKind::paragraph()));
                if (auto next = math_block(lines, end, dm->first, dm->second, ctx)) return *next;
                if (end > start) ctx.els.pop_back();
            }
            break;
        }
        if (end > start && (footnote_definition(l).has_value() || link_definition(l).has_value()))
            break;
        ++end;
    }

    std::string_view first = lines.get(start);
    if (auto fd = footnote_definition(first)) {
        ctx.kind = TopKind::Meta;
        ctx.push(Element::text_with_prefix({start, end}, TextKind::footnote_def(fd->label),
                                           (uint32_t)fd->prefix));
        FootnoteDef f;
        f.label = fd->label;
        f.line = start;
        ctx.defs.footnotes.push_back(std::move(f));
        return end;
    }
    if (link_definition(first)) {
        ctx.kind = TopKind::Meta;
        for (uint32_t i = start; i < end; ++i) {
            std::string_view l = lines.get(i);
            if (auto ld = link_definition(l)) {
                LinkDef d;
                d.label = ld->label;
                d.url = ld->url;
                d.title = ld->title;
                ctx.defs.links.push_back(std::move(d));
            }
            ctx.push(Element::text({i, i + 1}, TextKind::meta()));
        }
        return end;
    }
    if (end - start <= 40) {
        std::string text;
        for (uint32_t i = start; i < end; ++i) {
            if (!text.empty()) text.push_back('\n');
            text.append(lines.get(i));
        }
        if (auto items = detail::image_only(text)) {
            ctx.kind = TopKind::Images;
            ImagesEl im;
            im.items = std::move(*items);
            ctx.push(Element::with_data({start, end}, std::move(im)));
            return end;
        }
    }
    ctx.kind = TopKind::Paragraph;
    ctx.push(Element::text({start, end}, TextKind::paragraph()));
    return end;
}

bool is_block_start(std::string_view l) {
    if (fence_open(l).has_value() || atx_heading(l).has_value() || is_thematic_break(l) ||
        quote_strip(l).has_value() || display_math_open(l).has_value())
        return true;
    if (auto m = list_marker(l)) {
        size_t cs = std::min(m->content_start, l.size());
        std::string_view content = trim(l.substr(cs));
        return !content.empty() || m->kind.num() == std::optional<uint32_t>(1);
    }
    size_t indent = skip_spaces(l, 4);
    std::string_view rest = l.substr(std::min(indent, l.size()));
    if (starts_with(rest, "<!--") || starts_with(rest, "<?")) return true;
    if (starts_with(rest, "<!")) {
        std::string_view after = rest.substr(2);
        if (!(after.size() >= 1 && ascii_alpha_byte((unsigned char)after[0]))) return true;
    }
    return false;
}

Ctx parse_inner(std::vector<std::string> inner) {
    VecLines vl(std::move(inner));
    Ctx ctx;
    parse_range(vl, DocLang::Markdown, 0, vl.count(), ctx);
    return ctx;
}

uint32_t quote_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    std::vector<std::string> inner;
    std::vector<uint32_t> stripped;
    uint32_t j = start;
    while (j < n) {
        std::string_view l = lines.get(j);
        auto s = quote_strip(l);
        if (!s) break;
        inner.emplace_back(l.substr(std::min(*s, l.size())));
        stripped.push_back((uint32_t)*s);
        ++j;
    }
    ctx.kind = TopKind::Quote;
    uint32_t lazy = 0;
    while (j < n && lazy < 200) {
        std::string_view l = lines.get(j);
        if (is_blank(l) || is_block_start(l) || quote_strip(l).has_value()) break;
        inner.emplace_back(l);
        Ctx probe = parse_inner(inner);
        bool ends_open = !probe.els.empty() && el_is_text(probe.els.back().data) &&
                         probe.els.back().lines.end == (uint32_t)inner.size();
        if (!ends_open) {
            inner.pop_back();
            break;
        }
        stripped.push_back(0);
        ++j;
        ++lazy;
    }
    Ctx inner_ctx = parse_inner(std::move(inner));
    lift(inner_ctx.els, start, stripped);
    lift_defs(inner_ctx.defs, start);
    for (auto& el : inner_ctx.els) {
        el.quote = (uint8_t)std::min<uint32_t>((uint32_t)el.quote + 1, 255);
        el.indent_em += 1.0f;
    }
    for (auto& el : inner_ctx.els) ctx.els.push_back(std::move(el));
    merge_defs(ctx, std::move(inner_ctx.defs));
    return j;
}

struct Item {
    std::vector<std::string> inner;
    std::vector<uint32_t> stripped;
    uint32_t end = 0;
};

Item collect_item(const Lines& lines, uint32_t start, const ListItemInfo& m) {
    uint32_t n = lines.count();
    size_t width = m.content_start;
    std::string_view first = lines.get(start);
    Item item;
    item.inner.emplace_back(first.substr(std::min(width, first.size())));
    item.stripped.push_back((uint32_t)width);
    uint32_t j = start + 1;
    uint32_t end = start + 1;
    std::optional<std::pair<unsigned char, uint8_t>> fence;
    if (auto f = fence_open(item.inner[0])) fence = std::make_pair(f->ch, f->len);
    uint32_t pending_blanks = 0;
    while (j < n) {
        std::string_view l = lines.get(j);
        if (is_blank(l)) {
            ++pending_blanks;
            ++j;
            continue;
        }
        size_t indent = indent_columns(l);
        if (indent >= width) {
            if (pending_blanks > 0) {
                for (uint32_t k = 0; k < pending_blanks; ++k) {
                    item.inner.emplace_back();
                    item.stripped.push_back(0);
                }
                pending_blanks = 0;
            }
            size_t s = skip_spaces(l, width);
            std::string_view content = l.substr(std::min(s, l.size()));
            if (fence) {
                if (fence_close(content, fence->first, fence->second)) fence.reset();
            } else if (auto f = fence_open(content)) {
                fence = std::make_pair(f->ch, f->len);
            }
            item.inner.emplace_back(content);
            item.stripped.push_back((uint32_t)s);
            end = j + 1;
            ++j;
            continue;
        }
        if (!fence && pending_blanks == 0 && !list_marker(l).has_value() && !is_block_start(l)) {
            item.inner.emplace_back(l);
            item.stripped.push_back(0);
            end = j + 1;
            ++j;
            continue;
        }
        break;
    }
    item.end = end;
    return item;
}

uint32_t list_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    auto first_marker = list_marker(lines.get(start));
    std::optional<MarkerKind> family;
    if (first_marker) family = first_marker->kind;
    auto same = [&](const MarkerKind& kind) { return family.has_value() && family->same_family(kind); };
    uint32_t j = start;
    ctx.kind = TopKind::List;
    while (j < n) {
        std::string_view l = lines.get(j);
        auto mo = list_marker(l);
        if (!mo) break;
        if (!same(mo->kind)) break;
        ListItemInfo m = *mo;
        Item item = collect_item(lines, j, m);
        bool empty_start = !item.inner.empty() && trim_unicode(item.inner[0]).empty();
        uint32_t item_start = j;
        Ctx item_ctx = parse_inner(std::move(item.inner));
        lift(item_ctx.els, item_start, item.stripped);
        lift_defs(item_ctx.defs, item_start);
        for (auto& el : item_ctx.els) el.indent_em += 1.75f;
        if (item_ctx.els.empty()) {
            item_ctx.els.push_back(Element::text_with_prefix(
                {j, j + 1}, TextKind::list_item(), (uint32_t)lines.get(j).size()));
        } else if (empty_start) {
            absorb_marker_line(item_ctx.els, j, item.stripped);
        }
        if (!item_ctx.els.empty()) {
            Element& first = item_ctx.els.front();
            if (m.kind.ordered) {
                first.marker = Marker::number_m(m.kind.number);
            } else {
                first.marker = Marker::bullet();
            }
            if (auto* tel = first.text_el()) {
                if (tel->kind.tag == TextKind::Tag::Paragraph) tel->kind = TextKind::list_item();
            }
        }
        for (auto& el : item_ctx.els) ctx.els.push_back(std::move(el));
        merge_defs(ctx, std::move(item_ctx.defs));

        j = item.end;
        while (j < n && is_blank(lines.get(j))) ++j;
        if (j >= n) {
            j = item.end;
            break;
        }
        auto nm = list_marker(lines.get(j));
        if (!(nm && same(nm->kind))) {
            j = item.end;
            break;
        }
    }
    return j;
}

uint32_t fence_block(const Lines& lines, uint32_t start, const FenceInfo& f, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start + 1;
    bool closed = false;
    while (end < n) {
        if (fence_close(lines.get(end), f.ch, f.len)) {
            closed = true;
            break;
        }
        ++end;
    }
    uint32_t after = closed ? end + 1 : end;
    std::vector<std::string_view> words = split_whitespace_unicode(f.info);
    std::string lang;
    if (!words.empty()) {
        std::string_view w = words[0];
        size_t a = 0, b = w.size();
        while (a < b && (w[a] == '{' || w[a] == '}')) ++a;
        while (b > a && (w[b - 1] == '{' || w[b - 1] == '}')) --b;
        lang.assign(w.substr(a, b - a));
    }
    std::string info;
    for (size_t k = 1; k < words.size(); ++k) {
        if (!info.empty()) info.push_back(' ');
        info.append(words[k]);
    }

    Element el;
    if (f.ch == '`' && iequals_ascii(lang, "math")) {
        ctx.kind = TopKind::Math;
        el = Element::with_data({start, after}, MathEl{MathDelim::Directive});
    } else {
        ctx.kind = TopKind::Code;
        CodeEl ce;
        ce.content = {start + 1, end};
        ce.lang = lang;
        ce.info = info;
        ce.style = CodeStyle::fence((char)f.ch, f.len, f.indent, closed);
        el = Element::with_data({start, after}, std::move(ce));
    }
    el.hide_line(0, (uint32_t)lines.get(start).size());
    for (uint32_t i = 1; i < el.lines.len(); ++i) {
        uint32_t phys = start + i;
        if (closed && phys == end) {
            el.hide_line(i, (uint32_t)lines.get(phys).size());
        } else {
            std::string_view l = lines.get(phys);
            el.hidden_start[i] =
                std::min<uint32_t>((uint32_t)f.indent, (uint32_t)leading_whitespace(l));
        }
    }
    ctx.push(std::move(el));
    return after;
}

uint32_t indented_code(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start;
    while (end < n) {
        std::string_view l = lines.get(end);
        if (is_blank(l)) {
            uint32_t k = end + 1;
            while (k < n && is_blank(lines.get(k))) ++k;
            if (k < n && indent_columns(lines.get(k)) >= 4) {
                end = k;
                continue;
            }
            break;
        }
        if (indent_columns(l) < 4) break;
        ++end;
    }
    ctx.kind = TopKind::Code;
    CodeEl ce;
    ce.content = {start, end};
    ce.style = CodeStyle::indented();
    Element el = Element::with_data({start, end}, std::move(ce));
    for (uint32_t i = start; i < end; ++i) {
        el.hidden_start[(size_t)i - start] =
            (uint32_t)std::min<size_t>(4, leading_whitespace(lines.get(i)));
    }
    ctx.push(std::move(el));
    return end;
}

uint32_t html_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start + 1;
    while (end < n && !is_blank(lines.get(end))) ++end;
    ctx.kind = TopKind::Raw;
    ctx.push(Element::text({start, end}, TextKind::meta()));
    return end;
}

bool interrupts_table(std::string_view l) {
    return is_blank(l) || fence_open(l).has_value() || atx_heading(l).has_value() ||
           is_thematic_break(l) || quote_strip(l).has_value() ||
           display_math_open(l).has_value() || html_block_start(l);
}

uint32_t table_block(const Lines& lines, uint32_t start, std::vector<Align> aligns, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start + 2;
    while (end < n) {
        std::string_view l = lines.get(end);
        if (interrupts_table(l) || l.find('|') == std::string_view::npos) break;
        ++end;
    }
    std::vector<std::vector<std::string>> rows;
    rows.reserve(end - start);
    size_t cols = aligns.size();
    for (uint32_t i = start; i < end; ++i) {
        if (i == start + 1) continue;
        std::vector<std::string> cells = split_table_row(lines.get(i));
        if (cells.size() > cols) cols = cells.size();
        rows.push_back(std::move(cells));
    }
    for (auto& row : rows) {
        while (row.size() < cols) row.emplace_back();
    }
    if (aligns.size() < cols) aligns.resize(cols, Align::None);
    ctx.kind = TopKind::Table;
    std::string_view first = lines.get(start);
    size_t k = 0;
    while (k < first.size() && (first[k] == ' ' || first[k] == '\t')) ++k;
    TableEl te;
    te.syntax = TableSyntax::Pipe;
    te.rows = std::move(rows);
    te.header_rows = 1;
    te.aligns = std::move(aligns);
    te.indent.assign(first.substr(0, k));
    Element el = Element::with_data({start, end}, std::move(te));
    el.hide_line(1, (uint32_t)lines.get(start + 1).size());
    ctx.push(std::move(el));
    return end;
}

}  // namespace

uint32_t parse_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    std::string_view t = lines.get(start);

    if (auto f = fence_open(t)) return fence_block(lines, start, *f, ctx);
    if (auto h = atx_heading(t)) {
        ctx.kind = TopKind::Heading;
        Element el = Element::text_with_prefix({start, start + 1}, TextKind::heading(h->level),
                                               (uint32_t)h->hidden_start);
        el.hidden_end[0] = (uint32_t)h->hidden_end;
        size_t text_end = t.size() - h->hidden_end;
        std::string title(trim(t.substr(h->hidden_start, text_end - h->hidden_start)));
        HeadingDef hd;
        hd.line = start;
        hd.level = h->level;
        hd.style = 0;
        hd.text = std::move(title);
        ctx.defs.headings.push_back(std::move(hd));
        ctx.push(std::move(el));
        return start + 1;
    }
    if (is_thematic_break(t)) {
        ctx.kind = TopKind::Rule;
        Element el = Element::with_data({start, start + 1}, RuleData{});
        el.hide_line(0, (uint32_t)t.size());
        ctx.push(std::move(el));
        return start + 1;
    }
    if (quote_strip(t).has_value()) return quote_block(lines, start, ctx);
    if (list_marker(t).has_value()) return list_block(lines, start, ctx);
    if (auto dm = display_math_open(t)) {
        if (auto next = math_block(lines, start, dm->first, dm->second, ctx)) return *next;
    }
    if (indent_columns(t) >= 4) return indented_code(lines, start, ctx);
    if (html_block_start(t)) return html_block(lines, start, ctx);
    if (t.find('|') != std::string_view::npos && start + 1 < lines.count()) {
        auto aligns = table_delimiter(lines.get(start + 1));
        if (aligns) return table_block(lines, start, std::move(*aligns), ctx);
    }
    return paragraph(lines, start, ctx);
}

std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, uint32_t start) {
    Ctx ctx;
    uint32_t next = parse_block(lines, start, ctx);
    return {finish(std::move(ctx), start, next), next};
}

std::string render_pipe_table(const std::vector<std::vector<std::string>>& rows,
                              const std::vector<Align>& aligns, size_t header_rows,
                              const std::string& indent) {
    size_t cols = 0;
    for (const auto& r : rows) {
        if (r.size() > cols) cols = r.size();
    }
    std::vector<size_t> widths(cols, 3);
    for (size_t c = 0; c < cols; ++c) {
        size_t maxw = 0;
        for (const auto& r : rows) {
            if (c < r.size()) {
                size_t w = display_width(escape_cell(r[c]));
                if (w > maxw) maxw = w;
            }
        }
        widths[c] = std::max<size_t>(maxw, 3);
    }
    std::string out;
    for (size_t r = 0; r < rows.size(); ++r) {
        if (r > 0) out.push_back('\n');
        out += indent;
        out.push_back('|');
        const auto& row = rows[r];
        for (size_t c = 0; c < cols; ++c) {
            std::string cell =
                escape_cell(c < row.size() ? std::string_view(row[c]) : std::string_view());
            size_t w = display_width(cell);
            size_t pad = widths[c] > w ? widths[c] - w : 0;
            Align align = c < aligns.size() ? aligns[c] : Align::None;
            size_t left = 0, right = 0;
            if (align == Align::Right) {
                left = pad;
                right = 0;
            } else if (align == Align::Center) {
                left = pad / 2;
                right = pad - pad / 2;
            } else {
                left = 0;
                right = pad;
            }
            out.push_back(' ');
            out.append(left, ' ');
            out += cell;
            out.append(right, ' ');
            out += " |";
        }
        if (r + 1 == header_rows) {
            out.push_back('\n');
            out += indent;
            out.push_back('|');
            for (size_t c = 0; c < cols; ++c) {
                Align align = c < aligns.size() ? aligns[c] : Align::None;
                size_t left = (align == Align::Left || align == Align::Center) ? 1 : 0;
                size_t right = (align == Align::Right || align == Align::Center) ? 1 : 0;
                out.push_back(' ');
                if (left == 1) out.push_back(':');
                size_t dashes = widths[c] > (left + right) ? widths[c] - (left + right) : 0;
                if (dashes < 1) dashes = 1;
                out.append(dashes, '-');
                if (right == 1) out.push_back(':');
                out += " |";
            }
        }
    }
    return out;
}

}  // namespace macabea::core::parse::markdown
