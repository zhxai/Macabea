#include "core/parse.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/textutil.h"

namespace macabea::core::parse::asciidoc {
namespace {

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

int byte_at(std::string_view s, size_t k) {
    return k < s.size() ? (int)(unsigned char)s[k] : -1;
}

bool parse_u32_dec(std::string_view s, uint32_t& out) {
    if (s.empty()) return false;
    size_t i = 0;
    if (s[0] == '+') i = 1;
    if (i >= s.size()) return false;
    unsigned long long v = 0;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c < '0' || c > '9') return false;
        unsigned long long d = (unsigned long long)(c - '0');
        if (v > (0xFFFFFFFFull - d) / 10) return false;
        v = v * 10 + d;
    }
    out = (uint32_t)v;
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

// ---- Emphasis -------------------------------------------------------------

struct Emph {
    size_t end = 0;
    size_t cs = 0;
    size_t ce = 0;
    InlineKind kind;
};

bool boundary(std::optional<char32_t> c) {
    return !c.has_value() || is_whitespace_cp(*c) || is_punctuation(*c);
}

std::optional<Emph> emphasis(std::string_view text, size_t i) {
    size_t n = text.size();
    unsigned char ch = (unsigned char)text[i];
    size_t run = 0;
    while (i + run < n && (unsigned char)text[i + run] == ch) ++run;
    size_t len = 0;
    InlineKind kind;
    bool constrained = false;
    if (ch == '*' && run == 1) {
        len = 1; kind = ik_simple(InlineTag::Bold); constrained = true;
    } else if (ch == '*' && run == 2) {
        len = 2; kind = ik_simple(InlineTag::Bold); constrained = false;
    } else if (ch == '_' && run == 1) {
        len = 1; kind = ik_simple(InlineTag::Italic); constrained = true;
    } else if (ch == '_' && run == 2) {
        len = 2; kind = ik_simple(InlineTag::Italic); constrained = false;
    } else if (ch == '`' && run == 1) {
        len = 1; kind = ik_simple(InlineTag::Code); constrained = true;
    } else if (ch == '+' && run == 1) {
        len = 1; kind = ik_simple(InlineTag::Code); constrained = true;
    } else if (ch == '+' && run == 2) {
        len = 2; kind = ik_simple(InlineTag::Code); constrained = false;
    } else if (ch == '^' && run == 1) {
        len = 1; kind = ik_simple(InlineTag::Superscript); constrained = false;
    } else if (ch == '~' && run == 1) {
        len = 1; kind = ik_simple(InlineTag::Subscript); constrained = false;
    } else if (ch == '\'' && run == 1) {
        len = 1; kind = ik_simple(InlineTag::Italic); constrained = true;
    } else {
        return std::nullopt;
    }

    auto before = char_before_boundary(text, i);
    auto inside = char_at_boundary(text, i + len);
    if (!inside || is_whitespace_cp(*inside)) return std::nullopt;
    if (constrained && !boundary(before)) return std::nullopt;

    size_t j = i + len;
    while (j < n) {
        unsigned char bj = (unsigned char)text[j];
        if (bj == '\\') {
            j += 2;
            continue;
        }
        if (bj == '+' && byte_at(text, j + 1) == '+' && byte_at(text, j + 2) == '+') {
            size_t p3 = j + 3;
            size_t f = text.substr(p3).find("+++");
            if (f != std::string_view::npos) {
                j = p3 + f + 3;
                continue;
            }
        }
        if (bj == ch) {
            size_t nb = 0;
            while (j + nb < n && (unsigned char)text[j + nb] == ch) ++nb;
            if (nb == len) {
                auto last = char_before_boundary(text, j);
                auto after = char_at_boundary(text, j + len);
                bool last_ok = last.has_value() && !is_whitespace_cp(*last);
                bool after_ok = !constrained || boundary(after);
                if (last_ok && after_ok) {
                    Emph e;
                    e.end = j + len;
                    e.cs = i + len;
                    e.ce = j;
                    e.kind = kind;
                    return e;
                }
            }
            j += nb;
            continue;
        }
        j += 1;
        while (j < n && !utf8_is_boundary(text, j)) j += 1;
    }
    return std::nullopt;
}

// ---- Roles ----------------------------------------------------------------

bool has_role(std::string_view name, std::string_view want) {
    size_t i = 0;
    while (i < name.size()) {
        while (i < name.size()) {
            char32_t cp = 0;
            size_t nb = utf8_decode(name, i, cp);
            if (!is_whitespace_cp(cp)) break;
            i += nb;
        }
        if (i >= name.size()) break;
        size_t start = i;
        while (i < name.size()) {
            char32_t cp = 0;
            size_t nb = utf8_decode(name, i, cp);
            if (is_whitespace_cp(cp)) break;
            i += nb;
        }
        if (name.substr(start, i - start) == want) return true;
    }
    return false;
}

struct RoleHit {
    size_t end = 0;
    size_t cs = 0;
    size_t ce = 0;
    InlineKind kind;
};

std::optional<RoleHit> role(std::string_view text, size_t i) {
    size_t n = text.size();
    size_t rel = text.substr(i + 1).find(']');
    if (rel == std::string_view::npos) return std::nullopt;
    size_t close = i + rel + 1;
    std::string_view name = text.substr(i + 1, close - (i + 1));
    if (name.find('[') != std::string_view::npos || name.find('\n') != std::string_view::npos)
        return std::nullopt;
    if (close + 1 >= n) return std::nullopt;
    unsigned char marker = (unsigned char)text[close + 1];
    if (!(marker == '#' || marker == '*' || marker == '_')) return std::nullopt;
    bool doubled = (close + 2 < n && (unsigned char)text[close + 2] == marker);
    size_t content_start = close + (doubled ? 3 : 2);
    size_t j = content_start;
    while (j < n) {
        if ((unsigned char)text[j] == '\\') {
            j += 2;
            continue;
        }
        if ((unsigned char)text[j] == marker &&
            ((j + 1 < n && (unsigned char)text[j + 1] == marker) == doubled)) {
            auto last = char_before_boundary(text, j);
            auto after = char_at_boundary(text, j + 1);
            if (last.has_value() && !is_whitespace_cp(*last) &&
                (marker == '#' || doubled || boundary(after))) {
                InlineKind kind;
                if (has_role(name, "underline")) kind = ik_simple(InlineTag::Underline);
                else if (has_role(name, "line-through") || has_role(name, "strike"))
                    kind = ik_simple(InlineTag::Strikethrough);
                else if (marker == '*') kind = ik_simple(InlineTag::Bold);
                else if (marker == '_') kind = ik_simple(InlineTag::Italic);
                else kind = ik_simple(InlineTag::Plain);
                RoleHit hit;
                hit.end = j + (doubled ? 2 : 1);
                hit.cs = content_start;
                hit.ce = j;
                hit.kind = kind;
                return hit;
            }
        }
        j += 1;
        while (j < n && !utf8_is_boundary(text, j)) j += 1;
    }
    return std::nullopt;
}

// ---- Macros ---------------------------------------------------------------

struct Macro {
    size_t end = 0;
    size_t target_start = 0;
    size_t target_end = 0;
    std::optional<std::pair<size_t, size_t>> text;
};

bool is_ascii_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

bool is_target_trailing(unsigned char c) {
    return c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?';
}

std::optional<Macro> macro_at(std::string_view text, size_t i) {
    size_t n = text.size();
    size_t j = i;
    while (j < n) {
        unsigned char c = (unsigned char)text[j];
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) ++j;
        else break;
    }
    if (j == i || j + 1 >= n || text[j] != ':') return std::nullopt;
    j += 1;
    if (byte_at(text, j) == '/' && byte_at(text, j + 1) == '/') {
        j += 2;
    } else if (byte_at(text, j) == '/') {
        return std::nullopt;
    }
    size_t target_start = j;
    while (j < n && !is_ascii_ws((unsigned char)text[j]) && text[j] != '[') ++j;
    size_t target_end = j;
    while (target_end > target_start && is_target_trailing((unsigned char)text[target_end - 1]))
        --target_end;
    if (target_end == target_start && byte_at(text, j) != '[') return std::nullopt;
    Macro m;
    m.end = target_end;
    m.target_start = target_start;
    m.target_end = target_end;
    if (byte_at(text, j) == '[') {
        size_t depth = 1;
        size_t k = j + 1;
        int quote = -1;
        std::optional<size_t> plain;
        while (k < n) {
            if (text[k] == '\\' && byte_at(text, k + 1) == ']') {
                if (depth > 1) depth -= 1;
                k += 2;
                continue;
            }
            if (quote >= 0) {
                if ((unsigned char)text[k] == (unsigned char)quote) quote = -1;
            } else if (text[k] == '"') {
                quote = '"';
            } else if (text[k] == '[') {
                depth += 1;
            } else if (text[k] == ']') {
                if (!plain) plain = k;
                depth -= 1;
                if (depth == 0) {
                    size_t close = k;
                    if (plain && *plain < k &&
                        text.substr(*plain + 1, k - (*plain + 1)).find_first_of("[\n") !=
                            std::string_view::npos) {
                        close = *plain;
                    }
                    m.text = std::make_pair(j + 1, close);
                    m.end = close + 1;
                    return m;
                }
            } else if (text[k] == '\n') {
                break;
            }
            k += 1;
        }
        if (plain) {
            m.text = std::make_pair(j + 1, *plain);
            m.end = *plain + 1;
        }
    }
    return m;
}

std::string image_alt(std::string_view attrs) {
    size_t start = 0;
    while (true) {
        size_t comma = attrs.find(',', start);
        std::string_view seg = comma == std::string_view::npos
                                   ? attrs.substr(start)
                                   : attrs.substr(start, comma - start);
        std::string_view t = utrim(seg);
        if (t.size() >= 4 && t.substr(0, 4) == "alt=") {
            std::string_view v = t.substr(4);
            size_t a = 0, b = v.size();
            while (a < b && v[a] == '"') ++a;
            while (b > a && v[b - 1] == '"') --b;
            return std::string(v.substr(a, b - a));
        }
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    return std::string(attrs);
}

// ---- Labeled list labels ---------------------------------------------------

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

}  // namespace

// ---- Inline parser ---------------------------------------------------------

InlineDoc parse_inline(std::string_view text, const DocDefs& defs) {
    (void)defs;
    size_t n = text.size();
    std::vector<InlineSpan> spans;
    std::vector<size_t> closers;

    auto push = [&](size_t start, size_t end, size_t cs, size_t ce, InlineKind kind) {
        InlineSpan s;
        s.start = (uint32_t)start;
        s.end = (uint32_t)end;
        s.content_start = (uint32_t)cs;
        s.content_end = (uint32_t)ce;
        s.kind = std::move(kind);
        spans.push_back(std::move(s));
    };
    auto char_at = [&](size_t at) { return char_at_boundary(text, at); };
    auto before = [&](size_t at) { return char_before_boundary(text, at); };
    auto slice_eq = [&](size_t at, std::string_view lit) -> bool {
        return at <= n && lit.size() <= n - at && text.substr(at, lit.size()) == lit;
    };

    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)text[i];
        if (!utf8_is_boundary(text, i)) {
            i += 1;
            continue;
        }
        // The quote that closes an italics span is markup, not an apostrophe.
        if (!closers.empty() && closers.back() == i) {
            closers.pop_back();
            i += 1;
            continue;
        }
        // The label of a labeled list at the start of a line.
        if (i == 0 || text[i - 1] == '\n') {
            size_t relnl = text.substr(i).find('\n');
            size_t end_of_line = relnl == std::string_view::npos ? n : i + relnl;
            std::string_view line = text.substr(i, end_of_line - i);
            auto le = scan_label_end(line);
            if (le && le->first > 0) {
                size_t p = le->first;
                size_t len = le->second;
                push(i, i + p, i, i + p, ik_simple(InlineTag::Bold));
                push(i + p, i + p + len, i + p, i + p, ik_text(InlineTag::Symbol, ": "));
                i += p + len;
                continue;
            }
        }
        if (c == '\\') {
            auto nx = char_at(i + 1);
            if (nx && is_ascii_punctuation(*nx)) {
                push(i, i + 2, i + 1, i + 2, ik_simple(InlineTag::Escape));
                i += 2;
                continue;
            }
            if (nx && *nx == ' ') {
                push(i, i + 2, i, i, ik_text(InlineTag::Symbol, " "));
                i += 2;
                continue;
            }
        }
        if (c == '`' && byte_at(text, i + 1) == '`') {
            push(i, i + 2, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x201C)));
            i += 2;
            continue;
        }
        if (c == '\'' && byte_at(text, i + 1) == '\'') {
            push(i, i + 2, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x201D)));
            i += 2;
            continue;
        }
        if (c == '*' || c == '_' || c == '+' || c == '^' || c == '~' || c == '`' || c == '\'') {
            auto em = emphasis(text, i);
            if (em) {
                bool skip = em->kind.tag == InlineTag::Code;
                push(i, em->end, em->cs, em->ce, em->kind);
                if (c == '\'') closers.push_back(em->end - 1);
                i = skip ? em->end : em->cs;
                continue;
            }
        }
        if (c == '`') {
            auto nx = char_at(i + 1);
            auto bv = before(i);
            if (nx && !is_whitespace_cp(*nx) && !(bv && is_alphanumeric(*bv))) {
                push(i, i + 1, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x2018)));
                i += 1;
                continue;
            }
        }
        if (c == '\'') {
            auto bv = before(i);
            if (bv && is_alphanumeric(*bv)) {
                push(i, i + 1, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x2019)));
                i += 1;
                continue;
            }
        }
        if (c == '-' && byte_at(text, i + 1) == '-') {
            size_t run = 0;
            while (i + run < n && text[i + run] == '-') ++run;
            size_t take = std::min<size_t>(run, 3);
            push(i, i + take, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x2014)));
            i += take;
            continue;
        }
        if (c == '-' && byte_at(text, i + 1) == '>') {
            push(i, i + 2, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x2192)));
            i += 2;
            continue;
        }
        if (c == '<' && byte_at(text, i + 1) == '-') {
            push(i, i + 2, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x2190)));
            i += 2;
            continue;
        }
        if (c == '.' && byte_at(text, i + 1) == '.' && byte_at(text, i + 2) == '.') {
            push(i, i + 3, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x2026)));
            i += 3;
            continue;
        }
        if (c == '=' && byte_at(text, i + 1) == '>' && boundary(before(i))) {
            push(i, i + 2, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x21D2)));
            i += 2;
            continue;
        }
        if (c == '<' && byte_at(text, i + 1) == '=') {
            push(i, i + 2, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x21D0)));
            i += 2;
            continue;
        }
        if (c == '(' && (slice_eq(i, "(C)") || slice_eq(i, "(R)"))) {
            push(i, i + 3, i, i,
                 ik_text(InlineTag::Symbol, utf8_from_cp(slice_eq(i, "(C)") ? 0xA9 : 0xAE)));
            i += 3;
            continue;
        }
        if (c == '(' && slice_eq(i, "(TM)")) {
            push(i, i + 4, i, i, ik_text(InlineTag::Symbol, utf8_from_cp(0x2122)));
            i += 4;
            continue;
        }
        if (c == '&' && slice_eq(i, "&#")) {
            size_t semi_rel = text.substr(std::min(i + 2, n)).find(';');
            bool hex = byte_at(text, i + 2) == 'x' || byte_at(text, i + 2) == 'X';
            if (semi_rel != std::string_view::npos) {
                size_t semi = i + 2 + semi_rel;
                size_t dstart = hex ? i + 4 : i + 2;
                if (dstart <= semi) {
                    std::string_view digits = text.substr(dstart, semi - dstart);
                    uint32_t value = 0;
                    bool ok = false;
                    if (!digits.empty()) {
                        ok = hex ? parse_u32_hex(digits, value) : parse_u32_dec(digits, value);
                    }
                    if (ok && value <= 0x10FFFF && !(value >= 0xD800 && value <= 0xDFFF)) {
                        push(i, semi + 1, i, i,
                             ik_text(InlineTag::Symbol, utf8_from_cp((char32_t)value)));
                        i = semi + 1;
                        continue;
                    }
                }
            }
            i += 1;
            continue;
        }
        if (c == '+') {
            auto bv = before(i);
            bool at_eol = (i + 1 < n && text[i + 1] == '\n') || i + 1 == n;
            if (bv && is_whitespace_cp(*bv) && at_eol) {
                size_t take = (i + 1 < n && text[i + 1] == '\n') ? 2 : 1;
                push(i, i + take, i, i, ik_text(InlineTag::Symbol, "\n"));
                i += take;
                continue;
            }
        }
        if (c == '/' && byte_at(text, i + 1) == '/') {
            auto bv = before(i);
            if (!bv || is_whitespace_cp(*bv)) {
                size_t relnl = text.substr(i).find('\n');
                size_t end = relnl == std::string_view::npos ? n : i + relnl;
                std::string_view rest = ustrip_end(text.substr(i, end - i));
                if (rest.size() > 2 && rest[2] == ' ') {
                    push(i, i + rest.size(), i, i, ik_text(InlineTag::Symbol, std::string()));
                    i += rest.size();
                } else {
                    i += 2;
                }
                continue;
            }
        }
        if (c == '[') {
            auto ro = role(text, i);
            if (ro) {
                push(i, ro->end, ro->cs, ro->ce, ro->kind);
                i = ro->cs;
                continue;
            }
        }
        if (c == '+' && byte_at(text, i + 1) == '+' && byte_at(text, i + 2) == '+') {
            size_t p3 = i + 3;
            size_t k = text.substr(p3).find("+++");
            if (k != std::string_view::npos) {
                size_t end = p3 + k + 3;
                push(i, end, p3, end - 3, ik_simple(InlineTag::Plain));
                i = end;
            } else {
                i += 1;
            }
            continue;
        }
        if (c >= 'a' && c <= 'z') {
            size_t word_end = 0;
            while (i + word_end < n) {
                char ch = text[i + word_end];
                if (ch >= 'a' && ch <= 'z') ++word_end;
                else break;
            }
            std::string_view word = text.substr(i, word_end);
            std::string_view name;
            if ((word == "http" || word == "https" || word == "ftp" || word == "irc") &&
                slice_eq(i + word_end, "://")) {
                name = word;
            } else if (byte_at(text, i + word_end) == ':') {
                name = word;
            }
            bool known = name == "http" || name == "https" || name == "ftp" || name == "irc" ||
                         name == "link" || name == "mailto" || name == "image" ||
                         name == "latexmath" || name == "stem" || name == "footnote" ||
                         name == "xref" || name == "pass";
            auto bv = before(i);
            bool start_ok = !bv || is_whitespace_cp(*bv) || is_punctuation(*bv);
            if (known && start_ok) {
                auto mo = macro_at(text, i);
                if (mo) {
                    const Macro& m = *mo;
                    bool scheme = name == "http" || name == "https" || name == "ftp" || name == "irc";
                    std::string_view target =
                        scheme ? text.substr(i, m.target_end - i)
                               : text.substr(m.target_start, m.target_end - m.target_start);
                    bool has_kind = false;
                    InlineKind kind;
                    size_t cs = 0, ce = 0;
                    if (name == "latexmath" || name == "stem") {
                        if (m.text) {
                            kind = ik_math(MathDelim::LatexMath, false);
                            cs = m.text->first;
                            ce = m.text->second;
                            has_kind = true;
                        }
                    } else if (name == "image" && m.target_end > m.target_start) {
                        std::string alt;
                        if (m.text) {
                            alt = image_alt(text.substr(m.text->first, m.text->second - m.text->first));
                        }
                        kind = ik_image(std::string(target), std::move(alt));
                        cs = m.target_start;
                        ce = m.target_end;
                        has_kind = true;
                    } else if ((name == "link" || name == "mailto" || name == "http" ||
                                name == "https" || name == "ftp" || name == "irc") &&
                               m.target_end > m.target_start) {
                        kind = ik_link(LinkTarget::url(std::string(target)));
                        if (m.text) {
                            cs = m.text->first;
                            ce = m.text->second;
                        } else {
                            cs = m.target_start;
                            ce = m.target_end;
                        }
                        has_kind = true;
                    } else {
                        kind = ik_simple(InlineTag::Raw);
                        cs = i;
                        ce = m.end;
                        has_kind = true;
                    }
                    if (has_kind) {
                        push(i, m.end, cs, ce, kind);
                        i = m.end;
                        continue;
                    }
                }
            }
            i += word_end > 0 ? word_end : 1;
            continue;
        }
        i += 1;
    }

    std::stable_sort(spans.begin(), spans.end(), [](const InlineSpan& a, const InlineSpan& b) {
        if (a.start != b.start) return a.start < b.start;
        return a.end > b.end;
    });
    std::vector<InlineSpan> kept;
    kept.reserve(spans.size());
    std::vector<uint32_t> stack;
    for (auto& s : spans) {
        while (!stack.empty() && stack.back() <= s.start) stack.pop_back();
        if (!stack.empty() && s.end > stack.back()) continue;
        stack.push_back(s.end);
        kept.push_back(s);
    }

    InlineDoc doc;
    doc.text = std::string(text);
    doc.line_starts.push_back(0);
    for (size_t k = 0; k < n; ++k) {
        if (text[k] == '\n') doc.line_starts.push_back((uint32_t)(k + 1));
    }
    uint32_t objects = 0;
    for (const auto& s : kept) {
        if (s.kind.tag == InlineTag::Math || s.kind.tag == InlineTag::Image) ++objects;
    }
    doc.spans = std::move(kept);
    doc.object_count = objects;
    return doc;
}

}  // namespace macabea::core::parse::asciidoc
