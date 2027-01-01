#include "core/parse.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/textutil.h"

namespace macabea::core::parse::asciidoc {
namespace {

inline void append_sv(std::string& out, std::string_view sv) {
    if (!sv.empty()) out.append(sv.data(), sv.size());
}

// ---- Unicode / string helpers --------------------------------------------

bool is_whitespace_cp(char32_t c) {
    return c == ' ' || (c >= '\t' && c <= '\r') || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

std::string_view trim_start_sp_tab(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string_view ustrip_start(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t nb = utf8_decode(s, i, c);
        if (!is_whitespace_cp(c)) break;
        i += nb;
    }
    return s.substr(i);
}

std::string_view ustrip_end(std::string_view s) {
    size_t b = s.size();
    while (b > 0) {
        size_t p = utf8_prev_boundary(s, b);
        char32_t c = 0;
        utf8_decode(s, p, c);
        if (!is_whitespace_cp(c)) break;
        b = p;
    }
    return s.substr(0, b);
}

std::string_view utrim(std::string_view s) { return ustrip_end(ustrip_start(s)); }

std::vector<std::string_view> split_ws(std::string_view s) {
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size()) {
            char32_t c = 0;
            size_t nb = utf8_decode(s, i, c);
            if (!is_whitespace_cp(c)) break;
            i += nb;
        }
        if (i >= s.size()) break;
        size_t start = i;
        while (i < s.size()) {
            char32_t c = 0;
            size_t nb = utf8_decode(s, i, c);
            if (is_whitespace_cp(c)) break;
            i += nb;
        }
        out.push_back(s.substr(start, i - start));
    }
    return out;
}

std::string_view trim_quotes(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == '"' || s[a] == '\'')) ++a;
    while (b > a && (s[b - 1] == '"' || s[b - 1] == '\'')) --b;
    return s.substr(a, b - a);
}

std::optional<char32_t> char_at_boundary(std::string_view text, size_t at) {
    if (at >= text.size() || !utf8_is_boundary(text, at)) return std::nullopt;
    char32_t c = 0;
    utf8_decode(text, at, c);
    return c;
}

std::optional<char32_t> char_before_boundary(std::string_view text, size_t at) {
    if (at > text.size() || !utf8_is_boundary(text, at)) return std::nullopt;
    if (at == 0) return std::nullopt;
    size_t p = utf8_prev_boundary(text, at);
    char32_t c = 0;
    utf8_decode(text, p, c);
    return c;
}

bool parse_uint_dec(std::string_view s, unsigned long long limit, unsigned long long& out) {
    if (s.empty()) return false;
    size_t i = 0;
    if (s[0] == '+') i = 1;
    if (i >= s.size()) return false;
    unsigned long long v = 0;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c < '0' || c > '9') return false;
        unsigned long long d = (unsigned long long)(c - '0');
        if (d > limit) return false;
        if (v > (limit - d) / 10) return false;
        v = v * 10 + d;
    }
    out = v;
    return true;
}

bool parse_u32_dec(std::string_view s, uint32_t& out) {
    unsigned long long v = 0;
    if (!parse_uint_dec(s, 0xFFFFFFFFull, v)) return false;
    out = (uint32_t)v;
    return true;
}

bool parse_size_dec(std::string_view s, size_t& out) {
    unsigned long long v = 0;
    if (!parse_uint_dec(s, (unsigned long long)std::numeric_limits<size_t>::max(), v)) return false;
    out = (size_t)v;
    return true;
}

bool parse_u32_hex(std::string_view s, uint32_t& out) {
    if (s.empty()) return false;
    size_t i = 0;
    if (s[0] == '+') i = 1;
    if (i >= s.size()) return false;
    unsigned long long v = 0;
    for (; i < s.size(); ++i) {
        char c = s[i];
        int d = 0;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        if (v > (0xFFFFFFFFull - (unsigned long long)d) / 16) return false;
        v = v * 16 + (unsigned long long)d;
    }
    out = (uint32_t)v;
    return true;
}

bool parse_f32(std::string_view s, float& out) {
    if (s.empty()) return false;
    unsigned char f0 = (unsigned char)s[0];
    if (f0 == ' ' || f0 == '\t' || f0 == '\n' || f0 == '\r' || f0 == '\f' || f0 == '\v')
        return false;
    std::string tmp(s);
    size_t p = 0;
    if (tmp[p] == '+' || tmp[p] == '-') ++p;
    if (p + 1 < tmp.size() && tmp[p] == '0' && (tmp[p + 1] == 'x' || tmp[p + 1] == 'X'))
        return false;
    char* end = nullptr;
    float v = std::strtof(tmp.c_str(), &end);
    if (end == tmp.c_str()) return false;
    if ((size_t)(end - tmp.c_str()) != tmp.size()) return false;
    out = v;
    return true;
}

// ---- Line scanner ---------------------------------------------------------

struct Heading {
    uint8_t level = 0;
    size_t hidden_start = 0;
    size_t hidden_end = 0;
};

struct Underline {
    uint8_t level = 0;
    size_t len = 0;
};

struct Delim {
    uint8_t ch = 0;
    uint8_t len = 0;
};

struct Attribute {
    std::vector<std::string> positional;
    std::vector<std::pair<std::string, std::string>> named;
    std::optional<std::string> anchor;

    bool is(std::string_view name) const {
        if (positional.empty()) return false;
        return iequals_ascii(positional[0], name);
    }
    const std::string* get(std::string_view name) const {
        for (const auto& kv : named) {
            if (iequals_ascii(kv.first, name)) return &kv.second;
        }
        return nullptr;
    }
    void extend(Attribute other) {
        positional.insert(positional.end(), std::make_move_iterator(other.positional.begin()),
                          std::make_move_iterator(other.positional.end()));
        named.insert(named.end(), std::make_move_iterator(other.named.begin()),
                     std::make_move_iterator(other.named.end()));
        if (other.anchor) anchor = std::move(other.anchor);
    }
    bool is_empty() const { return positional.empty() && named.empty() && !anchor.has_value(); }
};

struct MarkerKind {
    enum class Tag { Bullet, Auto, Numbered };
    Tag tag = Tag::Bullet;
    uint32_t number = 0;
    std::string text;
};

struct ListItem {
    MarkerKind kind;
    uint8_t level = 1;
    size_t indent = 0;
    size_t marker_len = 0;
    size_t content_start = 0;
};

std::optional<Heading> scan_heading(std::string_view line) {
    std::string_view t = trim(line);
    if (t.empty() || t[0] != '=') return std::nullopt;
    size_t run = 0;
    while (run < t.size() && t[run] == '=') ++run;
    if (run > 6 || t.size() == run) return std::nullopt;
    std::string_view rest = t.substr(run);
    if (run == 1) {
        char32_t c = 0;
        utf8_decode(rest, 0, c);
        if (!is_whitespace_cp(c)) return std::nullopt;
    }
    size_t ws = leading_whitespace(line);
    size_t lead = rest.size() - ustrip_start(rest).size();
    Heading h;
    h.level = (uint8_t)(run - 1);
    h.hidden_start = ws + run + lead;
    h.hidden_end = line.size() - ustrip_end(line).size();
    return h;
}

std::optional<Underline> scan_underline(std::string_view line) {
    std::string_view t = trim(line);
    if (t.empty()) return std::nullopt;
    unsigned char first = (unsigned char)t[0];
    if (t.size() < 2) return std::nullopt;
    for (char c : t) {
        if ((unsigned char)c != first) return std::nullopt;
    }
    uint8_t level = 0;
    switch (first) {
        case '=': level = 0; break;
        case '-': level = 1; break;
        case '~': level = 2; break;
        case '^': level = 3; break;
        case '+': level = 4; break;
        default: return std::nullopt;
    }
    Underline u;
    u.level = level;
    u.len = utf8_count(t);
    return u;
}

std::optional<Delim> scan_delimiter(std::string_view line) {
    std::string_view t = trim(line);
    if (t.empty()) return std::nullopt;
    unsigned char first = (unsigned char)t[0];
    for (char c : t) {
        if ((unsigned char)c != first) return std::nullopt;
    }
    size_t len = t.size();
    bool ok = false;
    if (first == '-') ok = len == 2 || len >= 4;
    else if (first == '=' || first == '_' || first == '*' || first == '/' || first == '+' ||
             first == '.')
        ok = len >= 4;
    if (!ok) return std::nullopt;
    Delim d;
    d.ch = first;
    d.len = (uint8_t)std::min<size_t>(len, 255);
    return d;
}

std::optional<uint8_t> scan_table_border(std::string_view line) {
    std::string_view t = trim(line);
    if (t.empty()) return std::nullopt;
    unsigned char first = (unsigned char)t[0];
    if (first != '|' && first != ',' && first != ':') return std::nullopt;
    std::string_view rest = t.substr(1);
    if (rest.size() < 3) return std::nullopt;
    for (char c : rest) {
        if (c != '=') return std::nullopt;
    }
    return (uint8_t)first;
}

std::vector<std::string> split_items(std::string_view text) {
    std::vector<std::string> out;
    size_t depth = 0;
    std::optional<char32_t> quote;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        char32_t c = 0;
        size_t nb = utf8_decode(text, i, c);
        if (quote) {
            if (c == *quote) quote.reset();
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '[' || c == '{' || c == '(') {
            depth += 1;
        } else if (c == ']' || c == '}' || c == ')') {
            depth = depth > 0 ? depth - 1 : 0;
        } else if (c == ',' && depth == 0) {
            out.emplace_back(trim(text.substr(start, i - start)));
            start = i + 1;
        }
        i += nb;
    }
    out.emplace_back(trim(text.substr(start)));
    return out;
}

std::optional<Attribute> scan_attribute(std::string_view line) {
    std::string_view t = trim(line);
    if (t.size() < 2 || t.front() != '[' || t.back() != ']') return std::nullopt;
    std::string_view inner = t.substr(1, t.size() - 2);
    if (inner.empty()) return std::nullopt;
    Attribute attr;
    if (t.substr(0, 2) == "[[" && t.substr(t.size() - 2) == "]]") {
        attr.anchor = std::string(trim(inner.substr(1, inner.size() - 2)));
        return attr;
    }
    if (inner[0] == '#') {
        std::string_view id = inner.substr(1);
        if (!id.empty() && id.find(',') == std::string_view::npos) {
            size_t dot = id.find('.');
            attr.anchor = std::string(dot == std::string_view::npos ? id : id.substr(0, dot));
            return attr;
        }
    }
    int depth = 0;
    size_t pos = 0;
    while (pos < inner.size()) {
        char32_t c = 0;
        size_t nb = utf8_decode(inner, pos, c);
        if (c == '[') depth += 1;
        else if (c == ']') depth -= 1;
        if (depth < 0) return std::nullopt;
        pos += nb;
    }
    if (depth != 0) return std::nullopt;
    for (std::string& item : split_items(inner)) {
        if (item.empty()) continue;
        size_t eq = item.find('=');
        if (eq != std::string::npos) {
            std::string_view iv(item);
            std::string_view name = iv.substr(0, eq);
            std::string_view value = iv.substr(eq + 1);
            bool name_ok = !name.empty();
            if (name_ok) {
                size_t p = 0;
                while (p < name.size()) {
                    char32_t c = 0;
                    size_t nb = utf8_decode(name, p, c);
                    if (!(is_alphanumeric(c) || c == '_' || c == '-' || c == '.')) {
                        name_ok = false;
                        break;
                    }
                    p += nb;
                }
            }
            if (name_ok) {
                attr.named.emplace_back(to_ascii_lower(name), std::string(trim_quotes(value)));
                continue;
            }
        }
        attr.positional.emplace_back(trim_quotes(item));
    }
    return attr;
}

std::optional<std::string_view> scan_block_title(std::string_view line) {
    std::string_view t = trim(line);
    if (t.empty() || t[0] != '.') return std::nullopt;
    std::string_view rest = t.substr(1);
    if (rest.empty()) return std::nullopt;
    char32_t next = 0;
    utf8_decode(rest, 0, next);
    if (next != '.' && !is_whitespace_cp(next)) return rest;
    return std::nullopt;
}

std::optional<std::pair<Admonition, size_t>> scan_admonition_label(std::string_view line) {
    size_t ws = leading_whitespace(line);
    std::string_view rest = line.substr(std::min(ws, line.size()));
    size_t colon = rest.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    std::string_view name = rest.substr(0, colon);
    std::string_view after = rest.substr(colon + 1);
    if (!after.empty() && after[0] == ':') return std::nullopt;
    std::string up = to_ascii_upper(name);
    Admonition kind;
    if (up == "NOTE") kind = Admonition::Note;
    else if (up == "TIP") kind = Admonition::Tip;
    else if (up == "IMPORTANT") kind = Admonition::Important;
    else if (up == "WARNING") kind = Admonition::Warning;
    else if (up == "CAUTION") kind = Admonition::Caution;
    else return std::nullopt;
    size_t lead = after.size() - trim_start_sp_tab(after).size();
    return std::make_pair(kind, ws + name.size() + 1 + lead);
}

std::optional<uint32_t> roman_value(std::string_view s) {
    std::vector<uint32_t> values;
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t nb = utf8_decode(s, i, c);
        char32_t lc = (c >= 'A' && c <= 'Z') ? (c + 32) : c;
        if (lc == 'i') values.push_back(1);
        else if (lc == 'v') values.push_back(5);
        else if (lc == 'x') values.push_back(10);
        else return std::nullopt;
        i += nb;
    }
    if (values.empty()) return std::nullopt;
    uint32_t total = 0;
    for (size_t k = 0; k < values.size(); ++k) {
        uint32_t v = values[k];
        bool greater = false;
        for (size_t j = k + 1; j < values.size(); ++j) {
            if (values[j] > v) {
                greater = true;
                break;
            }
        }
        if (greater) {
            if (total < v) return std::nullopt;
            total -= v;
        } else {
            if (total > 0xFFFFFFFFu - v) return std::nullopt;
            total += v;
        }
    }
    return total;
}

std::optional<ListItem> scan_list_marker(std::string_view line) {
    size_t indent = leading_whitespace(line);
    if (indent > 3) return std::nullopt;
    std::string_view rest = line.substr(std::min(indent, line.size()));
    const char* b = rest.data();
    size_t blen = rest.size();
    auto run = [&](char ch) {
        size_t n = 0;
        while (n < blen && b[n] == ch) ++n;
        return n;
    };
    auto after = [&](size_t marker_len, bool need_space) -> std::optional<size_t> {
        std::string_view tail = rest.substr(std::min(marker_len, blen));
        size_t lead = tail.size() - trim_start_sp_tab(tail).size();
        if (lead > 0) return indent + marker_len + lead;
        if (tail.empty() && !need_space) return indent + marker_len;
        return std::nullopt;
    };
    static const char cand_ch[3] = {'*', '-', '.'};
    static const MarkerKind::Tag cand_tag[3] = {MarkerKind::Tag::Bullet, MarkerKind::Tag::Bullet,
                                                MarkerKind::Tag::Auto};
    for (int ci = 0; ci < 3; ++ci) {
        size_t len = run(cand_ch[ci]);
        if (len == 0 || len > 5) continue;
        auto cs = after(len, cand_ch[ci] == '.');
        if (!cs) return std::nullopt;
        ListItem it;
        it.kind.tag = cand_tag[ci];
        it.level = (uint8_t)std::min<size_t>(len, 5);
        it.indent = indent;
        it.marker_len = len;
        it.content_start = *cs;
        return it;
    }
    size_t word_len = 0;
    while (word_len < blen) {
        char c = b[word_len];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            break;
        ++word_len;
    }
    if (word_len == 0 || word_len > 9) return std::nullopt;
    if (word_len >= blen) return std::nullopt;
    char punct = b[word_len];
    if (!(punct == '.' || punct == ')')) return std::nullopt;
    std::string_view word = rest.substr(0, word_len);
    uint32_t number = 1;
    uint32_t parsed = 0;
    if (parse_u32_dec(word, parsed)) {
        number = parsed;
    } else if (auto rv = roman_value(word)) {
        number = *rv;
    } else {
        number = 1;
    }
    size_t marker_len = word_len + 1;
    auto cs = after(marker_len, true);
    if (!cs) return std::nullopt;
    ListItem it;
    it.kind.tag = MarkerKind::Tag::Numbered;
    it.kind.number = number;
    it.kind.text = std::string(rest.substr(0, marker_len));
    it.level = 1;
    it.indent = indent;
    it.marker_len = marker_len;
    it.content_start = *cs;
    return it;
}

std::optional<std::pair<size_t, size_t>> scan_label_end(std::string_view line) {
    std::string_view ts = trim_start_sp_tab(line);
    if (starts_with(ts, "//") || (!ts.empty() && ts[0] == '[')) return std::nullopt;
    size_t at = 0;
    while (true) {
        size_t i = line.substr(std::min(at, line.size())).find(':');
        if (i == std::string_view::npos) break;
        size_t p = at + i;
        size_t run = 0;
        while (p + run < line.size() && line[p + run] == ':') ++run;
        auto before = char_before_boundary(line, p);
        auto after = char_at_boundary(line, p + run);
        if (run >= 2 && run <= 4 && before.has_value() && !is_whitespace_cp(*before) &&
            (!after.has_value() || is_whitespace_cp(*after))) {
            return std::make_pair(p, run);
        }
        at = p + run;
    }
    size_t p = line.find(";;");
    if (p == std::string_view::npos) return std::nullopt;
    auto before = char_before_boundary(line, p);
    auto after = char_at_boundary(line, p + 2);
    if (before.has_value() && !is_whitespace_cp(*before) &&
        (!after.has_value() || is_whitespace_cp(*after)))
        return std::make_pair(p, (size_t)2);
    return std::nullopt;
}

std::optional<size_t> scan_attribute_entry(std::string_view line) {
    size_t ws = leading_whitespace(line);
    std::string_view rest = line.substr(std::min(ws, line.size()));
    if (rest.empty() || rest[0] != ':') return std::nullopt;
    std::string_view name = rest.substr(1);
    size_t len = 0;
    while (len < name.size()) {
        char c = name[len];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            c == '_' || c == '-' || c == '.')
            ++len;
        else
            break;
    }
    if (len == 0) return std::nullopt;
    std::string_view after = name.substr(len);
    if (after.empty() || after[0] != ':') return std::nullopt;
    after = after.substr(1);
    if (!(after.empty() || after[0] == ' ' || after[0] == '\t')) return std::nullopt;
    size_t lead = after.size() - trim_start_sp_tab(after).size();
    return ws + 1 + len + 1 + lead;
}

bool scan_comment_line(std::string_view line) {
    std::string_view t = trim(line);
    return t == "//" || starts_with(t, "// ");
}

struct ImageMacro {
    bool block = false;
    std::pair<size_t, size_t> target;
    std::pair<size_t, size_t> attrs;
};

std::optional<ImageMacro> scan_image_macro(std::string_view text) {
    bool block = starts_with(text, "image::");
    size_t target_start = 0;
    if (block) target_start = 7;
    else if (starts_with(text, "image:")) target_start = 6;
    else return std::nullopt;
    if (target_start > text.size()) return std::nullopt;
    size_t open_rel = text.substr(target_start).find('[');
    if (open_rel == std::string_view::npos) return std::nullopt;
    size_t open = target_start + open_rel;
    std::string_view target = text.substr(target_start, open - target_start);
    if (target.empty()) return std::nullopt;
    {
        size_t p = 0;
        while (p < target.size()) {
            char32_t c = 0;
            size_t nb = utf8_decode(target, p, c);
            if (is_whitespace_cp(c) || c == ']') return std::nullopt;
            p += nb;
        }
    }
    size_t depth = 1;
    std::optional<char32_t> quote;
    size_t pos = open + 1;
    while (pos < text.size()) {
        char32_t c = 0;
        size_t nb = utf8_decode(text, pos, c);
        if (quote) {
            if (c == *quote) quote.reset();
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '[') {
            depth += 1;
        } else if (c == ']') {
            depth -= 1;
            if (depth == 0) {
                ImageMacro m;
                m.block = block;
                m.target = {target_start, open};
                m.attrs = {open + 1, pos};
                return m;
            }
        }
        pos += nb;
    }
    return std::nullopt;
}

[[maybe_unused]] std::optional<std::pair<size_t, size_t>> scan_macro_brackets(
    std::string_view text, size_t at) {
    if (at > text.size()) return std::nullopt;
    size_t open_rel = text.substr(at).find('[');
    if (open_rel == std::string_view::npos) return std::nullopt;
    size_t open = at + open_rel;
    size_t depth = 1;
    size_t pos = open + 1;
    while (pos < text.size()) {
        char32_t c = 0;
        size_t nb = utf8_decode(text, pos, c);
        if (c == '[') depth += 1;
        else if (c == ']') {
            depth -= 1;
            if (depth == 0) return std::make_pair(open + 1, pos);
        } else if (c == '\n') {
            return std::nullopt;
        }
        pos += nb;
    }
    return std::nullopt;
}

std::pair<std::optional<size_t>, std::vector<Align>> attr_columns(const Attribute& attr) {
    const std::string* spec_ptr = attr.get("cols");
    if (!spec_ptr) return {std::nullopt, {}};
    std::string_view spec = utrim(*spec_ptr);
    size_t n = 0;
    if (parse_size_dec(spec, n)) return {n, {}};
    std::vector<std::string_view> specs;
    size_t start = 0;
    while (true) {
        size_t comma = spec.find(',', start);
        std::string_view piece =
            comma == std::string_view::npos ? spec.substr(start) : spec.substr(start, comma - start);
        specs.push_back(utrim(piece));
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    std::vector<Align> aligns;
    aligns.reserve(specs.size());
    for (std::string_view s : specs) {
        char32_t first = 0;
        if (!s.empty()) utf8_decode(s, 0, first);
        if (!s.empty() && first == '<') aligns.push_back(Align::Left);
        else if (!s.empty() && first == '^') aligns.push_back(Align::Center);
        else if (!s.empty() && first == '>') aligns.push_back(Align::Right);
        else aligns.push_back(Align::None);
    }
    std::optional<size_t> count;
    if (!specs.empty()) count = specs.size();
    return {count, aligns};
}

bool attr_has_header(const Attribute& attr) {
    bool named = false;
    if (const std::string* v = attr.get("options")) {
        std::string_view sv(*v);
        size_t start = 0;
        while (true) {
            size_t comma = sv.find(',', start);
            std::string_view piece =
                comma == std::string_view::npos ? sv.substr(start) : sv.substr(start, comma - start);
            if (utrim(piece) == "header") {
                named = true;
                break;
            }
            if (comma == std::string_view::npos) break;
            start = comma + 1;
        }
    }
    bool positional = false;
    for (const auto& p : attr.positional) {
        if (p == "%header" || p == "header") {
            positional = true;
            break;
        }
    }
    return named || positional;
}

}  // namespace

// ---------------------------------------------------------------------------
// PSV tables

namespace tables {

using ByteRange = std::pair<size_t, size_t>;

static bool is_ascii_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static size_t utf8_len(unsigned char b) {
    if (b <= 0x7f) return 1;
    if (b >= 0xc0 && b <= 0xdf) return 2;
    if (b >= 0xe0 && b <= 0xef) return 3;
    return 4;
}

static ByteRange trimmed_range(std::string_view line, size_t start, size_t end) {
    if (end < start) end = start;
    std::string_view piece = line.substr(start, end - start);
    std::string_view ts = ustrip_start(piece);
    std::string_view te = ustrip_end(piece);
    size_t new_start = start + piece.size() - ts.size();
    size_t new_end = start + te.size();
    return {new_start, new_end};
}

static ByteRange before_markup(std::string_view line, size_t rstart, size_t rend) {
    size_t end = rend;
    while (end > rstart && !is_ascii_ws((unsigned char)line[end - 1])) --end;
    std::string_view word = line.substr(end, rend - end);
    auto spec = [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'); };
    auto op = [](unsigned char c) {
        return c == '.' || c == '+' || c == '<' || c == '>' || c == '^';
    };
    bool markup = false;
    if (word.size() == 1) {
        markup = spec((unsigned char)word[0]);
    } else {
        bool any_op = false;
        bool all_ok = true;
        for (char ch : word) {
            unsigned char c = (unsigned char)ch;
            if (op(c)) any_op = true;
            if (!(spec(c) || op(c))) all_ok = false;
        }
        markup = any_op && all_ok;
    }
    size_t cut = markup ? end : rend;
    return trimmed_range(line, rstart, cut);
}

static std::optional<size_t> first_pipe(std::string_view line) {
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '|' && (i == 0 || line[i - 1] != '\\')) return i;
    }
    return std::nullopt;
}

static std::vector<ByteRange> cells_on(std::string_view line) {
    const unsigned char* b = (const unsigned char*)line.data();
    size_t len = line.size();
    std::vector<ByteRange> cells;
    std::optional<size_t> open;
    size_t i = 0;
    while (i < len) {
        if (b[i] == '\\' && i + 1 < len && b[i + 1] == '|') {
            i += 2;
            continue;
        }
        if (b[i] == '|') {
            if (open) {
                size_t start = *open;
                open.reset();
                cells.push_back(before_markup(line, start, i));
            }
            size_t text_pos = i + 1;
            while (text_pos < len && (b[text_pos] == ' ' || b[text_pos] == '\t')) text_pos += 1;
            open = text_pos;
            i = text_pos;
            continue;
        }
        i += utf8_len(b[i]);
    }
    if (open) cells.push_back(trimmed_range(line, *open, len));
    return cells;
}

std::vector<std::vector<std::vector<ByteRange>>> layout(
    const std::vector<std::string_view>& lines, const std::vector<size_t>& starts,
    std::optional<size_t> cols) {
    struct Cell {
        size_t line = 0;
        std::vector<ByteRange> ranges;
    };
    std::vector<Cell> cells;
    size_t count = std::min(lines.size(), starts.size());
    for (size_t i = 0; i < count; ++i) {
        std::string_view line = lines[i];
        size_t base = starts[i];
        if (utrim(line).empty()) continue;
        ByteRange lead;
        auto fp = first_pipe(line);
        if (!fp) lead = trimmed_range(line, 0, line.size());
        else if (*fp == 0) lead = {0, 0};
        else lead = before_markup(line, 0, *fp);
        if (lead.first < lead.second) {
            if (!cells.empty()) cells.back().ranges.push_back({base + lead.first, base + lead.second});
        }
        for (const ByteRange& range : cells_on(line)) {
            Cell c;
            c.line = i;
            c.ranges.push_back({base + range.first, base + range.second});
            cells.push_back(std::move(c));
        }
    }
    if (cols && *cols > 0) {
        size_t n = *cols;
        std::vector<std::vector<std::vector<ByteRange>>> rows;
        for (size_t start = 0; start < cells.size(); start += n) {
            std::vector<std::vector<ByteRange>> row;
            for (size_t k = start; k < cells.size() && k < start + n; ++k)
                row.push_back(cells[k].ranges);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    struct RowEntry {
        size_t line = 0;
        std::vector<std::vector<ByteRange>> row;
    };
    std::vector<RowEntry> grouped;
    for (auto& cell : cells) {
        if (!grouped.empty() && grouped.back().line == cell.line) {
            grouped.back().row.push_back(std::move(cell.ranges));
        } else {
            RowEntry r;
            r.line = cell.line;
            r.row.push_back(std::move(cell.ranges));
            grouped.push_back(std::move(r));
        }
    }
    std::vector<std::vector<std::vector<ByteRange>>> rows;
    rows.reserve(grouped.size());
    for (auto& r : grouped) rows.push_back(std::move(r.row));
    return rows;
}

std::string cell_text(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '|') {
            out.push_back('|');
            ++i;
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::string escape_cell(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        char c = text[i];
        unsigned char uc = (unsigned char)c;
        if (c == '\\' && i + 1 < text.size() && text[i + 1] == '|') {
            out += "\\|";
            i += 2;
        } else if (c == '|') {
            out += "\\|";
            i += 1;
        } else if (c == '\n' || c == '\r') {
            out.push_back(' ');
            i += 1;
        } else {
            size_t nb = utf8_len(uc);
            if (nb > text.size() - i) nb = text.size() - i;
            out.append(text.data() + i, nb);
            i += nb;
        }
    }
    return out;
}

std::string render(const std::vector<std::vector<std::string>>& rows,
                   const std::vector<Align>& aligns_in, size_t header_rows,
                   const std::string& indent,
                   const std::vector<std::pair<std::string, std::string>>& options) {
    std::string out;
    for (const auto& kv : options) {
        const std::string& name = kv.first;
        const std::string& value = kv.second;
        if (name == "cols" || name == "options") continue;
        out += indent;
        out.push_back('[');
        out += name;
        if (!value.empty()) {
            out += "=\"";
            out += value;
            out.push_back('"');
        }
        out += "]\n";
    }
    size_t cols = 0;
    for (const auto& row : rows) cols = std::max(cols, row.size());
    std::vector<Align> aligns;
    aligns.reserve(cols);
    for (size_t i = 0; i < cols; ++i)
        aligns.push_back(i < aligns_in.size() ? aligns_in[i] : Align::None);
    std::string_view written;
    for (const auto& kv : options) {
        if (kv.first == "cols") {
            written = kv.second;
            break;
        }
    }
    std::vector<std::string> spec;
    bool any_align = false;
    for (Align a : aligns) {
        if (a != Align::None) any_align = true;
    }
    if (any_align) {
        for (Align a : aligns) {
            switch (a) {
                case Align::Left: spec.push_back("<"); break;
                case Align::Center: spec.push_back("^"); break;
                case Align::Right: spec.push_back(">"); break;
                default: spec.push_back("1"); break;
            }
        }
    } else if (written.find_first_of("<^>") != std::string_view::npos) {
        spec.assign(cols, "1");
    } else {
        size_t start = 0;
        while (true) {
            size_t comma = written.find(',', start);
            std::string_view piece = comma == std::string_view::npos
                                         ? written.substr(start)
                                         : written.substr(start, comma - start);
            piece = utrim(piece);
            if (!piece.empty()) spec.emplace_back(piece);
            if (comma == std::string_view::npos) break;
            start = comma + 1;
        }
    }
    if (!spec.empty()) {
        out += indent;
        out += "[cols=\"";
        for (size_t i = 0; i < spec.size(); ++i) {
            if (i) out.push_back(',');
            out += spec[i];
        }
        out += "\"]\n";
    }
    std::vector<std::string> others;
    for (const auto& kv : options) {
        if (kv.first == "options") {
            std::string_view sv(kv.second);
            size_t start = 0;
            while (true) {
                size_t comma = sv.find(',', start);
                std::string_view piece = comma == std::string_view::npos
                                             ? sv.substr(start)
                                             : sv.substr(start, comma - start);
                piece = utrim(piece);
                if (!piece.empty() && piece != "header") others.emplace_back(piece);
                if (comma == std::string_view::npos) break;
                start = comma + 1;
            }
            break;
        }
    }
    std::vector<std::string> opts;
    if (header_rows > 0) opts.push_back("header");
    for (auto& o : others) opts.push_back(std::move(o));
    if (!opts.empty()) {
        out += indent;
        out += "[options=\"";
        for (size_t i = 0; i < opts.size(); ++i) {
            if (i) out.push_back(',');
            out += opts[i];
        }
        out += "\"]\n";
    }
    out += indent;
    out += "|===\n";
    for (const auto& row : rows) {
        std::string line = indent;
        for (const auto& cell : row) {
            if (line.size() > indent.size()) line.push_back(' ');
            std::vector<std::string_view> parts;
            std::string_view cv(cell);
            size_t st = 0;
            while (true) {
                size_t nl = cv.find('\n', st);
                if (nl == std::string_view::npos) {
                    parts.push_back(cv.substr(st));
                    break;
                }
                parts.push_back(cv.substr(st, nl - st));
                st = nl + 1;
            }
            line.push_back('|');
            line += escape_cell(parts.empty() ? std::string_view() : parts[0]);
            for (size_t pi = 1; pi < parts.size(); ++pi) {
                out += line;
                out.push_back('\n');
                line = indent + escape_cell(parts[pi]);
            }
        }
        out += line;
        out.push_back('\n');
    }
    out += indent;
    out += "|===";
    return out;
}

}  // namespace tables

// ---------------------------------------------------------------------------
// Block parser

namespace {

struct Preamble {
    LineRange head{0, 0};
    Attribute attr;
    std::optional<std::pair<uint32_t, std::string>> title;
    uint32_t at = 0;

    std::optional<std::pair<uint32_t, std::string>> free_title() const {
        if (!title) return std::nullopt;
        if (head.start == title->first) return title;
        return std::nullopt;
    }
    uint32_t from() const {
        auto ft = free_title();
        if (ft) return ft->first + 1;
        return head.start;
    }
    std::string attr_text(const Lines& lines) const {
        std::string out;
        for (uint32_t i = head.start; i < at; ++i) {
            if (title && title->first == i) continue;
            if (!out.empty()) out.push_back('\n');
            append_sv(out, trim(lines.get(i)));
        }
        return out;
    }
};

Preamble make_preamble(const Lines& lines, uint32_t start) {
    uint32_t n = lines.count();
    Preamble pre;
    pre.head = LineRange{start, start};
    pre.at = start;
    uint32_t k = start;
    while (k < n) {
        std::string_view l = lines.get(k);
        if (auto a = scan_attribute(l)) {
            pre.attr.extend(std::move(*a));
            pre.head.end = k + 1;
            k += 1;
            continue;
        }
        if (!pre.title) {
            if (auto t = scan_block_title(l)) {
                pre.title = std::make_pair(k, std::string(*t));
                pre.head.end = k + 1;
                k += 1;
                continue;
            }
        }
        break;
    }
    pre.at = k;
    return pre;
}

void push_caption(const Lines& lines, uint32_t line, Ctx& ctx) {
    std::string_view l = lines.get(line);
    size_t ws = leading_whitespace(l);
    ctx.push(Element::text_with_prefix(LineRange{line, line + 1}, TextKind::caption(),
                                       (uint32_t)(ws + 1)));
}

void show_preamble(const Lines& lines, const Preamble& pre, Ctx& ctx) {
    uint32_t i = pre.head.start;
    while (i < pre.at) {
        if (pre.title && pre.title->first == i) {
            push_caption(lines, i, ctx);
            i += 1;
            continue;
        }
        uint32_t start = i;
        while (i < pre.at && !(pre.title && pre.title->first == i)) i += 1;
        ctx.push(Element::text(LineRange{start, i}, TextKind::meta()));
    }
}

uint32_t show_head(const Lines& lines, const Preamble& pre, Ctx& ctx) {
    if (!pre.title) return pre.head.start;
    uint32_t line = pre.title->first;
    if (line > pre.head.start)
        ctx.push(Element::text(LineRange{pre.head.start, line}, TextKind::meta()));
    push_caption(lines, line, ctx);
    return line + 1;
}

void hide_all(const Lines& lines, Element& el) {
    for (uint32_t i = 0; i < (uint32_t)el.hidden_start.size(); ++i) {
        el.hide_line(i, (uint32_t)lines.get(el.lines.start + i).size());
    }
}

void hide_range_lines(const Lines& lines, Element& el, uint32_t from, uint32_t to) {
    for (uint32_t i = from; i < to; ++i) {
        el.hide_line(i, (uint32_t)lines.get(el.lines.start + i).size());
    }
}

Element hidden_range(const Lines& lines, uint32_t start, uint32_t end, TextKind kind) {
    Element el = Element::text(LineRange{start, end}, std::move(kind));
    if (end > start) hide_range_lines(lines, el, 0, end - start);
    return el;
}

uint32_t skip_blanks(const Lines& lines, uint32_t j) {
    while (j < lines.count() && is_blank(lines.get(j))) j += 1;
    return j;
}

bool is_thematic_break(std::string_view t0) {
    std::string_view t = trim(t0);
    if (t.size() < 3) return false;
    for (char c : t) {
        if (c != '\'') return false;
    }
    return true;
}

void hide_continuation_indent(const Lines& lines, Element& el, uint32_t first) {
    uint32_t base = el.lines.start;
    for (uint32_t i = first + 1; i < el.lines.end; ++i) {
        size_t idx = (size_t)(i - base);
        if (idx < el.hidden_start.size())
            el.hidden_start[idx] = (uint32_t)leading_whitespace(lines.get(i));
    }
}

std::optional<Admonition> admonition_kind_of(const Attribute& attr) {
    for (const auto& p : attr.positional) {
        if (auto a = admonition_from_name(p)) return a;
    }
    return std::nullopt;
}

std::pair<std::vector<Element>, BlockDefs> parse_stripped(std::vector<std::string> inner,
                                                          const std::vector<uint32_t>& stripped,
                                                          uint32_t base) {
    VecLines vl(std::move(inner));
    Ctx ctx;
    parse_range(vl, DocLang::AsciiDoc, 0, vl.count(), ctx);
    lift(ctx.els, base, stripped);
    lift_defs(ctx.defs, base);
    return {std::move(ctx.els), std::move(ctx.defs)};
}

std::pair<std::vector<Element>, BlockDefs> parse_body(const Lines& lines, uint32_t start,
                                                      uint32_t end) {
    std::vector<std::string> inner;
    if (end > start) inner.reserve(end - start);
    for (uint32_t i = start; i < end; ++i) inner.emplace_back(lines.get(i));
    std::vector<uint32_t> stripped(inner.size(), 0);
    return parse_stripped(std::move(inner), stripped, start);
}

Ctx parse_inner(std::vector<std::string> inner) {
    VecLines vl(std::move(inner));
    Ctx ctx;
    parse_range(vl, DocLang::AsciiDoc, 0, vl.count(), ctx);
    return ctx;
}

std::optional<uint32_t> find_close(const Lines& lines, uint32_t open, Delim d,
                                   std::optional<uint8_t> border) {
    uint32_t n = lines.count();
    for (uint32_t j = open + 1; j < n; ++j) {
        std::string_view l = lines.get(j);
        if (border) {
            auto b = scan_table_border(l);
            if (b && *b == *border) return j;
        } else {
            if (auto c = scan_delimiter(l)) {
                if (c->ch == d.ch && c->len >= d.len) return j;
            }
        }
    }
    return std::nullopt;
}

bool starts_block(std::string_view l) {
    if (is_blank(l)) return false;
    if (scan_heading(l)) return true;
    if (scan_delimiter(l)) return true;
    if (scan_table_border(l)) return true;
    if (scan_admonition_label(l)) return true;
    if (scan_list_marker(l)) return true;
    if (scan_label_end(l)) return true;
    if (scan_comment_line(l)) return true;
    if (scan_attribute_entry(l)) return true;
    if (scan_attribute(l)) return true;
    if (scan_block_title(l)) return true;
    std::string_view t = trim(l);
    if (t == "+" || t == "<<<") return true;
    if (is_thematic_break(l)) return true;
    if (auto im = scan_image_macro(l)) {
        if (im->block) return true;
    }
    return false;
}

uint32_t paragraph_end(const Lines& lines, uint32_t start) {
    uint32_t n = lines.count();
    uint32_t end = start + 1;
    while (end < n) {
        std::string_view l = lines.get(end);
        if (is_blank(l) || starts_block(l)) break;
        end += 1;
    }
    return end;
}

std::pair<std::string, std::string> listing_language(const Attribute& attr) {
    if (!attr.positional.empty() && iequals_ascii(attr.positional[0], "source")) {
        std::string_view rest =
            attr.positional.size() > 1 ? std::string_view(attr.positional[1]) : std::string_view();
        auto words = split_ws(rest);
        std::string lang = words.empty() ? std::string() : std::string(words[0]);
        std::string info;
        for (size_t i = 1; i < words.size(); ++i) {
            if (i > 1) info.push_back(' ');
            append_sv(info, words[i]);
        }
        return {lang, info};
    }
    return {"", ""};
}

std::vector<std::vector<std::string>> table_rows(const std::vector<std::string>& texts,
                                                 const std::vector<size_t>& starts,
                                                 std::optional<size_t> cols) {
    std::vector<std::string_view> refs;
    refs.reserve(texts.size());
    for (const auto& t : texts) refs.emplace_back(t);
    auto laid = tables::layout(refs, starts, cols);
    std::vector<std::vector<std::string>> rows;
    rows.reserve(laid.size());
    for (const auto& row : laid) {
        std::vector<std::string> out_row;
        out_row.reserve(row.size());
        for (const auto& cell : row) {
            std::string joined;
            for (size_t ri = 0; ri < cell.size(); ++ri) {
                const auto& r = cell[ri];
                size_t idx =
                    (size_t)(std::upper_bound(starts.begin(), starts.end(), r.first) - starts.begin()) - 1;
                const std::string& text = texts[idx];
                size_t rel_start = r.first - starts[idx];
                size_t rel_end = r.second - starts[idx];
                std::string piece = tables::cell_text(
                    std::string_view(text).substr(rel_start, rel_end - rel_start));
                if (ri > 0) joined.push_back('\n');
                joined += piece;
            }
            out_row.push_back(std::move(joined));
        }
        rows.push_back(std::move(out_row));
    }
    return rows;
}

// Forward declarations of block functions.
uint32_t heading_element(const Lines& lines, uint32_t line, const Heading& h, Ctx& ctx);
uint32_t underlined_title(const Lines& lines, uint32_t line, const Underline& u, Ctx& ctx);
uint32_t paragraph(const Lines& lines, const Preamble& pre, Ctx& ctx);
uint32_t literal_paragraph(const Lines& lines, const Preamble& pre, Ctx& ctx);
uint32_t admonition_paragraph(const Lines& lines, const Preamble& pre, uint32_t start,
                              Admonition kind, size_t hidden, Ctx& ctx);
uint32_t comment_paragraph(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t attribute_entries(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t delimited(const Lines& lines, const Preamble& pre, Delim d, Ctx& ctx);
std::vector<Element> container(const Lines& lines, const Preamble& pre, uint32_t open,
                               uint32_t body_end, std::optional<uint32_t> close, Ctx& ctx);
uint32_t box_block(const Lines& lines, const Preamble& pre, uint32_t head_end,
                   std::optional<LineRange> body, std::optional<uint32_t> tail, uint32_t end,
                   Admonition kind, std::string title, Ctx& ctx);
uint32_t math_block(const Lines& lines, const Preamble& pre, Ctx& ctx);
uint32_t admonition_block(const Lines& lines, const Preamble& pre, Admonition kind, Ctx& ctx);
ImageItem image_item(std::string_view src, std::string_view attrs);
uint32_t image_block(const Lines& lines, const Preamble& pre, std::string_view src,
                     std::string_view attrs, Ctx& ctx);
uint32_t psv_table(const Lines& lines, const Preamble& pre, Ctx& ctx);
uint32_t continuation_end(const Lines& lines, uint32_t start);
uint32_t list_block(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t labeled_list(const Lines& lines, uint32_t start, Ctx& ctx);

uint32_t heading_element(const Lines& lines, uint32_t line, const Heading& h, Ctx& ctx) {
    ctx.kind = TopKind::Heading;
    std::string_view t = lines.get(line);
    TextKind kind = h.level == 0 ? TextKind::title_k() : TextKind::heading(h.level);
    Element el = Element::text_with_prefix(LineRange{line, line + 1}, kind, (uint32_t)h.hidden_start);
    el.hidden_end[0] = (uint32_t)h.hidden_end;
    std::string_view slice;
    if (h.hidden_start <= t.size() && h.hidden_end <= t.size() - h.hidden_start)
        slice = t.substr(h.hidden_start, t.size() - h.hidden_end - h.hidden_start);
    std::string title(trim(slice));
    HeadingDef hd;
    hd.line = line;
    hd.level = h.level;
    hd.style = 0;
    hd.text = std::move(title);
    ctx.defs.headings.push_back(std::move(hd));
    ctx.push(std::move(el));
    return line + 1;
}

uint32_t underlined_title(const Lines& lines, uint32_t line, const Underline& u, Ctx& ctx) {
    ctx.kind = TopKind::Heading;
    TextKind kind = u.level == 0 ? TextKind::title_k() : TextKind::heading(u.level);
    Element el = Element::text(LineRange{line, line + 2}, kind);
    el.hide_line(1, (uint32_t)lines.get(line + 1).size());
    std::string title(trim(lines.get(line)));
    HeadingDef hd;
    hd.line = line;
    hd.level = u.level;
    hd.style = 0;
    hd.text = std::move(title);
    ctx.defs.headings.push_back(std::move(hd));
    ctx.push(std::move(el));
    return line + 2;
}

uint32_t paragraph(const Lines& lines, const Preamble& pre, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t start = pre.at;
    if (pre.attr.is("source") || pre.attr.is("listing") || pre.attr.is("literal"))
        return literal_paragraph(lines, pre, ctx);
    uint32_t end = paragraph_end(lines, start);
    if (start + 1 < n) {
        std::string_view next = lines.get(start + 1);
        if (auto u = scan_underline(next)) {
            std::string_view first = lines.get(start);
            std::string_view title = trim(first);
            size_t width = 0;
            bool has_alnum = false;
            size_t p = 0;
            while (p < title.size()) {
                char32_t c = 0;
                size_t nb = utf8_decode(title, p, c);
                width += is_cjk(c) ? 2 : 1;
                if (is_alphanumeric(c)) has_alnum = true;
                p += nb;
            }
            size_t diff = width > u->len ? width - u->len : u->len - width;
            bool starts_dot = !title.empty() && title[0] == '.';
            if (!starts_dot && has_alnum && diff <= 1) {
                show_preamble(lines, pre, ctx);
                return underlined_title(lines, start, *u, ctx);
            }
        }
    }
    ctx.kind = TopKind::Paragraph;
    if (pre.attr.is("quote") || pre.attr.is("verse")) {
        uint32_t from = show_head(lines, pre, ctx);
        Element el = Element::text(LineRange{from, end}, TextKind::paragraph());
        el.quote = 1;
        if (start > from) hide_range_lines(lines, el, 0, start - from);
        hide_continuation_indent(lines, el, start);
        ctx.push(std::move(el));
        return end;
    }
    show_preamble(lines, pre, ctx);
    Element el = Element::text(LineRange{start, end}, TextKind::paragraph());
    hide_continuation_indent(lines, el, start);
    ctx.push(std::move(el));
    return end;
}

uint32_t literal_paragraph(const Lines& lines, const Preamble& pre, Ctx& ctx) {
    uint32_t start = pre.at;
    uint32_t end = paragraph_end(lines, start);
    auto lang_info = listing_language(pre.attr);
    bool source = pre.attr.is("source") || pre.attr.is("listing");
    uint32_t from = show_head(lines, pre, ctx);
    ctx.kind = TopKind::Code;
    CodeEl c;
    c.content = LineRange{start, end};
    c.lang = std::move(lang_info.first);
    c.info = std::move(lang_info.second);
    c.style = CodeStyle::delimited(source ? '-' : '.', 0, pre.attr_text(lines));
    Element el = Element::with_data(LineRange{from, end}, std::move(c));
    if (start > from) hide_range_lines(lines, el, 0, start - from);
    size_t first = leading_whitespace(lines.get(start));
    for (uint32_t i = start; i < end; ++i) {
        size_t ws = std::min(leading_whitespace(lines.get(i)), first);
        if (ws > 0) el.hide_line(i - from, (uint32_t)ws);
    }
    ctx.push(std::move(el));
    return end;
}

uint32_t admonition_paragraph(const Lines& lines, const Preamble& pre, uint32_t start,
                              Admonition kind, size_t hidden, Ctx& ctx) {
    uint32_t end = paragraph_end(lines, start);
    ctx.kind = TopKind::Directive;
    bool own_label = start == pre.head.start;
    if (!own_label) {
        std::string title = pre.title ? pre.title->second : std::string();
        Element head =
            Element::text(LineRange{pre.head.start, start}, TextKind::admonition_title(kind, title));
        hide_all(lines, head);
        head.frame = FrameEdge{kind, true, false, 0};
        ctx.push(std::move(head));
    }
    Element el =
        Element::text_with_prefix(LineRange{start, end}, TextKind::paragraph(), (uint32_t)hidden);
    hide_continuation_indent(lines, el, start);
    if (own_label) el.marker = Marker::text_m(std::string(admonition_default_title(kind)));
    el.frame = FrameEdge{kind, own_label, true, 0};
    ctx.push(std::move(el));
    return end;
}

uint32_t comment_paragraph(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start;
    while (end < n && scan_comment_line(lines.get(end))) end += 1;
    ctx.kind = TopKind::Comment;
    ctx.push(Element::text(LineRange{start, end}, TextKind::comment()));
    return end;
}

uint32_t attribute_entries(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start;
    while (end < n && scan_attribute_entry(lines.get(end)).has_value()) end += 1;
    ctx.kind = TopKind::Meta;
    ctx.push(Element::text(LineRange{start, end}, TextKind::meta()));
    return end;
}

std::vector<Element> container(const Lines& lines, const Preamble& pre, uint32_t open,
                               uint32_t body_end, std::optional<uint32_t> close, Ctx& ctx) {
    std::vector<Element> els;
    std::string_view open_line = lines.get(open);
    bool quoted = starts_with(ustrip_start(open_line), "__");
    uint32_t from = pre.from();
    if (auto ft = pre.free_title()) {
        uint32_t line = ft->first;
        std::string_view l = lines.get(line);
        size_t ws = l.size() - trim_start_sp_tab(l).size();
        els.push_back(Element::text_with_prefix(LineRange{line, line + 1}, TextKind::caption(),
                                                (uint32_t)(ws + 1)));
    }
    if (from <= open) {
        els.push_back(hidden_range(lines, from, open + 1, TextKind::meta()));
    }
    auto parsed = parse_body(lines, open + 1, body_end);
    auto& body = parsed.first;
    for (auto& el : body) {
        if (quoted) {
            el.quote = (uint8_t)std::min<int>((int)el.quote + 1, 255);
            el.indent_em += 1.0f;
        }
    }
    for (auto& el : body) els.push_back(std::move(el));
    if (close) els.push_back(hidden_range(lines, *close, *close + 1, TextKind::meta()));
    merge_defs(ctx, std::move(parsed.second));
    return els;
}

uint32_t box_block(const Lines& lines, const Preamble& pre, uint32_t head_end,
                   std::optional<LineRange> body, std::optional<uint32_t> tail, uint32_t end,
                   Admonition kind, std::string title, Ctx& ctx) {
    ctx.kind = TopKind::Directive;
    Element head =
        Element::text(LineRange{pre.head.start, head_end}, TextKind::admonition_title(kind, title));
    hide_all(lines, head);
    head.frame = FrameEdge{kind, true, !body.has_value() && !tail.has_value(), 0};
    size_t head_index = ctx.els.size();
    ctx.push(std::move(head));
    size_t count = 0;
    if (body) {
        auto parsed = parse_body(lines, body->start, body->end);
        auto& els = parsed.first;
        count = els.size();
        for (size_t i = 0; i < els.size(); ++i) {
            Element& el = els[i];
            el.indent_em += 1.0f;
            bool last = (i + 1 == count);
            el.frame = FrameEdge{kind, false, last, 0};
            ctx.push(std::move(el));
        }
        merge_defs(ctx, std::move(parsed.second));
    }
    if (tail) {
        Element last = hidden_range(lines, *tail, *tail + 1, TextKind::meta());
        last.frame = FrameEdge{kind, false, true, 0};
        ctx.push(std::move(last));
    }
    if (count == 0 && head_index < ctx.els.size()) {
        if (ctx.els[head_index].frame) ctx.els[head_index].frame->bottom = true;
    }
    return end;
}

uint32_t delimited(const Lines& lines, const Preamble& pre, Delim d, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t open = pre.at;
    auto close = find_close(lines, open, d, std::nullopt);
    uint32_t body_end = close ? *close : n;
    uint32_t end = close ? *close + 1 : n;
    if (d.ch == '-' && d.len == 2) {
        ctx.kind = TopKind::Paragraph;
        auto els = container(lines, pre, open, body_end, close, ctx);
        for (auto& el : els) ctx.push(std::move(el));
    } else if (d.ch == '-' || d.ch == '.') {
        uint32_t from = show_head(lines, pre, ctx);
        auto lang_info = listing_language(pre.attr);
        ctx.kind = TopKind::Code;
        CodeEl c;
        c.content = LineRange{open + 1, body_end};
        c.lang = std::move(lang_info.first);
        c.info = std::move(lang_info.second);
        c.style = CodeStyle::delimited((char)d.ch, d.len, pre.attr_text(lines));
        Element el = Element::with_data(LineRange{from, end}, std::move(c));
        hide_range_lines(lines, el, 0, open + 1 - from);
        if (close) el.hide_line(*close - from, (uint32_t)lines.get(*close).size());
        ctx.push(std::move(el));
    } else if (d.ch == '/') {
        uint32_t from = show_head(lines, pre, ctx);
        ctx.kind = TopKind::Comment;
        ctx.push(Element::text(LineRange{from, end}, TextKind::comment()));
    } else if (d.ch == '+') {
        uint32_t from = show_head(lines, pre, ctx);
        ctx.kind = TopKind::Raw;
        ctx.push(Element::text(LineRange{from, end}, TextKind::meta()));
    } else if (d.ch == '=' || d.ch == '*') {
        std::string title;
        if (pre.title) title = pre.title->second;
        else if (d.ch == '*') title = "Sidebar";
        else {
            const std::string* cap = pre.attr.get("caption");
            title = cap ? *cap : "Example";
        }
        box_block(lines, pre, open + 1,
                  std::optional<LineRange>(LineRange{open + 1, body_end}), close, end,
                  Admonition::Other, title, ctx);
    } else {
        ctx.kind = TopKind::Quote;
        auto els = container(lines, pre, open, body_end, close, ctx);
        for (auto& el : els) ctx.push(std::move(el));
    }
    return end;
}

uint32_t math_block(const Lines& lines, const Preamble& pre, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t open = pre.at;
    ctx.kind = TopKind::Math;
    uint32_t from = show_head(lines, pre, ctx);
    Element el = Element::with_data(LineRange{from, open + 1}, MathEl{MathDelim::Directive});
    uint32_t hidden = open + 1 - from;
    if (auto d = scan_delimiter(lines.get(open))) {
        auto close = find_close(lines, open, *d, std::nullopt);
        el.lines.end = close ? *close + 1 : n;
        el.hidden_start.resize(el.lines.len(), 0);
        el.hidden_end.assign(el.lines.len(), 0);
        hide_range_lines(lines, el, 0, hidden);
        if (close) el.hide_line(*close - from, (uint32_t)lines.get(*close).size());
        uint32_t end = el.lines.end;
        ctx.push(std::move(el));
        return end;
    }
    uint32_t end = open + 1;
    if (end < n && !is_blank(lines.get(end))) end = paragraph_end(lines, end);
    el.lines.end = end;
    el.hidden_start.resize(el.lines.len(), 0);
    el.hidden_end.assign(el.lines.len(), 0);
    hide_range_lines(lines, el, 0, hidden);
    ctx.push(std::move(el));
    return end;
}

uint32_t admonition_block(const Lines& lines, const Preamble& pre, Admonition kind, Ctx& ctx) {
    uint32_t open = pre.at;
    std::string title = pre.title ? pre.title->second : std::string();
    if (auto d = scan_delimiter(lines.get(open))) {
        if (auto c = find_close(lines, open, *d, std::nullopt)) {
            return box_block(lines, pre, open + 1,
                             std::optional<LineRange>(LineRange{open + 1, *c}), *c, *c + 1, kind,
                             title, ctx);
        }
        return box_block(lines, pre, open + 1,
                         std::optional<LineRange>(LineRange{open + 1, lines.count()}),
                         std::nullopt, lines.count(), kind, title, ctx);
    }
    uint32_t end = paragraph_end(lines, open);
    return box_block(lines, pre, open, std::optional<LineRange>(LineRange{open, end}),
                     std::nullopt, end, kind, title, ctx);
}

ImageItem image_item(std::string_view src, std::string_view attrs) {
    std::string attr_line = "[" + std::string(attrs) + "]";
    Attribute attr;
    if (auto a = scan_attribute(attr_line)) attr = std::move(*a);
    auto get = [&](const char* k) -> std::optional<std::string> {
        const std::string* v = attr.get(k);
        if (!v) return std::nullopt;
        std::string_view t = trim(*v);
        if (t.empty()) return std::nullopt;
        return std::string(t);
    };
    std::optional<std::string> named_width = get("width");
    std::optional<std::string_view> width_text;
    if (named_width) width_text = std::string_view(*named_width);
    else if (attr.positional.size() > 1) width_text = trim(attr.positional[1]);
    ImageItem item;
    item.src = std::string(src);
    if (auto alt = get("alt")) item.alt = std::move(*alt);
    else if (!attr.positional.empty()) item.alt = attr.positional[0];
    if (auto t = get("title")) item.title = std::move(*t);
    if (width_text) {
        std::string_view v = *width_text;
        bool pct = !v.empty() && v.back() == '%';
        if (!pct) {
            size_t d = 0;
            while (d < v.size() && v[d] >= '0' && v[d] <= '9') ++d;
            uint32_t w = 0;
            if (parse_u32_dec(v.substr(0, d), w)) item.width = w;
        } else {
            std::string_view t = v;
            while (!t.empty() && t.back() == '%') t = t.substr(0, t.size() - 1);
            float f = 0;
            if (parse_f32(t, f)) item.scale = f / 100.0f;
        }
    }
    return item;
}

uint32_t image_block(const Lines& lines, const Preamble& pre, std::string_view src,
                     std::string_view attrs, Ctx& ctx) {
    ctx.kind = TopKind::Images;
    std::string attr_line = "[" + std::string(attrs) + "]";
    Attribute attr;
    if (auto a = scan_attribute(attr_line)) attr = std::move(*a);
    uint32_t from = show_head(lines, pre, ctx);
    ImagesEl images;
    images.items.push_back(image_item(src, attrs));
    DirectiveInfo dir;
    dir.name = "image";
    dir.head = std::string(lines.get(pre.at));
    dir.options = attr.named;
    images.directive = std::move(dir);
    Element el = Element::with_data(LineRange{from, pre.at + 1}, std::move(images));
    hide_all(lines, el);
    ctx.push(std::move(el));
    return pre.at + 1;
}

uint32_t psv_table(const Lines& lines, const Preamble& pre, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t open = pre.at;
    auto close = find_close(lines, open, Delim{'|', 3}, std::optional<uint8_t>('|'));
    uint32_t body_end = close ? *close : n;
    uint32_t end = close ? *close + 1 : n;
    auto cols_aligns = attr_columns(pre.attr);
    auto cols = cols_aligns.first;
    auto aligns = std::move(cols_aligns.second);
    size_t header_rows = attr_has_header(pre.attr) ? 1 : 0;
    std::vector<std::string> texts;
    std::vector<size_t> starts;
    size_t at = 0;
    for (uint32_t i = open + 1; i < body_end; ++i) {
        std::string l(lines.get(i));
        starts.push_back(at);
        at += l.size() + 1;
        texts.push_back(std::move(l));
    }
    auto rows = table_rows(texts, starts, cols);
    ctx.kind = TopKind::Table;
    uint32_t from = show_head(lines, pre, ctx);
    TableEl table;
    table.syntax = TableSyntax::Psv;
    table.rows = std::move(rows);
    table.header_rows = header_rows;
    table.aligns = std::move(aligns);
    table.indent.clear();
    table.head.clear();
    table.options = pre.attr.named;
    Element el = Element::with_data(LineRange{from, end}, std::move(table));
    hide_all(lines, el);
    ctx.push(std::move(el));
    return end;
}

// ---- Lists ----------------------------------------------------------------

struct Item {
    std::vector<std::string> inner;
    std::vector<uint32_t> stripped;
    uint32_t end = 0;
};

uint32_t continuation_end(const Lines& lines, uint32_t start) {
    uint32_t n = lines.count();
    uint32_t k = start;
    while (k < n && (scan_attribute(lines.get(k)).has_value() ||
                     scan_block_title(lines.get(k)).has_value()))
        k += 1;
    if (k >= n) return k;
    std::string_view l = lines.get(k);
    if (auto d = scan_delimiter(l)) {
        auto c = find_close(lines, k, *d, std::nullopt);
        return c ? *c + 1 : n;
    }
    if (auto ch = scan_table_border(l)) {
        auto c = find_close(lines, k, Delim{'|', 3}, ch);
        return c ? *c + 1 : n;
    }
    return paragraph_end(lines, k);
}

Item collect_item(const Lines& lines, uint32_t start, const ListItem& m) {
    uint32_t n = lines.count();
    size_t width = m.content_start;
    std::string_view first = lines.get(start);
    size_t cut = std::min(width, first.size());
    Item item;
    item.inner.emplace_back(first.substr(cut));
    item.stripped.push_back((uint32_t)cut);
    uint32_t j = start + 1;
    uint32_t end = start + 1;
    std::optional<Delim> open = scan_delimiter(item.inner[0]);
    uint32_t pending = 0;
    while (j < n) {
        std::string_view l = lines.get(j);
        if (is_blank(l)) {
            pending += 1;
            j += 1;
            continue;
        }
        size_t indent = indent_columns(l);
        if (indent >= width || open.has_value()) {
            if (pending > 0) {
                for (uint32_t q = 0; q < pending; ++q) {
                    item.inner.emplace_back();
                    item.stripped.push_back(0);
                }
                pending = 0;
            }
            size_t s = skip_spaces(l, width);
            std::string_view content = l.substr(std::min(s, l.size()));
            if (open) {
                if (auto c = scan_delimiter(content)) {
                    if (c->ch == open->ch && c->len >= open->len) open.reset();
                }
            } else if (auto f = scan_delimiter(content)) {
                open = *f;
            }
            item.inner.emplace_back(content);
            item.stripped.push_back((uint32_t)s);
            end = j + 1;
            j += 1;
            continue;
        }
        if (pending == 0 && !open && trim(l) == "+") {
            uint32_t block_end = continuation_end(lines, j + 1);
            if (block_end > j + 1) {
                item.inner.emplace_back(l);
                item.stripped.push_back(0);
                for (uint32_t i = j + 1; i < block_end; ++i) {
                    std::string_view li = lines.get(i);
                    size_t s = skip_spaces(li, width);
                    item.inner.emplace_back(li.substr(std::min(s, li.size())));
                    item.stripped.push_back((uint32_t)s);
                }
                end = block_end;
                j = block_end;
                continue;
            }
        }
        if (pending == 0 && !open && !starts_block(l)) {
            item.inner.emplace_back(l);
            item.stripped.push_back(0);
            end = j + 1;
            j += 1;
            continue;
        }
        break;
    }
    item.end = end;
    return item;
}

bool same_list(const ListItem& first, const ListItem& m) {
    if (first.indent != m.indent) return false;
    if (first.kind.tag == MarkerKind::Tag::Bullet && m.kind.tag == MarkerKind::Tag::Bullet)
        return true;
    if (first.kind.tag == MarkerKind::Tag::Auto && m.kind.tag == MarkerKind::Tag::Auto)
        return true;
    if (first.kind.tag == MarkerKind::Tag::Numbered && m.kind.tag == MarkerKind::Tag::Numbered)
        return true;
    return false;
}

uint32_t list_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    auto first_opt = scan_list_marker(lines.get(start));
    if (!first_opt) return start + 1;
    ListItem first = *first_opt;
    uint8_t base = first.level;
    ctx.kind = TopKind::List;
    uint32_t counters[6] = {0, 0, 0, 0, 0, 0};
    uint32_t j = start;
    uint32_t end = start + 1;
    while (j < n) {
        auto m_opt = scan_list_marker(lines.get(j));
        if (!m_opt) break;
        if (!(j == start || same_list(first, *m_opt))) break;
        ListItem m = *m_opt;
        size_t depth = (size_t)((m.level > base ? m.level : base) - base);
        Item item = collect_item(lines, j, m);
        bool empty_start = !item.inner.empty() && utrim(item.inner[0]).empty();
        Ctx item_ctx = parse_inner(std::move(item.inner));
        lift(item_ctx.els, j, item.stripped);
        lift_defs(item_ctx.defs, j);
        for (auto& el : item_ctx.els) el.indent_em += 1.75f * (float)(depth + 1);
        if (item_ctx.els.empty()) {
            item_ctx.els.push_back(Element::text_with_prefix(
                LineRange{j, j + 1}, TextKind::list_item(), (uint32_t)lines.get(j).size()));
        } else if (empty_start) {
            absorb_marker_line(item_ctx.els, j, item.stripped);
        }
        Marker marker;
        if (m.kind.tag == MarkerKind::Tag::Bullet) {
            marker = Marker::bullet();
        } else if (m.kind.tag == MarkerKind::Tag::Auto) {
            uint32_t d = depth < 6 ? (uint32_t)depth : 5;
            counters[d] += 1;
            for (size_t deeper = (size_t)d + 1; deeper < 6; ++deeper) counters[deeper] = 0;
            marker = Marker::number_m(counters[d]);
        } else {
            bool digits = true;
            for (char c : m.kind.text) {
                if (!((c >= '0' && c <= '9') || c == '.' || c == ')')) {
                    digits = false;
                    break;
                }
            }
            if (digits) marker = Marker::number_m(m.kind.number);
            else marker = Marker::text_m(m.kind.text);
        }
        if (!item_ctx.els.empty()) {
            Element& first_el = item_ctx.els.front();
            first_el.marker = marker;
            if (auto* t = std::get_if<TextEl>(&first_el.data)) {
                if (t->kind == TextKind::paragraph()) t->kind = TextKind::list_item();
            }
        }
        ctx.els.insert(ctx.els.end(), std::make_move_iterator(item_ctx.els.begin()),
                       std::make_move_iterator(item_ctx.els.end()));
        merge_defs(ctx, std::move(item_ctx.defs));
        end = item.end;
        j = end;
        uint32_t next = skip_blanks(lines, j);
        if (next >= n) break;
        auto nm = scan_list_marker(lines.get(next));
        if (!nm || !same_list(first, *nm)) break;
        j = next;
    }
    return end;
}

uint32_t labeled_list(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    ctx.kind = TopKind::List;
    uint32_t j = start;
    uint32_t prev_end = start;
    while (j < n) {
        auto le = scan_label_end(lines.get(j));
        if (!le) break;
        size_t p = le->first;
        size_t len = le->second;
        std::string_view l = lines.get(j);
        std::string_view rest = trim(l.substr(std::min(p + len, l.size())));
        if (rest.empty()) {
            Element term = Element::text(LineRange{j, j + 1}, TextKind::term());
            term.hidden_end[0] = (uint32_t)(l.size() - p);
            term.gap_before = (uint8_t)std::min<uint32_t>(j - prev_end, 255);
            ctx.push(std::move(term));
            size_t term_indent = indent_columns(l);
            uint32_t body_start = skip_blanks(lines, j + 1);
            uint32_t body_end = body_start;
            if (body_start < n && indent_columns(lines.get(body_start)) > term_indent) {
                while (body_end < n && !is_blank(lines.get(body_end)) &&
                       indent_columns(lines.get(body_end)) > term_indent) {
                    body_end += 1;
                }
                size_t indent = indent_columns(lines.get(body_start));
                std::vector<std::string> inner;
                std::vector<uint32_t> stripped;
                for (uint32_t i = body_start; i < body_end; ++i) {
                    std::string_view line = lines.get(i);
                    size_t s = skip_spaces(line, indent);
                    inner.emplace_back(line.substr(std::min(s, line.size())));
                    stripped.push_back((uint32_t)s);
                }
                auto parsed = parse_stripped(std::move(inner), stripped, body_start);
                auto& els = parsed.first;
                for (auto& el : els) el.indent_em += 1.75f;
                if (!els.empty()) {
                    els.front().gap_before =
                        (uint8_t)std::min<uint32_t>(body_start - j - 1, 255);
                    if (auto* t = std::get_if<TextEl>(&els.front().data)) {
                        if (t->kind == TextKind::paragraph()) t->kind = TextKind::definition();
                    }
                }
                ctx.els.insert(ctx.els.end(), std::make_move_iterator(els.begin()),
                               std::make_move_iterator(els.end()));
                merge_defs(ctx, std::move(parsed.second));
                prev_end = body_end;
            } else {
                prev_end = j + 1;
            }
        } else {
            uint32_t end = j + 1;
            while (end < n) {
                std::string_view next = lines.get(end);
                if (is_blank(next) || scan_label_end(next).has_value() ||
                    indent_columns(next) == 0 || starts_block(next))
                    break;
                end += 1;
            }
            Element el = Element::text(LineRange{j, end}, TextKind::paragraph());
            for (uint32_t i = j + 1; i < end; ++i) {
                size_t idx = (size_t)(i - j);
                if (idx < el.hidden_start.size())
                    el.hidden_start[idx] = (uint32_t)leading_whitespace(lines.get(i));
            }
            el.gap_before = (uint8_t)std::min<uint32_t>(j - prev_end, 255);
            ctx.push(std::move(el));
            prev_end = end;
        }
        j = skip_blanks(lines, prev_end);
        if (j >= n) break;
    }
    return prev_end;
}

}  // namespace

uint32_t parse_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    Preamble pre = make_preamble(lines, start);
    uint32_t k = pre.at;
    if (k >= n || is_blank(lines.get(k))) {
        ctx.kind = TopKind::Meta;
        show_preamble(lines, pre, ctx);
        return k;
    }
    std::string_view t = lines.get(k);

    if (auto b = scan_table_border(t)) {
        if (*b == '|') return psv_table(lines, pre, ctx);
    }
    if (auto im = scan_image_macro(t)) {
        if (im->block) {
            size_t after = im->attrs.second + 1;
            std::string_view tail = after <= t.size() ? t.substr(after) : std::string_view();
            if (trim(tail).empty()) {
                std::string_view src = t.substr(im->target.first, im->target.second - im->target.first);
                std::string_view attrs = t.substr(im->attrs.first, im->attrs.second - im->attrs.first);
                return image_block(lines, pre, src, attrs, ctx);
            }
        }
    }
    if (pre.attr.is("latexmath") || pre.attr.is("stem")) return math_block(lines, pre, ctx);
    if (auto kind = admonition_kind_of(pre.attr)) return admonition_block(lines, pre, *kind, ctx);
    if (auto d = scan_delimiter(t)) return delimited(lines, pre, *d, ctx);
    if (auto h = scan_heading(t)) {
        show_preamble(lines, pre, ctx);
        return heading_element(lines, k, *h, ctx);
    }
    if (auto al = scan_admonition_label(t)) {
        return admonition_paragraph(lines, pre, k, al->first, al->second, ctx);
    }
    if (scan_list_marker(t)) {
        show_preamble(lines, pre, ctx);
        return list_block(lines, k, ctx);
    }
    if (scan_label_end(t)) {
        show_preamble(lines, pre, ctx);
        return labeled_list(lines, k, ctx);
    }
    if (scan_comment_line(t)) {
        show_preamble(lines, pre, ctx);
        return comment_paragraph(lines, k, ctx);
    }
    if (scan_attribute_entry(t)) {
        show_preamble(lines, pre, ctx);
        return attribute_entries(lines, k, ctx);
    }
    if (trim(t) == "+") {
        show_preamble(lines, pre, ctx);
        ctx.kind = TopKind::Meta;
        Element el = Element::text(LineRange{k, k + 1}, TextKind::meta());
        el.hide_line(0, (uint32_t)t.size());
        ctx.push(std::move(el));
        return k + 1;
    }
    if (trim(t) == "<<<" || is_thematic_break(t)) {
        show_preamble(lines, pre, ctx);
        ctx.kind = TopKind::Rule;
        Element el = Element::with_data(LineRange{k, k + 1}, RuleData{});
        el.hide_line(0, (uint32_t)t.size());
        ctx.push(std::move(el));
        return k + 1;
    }
    if (!t.empty() && (t[0] == ' ' || t[0] == '\t')) {
        show_preamble(lines, pre, ctx);
        return literal_paragraph(lines, pre, ctx);
    }
    return paragraph(lines, pre, ctx);
}

std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, uint32_t start) {
    Ctx ctx;
    uint32_t next = parse_block(lines, start, ctx);
    return {finish(std::move(ctx), start, next), next};
}

std::string render_psv_table(const TableEl& table) {
    return tables::render(table.rows, table.aligns, table.header_rows, table.indent,
                          table.options);
}

}  // namespace macabea::core::parse::asciidoc
