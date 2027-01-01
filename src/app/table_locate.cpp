#include "app/table.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/model.h"
#include "core/parse.h"
#include "core/parse/scribble.h"
#include "core/textutil.h"

// The PSV table layout is shared with the AsciiDoc parser, where it lives in
// namespace tables (src/core/parse/asciidoc.cpp). It has external linkage but
// no public header declaration.
namespace macabea::core::parse::asciidoc::tables {
using ByteRange = std::pair<size_t, size_t>;
std::vector<std::vector<std::vector<ByteRange>>> layout(
    const std::vector<std::string_view>& lines, const std::vector<size_t>& starts,
    std::optional<size_t> cols);
}  // namespace macabea::core::parse::asciidoc::tables

namespace macabea::app {

namespace {

using BRange = std::pair<size_t, size_t>;
using CellRanges = std::vector<BRange>;
using RowCells = std::vector<CellRanges>;
using Cells = std::vector<RowCells>;

namespace scan = core::parse::scribble::scan;

// ---------------------------------------------------------------------------
// Small local helpers (only the pieces locate needs are reproduced).

bool is_unicode_ws(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

std::string_view trim_unicode_view(std::string_view s) {
    size_t a = 0;
    while (a < s.size()) {
        char32_t c = 0;
        size_t n = core::utf8_decode(s, a, c);
        if (n == 0 || !is_unicode_ws(c)) break;
        a += n;
    }
    size_t b = s.size();
    while (b > a) {
        size_t p = core::utf8_prev_boundary(s, b);
        char32_t c = 0;
        core::utf8_decode(s, p, c);
        if (!is_unicode_ws(c)) break;
        b = p;
    }
    return s.substr(a, b - a);
}

std::string_view ustrip_start(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t nb = core::utf8_decode(s, i, c);
        if (!is_unicode_ws(c)) break;
        i += nb;
    }
    return s.substr(i);
}

std::string_view ustrip_end(std::string_view s) {
    size_t b = s.size();
    while (b > 0) {
        size_t p = core::utf8_prev_boundary(s, b);
        char32_t c = 0;
        core::utf8_decode(s, p, c);
        if (!is_unicode_ws(c)) break;
        b = p;
    }
    return s.substr(0, b);
}

std::string_view utrim(std::string_view s) { return ustrip_end(ustrip_start(s)); }

bool is_sp_tab_cr(char c) { return c == ' ' || c == '\t' || c == '\r'; }

size_t trim_start_sp_len(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return i;
}

size_t trim_start_sp_cr_len(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && is_sp_tab_cr(s[i])) ++i;
    return i;
}

size_t trim_end_sp_cr_len(std::string_view s) {
    size_t b = s.size();
    while (b > 0 && is_sp_tab_cr(s[b - 1])) --b;
    return b;
}

size_t utf8_len(unsigned char b) {
    if (b <= 0x7f) return 1;
    if (b >= 0xc0 && b <= 0xdf) return 2;
    if (b >= 0xe0 && b <= 0xef) return 3;
    return 4;
}

size_t char_utf8_len(char32_t c) {
    if (c <= 0x7F) return 1;
    if (c <= 0x7FF) return 2;
    if (c <= 0xFFFF) return 3;
    return 4;
}

// ---------------------------------------------------------------------------
// rest::scan helpers (kept identical to the ones in parse/rest.cpp).

std::string_view rtrim(std::string_view l) { return l.substr(0, trim_end_sp_cr_len(l)); }

bool is_simple_border(std::string_view l) {
    std::string_view t = rtrim(l);
    if (t.empty() || t.front() != '=' || t.back() != '=') return false;
    for (char c : t) {
        if (!(c == '=' || c == ' ' || c == '\t')) return false;
    }
    return true;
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

std::optional<std::pair<std::string, std::string>> rest_option(std::string_view l) {
    if (core::indent_columns(l) == 0) return std::nullopt;
    std::string_view t = l.substr(trim_start_sp_len(l));
    if (t.empty() || t[0] != ':') return std::nullopt;
    size_t p = t.substr(1).find(':');
    if (p == std::string_view::npos) return std::nullopt;
    std::string_view name = t.substr(1, p);
    if (!is_option_name(name)) return std::nullopt;
    std::string_view after = t.substr(p + 2);
    if (after.empty()) return std::make_pair(std::string(name), std::string());
    if (!(after[0] == ' ' || after[0] == '\t')) return std::nullopt;
    return std::make_pair(std::string(name), std::string(core::trim(after)));
}

unsigned char csv_delim(const std::vector<std::pair<std::string, std::string>>& options) {
    for (const auto& kv : options) {
        if (core::iequals_ascii(kv.first, "delim")) {
            std::string_view t = trim_unicode_view(kv.second);
            if (t == "tab") return (unsigned char)'\t';
            if (t == "space") return (unsigned char)' ';
            if (t.size() == 1) return (unsigned char)t[0];
            return (unsigned char)',';
        }
    }
    return (unsigned char)',';
}

// ---------------------------------------------------------------------------
// asciidoc::scan helpers (for PSV tables; the parser's own copies are in an
// anonymous namespace in parse/asciidoc.cpp).

std::optional<unsigned char> table_border_char(std::string_view line) {
    std::string_view t = core::trim(line);
    if (t.empty()) return std::nullopt;
    unsigned char first = (unsigned char)t[0];
    if (first != '|' && first != ',' && first != ':') return std::nullopt;
    std::string_view rest = t.substr(1);
    if (rest.size() < 3) return std::nullopt;
    for (char c : rest) {
        if (c != '=') return std::nullopt;
    }
    return first;
}

struct Attr {
    std::vector<std::string> positional;
    std::vector<std::pair<std::string, std::string>> named;
    std::optional<std::string> anchor;

    const std::string* get(std::string_view name) const {
        for (const auto& kv : named) {
            if (core::iequals_ascii(kv.first, name)) return &kv.second;
        }
        return nullptr;
    }
    void extend(Attr other) {
        positional.insert(positional.end(), other.positional.begin(), other.positional.end());
        named.insert(named.end(), other.named.begin(), other.named.end());
        if (other.anchor) anchor = std::move(other.anchor);
    }
};

std::string_view trim_quotes(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == '"' || s[a] == '\'')) ++a;
    while (b > a && (s[b - 1] == '"' || s[b - 1] == '\'')) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> split_attr_items(std::string_view text) {
    std::vector<std::string> out;
    size_t depth = 0;
    std::optional<char32_t> quote;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        char32_t c = 0;
        size_t nb = core::utf8_decode(text, i, c);
        if (quote) {
            if (c == *quote) quote.reset();
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '[' || c == '{' || c == '(') {
            depth += 1;
        } else if (c == ']' || c == '}' || c == ')') {
            depth = depth > 0 ? depth - 1 : 0;
        } else if (c == ',' && depth == 0) {
            out.emplace_back(core::trim(text.substr(start, i - start)));
            start = i + 1;
        }
        i += nb;
    }
    out.emplace_back(core::trim(text.substr(start)));
    return out;
}

std::optional<Attr> attribute_line(std::string_view line) {
    std::string_view t = core::trim(line);
    if (t.size() < 2 || t.front() != '[' || t.back() != ']') return std::nullopt;
    std::string_view inner = t.substr(1, t.size() - 2);
    if (inner.empty()) return std::nullopt;
    Attr attr;
    if (t.size() >= 2 && t.substr(0, 2) == "[[" && t.substr(t.size() - 2) == "]]") {
        std::string_view body = inner.size() >= 2 ? inner.substr(1, inner.size() - 2) : std::string_view();
        attr.anchor = std::string(utrim(body));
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
        size_t nb = core::utf8_decode(inner, pos, c);
        if (c == '[') depth += 1;
        else if (c == ']') depth -= 1;
        if (depth < 0) return std::nullopt;
        pos += nb;
    }
    if (depth != 0) return std::nullopt;
    for (std::string_view item : split_attr_items(inner)) {
        if (item.empty()) continue;
        size_t eq = item.find('=');
        if (eq != std::string_view::npos) {
            std::string_view name = item.substr(0, eq);
            std::string_view value = item.substr(eq + 1);
            bool name_ok = !name.empty();
            if (name_ok) {
                size_t p = 0;
                while (p < name.size()) {
                    char32_t c = 0;
                    size_t nb = core::utf8_decode(name, p, c);
                    if (!(core::is_alphanumeric(c) || c == '_' || c == '-' || c == '.')) {
                        name_ok = false;
                        break;
                    }
                    p += nb;
                }
            }
            if (name_ok) {
                attr.named.emplace_back(core::to_ascii_lower(name), std::string(trim_quotes(value)));
                continue;
            }
        }
        attr.positional.emplace_back(trim_quotes(item));
    }
    return attr;
}

bool parse_size_dec(std::string_view s, size_t& out) {
    if (s.empty()) return false;
    size_t i = 0;
    if (s[0] == '+') i = 1;
    if (i >= s.size()) return false;
    unsigned long long v = 0;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c < '0' || c > '9') return false;
        unsigned long long d = (unsigned long long)(c - '0');
        if (v > (0xFFFFFFFFFFFFFFFFull - d) / 10) return false;
        v = v * 10 + d;
    }
    out = (size_t)v;
    return true;
}

std::optional<size_t> attr_columns(const Attr& attr) {
    const std::string* spec_ptr = attr.get("cols");
    if (!spec_ptr) return std::nullopt;
    std::string_view spec = utrim(*spec_ptr);
    size_t n = 0;
    if (parse_size_dec(spec, n)) return n;
    size_t count = 1;
    for (char ch : spec) {
        if (ch == ',') ++count;
    }
    return count;
}

// ---------------------------------------------------------------------------
// decode

void push_decoded(std::string& out, std::vector<size_t>& raw, char32_t c, size_t at) {
    std::string bytes = core::utf8_from_cp(c);
    for (size_t k = 0; k < bytes.size(); ++k) raw.push_back(at);
    out.append(bytes);
}

Decoded decoded_identity(std::string_view text) {
    Decoded d;
    d.text.assign(text);
    d.raw.assign(text.size() + 1, 0);
    size_t i = 0;
    while (i < text.size()) {
        char32_t c = 0;
        size_t n = core::utf8_decode(text, i, c);
        if (n == 0) n = 1;
        for (size_t k = 0; k < n && i + k < text.size(); ++k) d.raw[i + k] = i;
        i += n;
    }
    d.raw[text.size()] = text.size();
    return d;
}

template <typename F>
Decoded unescaped(std::string_view text, F of) {
    Decoded d;
    d.text.reserve(text.size());
    d.raw.reserve(text.size() + 1);
    size_t i = 0;
    while (i < text.size()) {
        char32_t c = 0;
        size_t n = core::utf8_decode(text, i, c);
        if (n == 0) n = 1;
        if (c == '\\' && i + n < text.size()) {
            char32_t next = 0;
            size_t nn = core::utf8_decode(text, i + n, next);
            if (std::optional<char32_t> rep = of(next)) {
                push_decoded(d.text, d.raw, *rep, i);
                i += n + nn;
                continue;
            }
        }
        push_decoded(d.text, d.raw, c, i);
        i += n;
    }
    d.raw.push_back(text.size());
    return d;
}

Decoded undoubled(std::string_view text, char32_t ch) {
    Decoded d;
    d.text.reserve(text.size());
    d.raw.reserve(text.size() + 1);
    size_t i = 0;
    while (i < text.size()) {
        char32_t c = 0;
        size_t n = core::utf8_decode(text, i, c);
        if (n == 0) n = 1;
        size_t next_i = i + n;
        if (c == ch && next_i < text.size()) {
            char32_t nx = 0;
            size_t nn = core::utf8_decode(text, next_i, nx);
            if (nx == ch) next_i += nn;
        }
        push_decoded(d.text, d.raw, c, i);
        i = next_i;
    }
    d.raw.push_back(text.size());
    return d;
}

Decoded shifted(Decoded inner, size_t by, size_t whole) {
    for (size_t& r : inner.raw) r += by;
    if (!inner.raw.empty()) inner.raw.back() = whole;
    return inner;
}

char joiner_char(Joiner j) { return j == Joiner::Newline ? '\n' : ' '; }

// ---------------------------------------------------------------------------
// Cells of the individual syntaxes

RowCells lift(const std::vector<BRange>& ranges, size_t base) {
    RowCells out;
    out.reserve(ranges.size());
    for (const auto& r : ranges) out.push_back(CellRanges{BRange{r.first + base, r.second + base}});
    return out;
}

std::optional<Located> pipe(const core::TableEl& table, const std::vector<std::string_view>& lines,
                            const std::vector<size_t>& starts) {
    // The header, the delimiter row, then the body.
    if (lines.size() != table.rows.size() + 1) return std::nullopt;
    Cells cells;
    cells.reserve(lines.size());
    for (size_t r = 0; r < lines.size(); ++r) {
        if (r == 1) continue;
        cells.push_back(lift(pipe_cells(lines[r]), starts[r]));
    }
    Located loc;
    loc.cells = std::move(cells);
    return loc;
}

Located grid(const std::vector<std::string_view>& lines, const std::vector<size_t>& starts) {
    Cells rows;
    RowCells current;
    bool open = false;
    size_t n = std::min(lines.size(), starts.size());
    for (size_t li = 0; li < n; ++li) {
        std::string_view line = lines[li];
        size_t base = starts[li];
        std::string_view t = line.substr(0, trim_end_sp_cr_len(line));
        if (!t.empty() && t.front() == '+') {
            if (open) {
                rows.push_back(std::move(current));
                current.clear();
                open = false;
            }
        } else if (!t.empty() && t.front() == '|') {
            std::string_view rest = t.substr(1);
            std::vector<std::string_view> parts;
            size_t p = 0;
            while (true) {
                size_t bar = rest.find('|', p);
                if (bar == std::string_view::npos) {
                    parts.push_back(rest.substr(p));
                    break;
                }
                parts.push_back(rest.substr(p, bar - p));
                p = bar + 1;
            }
            if (!parts.empty() && parts.back().empty()) parts.pop_back();
            size_t at = 1;
            std::vector<BRange> segments;
            segments.reserve(parts.size());
            for (std::string_view part : parts) {
                segments.push_back(trimmed(line, BRange{at, at + part.size()}));
                at += part.size() + 1;
            }
            if (!open) {
                current.clear();
                current.reserve(segments.size());
                for (const auto& s : segments) current.push_back(CellRanges{BRange{s.first + base, s.second + base}});
                open = true;
            } else {
                // A continuation line of a multi-line cell.
                for (size_t k = 0; k < segments.size() && k < current.size(); ++k) {
                    const BRange& s = segments[k];
                    if (s.first < s.second) current[k].push_back(BRange{s.first + base, s.second + base});
                }
            }
        }
    }
    if (open) rows.push_back(std::move(current));
    Located loc;
    loc.cells = std::move(rows);
    return loc;
}

Located simple(const std::vector<std::string_view>& lines, const std::vector<size_t>& starts) {
    std::vector<size_t> cols = core::ruler_columns(lines.empty() ? std::string_view() : lines[0]);
    if (cols.empty()) return Located{};
    size_t first_end = cols.size() >= 2 ? cols[1] : SIZE_MAX;
    Cells rows;
    size_t n = std::min(lines.size(), starts.size());
    for (size_t li = 1; li < n; ++li) {
        std::string_view line = lines[li];
        size_t base = starts[li];
        if (is_simple_border(line)) continue;
        std::vector<core::ColumnPos> positions = core::column_positions(line);
        // A blank first column continues the previous row.
        bool continues = !rows.empty();
        if (continues) {
            for (const auto& p : positions) {
                if (p.col < first_end && !is_unicode_ws(p.ch)) {
                    continues = false;
                    break;
                }
            }
        }
        if (!continues) rows.push_back(RowCells(cols.size()));
        for (size_t k = 0; k < cols.size(); ++k) {
            size_t from = cols[k];
            size_t to = k + 1 < cols.size() ? cols[k + 1] : SIZE_MAX;
            std::vector<core::ColumnPos> inside;
            for (const auto& p : positions) {
                if (p.col >= from && p.col < to) inside.push_back(p);
            }
            // Where the column starts in the line (its end when the line is shorter).
            size_t at = inside.empty() ? line.size() : inside.front().byte;
            std::vector<core::ColumnPos> text;
            for (const auto& p : inside) {
                if (!is_unicode_ws(p.ch)) text.push_back(p);
            }
            if (text.empty()) {
                if (!continues) rows.back()[k] = CellRanges{BRange{at + base, at + base}};
                continue;
            }
            const core::ColumnPos& first = text.front();
            const core::ColumnPos& last = text.back();
            size_t seg_start = first.byte;
            size_t seg_end = last.byte + char_utf8_len(last.ch);
            if (!rows.empty() && k < rows.back().size()) {
                rows.back()[k].push_back(BRange{seg_start + base, seg_end + base});
            }
        }
    }
    Located loc;
    loc.cells = std::move(rows);
    return loc;
}

// Start of the text after a list marker, within the line the marker ends.
size_t after_marker(std::string_view line, std::string_view marker) {
    std::string_view tail = marker.substr(1);
    size_t lead = trim_start_sp_len(tail);
    return line.size() - (tail.size() - lead);
}

Located list_table(const std::vector<std::string_view>& lines, const std::vector<size_t>& starts) {
    size_t i = 1;
    while (i < lines.size() && rest_option(lines[i]).has_value()) ++i;
    while (i < lines.size() && core::is_blank(lines[i])) ++i;
    size_t ind = SIZE_MAX;
    for (size_t k = i; k < lines.size(); ++k) {
        if (!core::is_blank(lines[k])) ind = std::min(ind, core::indent_columns(lines[k]));
    }
    size_t ind_cols = ind == SIZE_MAX ? 0 : ind;
    Cells rows;
    size_t n = std::min(lines.size(), starts.size());
    for (size_t li = i; li < n; ++li) {
        std::string_view line = lines[li];
        size_t base = starts[li];
        if (core::is_blank(line)) continue;
        size_t skip = std::min(core::skip_spaces(line, ind_cols), line.size());
        std::string_view rest0 = line.substr(skip);
        std::string_view t = rest0.substr(trim_start_sp_len(rest0));
        size_t end = base + line.size();
        if (t.starts_with("* ") || t == "*") {
            rows.push_back(RowCells{});
            std::string_view rest = t.substr(1);
            rest = rest.substr(trim_start_sp_len(rest));
            if (rest.starts_with("- ") || rest == "-") {
                rows.back().push_back(CellRanges{BRange{base + after_marker(line, rest), end}});
            }
        } else if (t.starts_with("- ") || t == "-") {
            if (rows.empty()) rows.push_back(RowCells{});
            rows.back().push_back(CellRanges{BRange{base + after_marker(line, t), end}});
        } else if (!rows.empty() && !rows.back().empty()) {
            // Continuation of the last cell.
            rows.back().back().push_back(BRange{base + (line.size() - t.size()), end});
        }
    }
    Located loc;
    loc.cells = std::move(rows);
    return loc;
}

// The fields of one CSV line (byte ranges), as parse_csv reads them.
// None for a quoted field that does not close on the line.
std::optional<std::vector<BRange>> csv_fields(std::string_view line, unsigned char delim) {
    const unsigned char* b = (const unsigned char*)line.data();
    size_t len = line.size();
    std::vector<BRange> fields;
    size_t i = 0;
    while (true) {
        if (i < len && b[i] == '"') {
            size_t start = i;
            i += 1;
            while (true) {
                if (i >= len) return std::nullopt;
                if (b[i] == '"') {
                    if (i + 1 < len && b[i + 1] == '"') {
                        i += 2;
                        continue;
                    }
                    i += 1;
                    break;
                }
                i += utf8_len(b[i]);
            }
            fields.push_back(BRange{start, i});
            // Only blanks may follow the closing quote before a delimiter.
            while (i < len && b[i] != delim) {
                if (b[i] == '\r' || b[i] == ' ' || b[i] == '\t') {
                    i += 1;
                } else {
                    return std::nullopt;
                }
            }
        } else {
            size_t start = i;
            while (i < len && b[i] != delim) i += utf8_len(b[i]);
            fields.push_back(trimmed(line, BRange{start, i}));
        }
        if (i >= len) break;
        i += 1;
    }
    return fields;
}

std::optional<Located> csv_table(const core::TableEl& table, const std::vector<std::string_view>& lines,
                                 const std::vector<size_t>& starts) {
    unsigned char delim = csv_delim(table.options);
    Cells rows;
    size_t i = 1;
    while (i < lines.size()) {
        auto opt = rest_option(lines[i]);
        if (!opt) break;
        if (core::iequals_ascii(opt->first, "header")) {
            std::string_view line = lines[i];
            std::string_view t = line.substr(trim_start_sp_len(line));
            if (t.size() < 2) return std::nullopt;
            size_t colon = t.substr(1).find(':');
            if (colon == std::string_view::npos) return std::nullopt;
            size_t end = colon + 1;  // index of the closing colon in t
            if (end + 1 > t.size()) return std::nullopt;
            std::string_view value = t.substr(end + 1);
            value = value.substr(trim_start_sp_len(value));
            size_t at = line.size() - value.size();
            value = value.substr(0, trim_end_sp_cr_len(value));
            auto fields = csv_fields(value, delim);
            if (!fields) return std::nullopt;
            rows.push_back(lift(*fields, starts[i] + at));
        }
        ++i;
    }
    while (i < lines.size() && core::is_blank(lines[i])) ++i;
    size_t n = std::min(lines.size(), starts.size());
    for (size_t li = i; li < n; ++li) {
        std::string_view line = lines[li];
        size_t base = starts[li];
        if (line.empty()) continue;
        size_t skip = std::min(core::skip_spaces(line, core::indent_columns(line)), line.size());
        std::string_view t = line.substr(skip);
        size_t at = line.size() - t.size();
        auto fields = csv_fields(t, delim);
        if (!fields) return std::nullopt;
        rows.push_back(lift(*fields, base + at));
    }
    Located loc;
    loc.cells = std::move(rows);
    return loc;
}

// Contents of the bracket groups at the top level of toks[rstart..rend), in order.
std::vector<BRange> groups(const std::vector<scan::Tok>& toks, size_t rstart, size_t rend) {
    std::vector<BRange> out;
    size_t depth = 0;
    size_t start = 0;
    for (size_t i = rstart; i < rend && i < toks.size(); ++i) {
        if (toks[i].kind == scan::TokKind::Open) {
            if (depth == 0) start = i + 1;
            depth += 1;
        } else if (toks[i].kind == scan::TokKind::Close) {
            depth = depth > 0 ? depth - 1 : 0;
            if (depth == 0) out.push_back(BRange{start, i});
        }
    }
    return out;
}

bool is_list_tok(const scan::Tok& t) {
    return t.kind == scan::TokKind::Atom && (t.text == "list" || t.text == "'list");
}

// The (list (list …) …) form among toks[rstart..rend) (at any depth): its rows
// as lists of token indices.
std::optional<std::vector<std::vector<size_t>>> find_list(const std::vector<scan::Tok>& toks, size_t rstart,
                                                          size_t rend) {
    if (rend > toks.size()) rend = toks.size();
    size_t rlen = rend > rstart ? rend - rstart : 0;
    if (rlen >= 2 && is_list_tok(toks[rstart])) {
        std::vector<BRange> inner = groups(toks, rstart + 1, rend);
        bool tight = !inner.empty() && inner[0].first == rstart + 2 && inner.back().second + 1 == rend;
        for (size_t k = 0; tight && k + 1 < inner.size(); ++k) {
            if (inner[k].second + 2 != inner[k + 1].first) tight = false;
        }
        if (tight) {
            std::vector<std::vector<size_t>> rows;
            for (const auto& g : inner) {
                std::vector<size_t> row;
                for (size_t i = g.first; i < g.second && i < toks.size(); ++i) {
                    if (is_list_tok(toks[i])) continue;
                    if (toks[i].kind == scan::TokKind::Open || toks[i].kind == scan::TokKind::Close) {
                        return std::nullopt;
                    }
                    row.push_back(i);
                }
                rows.push_back(std::move(row));
            }
            return rows;
        }
    }
    for (const auto& g : groups(toks, rstart, rend)) {
        auto found = find_list(toks, g.first, g.second);
        if (found) return found;
    }
    return std::nullopt;
}

std::optional<Located> scribble(const core::TableEl& table, std::string_view source) {
    size_t at_pos = source.find('@');
    if (at_pos == std::string_view::npos) return std::nullopt;
    auto tabular = scan::command_at(source, at_pos, 0);
    if (!tabular) return std::nullopt;
    if (tabular->name(source) != "tabular") return std::nullopt;
    Cells rows;
    if (table.syntax == core::TableSyntax::ScribbleRow) {
        std::vector<scan::Cmd> row_cmds;
        if (tabular->opts) {
            std::vector<scan::Tok> toks = scan::racket_tokens(source, *tabular->opts);
            for (const scan::Cmd* c : scan::commands(toks)) {
                if (c->name(source) == "row") row_cmds.push_back(*c);
            }
        }
        // Top-level @ forms of the body.
        if (tabular->body) {
            scan::Range body = *tabular->body;
            size_t i = body.start;
            while (i < body.end) {
                if (i < source.size() && source[i] == '@') {
                    auto cmd = scan::command_at(source, i, 0);
                    if (!cmd) {
                        i += 1;
                        continue;
                    }
                    size_t end = cmd->end;
                    if (cmd->name(source) == "row") row_cmds.push_back(*cmd);
                    i = end;
                } else {
                    if (i >= source.size()) break;
                    i += utf8_len((unsigned char)source[i]);
                }
            }
        }
        for (const scan::Cmd& row : row_cmds) {
            RowCells cells;
            for (const std::optional<scan::Range>* rp : {&row.opts, &row.body}) {
                if (!rp->has_value()) continue;
                std::vector<scan::Tok> toks = scan::racket_tokens(source, **rp);
                for (const scan::Cmd* c : scan::commands(toks)) {
                    if (c->name(source) == "cell") {
                        if (!c->body) return std::nullopt;
                        cells.push_back(CellRanges{trimmed(source, BRange{c->body->start, c->body->end})});
                    }
                }
            }
            if (cells.empty()) return std::nullopt;
            rows.push_back(std::move(cells));
        }
        Located loc;
        loc.cells = std::move(rows);
        return loc;
    }
    // The (list (list …) …) form among the options.
    if (!tabular->opts) return std::nullopt;
    std::vector<scan::Tok> toks = scan::racket_tokens(source, *tabular->opts);
    auto rows_tokens = find_list(toks, 0, toks.size());
    if (!rows_tokens) return std::nullopt;
    for (const auto& row : *rows_tokens) {
        RowCells cells;
        for (size_t ti : row) {
            if (ti >= toks.size()) return std::nullopt;
            const scan::Tok& tok = toks[ti];
            if (tok.kind == scan::TokKind::Str) {
                cells.push_back(CellRanges{BRange{tok.range.start, tok.range.end}});
            } else if (tok.kind == scan::TokKind::Atom) {
                if (tok.text == "cont") return std::nullopt;
                size_t quotes = 0;
                while (quotes < tok.text.size() && tok.text[quotes] == '\'') ++quotes;
                size_t start = tok.range.start + (tok.text.size() - quotes);
                cells.push_back(CellRanges{BRange{start, tok.range.end}});
            } else if (tok.kind == scan::TokKind::Cmd) {
                cells.push_back(CellRanges{BRange{tok.cmd.start, tok.cmd.end}});
            } else {
                return std::nullopt;
            }
        }
        rows.push_back(std::move(cells));
    }
    Located loc;
    loc.cells = std::move(rows);
    return loc;
}

// The cells of an AsciiDoc table: the lines between its |=== borders, read
// with the parser's own layout (the attributes above the table say how many
// columns there are).
std::optional<Located> psv(const std::vector<std::string_view>& lines, const std::vector<size_t>& starts) {
    auto border = [](std::string_view l) {
        auto b = table_border_char(l);
        return b && *b == (unsigned char)'|';
    };
    std::optional<size_t> open;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (border(lines[i])) {
            open = i;
            break;
        }
    }
    if (!open) return std::nullopt;
    std::optional<size_t> close;
    for (size_t i = lines.size(); i > *open + 1;) {
        --i;
        if (border(lines[i])) {
            close = i;
            break;
        }
    }
    if (!close) return std::nullopt;
    Attr attr;
    for (size_t i = 0; i < *open; ++i) {
        if (auto a = attribute_line(lines[i])) attr.extend(std::move(*a));
    }
    std::optional<size_t> cols = attr_columns(attr);
    std::vector<std::string_view> body_lines;
    std::vector<size_t> body_starts;
    for (size_t i = *open + 1; i < *close; ++i) {
        body_lines.push_back(lines[i]);
        body_starts.push_back(i < starts.size() ? starts[i] : 0);
    }
    Located loc;
    loc.cells = core::parse::asciidoc::tables::layout(body_lines, body_starts, cols);
    return loc;
}

std::vector<Decoded> located_parts(const Located& loc, size_t row, size_t col, core::TableSyntax syntax,
                                   std::string_view source) {
    std::vector<Decoded> out;
    const auto& ranges = loc.cell(row, col);
    out.reserve(ranges.size());
    for (const auto& r : ranges) {
        size_t a = std::min(r.first, source.size());
        size_t b = std::min(r.second, source.size());
        if (b < a) b = a;
        out.push_back(decode(syntax, source.substr(a, b - a)));
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Joiner / Decoded

Joiner joiner(core::TableSyntax syntax) {
    using TS = core::TableSyntax;
    switch (syntax) {
        case TS::Grid:
        case TS::Pipe:
        case TS::Psv:
        case TS::CsvTable:
        case TS::ScribbleList:
        case TS::ScribbleRow:
            return Joiner::Newline;
        case TS::Simple:
        case TS::ListTable:
            return Joiner::Space;
    }
    return Joiner::Newline;
}

size_t Decoded::to_raw(size_t d) const {
    if (d < raw.size()) return raw[d];
    if (!raw.empty()) return raw.back();
    return 0;
}

size_t Decoded::to_text(size_t at) const {
    size_t idx = size_t(std::lower_bound(raw.begin(), raw.end(), at) - raw.begin());
    return std::min(idx, text.size());
}

Decoded decode(core::TableSyntax syntax, std::string_view raw) {
    using TS = core::TableSyntax;
    bool quoted = raw.size() >= 2 && raw.front() == '"' && raw.back() == '"';
    switch (syntax) {
        case TS::Pipe:
        case TS::Psv:
            return unescaped(raw, [](char32_t c) -> std::optional<char32_t> {
                if (c == '|') return c;
                return std::nullopt;
            });
        case TS::CsvTable:
            if (quoted) {
                std::string_view inner = raw.substr(1, raw.size() - 2);
                return shifted(undoubled(inner, '"'), 1, raw.size());
            }
            break;
        case TS::ScribbleList:
        case TS::ScribbleRow:
            if (quoted) {
                std::string_view inner = raw.substr(1, raw.size() - 2);
                return shifted(unescaped(inner,
                                         [](char32_t c) -> std::optional<char32_t> {
                                             switch (c) {
                                                 case 'n': return (char32_t)'\n';
                                                 case 't': return (char32_t)'\t';
                                                 case 'r': return (char32_t)'\r';
                                                 default: return c;
                                             }
                                         }),
                               1, raw.size());
            }
            break;
        default:
            break;
    }
    return decoded_identity(raw);
}

// ---------------------------------------------------------------------------
// Located

std::pair<size_t, size_t> Located::dims() const {
    size_t cols = 0;
    for (const auto& row : cells) cols = std::max(cols, row.size());
    return {cells.size(), cols};
}

const std::vector<std::pair<size_t, size_t>>& Located::cell(size_t row, size_t col) const {
    static const std::vector<std::pair<size_t, size_t>> kEmpty;
    if (row >= cells.size()) return kEmpty;
    const auto& r = cells[row];
    if (col >= r.size()) return kEmpty;
    return r[col];
}

std::string Located::cell_text(size_t row, size_t col, core::TableSyntax syntax, std::string_view source) const {
    char j = joiner_char(joiner(syntax));
    std::vector<Decoded> parts = located_parts(*this, row, col, syntax, source);
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back(j);
        out += parts[i].text;
    }
    return out;
}

std::optional<std::pair<size_t, size_t>> Located::cell_at(size_t at) const {
    std::optional<std::tuple<size_t, size_t, bool>> last;
    std::optional<std::pair<size_t, size_t>> next;
    for (size_t r = 0; r < cells.size(); ++r) {
        const auto& row = cells[r];
        for (size_t c = 0; c < row.size(); ++c) {
            const auto& cell_ranges = row[c];
            if (cell_ranges.empty()) continue;
            const BRange& first = cell_ranges.front();
            bool inside = false;
            for (const auto& range : cell_ranges) {
                if (range.first <= at && at <= range.second) {
                    inside = true;
                    break;
                }
            }
            if (inside) return std::make_pair(r, c);
            if (first.first <= at) {
                last = std::make_tuple(r, c, first.first == first.second);
            } else if (!next) {
                next = std::make_pair(r, c);
            }
        }
    }
    if (last && std::get<2>(*last)) return std::make_pair(std::get<0>(*last), std::get<1>(*last));
    return next;
}

std::optional<size_t> Located::anchor(size_t row, size_t col, core::TableSyntax syntax, std::string_view source,
                                      bool last) const {
    if (cell(row, col).empty()) return std::nullopt;
    size_t offset = last ? cell_text(row, col, syntax, source).size() : 0;
    return source_offset(row, col, syntax, source, offset);
}

std::optional<std::pair<size_t, size_t>> Located::cell_span(size_t row, size_t col) const {
    const auto& c = cell(row, col);
    if (c.empty()) return std::nullopt;
    return std::make_pair(c.front().first, c.back().second);
}

size_t Located::cell_offset(size_t row, size_t col, core::TableSyntax syntax, std::string_view source,
                            size_t at) const {
    size_t base = 0;
    constexpr size_t kJoinerLen = 1;  // '\n' and ' ' are one byte
    std::vector<Decoded> parts = located_parts(*this, row, col, syntax, source);
    const auto& ranges = cell(row, col);
    for (size_t i = 0; i < parts.size() && i < ranges.size(); ++i) {
        const Decoded& decoded = parts[i];
        const BRange& range = ranges[i];
        if (at < range.second || i + 1 == ranges.size()) {
            size_t inside = at > range.first ? at - range.first : 0;
            size_t range_len = range.second > range.first ? range.second - range.first : 0;
            if (inside > range_len) inside = range_len;
            return base + decoded.to_text(inside);
        }
        base += decoded.len() + kJoinerLen;
    }
    return base;
}

size_t Located::source_offset(size_t row, size_t col, core::TableSyntax syntax, std::string_view source,
                              size_t offset) const {
    size_t left = offset;
    constexpr size_t kJoinerLen = 1;
    std::vector<Decoded> parts = located_parts(*this, row, col, syntax, source);
    const auto& ranges = cell(row, col);
    for (size_t i = 0; i < parts.size() && i < ranges.size(); ++i) {
        const Decoded& decoded = parts[i];
        const BRange& range = ranges[i];
        if (left < decoded.len() || i + 1 == ranges.size()) {
            size_t d = left < decoded.len() ? left : decoded.len();
            return range.first + decoded.to_raw(d);
        }
        left -= decoded.len() + kJoinerLen;
    }
    // A cell without text: where the cell after it starts, or the table ends.
    std::optional<size_t> after;
    if (row < cells.size()) {
        const auto& r = cells[row];
        for (size_t c = col + 1; c < r.size(); ++c) {
            if (!r[c].empty()) {
                after = r[c].front().first;
                break;
            }
        }
    }
    if (!after) {
        for (size_t rr = row + 1; rr < cells.size(); ++rr) {
            for (const auto& c : cells[rr]) {
                if (!c.empty()) {
                    after = c.front().first;
                    break;
                }
            }
            if (after) break;
        }
    }
    return after ? *after : source.size();
}

// ---------------------------------------------------------------------------
// Locate / helpers

std::optional<Located> locate(const core::TableEl& table, std::string_view source) {
    std::vector<std::string_view> lines;
    std::vector<size_t> starts;
    {
        size_t at = 0;
        size_t p = 0;
        while (true) {
            size_t nl = source.find('\n', p);
            if (nl == std::string_view::npos) {
                starts.push_back(at);
                lines.push_back(source.substr(p));
                break;
            }
            starts.push_back(at);
            lines.push_back(source.substr(p, nl - p));
            at += (nl - p) + 1;
            p = nl + 1;
        }
    }
    using TS = core::TableSyntax;
    std::optional<Located> located;
    switch (table.syntax) {
        case TS::Pipe: located = pipe(table, lines, starts); break;
        case TS::Grid: located = grid(lines, starts); break;
        case TS::Simple: located = simple(lines, starts); break;
        case TS::ListTable: located = list_table(lines, starts); break;
        case TS::CsvTable: located = csv_table(table, lines, starts); break;
        case TS::ScribbleList:
        case TS::ScribbleRow: located = scribble(table, source); break;
        case TS::Psv: located = psv(lines, starts); break;
    }
    if (!located) return std::nullopt;
    if (located->cells.size() != table.rows.size()) return std::nullopt;
    for (size_t r = 0; r < located->cells.size(); ++r) {
        RowCells& row = located->cells[r];
        const std::vector<std::string>& model = table.rows[r];
        if (row.size() > model.size()) return std::nullopt;
        while (row.size() < model.size()) row.push_back(CellRanges{});
    }
    return located;
}

std::pair<size_t, size_t> trimmed(std::string_view text, std::pair<size_t, size_t> range) {
    size_t a = std::min(range.first, text.size());
    size_t b = std::min(range.second, text.size());
    if (b < a) b = a;
    std::string_view piece = text.substr(a, b - a);
    size_t lead = trim_start_sp_cr_len(piece);
    std::string_view t = core::trim(piece);
    size_t len = t.size();
    if (len == 0) return std::make_pair(range.first, range.first);
    size_t start = range.first + lead;
    return std::make_pair(start, start + len);
}

std::vector<std::pair<size_t, size_t>> pipe_cells(std::string_view line) {
    std::string_view t = core::trim(line);
    size_t lead = trim_start_sp_cr_len(line);
    size_t end = lead + t.size();
    const unsigned char* bytes = (const unsigned char*)line.data();
    std::vector<BRange> cells;
    size_t start = lead + (!t.empty() && t.front() == '|' ? 1 : 0);
    size_t i = start;
    while (i < end) {
        if (bytes[i] == '\\' && i + 1 < end && bytes[i + 1] == '|') {
            i += 2;
        } else if (bytes[i] == '|') {
            cells.push_back(trimmed(line, BRange{start, i}));
            start = i + 1;
            i += 1;
        } else {
            i += utf8_len(bytes[i]);
        }
    }
    // A trailing pipe closes the last cell; anything after it is one more.
    if (start < end || !t.ends_with('|') || t.ends_with("\\|")) {
        cells.push_back(trimmed(line, BRange{start, end}));
    }
    return cells;
}

}  // namespace macabea::app
