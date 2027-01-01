#include "core/parse.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/model.h"
#include "core/textutil.h"

namespace macabea::core::parse::rest {
namespace {

// ---------------------------------------------------------------------------
// Small local helpers

bool is_unicode_whitespace(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

std::string_view trim_unicode_view(std::string_view s) {
    size_t a = 0;
    while (a < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, a, c);
        if (n == 0 || !is_unicode_whitespace(c)) break;
        a += n;
    }
    size_t b = s.size();
    while (b > a) {
        size_t p = utf8_prev_boundary(s, b);
        char32_t c = 0;
        utf8_decode(s, p, c);
        if (!is_unicode_whitespace(c)) break;
        b = p;
    }
    return s.substr(a, b - a);
}

std::string_view trim_start_spaces_tabs(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string_view trim_matches_char(std::string_view s, char c) {
    size_t a = 0, b = s.size();
    while (a < b && s[a] == c) ++a;
    while (b > a && s[b - 1] == c) --b;
    return s.substr(a, b - a);
}

std::string_view trim_matches_angle(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == '<' || s[a] == '>')) ++a;
    while (b > a && (s[b - 1] == '<' || s[b - 1] == '>')) --b;
    return s.substr(a, b - a);
}

std::optional<uint32_t> parse_u32_str(std::string_view s) {
    if (s.empty()) return std::nullopt;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + (uint64_t)(c - '0');
        if (v > 0xFFFFFFFFull) return std::nullopt;
    }
    return (uint32_t)v;
}

std::optional<size_t> parse_usize_ok(std::string_view s) {
    if (s.empty()) return std::nullopt;
    size_t i = 0;
    if (s[0] == '+') {
        i = 1;
        if (i == s.size()) return std::nullopt;
    }
    uint64_t v = 0;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c < '0' || c > '9') return std::nullopt;
        uint64_t d = (uint64_t)(c - '0');
        if (v > (std::numeric_limits<uint64_t>::max() - d) / 10) return std::nullopt;
        v = v * 10 + d;
        if (v > (uint64_t)std::numeric_limits<size_t>::max()) return std::nullopt;
    }
    return (size_t)v;
}

std::optional<float> parse_f32_ok(std::string s) {
    if (s.empty()) return std::nullopt;
    char* end = nullptr;
    float v = std::strtof(s.c_str(), &end);
    if (end == s.c_str() || end != s.c_str() + s.size()) return std::nullopt;
    return v;
}

size_t display_width(std::string_view s) {
    size_t w = 0;
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        if (n == 0) break;
        i += n;
        w += is_cjk(c) ? 2 : 1;
    }
    return w;
}

std::vector<std::string_view> split_newlines(std::string_view s) {
    std::vector<std::string_view> out;
    size_t pos = 0;
    while (true) {
        size_t p = s.find('\n', pos);
        if (p == std::string_view::npos) {
            out.push_back(s.substr(pos));
            break;
        }
        out.push_back(s.substr(pos, p - pos));
        pos = p + 1;
    }
    return out;
}

std::string replace_newlines(std::string_view s, std::string_view repl) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        if (c == '\n')
            out.append(repl);
        else
            out.push_back(c);
    }
    return out;
}

std::string join_strings(const std::vector<std::string>& parts, std::string_view sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.append(sep);
        out.append(parts[i]);
    }
    return out;
}

std::string_view trim_end_spaces(std::string_view l) {
    size_t end = l.size();
    while (end > 0 && (l[end - 1] == ' ' || l[end - 1] == '\t' || l[end - 1] == '\r')) --end;
    return l.substr(0, end);
}

// ---------------------------------------------------------------------------
// Line-level scanners

bool is_adornment_char(char32_t c) { return is_ascii_punctuation(c) && c != '\\'; }

std::string_view rtrim(std::string_view l) {
    size_t end = l.size();
    while (end > 0 && (l[end - 1] == ' ' || l[end - 1] == '\t' || l[end - 1] == '\r')) --end;
    return l.substr(0, end);
}

std::optional<char32_t> adornment(std::string_view l) {
    std::string_view t = rtrim(l);
    if (t.empty()) return std::nullopt;
    char32_t c = 0;
    utf8_decode(t, 0, c);
    if (!is_adornment_char(c)) return std::nullopt;
    size_t pos = 0;
    while (pos < t.size()) {
        char32_t x = 0;
        size_t n = utf8_decode(t, pos, x);
        if (n == 0) break;
        if (x != c) return std::nullopt;
        pos += n;
    }
    return c;
}

bool is_transition(std::string_view l) {
    auto a = adornment(l);
    return a.has_value() && utf8_count(rtrim(l)) >= 4;
}

std::optional<char32_t> overline(const Lines& lines, uint32_t start) {
    std::string_view over = lines.get(start);
    auto c = adornment(over);
    if (!c) return std::nullopt;
    std::string_view title = lines.get(start + 1);
    if (is_blank(title) || adornment(title).has_value()) return std::nullopt;
    std::string_view under = lines.get(start + 2);
    auto ua = adornment(under);
    if (!ua || *ua != *c) return std::nullopt;
    std::string_view t = rtrim(title);
    size_t lead = 0;
    while (lead < t.size() && (t[lead] == ' ' || t[lead] == '\t')) ++lead;
    size_t tlen = utf8_count(t.substr(lead));
    size_t ulen = utf8_count(rtrim(under));
    size_t olen = utf8_count(rtrim(over));
    if (ulen >= tlen && olen >= tlen) return c;
    return std::nullopt;
}

bool is_grid_border(std::string_view l) {
    std::string_view t = rtrim(l);
    if (t.size() < 4 || t[0] != '+' || t[1] == '+' || t.back() != '+') return false;
    for (char c : t) {
        if (!(c == '+' || c == '-' || c == '=')) return false;
    }
    return true;
}

bool is_simple_border(std::string_view l) {
    std::string_view t = rtrim(l);
    if (t.empty() || t.front() != '=' || t.back() != '=') return false;
    for (char c : t) {
        if (!(c == '=' || c == ' ' || c == '\t')) return false;
    }
    return true;
}

bool is_directive_name(std::string_view name) {
    if (name.empty()) return false;
    for (unsigned char c : name) {
        bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  c == '-' || c == '_' || c == '.' || c == ':' || c == '+';
        if (!ok) return false;
    }
    unsigned char c0 = (unsigned char)name[0];
    return (c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z');
}

std::optional<std::pair<std::string_view, size_t>> directive_head(std::string_view rest) {
    size_t colons = rest.find("::");
    if (colons == std::string_view::npos) return std::nullopt;
    std::string_view name = rest.substr(0, colons);
    if (!is_directive_name(name)) return std::nullopt;
    size_t args = colons + 2;
    return std::make_pair(name, args + leading_whitespace(rest.substr(args)));
}

bool is_option_name(std::string_view name) {
    if (name.empty()) return false;
    for (unsigned char c : name) {
        bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

std::optional<std::pair<std::string, std::string>> option(std::string_view l) {
    if (indent_columns(l) == 0) return std::nullopt;
    std::string_view t = trim_start_spaces_tabs(l);
    if (t.empty() || t[0] != ':') return std::nullopt;
    size_t p = t.substr(1).find(':');
    if (p == std::string_view::npos) return std::nullopt;
    std::string_view name = t.substr(1, p);
    if (!is_option_name(name)) return std::nullopt;
    std::string_view after = t.substr(p + 2);
    if (after.empty()) return std::make_pair(std::string(name), std::string());
    if (!(after[0] == ' ' || after[0] == '\t')) return std::nullopt;
    return std::make_pair(std::string(name), std::string(trim(after)));
}

std::optional<size_t> field_name(std::string_view l) {
    if (l.empty() || l[0] != ':') return std::nullopt;
    size_t p = l.substr(1).find(':');
    if (p == std::string_view::npos) return std::nullopt;
    std::string_view name = l.substr(1, p);
    if (!is_option_name(name)) return std::nullopt;
    std::string_view after = l.substr(p + 2);
    if (after.empty() || after[0] == ' ' || after[0] == '\t') return p + 2;
    return std::nullopt;
}

std::optional<uint32_t> literal_marker(std::string_view l) {
    std::string_view t = rtrim(l);
    if (!t.ends_with("::")) return std::nullopt;
    if (t == "::") return (uint32_t)l.size();
    std::string_view before = t.substr(0, t.size() - 2);
    size_t hidden = 1;
    if (!before.empty()) {
        size_t p = utf8_prev_boundary(before, before.size());
        char32_t c = 0;
        utf8_decode(before, p, c);
        if (c == ' ' || c == '\t') hidden = 3;
    }
    return (uint32_t)hidden + (uint32_t)(l.size() - t.size());
}

std::optional<std::pair<std::string, std::string>> target(std::string_view rest) {
    if (rest.empty() || rest[0] != '_') return std::nullopt;
    std::string_view after = rest.substr(1);
    if (!after.empty() && after[0] == '_') return std::nullopt;
    size_t colon = after.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    std::string_view name = trim(after.substr(0, colon));
    if (name.empty()) return std::nullopt;
    std::string_view url = trim(after.substr(colon + 1));
    if (url.size() >= 2 && url.front() == '<' && url.back() == '>')
        url = url.substr(1, url.size() - 2);
    return std::make_pair(std::string(name), std::string(url));
}

// ---- lists -----------------------------------------------------------------

enum class Seq { Arabic, AlphaUpper, AlphaLower, RomanUpper, RomanLower, Auto };

struct Family {
    enum class Tag { Bullet, Enum };
    Tag tag = Tag::Bullet;
    char bullet = 0;
    Seq seq = Seq::Arabic;
    bool paren = false;
    unsigned char suffix = 0;
    bool operator==(const Family&) const = default;
    static Family bullet_f(char c) {
        Family f;
        f.tag = Tag::Bullet;
        f.bullet = c;
        return f;
    }
    static Family enum_f(Seq sq, bool par, unsigned char suf) {
        Family f;
        f.tag = Tag::Enum;
        f.seq = sq;
        f.paren = par;
        f.suffix = suf;
        return f;
    }
};

struct ScanMarker {
    Family family;
    size_t marker_len = 0;
    size_t content_start = 0;
    uint32_t number = 0;
};

uint32_t roman_value(const std::vector<char>& cs) {
    auto v = [](char c) -> int {
        switch (c) {
            case 'I': case 'i': return 1;
            case 'V': case 'v': return 5;
            case 'X': case 'x': return 10;
            case 'L': case 'l': return 50;
            case 'C': case 'c': return 100;
            case 'D': case 'd': return 500;
            case 'M': case 'm': return 1000;
            default: return 0;
        }
    };
    int32_t total = 0;
    for (size_t k = 0; k < cs.size(); ++k) {
        int cur = v(cs[k]);
        bool bigger = false;
        for (size_t n = k + 1; n < cs.size(); ++n) {
            if (v(cs[n]) > cur) {
                bigger = true;
                break;
            }
        }
        total += bigger ? -cur : cur;
    }
    return (uint32_t)std::max<int32_t>(total, 0);
}

std::optional<std::tuple<Family, size_t, uint32_t>> enumerate(std::string_view l) {
    if (l.empty()) return std::nullopt;
    size_t i = 0;
    bool paren = l[0] == '(';
    if (paren) i = 1;
    size_t start = i;
    Seq seq = Seq::Arabic;
    uint32_t number = 0;
    if (i < l.size() && l[i] == '#') {
        ++i;
        seq = Seq::Auto;
        number = 0;
    } else if (i < l.size() && l[i] >= '0' && l[i] <= '9') {
        while (i < l.size() && l[i] >= '0' && l[i] <= '9') ++i;
        seq = Seq::Arabic;
        number = parse_u32_str(l.substr(start, i - start)).value_or(0);
    } else {
        std::vector<char> letters;
        size_t pos = start;
        while (pos < l.size() && letters.size() < 8) {
            unsigned char c = (unsigned char)l[pos];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break;
            letters.push_back((char)c);
            ++pos;
        }
        if (letters.empty() || letters.size() > 7) return std::nullopt;
        i = pos;
        bool upper = letters[0] >= 'A' && letters[0] <= 'Z';
        auto is_roman = [&](char c) {
            if (upper)
                return c == 'I' || c == 'V' || c == 'X' || c == 'L' || c == 'C' || c == 'D' ||
                       c == 'M';
            return c == 'i' || c == 'v' || c == 'x' || c == 'l' || c == 'c' || c == 'd' ||
                   c == 'm';
        };
        bool all_roman = true;
        for (char c : letters) {
            if (!is_roman(c)) {
                all_roman = false;
                break;
            }
        }
        if (all_roman) {
            seq = upper ? Seq::RomanUpper : Seq::RomanLower;
            number = roman_value(letters);
        } else if (letters.size() == 1) {
            seq = upper ? Seq::AlphaUpper : Seq::AlphaLower;
            char lc = (letters[0] >= 'A' && letters[0] <= 'Z')
                          ? (char)(letters[0] - 'A' + 'a')
                          : letters[0];
            number = (uint32_t)(lc - 'a') + 1;
        } else {
            return std::nullopt;
        }
    }
    unsigned char suffix = 0;
    if (paren) {
        if (!(i < l.size() && l[i] == ')')) return std::nullopt;
        suffix = (unsigned char)')';
        ++i;
        if (i < l.size() && l[i] == '.') ++i;
    } else {
        if (i < l.size() && (l[i] == '.' || l[i] == ')')) {
            suffix = (unsigned char)l[i];
            ++i;
        } else {
            return std::nullopt;
        }
    }
    if (i < l.size()) {
        unsigned char c = (unsigned char)l[i];
        if (c != ' ' && c != '\t') return std::nullopt;
    }
    return std::make_tuple(Family::enum_f(seq, paren, suffix), i, number);
}

std::optional<ScanMarker> list_marker(std::string_view l) {
    if (l.empty()) return std::nullopt;
    Family family;
    size_t len = 0;
    uint32_t number = 0;
    char b0 = l[0];
    if (b0 == '-' || b0 == '*' || b0 == '+') {
        if (l.size() > 1 && l[1] != ' ' && l[1] != '\t') return std::nullopt;
        family = Family::bullet_f(b0);
        len = 1;
        number = 0;
    } else {
        auto e = enumerate(l);
        if (!e) return std::nullopt;
        family = std::get<0>(*e);
        len = std::get<1>(*e);
        number = std::get<2>(*e);
    }
    size_t i = len;
    while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) ++i;
    if (family.tag == Family::Tag::Enum && i <= len) return std::nullopt;
    ScanMarker m;
    m.family = family;
    m.marker_len = len;
    m.content_start = i > len ? i : len + 1;
    m.number = number;
    return m;
}

bool starts_block(std::string_view l) {
    if (indent_columns(l) > 0) return false;
    if (starts_with(l, ".. ") || l == ".." || starts_with(l, "|") || starts_with(l, ">>>"))
        return true;
    return is_grid_border(l) || list_marker(l).has_value() || field_name(l).has_value();
}

bool ends_simple_table(std::string_view l) {
    if (indent_columns(l) > 0) return false;
    if (starts_with(l, ".. ") || starts_with(l, "|") || starts_with(l, ">>>") ||
        is_grid_border(l))
        return true;
    if (is_simple_border(l)) return false;
    return adornment(l).has_value();
}

// ---------------------------------------------------------------------------
// Table parsing

void pad_rows(std::vector<std::vector<std::string>>& rows) {
    size_t cols = 0;
    for (const auto& row : rows) cols = std::max(cols, row.size());
    for (auto& row : rows) {
        while (row.size() < cols) row.emplace_back();
    }
}

std::vector<std::string> split_grid_cells(std::string_view t) {
    std::string_view inner = t.substr(1);
    std::vector<std::string_view> raw;
    size_t pos = 0;
    while (true) {
        size_t p = inner.find('|', pos);
        if (p == std::string_view::npos) {
            raw.push_back(inner.substr(pos));
            break;
        }
        raw.push_back(inner.substr(pos, p - pos));
        pos = p + 1;
    }
    if (!raw.empty() && raw.back().empty()) raw.pop_back();
    std::vector<std::string> out;
    out.reserve(raw.size());
    for (auto p : raw) out.emplace_back(trim(p));
    return out;
}

std::pair<std::vector<std::vector<std::string>>, size_t> parse_grid_table(const Lines& lines,
                                                                          uint32_t start,
                                                                          uint32_t end) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> current;
    bool open = false;
    size_t header_rows = 0;
    for (uint32_t i = start; i < end; ++i) {
        std::string_view l = lines.get(i);
        std::string_view t = trim_end_spaces(l);
        if (starts_with(t, "+")) {
            if (open) {
                rows.push_back(std::move(current));
                current.clear();
                open = false;
            }
            if (t.find('=') != std::string_view::npos) header_rows = rows.size();
        } else if (starts_with(t, "|")) {
            auto cells = split_grid_cells(t);
            if (!open) {
                current = std::move(cells);
                open = true;
            } else {
                for (size_t k = 0; k < cells.size(); ++k) {
                    const std::string& c = cells[k];
                    if (c.empty()) continue;
                    if (k < current.size()) {
                        if (!current[k].empty()) current[k].push_back('\n');
                        current[k].append(c);
                    }
                }
            }
        }
    }
    if (open) rows.push_back(std::move(current));
    pad_rows(rows);
    return {std::move(rows), header_rows};
}

std::pair<std::vector<std::vector<std::string>>, size_t> parse_simple_table(const Lines& lines,
                                                                            uint32_t start,
                                                                            uint32_t end) {
    std::vector<size_t> cols = ruler_columns(lines.get(start));
    if (cols.empty()) return {{}, 0};
    size_t first_end = cols.size() > 1 ? cols[1] : std::numeric_limits<size_t>::max();
    std::vector<std::vector<std::string>> rows;
    size_t header_rows = 1;
    bool header_set = false;
    for (uint32_t i = start + 1; i < end; ++i) {
        std::string_view l = lines.get(i);
        if (is_simple_border(l)) {
            if (!header_set) {
                header_rows = rows.size();
                header_set = true;
            }
            continue;
        }
        std::vector<ColumnPos> positions = column_positions(l);
        auto cell = [&](size_t from, size_t to) -> std::string {
            std::string out;
            for (const auto& p : positions) {
                if (p.col >= from && p.col < to) utf8_append(out, p.ch);
            }
            return std::string(trim_unicode_view(out));
        };
        bool first_blank = true;
        for (const auto& p : positions) {
            if (p.col < first_end && !is_unicode_whitespace(p.ch)) {
                first_blank = false;
                break;
            }
        }
        if (first_blank && !rows.empty()) {
            size_t cols_len = cols.size();
            for (size_t k = 0; k < cols_len; ++k) {
                std::string t = cell(cols[k], k + 1 < cols_len ? cols[k + 1]
                                                               : std::numeric_limits<size_t>::max());
                if (t.empty()) continue;
                if (k < rows.back().size()) {
                    std::string& slot = rows.back()[k];
                    if (!slot.empty()) slot.push_back(' ');
                    slot.append(t);
                }
            }
            continue;
        }
        std::vector<std::string> cells;
        cells.reserve(cols.size());
        for (size_t k = 0; k < cols.size(); ++k) {
            cells.push_back(cell(cols[k], k + 1 < cols.size() ? cols[k + 1]
                                                              : std::numeric_limits<size_t>::max()));
        }
        rows.push_back(std::move(cells));
    }
    pad_rows(rows);
    header_rows = std::min(header_rows, rows.size());
    return {std::move(rows), header_rows};
}

std::vector<std::vector<std::string>> parse_list_table(const std::vector<std::string>& body) {
    std::vector<std::vector<std::string>> rows;
    for (const std::string& raw : body) {
        if (trim_unicode_view(raw).empty()) continue;
        std::string_view t = trim_start_spaces_tabs(raw);
        if (starts_with(t, "* ") || t == "*") {
            rows.emplace_back();
            std::string_view rest = trim_start_spaces_tabs(t.substr(1));
            if (starts_with(rest, "- ") || rest == "-") {
                rows.back().emplace_back(trim_start_spaces_tabs(rest.substr(1)));
            }
        } else if (starts_with(t, "- ") || t == "-") {
            if (rows.empty()) rows.emplace_back();
            rows.back().emplace_back(trim_start_spaces_tabs(t.substr(1)));
        } else if (!rows.empty()) {
            if (!rows.back().empty()) {
                std::string& cell = rows.back().back();
                if (!cell.empty()) cell.push_back(' ');
                cell.append(t);
            }
        }
    }
    pad_rows(rows);
    return rows;
}

std::vector<std::vector<std::string>> parse_csv(std::string_view text, unsigned char delim) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool quoted = false;
    bool any = false;
    auto flush = [&]() {
        if (!quoted) field = std::string(trim_unicode_view(field));
        row.push_back(std::move(field));
        field.clear();
        quoted = false;
    };
    size_t i = 0;
    while (i < text.size()) {
        unsigned char ch = (unsigned char)text[i];
        if (ch == '"' && !quoted && trim_unicode_view(field).empty()) {
            any = true;
            quoted = true;
            field.clear();
            ++i;
            while (i < text.size()) {
                if (text[i] == '"') {
                    if (i + 1 < text.size() && text[i + 1] == '"') {
                        field.push_back('"');
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                char32_t cp = 0;
                size_t n = utf8_decode(text, i, cp);
                if (n == 0) n = 1;
                field.append(text.substr(i, n));
                i += n;
            }
        } else if (ch == delim) {
            flush();
            any = true;
            ++i;
        } else if (ch == '\r') {
            ++i;
        } else if (ch == '\n') {
            if (any || !field.empty() || !row.empty()) {
                flush();
                rows.push_back(std::move(row));
                row.clear();
                any = false;
            }
            ++i;
        } else {
            char32_t cp = 0;
            size_t n = utf8_decode(text, i, cp);
            if (n == 0) n = 1;
            field.append(text.substr(i, n));
            i += n;
            any = true;
        }
    }
    if (any || !field.empty() || !row.empty()) {
        flush();
        rows.push_back(std::move(row));
    }
    pad_rows(rows);
    return rows;
}

// ---------------------------------------------------------------------------
// Block helpers

struct Body {
    uint32_t start = 0;
    uint32_t end = 0;
    size_t indent = 0;
};

struct Item {
    std::vector<std::string> inner;
    std::vector<uint32_t> stripped;
    uint32_t end = 0;
};

std::pair<uint32_t, size_t> indented_block_end(const Lines& lines, uint32_t start);
uint32_t explicit_end(const Lines& lines, uint32_t start);
uint32_t section_title(const Lines& lines, uint32_t start, uint32_t title_start, uint32_t under,
                       std::optional<char32_t> over, char32_t c, Ctx& ctx);
uint32_t paragraph(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t definition_list(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t field_list(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t line_block(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t doctest(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t grid_table(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t simple_table(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t block_quote(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t list_block(const Lines& lines, uint32_t start, const ScanMarker& first, Ctx& ctx);
uint32_t explicit_markup(const Lines& lines, uint32_t start, Ctx& ctx);
uint32_t footnote(const Lines& lines, uint32_t start, std::string_view label, Ctx& ctx);
uint32_t directive(const Lines& lines, uint32_t start, std::string_view name, size_t args_at,
                   Ctx& ctx);
uint32_t admonition(const Lines& lines, uint32_t start, uint32_t header_end,
                    std::optional<Body> body, Admonition kind, std::string title, Ctx& ctx);

std::pair<uint32_t, size_t> indented_block_end(const Lines& lines, uint32_t start) {
    uint32_t n = lines.count();
    uint32_t end = start;
    size_t common = std::numeric_limits<size_t>::max();
    uint32_t k = start;
    while (k < n) {
        std::string_view l = lines.get(k);
        if (is_blank(l)) {
            uint32_t m = k + 1;
            while (m < n && is_blank(lines.get(m))) ++m;
            if (m < n && indent_columns(lines.get(m)) > 0) {
                k = m;
                continue;
            }
            break;
        }
        size_t ind = indent_columns(l);
        if (ind == 0) break;
        common = std::min(common, ind);
        end = k + 1;
        ++k;
    }
    return {end, common == std::numeric_limits<size_t>::max() ? 0 : common};
}

uint32_t explicit_end(const Lines& lines, uint32_t start) {
    return indented_block_end(lines, start + 1).first;
}

std::pair<std::vector<Element>, BlockDefs> parse_stripped(std::vector<std::string> inner,
                                                          const std::vector<uint32_t>& stripped,
                                                          uint32_t base) {
    VecLines vl(std::move(inner));
    Ctx ctx;
    parse_range(vl, DocLang::Rest, 0, vl.count(), ctx);
    lift(ctx.els, base, stripped);
    lift_defs(ctx.defs, base);
    return {std::move(ctx.els), std::move(ctx.defs)};
}

std::pair<std::vector<Element>, BlockDefs> parse_body(const Lines& lines, uint32_t start,
                                                      uint32_t end, size_t indent) {
    std::vector<std::string> inner;
    std::vector<uint32_t> stripped;
    inner.reserve(end > start ? end - start : 0);
    stripped.reserve(end > start ? end - start : 0);
    for (uint32_t i = start; i < end; ++i) {
        std::string_view l = lines.get(i);
        size_t s = is_blank(l) ? l.size() : skip_spaces(l, indent);
        inner.emplace_back(l.substr(std::min(s, l.size())));
        stripped.push_back((uint32_t)s);
    }
    return parse_stripped(std::move(inner), stripped, start);
}

void hide_all(const Lines& lines, Element& el) {
    for (uint32_t i = 0; i < (uint32_t)el.hidden_start.size(); ++i) {
        el.hide_line(i, (uint32_t)lines.get(el.lines.start + i).size());
    }
}

uint32_t skip_blanks(const Lines& lines, uint32_t j) {
    uint32_t n = lines.count();
    while (j < n && is_blank(lines.get(j))) ++j;
    return j;
}

// ---------------------------------------------------------------------------
// Leaves

uint32_t section_title(const Lines& lines, uint32_t start, uint32_t title_start, uint32_t under,
                       std::optional<char32_t> over, char32_t c, Ctx& ctx) {
    uint16_t style = (uint16_t)c | (over.has_value() ? 0x100 : 0);
    std::string text;
    for (uint32_t i = title_start; i < under; ++i) {
        if (!text.empty()) text.push_back(' ');
        text.append(trim(lines.get(i)));
    }
    Element el = Element::text({start, under + 1}, TextKind::heading_rest(style));
    el.hide_line(under - start, (uint32_t)lines.get(under).size());
    if (over.has_value()) el.hide_line(0, (uint32_t)lines.get(start).size());
    ctx.kind = TopKind::Heading;
    HeadingDef h;
    h.line = title_start;
    h.level = 0;
    h.style = style;
    h.text = std::move(text);
    ctx.defs.headings.push_back(std::move(h));
    ctx.push(std::move(el));
    return under + 1;
}

uint32_t paragraph(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start + 1;
    std::optional<char32_t> underline;
    while (end < n) {
        std::string_view l = lines.get(end);
        if (is_blank(l)) break;
        if (indent_columns(l) > 0) {
            if (end == start + 1) return definition_list(lines, start, ctx);
            break;
        }
        if (auto c = adornment(l)) {
            underline = c;
            break;
        }
        if (starts_block(l)) break;
        ++end;
    }
    if (underline) return section_title(lines, start, start, end, std::nullopt, *underline, ctx);

    ctx.kind = TopKind::Paragraph;
    Element el = Element::text({start, end}, TextKind::paragraph());
    uint32_t last = end - 1;
    auto literal = literal_marker(lines.get(last));
    if (literal) el.hidden_end[last - start] = *literal;
    ctx.push(std::move(el));
    if (!literal) return end;

    uint32_t j = skip_blanks(lines, end);
    if (j >= n || indent_columns(lines.get(j)) == 0) return end;
    auto [code_end, indent] = indented_block_end(lines, j);
    CodeEl ce;
    ce.content = {j, code_end};
    ce.lang = std::string();
    ce.info = std::string();
    ce.style = CodeStyle::literal();
    Element code = Element::with_data({j, code_end}, std::move(ce));
    for (uint32_t i = j; i < code_end; ++i) {
        code.hidden_start[(size_t)(i - j)] =
            std::min<uint32_t>((uint32_t)indent, (uint32_t)leading_whitespace(lines.get(i)));
    }
    code.gap_before = (uint8_t)std::min<uint32_t>(j - end, 255);
    ctx.push(std::move(code));
    return code_end;
}

uint32_t definition_list(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    ctx.kind = TopKind::List;
    uint32_t term_line = start;
    uint32_t prev_end = start;
    while (true) {
        {
            Element term = Element::text({term_line, term_line + 1}, TextKind::term());
            term.gap_before = (uint8_t)std::min<uint32_t>(term_line - prev_end, 255);
            ctx.push(std::move(term));
        }
        uint32_t body_start = skip_blanks(lines, term_line + 1);
        if (body_start >= n || indent_columns(lines.get(body_start)) == 0) {
            if (!ctx.els.empty()) {
                if (auto* te = ctx.els.back().text_el()) te->kind = TextKind::paragraph();
            }
            return term_line + 1;
        }
        auto [body_end, indent] = indented_block_end(lines, body_start);
        auto parsed = parse_body(lines, body_start, body_end, indent);
        std::vector<Element>& els = parsed.first;
        BlockDefs& defs = parsed.second;
        for (auto& el : els) el.indent_em += 1.75f;
        uint8_t gap = (uint8_t)std::min<uint32_t>(body_start - term_line - 1, 255);
        if (!els.empty()) {
            Element& first = els.front();
            if (auto* te = first.text_el()) {
                if (te->kind.tag == TextKind::Tag::Paragraph) te->kind = TextKind::definition();
            }
            first.gap_before = gap;
        }
        ctx.els.insert(ctx.els.end(), std::make_move_iterator(els.begin()),
                       std::make_move_iterator(els.end()));
        merge_defs(ctx, std::move(defs));
        prev_end = body_end;

        uint32_t next_term = skip_blanks(lines, body_end);
        if (next_term >= n || starts_block(lines.get(next_term))) return body_end;
        uint32_t after = skip_blanks(lines, next_term + 1);
        if (after >= n || indent_columns(lines.get(after)) == 0) return body_end;
        term_line = next_term;
    }
}

uint32_t field_list(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t j = start;
    while (j < n) {
        if (!field_name(lines.get(j))) break;
        ++j;
        while (j < n && !is_blank(lines.get(j)) && indent_columns(lines.get(j)) > 0) ++j;
    }
    ctx.kind = TopKind::Meta;
    ctx.push(Element::text({start, j}, TextKind::meta()));
    return j;
}

uint32_t line_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t j = start;
    ctx.kind = TopKind::Paragraph;
    while (j < n) {
        std::string_view l = lines.get(j);
        if (starts_with(l, "|")) {
            size_t hidden = 1 + leading_whitespace(l.substr(1));
            Element el = Element::text_with_prefix({j, j + 1}, TextKind::line_block(),
                                                   (uint32_t)hidden);
            if (trim(l.substr(1)).empty()) el.hide_line(0, (uint32_t)l.size());
            ctx.push(std::move(el));
            ++j;
        } else if (j > start && indent_columns(l) > 0 && !is_blank(l)) {
            if (!ctx.els.empty()) {
                Element& last = ctx.els.back();
                last.lines.end = j + 1;
                last.hidden_start.push_back((uint32_t)leading_whitespace(l));
                last.hidden_end.push_back(0);
            }
            ++j;
        } else {
            break;
        }
    }
    return j;
}

uint32_t doctest(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start + 1;
    while (end < n && !is_blank(lines.get(end))) ++end;
    ctx.kind = TopKind::Code;
    CodeEl ce;
    ce.content = {start, end};
    ce.lang = "python";
    ce.info = std::string();
    ce.style = CodeStyle::directive("doctest");
    ctx.push(Element::with_data({start, end}, std::move(ce)));
    return end;
}

Element code_element(const Lines& lines, uint32_t start, uint32_t body_start, uint32_t body_end,
                     size_t indent, std::string lang, std::string info, CodeStyle style) {
    CodeEl ce;
    ce.content = {body_start, body_end};
    ce.lang = std::move(lang);
    ce.info = std::move(info);
    ce.style = std::move(style);
    Element el = Element::with_data({start, body_end}, std::move(ce));
    for (uint32_t i = start; i < body_start; ++i)
        el.hide_line(i - start, (uint32_t)lines.get(i).size());
    for (uint32_t i = body_start; i < body_end; ++i) {
        el.hidden_start[(size_t)(i - start)] =
            std::min<uint32_t>((uint32_t)indent, (uint32_t)leading_whitespace(lines.get(i)));
    }
    return el;
}

Element table_element(const Lines& lines, LineRange range, TableSyntax syntax,
                      std::vector<std::vector<std::string>> rows, size_t header_rows,
                      std::string head, std::vector<std::pair<std::string, std::string>> options,
                      std::string indent) {
    size_t cols = 0;
    for (const auto& r : rows) cols = std::max(cols, r.size());
    TableEl t;
    t.syntax = syntax;
    t.rows = std::move(rows);
    t.header_rows = header_rows;
    t.aligns.assign(cols, Align::None);
    t.indent = std::move(indent);
    t.head = std::move(head);
    t.options = std::move(options);
    Element el = Element::with_data(range, std::move(t));
    hide_all(lines, el);
    return el;
}

uint32_t grid_table(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start;
    while (end < n) {
        std::string_view l = lines.get(end);
        if (is_blank(l) || !(starts_with(l, "+") || starts_with(l, "|"))) break;
        ++end;
    }
    auto parsed = parse_grid_table(lines, start, end);
    ctx.kind = TopKind::Table;
    Element el = table_element(lines, {start, end}, TableSyntax::Grid, std::move(parsed.first),
                               parsed.second, std::string(), {}, std::string());
    ctx.push(std::move(el));
    return end;
}

uint32_t simple_table(const Lines& lines, uint32_t start, Ctx& ctx) {
    uint32_t n = lines.count();
    uint32_t end = start + 1;
    while (end < n) {
        std::string_view l = lines.get(end);
        if (is_blank(l) || ends_simple_table(l)) break;
        ++end;
    }
    auto parsed = parse_simple_table(lines, start, end);
    ctx.kind = TopKind::Table;
    Element el = table_element(lines, {start, end}, TableSyntax::Simple, std::move(parsed.first),
                               parsed.second, std::string(), {}, std::string());
    ctx.push(std::move(el));
    return end;
}

uint32_t block_quote(const Lines& lines, uint32_t start, Ctx& ctx) {
    auto [end, indent] = indented_block_end(lines, start);
    auto parsed = parse_body(lines, start, end, indent);
    for (auto& el : parsed.first) {
        el.quote = el.quote < 255 ? (uint8_t)(el.quote + 1) : (uint8_t)255;
        el.indent_em += 1.0f;
    }
    ctx.kind = TopKind::Quote;
    ctx.els.insert(ctx.els.end(), std::make_move_iterator(parsed.first.begin()),
                   std::make_move_iterator(parsed.first.end()));
    merge_defs(ctx, std::move(parsed.second));
    return end;
}

Item collect_item(const Lines& lines, uint32_t start, const ScanMarker& m) {
    uint32_t n = lines.count();
    size_t width = m.content_start;
    std::string_view first = lines.get(start);
    size_t cut = std::min(width, first.size());
    Item item;
    item.inner.emplace_back(first.substr(cut));
    item.stripped.push_back((uint32_t)cut);
    uint32_t j = start + 1;
    uint32_t end = start + 1;
    uint32_t pending = 0;
    while (j < n) {
        std::string_view l = lines.get(j);
        if (is_blank(l)) {
            ++pending;
            ++j;
            continue;
        }
        if (indent_columns(l) >= m.marker_len + 1) {
            for (uint32_t k = 0; k < pending; ++k) {
                item.inner.emplace_back();
                item.stripped.push_back(0);
            }
            pending = 0;
            size_t s = skip_spaces(l, width);
            item.inner.emplace_back(l.substr(std::min(s, l.size())));
            item.stripped.push_back((uint32_t)s);
            end = j + 1;
            ++j;
            continue;
        }
        break;
    }
    item.end = end;
    return item;
}

uint32_t list_block(const Lines& lines, uint32_t start, const ScanMarker& first, Ctx& ctx) {
    uint32_t n = lines.count();
    Family family = first.family;
    uint32_t j = start;
    ctx.kind = TopKind::List;
    while (j < n) {
        auto m = list_marker(lines.get(j));
        if (!m) break;
        if (!(m->family == family)) break;
        Marker marker;
        if (m->family.tag == Family::Tag::Bullet) {
            marker = Marker::bullet();
        } else if (m->family.seq == Seq::Arabic && !m->family.paren && m->family.suffix == '.') {
            marker = Marker::number_m(m->number);
        } else {
            marker = Marker::text_m(std::string(lines.get(j).substr(0, m->marker_len)));
        }
        Item item = collect_item(lines, j, *m);
        bool empty_start = !item.inner.empty() && trim_unicode_view(item.inner.front()).empty();
        auto parsed = parse_stripped(std::move(item.inner), item.stripped, j);
        std::vector<Element>& els = parsed.first;
        for (auto& el : els) el.indent_em += 1.75f;
        if (els.empty()) {
            els.push_back(Element::text_with_prefix({j, j + 1}, TextKind::list_item(),
                                                    (uint32_t)lines.get(j).size()));
        } else if (empty_start) {
            absorb_marker_line(els, j, item.stripped);
        }
        if (!els.empty()) {
            els.front().marker = marker;
            if (auto* te = els.front().text_el()) {
                if (te->kind.tag == TextKind::Tag::Paragraph) te->kind = TextKind::list_item();
            }
        }
        ctx.els.insert(ctx.els.end(), std::make_move_iterator(els.begin()),
                       std::make_move_iterator(els.end()));
        merge_defs(ctx, std::move(parsed.second));

        j = item.end;
        uint32_t next = skip_blanks(lines, j);
        if (next >= n) break;
        auto nm = list_marker(lines.get(next));
        if (!nm || !(nm->family == family)) break;
        j = next;
    }
    return j;
}

// ---------------------------------------------------------------------------
// Explicit markup

bool only_indent(std::string_view l) { return !l.empty() && is_blank(l); }

std::optional<Body> boxed_body(const Lines& lines, uint32_t from, std::optional<Body> body) {
    uint32_t n = lines.count();
    if (!body) {
        uint32_t k = from;
        while (k < n && lines.get(k).empty()) ++k;
        if (k == n || !only_indent(lines.get(k))) return std::nullopt;
        uint32_t first = k;
        while (k < n && only_indent(lines.get(k))) ++k;
        return Body{first, k, indent_columns(lines.get(first))};
    }
    uint32_t start = body->start;
    uint32_t end = body->end;
    size_t indent = body->indent;
    uint32_t k = end;
    while (k < n && is_blank(lines.get(k))) ++k;
    if (k > end && only_indent(lines.get(k - 1))) end = k;
    return Body{start, end, indent};
}

std::vector<Element> empty_paragraphs(const Lines& lines, uint32_t start, uint32_t end) {
    std::vector<Element> out;
    uint32_t i = start;
    while (i < end) {
        if (only_indent(lines.get(i))) {
            uint32_t first = i;
            while (i < end && only_indent(lines.get(i))) ++i;
            out.push_back(Element::text({first, i}, TextKind::paragraph()));
        } else {
            ++i;
        }
    }
    return out;
}

uint32_t admonition(const Lines& lines, uint32_t start, uint32_t header_end,
                    std::optional<Body> body, Admonition kind, std::string title, Ctx& ctx) {
    size_t head_index = ctx.els.size();
    Element head = Element::text({start, header_end}, TextKind::admonition_title(kind, title));
    hide_all(lines, head);
    FrameEdge fe;
    fe.kind = kind;
    fe.top = true;
    fe.bottom = !body.has_value();
    fe.indent = 0;
    head.frame = fe;
    ctx.kind = TopKind::Directive;
    ctx.push(std::move(head));
    if (!body) return header_end;

    FrameEdge frame;
    frame.kind = kind;
    frame.top = false;
    frame.bottom = false;
    frame.indent = (uint16_t)std::min<size_t>(body->indent, (size_t)std::numeric_limits<uint16_t>::max());
    auto parsed = parse_body(lines, body->start, body->end, body->indent);
    std::vector<Element>& parsed_els = parsed.first;
    BlockDefs& defs = parsed.second;
    std::vector<Element> els;
    els.reserve(parsed_els.size() + 1);
    uint32_t covered = body->start;
    for (auto& el : parsed_els) {
        auto empties = empty_paragraphs(lines, covered, el.lines.start);
        for (auto& e : empties) els.push_back(std::move(e));
        covered = el.lines.end;
        els.push_back(std::move(el));
    }
    {
        auto empties = empty_paragraphs(lines, covered, body->end);
        for (auto& e : empties) els.push_back(std::move(e));
    }
    size_t count = els.size();
    for (size_t i = 0; i < count; ++i) {
        els[i].indent_em += 1.0f;
        FrameEdge f = frame;
        f.bottom = (i + 1 == count);
        els[i].frame = f;
    }
    ctx.els.insert(ctx.els.end(), std::make_move_iterator(els.begin()),
                   std::make_move_iterator(els.end()));
    merge_defs(ctx, std::move(defs));
    if (count == 0) {
        if (ctx.els[head_index].frame) ctx.els[head_index].frame->bottom = true;
    }
    return body->end;
}

ImageItem image_item(std::string_view src, const std::vector<std::pair<std::string, std::string>>& options) {
    auto get = [&](std::string_view k) -> std::optional<std::string_view> {
        for (const auto& [a, v] : options) {
            if (iequals_ascii(a, k)) return trim(v);
        }
        return std::nullopt;
    };
    std::string_view s = trim(src);
    s = trim_matches_char(s, '"');
    s = trim_matches_angle(s);
    s = trim_unicode_view(s);
    ImageItem item;
    item.src = std::string(s);
    if (auto v = get("width")) {
        std::string lower = to_ascii_lower(*v);
        if (lower.ends_with("px")) {
            size_t k = 0;
            while (k < v->size() && (*v)[k] >= '0' && (*v)[k] <= '9') ++k;
            if (auto w = parse_u32_str(v->substr(0, k))) item.width = *w;
        }
    }
    if (auto v = get("scale")) {
        std::string_view t = *v;
        while (!t.empty() && t.back() == '%') t = t.substr(0, t.size() - 1);
        t = trim_unicode_view(t);
        if (auto f = parse_f32_ok(std::string(t))) item.scale = *f / 100.0f;
    }
    if (auto v = get("alt")) item.alt = std::string(*v);
    item.title = std::string();
    return item;
}

std::string capitalize(std::string_view name) {
    if (name.empty()) return std::string();
    std::string out;
    size_t i = 0;
    while (i < name.size()) {
        unsigned char c = (unsigned char)name[i];
        if (c >= 'a' && c <= 'z') {
            out.push_back((char)(c - 'a' + 'A'));
        } else {
            out.push_back((char)c);
        }
        ++i;
        break;
    }
    out.append(name.substr(i));
    return out;
}

std::optional<std::string_view> first_word(std::string_view args, std::string& rest_out) {
    std::vector<std::string_view> words;
    size_t i = 0;
    while (i < args.size()) {
        while (i < args.size()) {
            char32_t c = 0;
            size_t n = utf8_decode(args, i, c);
            if (n == 0 || !is_unicode_whitespace(c)) break;
            i += n;
        }
        if (i >= args.size()) break;
        size_t start = i;
        while (i < args.size()) {
            char32_t c = 0;
            size_t n = utf8_decode(args, i, c);
            if (n == 0 || is_unicode_whitespace(c)) break;
            i += n;
        }
        words.push_back(args.substr(start, i - start));
    }
    if (words.empty()) {
        rest_out.clear();
        return std::nullopt;
    }
    std::string rest;
    for (size_t k = 1; k < words.size(); ++k) {
        if (k > 1) rest.push_back(' ');
        rest.append(words[k]);
    }
    rest_out = std::move(rest);
    return words[0];
}

uint32_t footnote(const Lines& lines, uint32_t start, std::string_view label, Ctx& ctx) {
    std::string_view t = lines.get(start);
    size_t open = 3 + 1 + label.size() + 1;
    size_t content = open + leading_whitespace(t.substr(std::min(open, t.size())));
    uint32_t end = explicit_end(lines, start);
    size_t common = indented_block_end(lines, start + 1).second;
    std::vector<std::string> inner;
    std::vector<uint32_t> stripped;
    inner.emplace_back(t.substr(std::min(content, t.size())));
    stripped.push_back((uint32_t)content);
    for (uint32_t i = start + 1; i < end; ++i) {
        std::string_view l = lines.get(i);
        size_t s = is_blank(l) ? l.size() : skip_spaces(l, common);
        inner.emplace_back(l.substr(std::min(s, l.size())));
        stripped.push_back((uint32_t)s);
    }
    auto parsed = parse_stripped(std::move(inner), stripped, start);
    std::vector<Element>& els = parsed.first;
    for (auto& el : els) el.indent_em += 1.0f;
    if (els.empty()) {
        els.push_back(Element::text_with_prefix({start, start + 1}, TextKind::footnote_def(std::string(label)),
                                                (uint32_t)content));
    }
    if (!els.empty()) {
        if (auto* te = els.front().text_el()) {
            if (te->kind.tag == TextKind::Tag::Paragraph)
                te->kind = TextKind::footnote_def(std::string(label));
        }
    }
    ctx.kind = TopKind::Meta;
    ctx.els.insert(ctx.els.end(), std::make_move_iterator(els.begin()),
                   std::make_move_iterator(els.end()));
    merge_defs(ctx, std::move(parsed.second));
    FootnoteDef fd;
    fd.label = std::string(label);
    fd.line = start;
    ctx.defs.footnotes.push_back(std::move(fd));
    return end;
}

uint32_t directive(const Lines& lines, uint32_t start, std::string_view name, size_t args_at,
                   Ctx& ctx) {
    uint32_t n = lines.count();
    std::string head(lines.get(start));
    std::string lower = to_ascii_lower(name);
    std::string_view head_sv(head);
    std::string_view args = trim(head_sv.substr(std::min(args_at, head_sv.size())));

    uint32_t j = start + 1;
    std::vector<std::pair<std::string, std::string>> options;
    while (j < n) {
        if (is_blank(lines.get(j))) break;
        auto o = option(lines.get(j));
        if (!o) break;
        options.push_back(std::move(*o));
        ++j;
    }
    uint32_t head_end = j;
    uint32_t body_start = skip_blanks(lines, head_end);
    bool has_body = body_start < n && indent_columns(lines.get(body_start)) > 0;
    uint32_t body_end = head_end;
    size_t body_indent = 0;
    if (has_body) {
        auto r = indented_block_end(lines, body_start);
        body_end = r.first;
        body_indent = r.second;
    }
    std::optional<Body> body;
    if (has_body) body = Body{body_start, body_end, body_indent};
    auto opt = [&](std::string_view k) -> std::optional<std::string_view> {
        for (const auto& [a, v] : options) {
            if (iequals_ascii(a, k)) return std::string_view(v);
        }
        return std::nullopt;
    };
    uint32_t header_end = has_body ? body_start : head_end;

    auto is_admon = [](const std::string& s) {
        return s == "attention" || s == "caution" || s == "danger" || s == "error" ||
               s == "hint" || s == "important" || s == "note" || s == "tip" || s == "warning" ||
               s == "admonition" || s == "topic" || s == "sidebar" || s == "versionadded" ||
               s == "versionchanged" || s == "deprecated";
    };
    if (is_admon(lower)) {
        Admonition kind = admonition_from_name(lower).value_or(Admonition::Other);
        auto b = boxed_body(lines, head_end, body);
        uint32_t he = b ? b->start : head_end;
        return admonition(lines, start, he, b, kind, std::string(args), ctx);
    }
    if (lower == "image") {
        ctx.kind = TopKind::Images;
        ImagesEl im;
        im.items.push_back(image_item(args, options));
        DirectiveInfo di;
        di.name = lower;
        di.head = head;
        di.options = options;
        di.caption = std::nullopt;
        im.directive = std::move(di);
        Element el = Element::with_data({start, header_end}, std::move(im));
        hide_all(lines, el);
        ctx.push(std::move(el));
        return header_end;
    }
    if (lower == "figure") {
        ctx.kind = TopKind::Images;
        std::optional<LineRange> caption;
        std::optional<Body> legend;
        if (body) {
            std::string_view first = lines.get(body->start);
            size_t stripped_px = skip_spaces(first, body->indent);
            bool plain = !starts_block(first.substr(std::min(stripped_px, first.size())));
            uint32_t cap_end = body->start;
            while (cap_end < body->end && !is_blank(lines.get(cap_end))) ++cap_end;
            if (plain) {
                caption = LineRange{body->start, cap_end};
                legend = Body{cap_end, body->end, body->indent};
            } else {
                legend = Body{body->start, body->end, body->indent};
            }
        }
        uint32_t img_end = caption ? caption->start : header_end;
        ImagesEl im;
        im.items.push_back(image_item(args, options));
        DirectiveInfo di;
        di.name = lower;
        di.head = head;
        di.options = options;
        di.caption = caption;
        im.directive = std::move(di);
        Element el = Element::with_data({start, img_end}, std::move(im));
        hide_all(lines, el);
        ctx.push(std::move(el));
        if (caption) {
            Element cap = Element::text_with_prefix(*caption, TextKind::caption(),
                                                    (uint32_t)body_indent);
            for (uint32_t i = caption->start + 1; i < caption->end; ++i) {
                cap.hidden_start[(size_t)(i - caption->start)] =
                    std::min<uint32_t>((uint32_t)body_indent,
                                       (uint32_t)leading_whitespace(lines.get(i)));
            }
            cap.indent_em += 1.0f;
            ctx.push(std::move(cap));
        }
        if (legend) {
            uint32_t first = skip_blanks(lines, legend->start);
            if (first < legend->end) {
                auto parsed = parse_body(lines, first, legend->end, legend->indent);
                for (auto& e : parsed.first) e.indent_em += 1.0f;
                if (!parsed.first.empty())
                    parsed.first.front().gap_before =
                        (uint8_t)std::min<uint32_t>(first - legend->start, 255);
                ctx.els.insert(ctx.els.end(), std::make_move_iterator(parsed.first.begin()),
                               std::make_move_iterator(parsed.first.end()));
                merge_defs(ctx, std::move(parsed.second));
            }
        }
        return body_end;
    }
    if (lower == "math") {
        ctx.kind = TopKind::Math;
        Element el;
        if (body) {
            MathEl me;
            me.delim = MathDelim::Directive;
            el = Element::with_data({start, body->end}, std::move(me));
            for (uint32_t i = start; i < body->start; ++i)
                el.hide_line(i - start, (uint32_t)lines.get(i).size());
            for (uint32_t i = body->start; i < body->end; ++i) {
                el.hidden_start[(size_t)(i - start)] =
                    std::min<uint32_t>((uint32_t)body->indent,
                                       (uint32_t)leading_whitespace(lines.get(i)));
            }
        } else {
            MathEl me;
            me.delim = MathDelim::Directive;
            el = Element::with_data({start, head_end}, std::move(me));
            if (args.empty())
                el.hide_line(0, (uint32_t)head.size());
            else
                el.hide_line(0, (uint32_t)args_at);
            for (uint32_t i = start + 1; i < head_end; ++i)
                el.hide_line(i - start, (uint32_t)lines.get(i).size());
        }
        if (!options.empty()) {
            for (uint32_t i = start + 1; i < head_end; ++i)
                el.hide_line(i - start, (uint32_t)lines.get(i).size());
        }
        ctx.push(std::move(el));
        return body_end;
    }
    auto is_code = [](const std::string& s) {
        return s == "code" || s == "code-block" || s == "sourcecode" || s == "doctest" ||
               s == "testcode" || s == "testsetup" || s == "testcleanup" || s == "parsed-literal" ||
               s == "raw" || s == "console" || s == "ipython";
    };
    if (is_code(lower)) {
        std::string lang, info;
        if (lower == "code" || lower == "code-block" || lower == "sourcecode" || lower == "raw") {
            std::string rest_words;
            auto w = first_word(args, rest_words);
            lang = w ? std::string(*w) : std::string();
            info = std::move(rest_words);
        } else if (lower == "parsed-literal") {
            lang.clear();
            info.clear();
        } else if (lower == "console") {
            lang = "shell";
            info.clear();
        } else {
            lang = "python";
            info.clear();
        }
        if (auto l = opt("language")) lang = std::string(*l);
        if (!body) {
            ctx.kind = TopKind::Meta;
            ctx.push(Element::text({start, head_end}, TextKind::meta()));
            return head_end;
        }
        ctx.kind = TopKind::Code;
        Element el = code_element(lines, start, body->start, body->end, body->indent, lang, info,
                                  CodeStyle::directive(lower));
        ctx.push(std::move(el));
        return body->end;
    }
    if (lower == "list-table" || lower == "csv-table") {
        std::vector<std::string> body_text;
        if (body) {
            for (uint32_t i = body->start; i < body->end; ++i) {
                std::string_view l = lines.get(i);
                if (is_blank(l)) {
                    body_text.emplace_back();
                } else {
                    size_t s = skip_spaces(l, body->indent);
                    body_text.emplace_back(l.substr(std::min(s, l.size())));
                }
            }
        }
        std::vector<std::vector<std::string>> rows;
        size_t header_rows = 0;
        if (lower == "list-table") {
            if (auto v = opt("header-rows")) {
                if (auto n_ok = parse_usize_ok(trim_unicode_view(*v))) header_rows = *n_ok;
            }
            rows = parse_list_table(body_text);
        } else {
            unsigned char delim = ',';
            if (auto d = opt("delim")) {
                if (*d == "tab")
                    delim = '\t';
                else if (*d == "space")
                    delim = ' ';
                else if (d->size() == 1)
                    delim = (unsigned char)(*d)[0];
            }
            if (auto h = opt("header")) {
                auto header = parse_csv(*h, delim);
                header_rows = header.size();
                rows.insert(rows.end(), std::make_move_iterator(header.begin()),
                            std::make_move_iterator(header.end()));
            }
            std::string joined = join_strings(body_text, "\n");
            auto body_rows = parse_csv(joined, delim);
            rows.insert(rows.end(), std::make_move_iterator(body_rows.begin()),
                        std::make_move_iterator(body_rows.end()));
        }
        TableSyntax syntax = lower == "list-table" ? TableSyntax::ListTable : TableSyntax::CsvTable;
        ctx.kind = TopKind::Table;
        size_t hi = 0;
        while (hi < head.size() && (head[hi] == ' ' || head[hi] == '\t')) ++hi;
        std::string head_indent = head.substr(0, hi);
        Element el = table_element(lines, {start, body_end}, syntax, std::move(rows), header_rows,
                                   head, options, head_indent);
        ctx.push(std::move(el));
        return body_end;
    }
    if (lower == "table") {
        ctx.kind = TopKind::Table;
        ctx.push(Element::text({start, head_end}, TextKind::meta()));
        if (body) {
            auto parsed = parse_body(lines, body->start, body->end, body->indent);
            for (auto& e : parsed.first) e.indent_em += 1.0f;
            if (!parsed.first.empty())
                parsed.first.front().gap_before =
                    (uint8_t)std::min<uint32_t>(body->start - head_end, 255);
            ctx.els.insert(ctx.els.end(), std::make_move_iterator(parsed.first.begin()),
                           std::make_move_iterator(parsed.first.end()));
            merge_defs(ctx, std::move(parsed.second));
            return body->end;
        }
        return head_end;
    }
    std::string title = capitalize(lower);
    if (!args.empty()) {
        title += ": ";
        title.append(args);
    }
    auto b = boxed_body(lines, head_end, body);
    uint32_t he = b ? b->start : head_end;
    return admonition(lines, start, he, b, Admonition::Other, title, ctx);
}

uint32_t explicit_markup(const Lines& lines, uint32_t start, Ctx& ctx) {
    std::string_view t = lines.get(start);
    std::string_view rest = t == ".." ? std::string_view() : t.substr(3);
    if (starts_with(rest, "[")) {
        size_t close = rest.find(']');
        if (close != std::string_view::npos) {
            std::string_view label = rest.substr(1, close - 1);
            std::string_view after = rest.substr(close + 1);
            if (!label.empty() &&
                (after.empty() || after[0] == ' ' || after[0] == '\t')) {
                return footnote(lines, start, label, ctx);
            }
        }
    }
    if (starts_with(rest, "_") || starts_with(rest, "|")) {
        uint32_t end = explicit_end(lines, start);
        if (auto tgt = target(rest)) {
            LinkDef ld;
            ld.label = tgt->first;
            ld.url = tgt->second;
            ld.title = std::string();
            ctx.defs.links.push_back(std::move(ld));
        }
        ctx.kind = TopKind::Meta;
        ctx.push(Element::text({start, end}, TextKind::meta()));
        return end;
    }
    if (auto dh = directive_head(rest)) {
        return directive(lines, start, dh->first, 3 + dh->second, ctx);
    }
    uint32_t end = explicit_end(lines, start);
    ctx.kind = TopKind::Comment;
    ctx.push(Element::text({start, end}, TextKind::comment()));
    return end;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public entry points

std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, uint32_t start) {
    Ctx ctx;
    uint32_t next = parse_block(lines, start, ctx);
    TopBlock block = finish(std::move(ctx), start, next);
    return {std::move(block), next};
}

uint32_t parse_block(const Lines& lines, uint32_t start, Ctx& ctx) {
    std::string_view t = lines.get(start);

    if (indent_columns(t) > 0) return block_quote(lines, start, ctx);
    if (auto c = overline(lines, start))
        return section_title(lines, start, start + 1, start + 2, c, *c, ctx);
    if (is_grid_border(t)) return grid_table(lines, start, ctx);
    if (is_simple_border(t) && !is_blank(lines.get(start + 1)) &&
        !adornment(lines.get(start + 1)).has_value())
        return simple_table(lines, start, ctx);
    if (starts_with(t, ".. ") || t == "..") return explicit_markup(lines, start, ctx);
    if (auto m = list_marker(t)) return list_block(lines, start, *m, ctx);
    if (starts_with(t, "|")) return line_block(lines, start, ctx);
    if (is_transition(t)) {
        ctx.kind = TopKind::Rule;
        Element el = Element::with_data({start, start + 1}, RuleData{});
        el.hide_line(0, (uint32_t)t.size());
        ctx.push(std::move(el));
        return start + 1;
    }
    if (field_name(t)) return field_list(lines, start, ctx);
    if (starts_with(t, ">>>")) return doctest(lines, start, ctx);
    return paragraph(lines, start, ctx);
}

// ---------------------------------------------------------------------------
// Table rendering

std::string render_grid_table(const std::vector<std::vector<std::string>>& rows, size_t header_rows,
                              const std::string& indent) {
    size_t cols = 0;
    for (const auto& row : rows) cols = std::max(cols, row.size());
    if (cols < 1) cols = 1;
    std::vector<size_t> widths(cols, 1);
    for (const auto& row : rows) {
        for (size_t c = 0; c < row.size(); ++c) {
            if (c < cols) {
                for (std::string_view line : split_newlines(row[c]))
                    widths[c] = std::max(widths[c], display_width(line));
            }
        }
    }
    auto border = [&](char ch) {
        std::string s = indent;
        s.push_back('+');
        for (size_t w : widths) {
            for (size_t k = 0; k < w + 2; ++k) s.push_back(ch);
            s.push_back('+');
        }
        return s;
    };
    std::string out = border('-');
    if (rows.empty()) return out;
    out.push_back('\n');
    for (size_t r = 0; r < rows.size(); ++r) {
        const auto& row = rows[r];
        size_t height = 1;
        for (const auto& cell : row) height = std::max(height, split_newlines(cell).size());
        for (size_t k = 0; k < height; ++k) {
            out.append(indent);
            out.push_back('|');
            for (size_t c = 0; c < cols; ++c) {
                std::string_view seg;
                if (c < row.size()) {
                    auto parts = split_newlines(row[c]);
                    if (k < parts.size()) seg = parts[k];
                }
                out.push_back(' ');
                out.append(seg);
                for (size_t w = display_width(seg); w < widths[c]; ++w) out.push_back(' ');
                out.append(" |");
            }
            out.push_back('\n');
        }
        char sep = (r + 1 == header_rows && r + 1 < rows.size()) ? '=' : '-';
        out.append(border(sep));
        out.push_back('\n');
    }
    out.pop_back();
    return out;
}

std::string render_simple_table(const std::vector<std::vector<std::string>>& rows,
                                size_t header_rows, const std::string& indent) {
    size_t cols = 0;
    for (const auto& row : rows) cols = std::max(cols, row.size());
    if (cols < 1) cols = 1;
    std::vector<size_t> widths(cols, 1);
    for (const auto& row : rows) {
        for (size_t c = 0; c < row.size(); ++c) {
            if (c + 1 < cols) {
                std::string cell = replace_newlines(row[c], " ");
                widths[c] = std::max(widths[c], display_width(cell));
            }
        }
    }
    auto border = [&](char ch) {
        std::string s = indent;
        for (size_t c = 0; c < cols; ++c) {
            if (c > 0) s.append("  ");
            for (size_t k = 0; k < widths[c]; ++k) s.push_back(ch);
        }
        return s;
    };
    std::string out = border('=');
    out.push_back('\n');
    for (size_t r = 0; r < rows.size(); ++r) {
        out.append(indent);
        for (size_t c = 0; c < cols; ++c) {
            std::string cell = c < rows[r].size() ? replace_newlines(rows[r][c], " ") : std::string();
            if (c > 0) out.append("  ");
            out.append(cell);
            if (c + 1 < cols) {
                for (size_t w = display_width(cell); w < widths[c]; ++w) out.push_back(' ');
            }
        }
        out.push_back('\n');
        if (header_rows > 0 && r + 1 == header_rows && r + 1 < rows.size()) {
            out.append(border('='));
            out.push_back('\n');
        }
    }
    out.append(border('='));
    return out;
}

std::string render_list_table(const std::vector<std::vector<std::string>>& rows, size_t header_rows,
                              const std::string& indent, const std::string& head,
                              const std::vector<std::pair<std::string, std::string>>& options) {
    std::string out = head + "\n";
    if (header_rows > 0) {
        out.append(indent);
        out.append("   :header-rows: ");
        out.append(std::to_string(header_rows));
        out.push_back('\n');
    }
    for (const auto& [k, v] : options) {
        if (!iequals_ascii(k, "header-rows") && !v.empty()) {
            out.append(indent);
            out.append("   :");
            out.append(k);
            out.append(": ");
            out.append(v);
            out.push_back('\n');
        }
    }
    out.push_back('\n');
    for (const auto& row : rows) {
        out.append(indent);
        out.append("   *");
        for (size_t c = 0; c < row.size(); ++c) {
            if (c == 0) {
                out.append(" - ");
            } else {
                out.push_back('\n');
                out.append(indent);
                out.append("     - ");
            }
            auto lines = split_newlines(row[c]);
            out.append(lines.empty() ? std::string_view() : lines[0]);
            for (size_t k = 1; k < lines.size(); ++k) {
                out.push_back('\n');
                out.append(indent);
                out.append("           ");
                out.append(lines[k]);
            }
        }
        out.push_back('\n');
    }
    if (!out.empty()) out.pop_back();
    return out;
}

namespace {

unsigned char csv_delim(const std::vector<std::pair<std::string, std::string>>& options) {
    for (const auto& [k, v] : options) {
        if (iequals_ascii(k, "delim")) {
            std::string_view t = trim_unicode_view(v);
            if (t == "tab") return (unsigned char)'\t';
            if (t == "space") return (unsigned char)' ';
            if (t.size() == 1) return (unsigned char)t[0];
            return (unsigned char)',';
        }
    }
    return (unsigned char)',';
}

std::string csv_field(std::string_view s, unsigned char delim) {
    std::string dchar = utf8_from_cp((char32_t)delim);
    bool needs = s.find(dchar) != std::string_view::npos || s.find('"') != std::string_view::npos ||
                 s.find('\n') != std::string_view::npos || trim(s) != s || s.empty();
    if (!needs) return std::string(s);
    std::string out;
    out.push_back('"');
    for (char ch : s) {
        if (ch == '"')
            out.append("\"\"");
        else
            out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

std::string csv_row(const std::vector<std::string>& row, unsigned char delim) {
    std::string dchar = utf8_from_cp((char32_t)delim);
    std::string out;
    for (size_t i = 0; i < row.size(); ++i) {
        if (i > 0) out.append(dchar);
        out.append(csv_field(row[i], delim));
    }
    return out;
}

}  // namespace

std::string render_csv_table(const std::vector<std::vector<std::string>>& rows, size_t header_rows,
                             const std::string& indent, const std::string& head,
                             const std::vector<std::pair<std::string, std::string>>& options) {
    unsigned char delim = csv_delim(options);
    size_t hr = std::min(header_rows, rows.size());
    std::string out = head + "\n";
    if (hr > 0) {
        std::vector<std::string> hlines;
        for (size_t r = 0; r < hr; ++r) hlines.push_back(csv_row(rows[r], delim));
        std::string text = join_strings(hlines, "\n");
        std::string cont = "\n" + indent + "           ";
        out.append(indent);
        out.append("   :header: ");
        out.append(replace_newlines(text, cont));
        out.push_back('\n');
    }
    for (const auto& [k, v] : options) {
        if (!iequals_ascii(k, "header") && !v.empty()) {
            out.append(indent);
            out.append("   :");
            out.append(k);
            out.append(": ");
            out.append(v);
            out.push_back('\n');
        }
    }
    out.push_back('\n');
    for (size_t r = hr; r < rows.size(); ++r) {
        out.append(indent);
        out.append("   ");
        std::string cont = "\n" + indent + "   ";
        out.append(replace_newlines(csv_row(rows[r], delim), cont));
        out.push_back('\n');
    }
    if (!out.empty()) out.pop_back();
    return out;
}

}  // namespace macabea::core::parse::rest
