#include "core/parse.h"

#include <algorithm>
#include <cstdint>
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

bool is_unicode_whitespace(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

bool is_ascii_ws_byte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\x0C' || c == '\r';
}

bool is_ascii_digit_byte(unsigned char c) { return c >= '0' && c <= '9'; }

bool is_ascii_alnum_byte(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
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

std::optional<char32_t> char_at(std::string_view s, size_t i) {
    if (i >= s.size()) return std::nullopt;
    if (!utf8_is_boundary(s, i)) return std::nullopt;
    char32_t c = 0;
    utf8_decode(s, i, c);
    return c;
}

std::optional<char32_t> prev_char(std::string_view s, size_t i) {
    if (i == 0 || i > s.size()) return std::nullopt;
    if (!utf8_is_boundary(s, i)) return std::nullopt;
    size_t pos = utf8_prev_boundary(s, i);
    char32_t c = 0;
    utf8_decode(s, pos, c);
    return c;
}

size_t char_len_at(std::string_view s, size_t i) {
    if (i >= s.size() || !utf8_is_boundary(s, i)) return 0;
    char32_t c = 0;
    return utf8_decode(s, i, c);
}

size_t run_len(std::string_view s, size_t i, char ch) {
    size_t k = i;
    while (k < s.size() && s[k] == ch) ++k;
    return k - i;
}

bool can_open_markup(std::string_view s, size_t i) {
    auto c = prev_char(s, i);
    if (!c) return true;
    if (is_unicode_whitespace(*c)) return true;
    switch (*c) {
        case '-': case ':': case '\'': case '"': case '<': case '[': case '{': case '/': case '(':
            return true;
        default:
            return false;
    }
}

bool can_close_markup(std::string_view s, size_t j) {
    auto c = char_at(s, j);
    if (!c) return true;
    if (is_unicode_whitespace(*c)) return true;
    switch (*c) {
        case '-': case '.': case ',': case ':': case ';': case '!': case '?': case '\\':
        case ')': case ']': case '}': case '>': case '/':
            return true;
        default:
            return false;
    }
}

bool markup_may_start(std::string_view s, size_t i) {
    if (can_open_markup(s, i)) return true;
    auto c = prev_char(s, i);
    return c && is_punctuation(*c);
}

bool markup_may_end(std::string_view s, size_t j) {
    if (can_close_markup(s, j)) return true;
    auto c = char_at(s, j);
    return c && is_punctuation(*c);
}

// `\(`...`\)` / `\[`...`\]`, never crossing a blank line.
std::optional<std::tuple<size_t, size_t, size_t, MathDelim>> scan_bracket_math(std::string_view text,
                                                                               size_t i) {
    if (i + 1 >= text.size()) return std::nullopt;
    std::string_view close = text[i + 1] == '(' ? std::string_view("\\)") : std::string_view("\\]");
    MathDelim delim = text[i + 1] == '(' ? MathDelim::Paren : MathDelim::Bracket;
    size_t j = i + 2;
    while (j <= text.size()) {
        size_t p = text.find(close, j);
        if (p == std::string_view::npos) break;
        size_t at = p;
        if (text.substr(i + 2, at - (i + 2)).find("\n\n") != std::string_view::npos)
            return std::nullopt;
        size_t backslashes = 0;
        size_t k = at;
        while (k > i + 2 && text[k - 1] == '\\') {
            ++backslashes;
            --k;
        }
        if (backslashes % 2 == 0) return {{i + 2, at, at + 2, delim}};
        j = at + 1;
    }
    return std::nullopt;
}

// `$...$` (inline) and `$$...$$` (display), with pandoc's whitespace and digit rules.
std::optional<std::tuple<size_t, size_t, size_t, MathDelim>> dollar_math(std::string_view text,
                                                                         size_t i, size_t run) {
    if (run > 2) return std::nullopt;
    size_t n = text.size();
    size_t start = i + run;
    if (start >= n || is_ascii_ws_byte((unsigned char)text[start])) return std::nullopt;
    size_t j = start;
    while (j < n) {
        unsigned char ch = (unsigned char)text[j];
        if (ch == '\n' && j + 1 < n && text[j + 1] == '\n') return std::nullopt;
        if (ch == '\\') {
            j += 2;
        } else if (ch == '$') {
            size_t r = run_len(text, j, '$');
            if (r == run) {
                bool digit_after = run == 1 && j + 1 < n && is_ascii_digit_byte((unsigned char)text[j + 1]);
                if (j > start && !is_ascii_ws_byte((unsigned char)text[j - 1]) && !digit_after) {
                    MathDelim delim = run == 1 ? MathDelim::Dollar : MathDelim::DollarDollar;
                    return {{start, j, j + run, delim}};
                }
                return std::nullopt;
            }
            j += r;
        } else {
            ++j;
        }
    }
    return std::nullopt;
}

bool is_role_name(std::string_view name) {
    if (name.empty()) return false;
    for (unsigned char c : name) {
        if (!(is_ascii_alnum_byte(c) || c == '-' || c == '_')) return false;
    }
    return true;
}

// `text <url>` -> (byte length of `text`, url).
std::optional<std::pair<size_t, std::string>> embedded_url(std::string_view inner) {
    size_t lt = inner.rfind(" <");
    if (lt == std::string_view::npos) return std::nullopt;
    std::string_view url = inner.substr(lt + 2);
    if (url.empty() || url.back() != '>') return std::nullopt;
    url = url.substr(0, url.size() - 1);
    if (url.empty() || url.find('>') != std::string_view::npos ||
        url.find('\n') != std::string_view::npos)
        return std::nullopt;
    return std::make_pair(lt, std::string(url));
}

// reST reference names are case-insensitive and whitespace-normalised.
std::string normalise_ref(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    bool last_space = false;
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        if (n == 0) n = 1;
        if (is_unicode_whitespace(c)) {
            if (!last_space && !out.empty()) out.push_back(' ');
            last_space = true;
        } else {
            out += cp_lower(c);
            last_space = false;
        }
        i += n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

InlineKind role_kind(std::string_view name, std::string_view content) {
    std::string n = to_ascii_lower(name);
    if (n == "math") return ik_math(MathDelim::Role, false);
    if (n == "displaymath") return ik_math(MathDelim::Role, true);
    if (n == "strong" || n == "bold" || n == "bold-italic") return ik_simple(InlineTag::Bold);
    if (n == "literal" || n == "code" || n == "samp" || n == "file" || n == "command" ||
        n == "regexp" || n == "kbd" || n == "token" || n == "path")
        return ik_simple(InlineTag::Code);
    if (n == "subscript" || n == "sub") return ik_simple(InlineTag::Subscript);
    if (n == "superscript" || n == "sup") return ik_simple(InlineTag::Superscript);
    if (n == "underline") return ik_simple(InlineTag::Underline);
    if (n == "strike" || n == "strikethrough" || n == "del") return ik_simple(InlineTag::Strikethrough);
    if (n == "raw" || n == "raw-html" || n == "html" || n == "raw-latex" || n == "latex" ||
        n == "date" || n == "replacement")
        return ik_simple(InlineTag::Raw);
    if (n == "footnote-reference") return ik_footnote_ref(std::string(trim_unicode_view(content)));
    if (n == "emphasis" || n == "emph" || n == "italic" || n == "title-reference" || n == "title" ||
        n == "cite" || n == "pep-reference" || n == "rfc-reference" || n == "guilabel" ||
        n == "menuselection" || n == "index" || n == "abbr" || n == "abbreviation")
        return ik_simple(InlineTag::Italic);
    return ik_text(InlineTag::Command, n);
}

struct Parser {
    std::string_view s;
    std::vector<InlineSpan> spans;

    void push(size_t start, size_t end, size_t cs, size_t ce, InlineKind kind) {
        InlineSpan sp;
        sp.start = (uint32_t)start;
        sp.end = (uint32_t)end;
        sp.content_start = (uint32_t)cs;
        sp.content_end = (uint32_t)ce;
        sp.kind = std::move(kind);
        spans.push_back(std::move(sp));
    }

    std::optional<size_t> single(size_t from, size_t to, char c) const {
        size_t j = from;
        while (j < to) {
            if (j < s.size() && s[j] == c) {
                size_t r = run_len(s, j, c);
                if (r == 1) return j;
                j += r;
            } else {
                ++j;
            }
        }
        return std::nullopt;
    }

    void scan(size_t from, size_t to, uint32_t depth) {
        to = std::min(to, s.size());
        size_t i = from;
        while (i < to) {
            if (!utf8_is_boundary(s, i)) {
                ++i;
                continue;
            }
            char ch = s[i];
            if (ch == '\\') {
                if (depth < 8 && i + 1 < s.size() && (s[i + 1] == '(' || s[i + 1] == '[')) {
                    auto bm = scan_bracket_math(s, i);
                    if (bm) {
                        auto [cs, ce, end, delim] = *bm;
                        if (end <= to) {
                            push(i, end, cs, ce, ik_math(delim, delim == MathDelim::Bracket));
                            i = end;
                            continue;
                        }
                    }
                }
                if (i + 1 >= s.size()) {
                    ++i;
                } else if (s[i + 1] == '\n') {
                    push(i, i + 1, i, i, ik_simple(InlineTag::Escape));
                    ++i;
                } else {
                    size_t len = char_len_at(s, i + 1);
                    size_t ce = i + 1 + (len ? len : 1);
                    push(i, ce, i + 1, ce, ik_simple(InlineTag::Escape));
                    i = ce;
                }
            } else if (ch == '`') {
                i = backquote(i, to, depth);
            } else if (ch == '*') {
                i = star(i, to, depth);
            } else if (ch == ':') {
                if (markup_may_start(s, i))
                    i = role(i, to, depth);
                else
                    ++i;
            } else if (ch == '[') {
                i = bracket(i, to);
            } else if (ch == '_') {
                i = trailing_reference(i, to);
            } else if (ch == '|') {
                i = substitution(i, to);
            } else if (ch == '$') {
                size_t run = run_len(s, i, '$');
                auto dm = dollar_math(s, i, run);
                if (dm && std::get<2>(*dm) <= to) {
                    auto [cs, ce, end, delim] = *dm;
                    push(i, end, cs, ce, ik_math(delim, delim == MathDelim::DollarDollar));
                    i = end;
                } else {
                    i += run;
                }
            } else if (ch == 'h' || ch == 'f' || ch == 'm' || ch == 'w') {
                if (word_start(i)) {
                    auto end = uri(i, to);
                    if (end) {
                        push(i, *end, i, *end, ik_simple(InlineTag::Url));
                        i = *end;
                    } else {
                        ++i;
                    }
                } else {
                    ++i;
                }
            } else {
                ++i;
            }
        }
    }

    // Whether the text just before `j` may end inline markup.
    bool glued(size_t j) const {
        auto c = prev_char(s, j);
        if (!c) return false;
        if (is_unicode_whitespace(*c)) {
            if (*c != ' ') return false;
            size_t end = j >= 1 ? j - 1 : 0;
            return end > 0 && s.substr(0, end).ends_with("\\");
        }
        return true;
    }

    bool word_start(size_t i) const {
        auto c = prev_char(s, i);
        if (!c) return true;
        if (is_unicode_whitespace(*c)) return true;
        return *c == '(' || *c == '<' || *c == '"' || *c == '\'';
    }

    size_t backquote(size_t i, size_t to, uint32_t depth) {
        size_t run = run_len(s, i, '`');
        if (!markup_may_start(s, i)) return i + run;
        if (run >= 2) {
            size_t start = i + 2;
            if (start > to) return i + run;
            size_t j = start;
            while (j <= to) {
                size_t off = s.substr(j, to - j).find("``");
                if (off == std::string_view::npos) break;
                size_t close = j + off;
                if (close + 2 < s.size() && s[close + 2] == '`') {
                    j = close + 1;
                    continue;
                }
                if (close > start) {
                    push(i, close + 2, start, close, ik_simple(InlineTag::Code));
                    return close + 2;
                }
                break;
            }
            return i + run;
        }
        size_t start = i + 1;
        auto close_opt = single(start, to, '`');
        if (!close_opt) return i + 1;
        size_t close = *close_opt;
        if (close == start) return close + 1;
        size_t after = close + 1;
        if (after < s.size() && s[after] == '_') {
            size_t end = (after + 1 < s.size() && s[after + 1] == '_') ? after + 2 : after + 1;
            std::string_view inner = s.substr(start, close - start);
            if (auto eu = embedded_url(inner)) {
                push(i, end, start, start + eu->first, ik_link(LinkTarget::url(eu->second)));
                scan(start, start + eu->first, depth + 1);
            } else {
                push(i, end, start, close, ik_link(LinkTarget::ref(normalise_ref(inner))));
                scan(start, close, depth + 1);
            }
            return end;
        }
        if (after < s.size() && s[after] == ':') {
            if (after + 1 <= to) {
                size_t off = s.substr(after + 1, to - (after + 1)).find(':');
                if (off != std::string_view::npos) {
                    size_t re = after + off + 2;
                    std::string_view rname = s.substr(after + 1, re - 1 - (after + 1));
                    if (is_role_name(rname)) {
                        InlineKind kind = role_kind(rname, s.substr(start, close - start));
                        bool opaque = kind.tag == InlineTag::Math || kind.tag == InlineTag::Code ||
                                      kind.tag == InlineTag::FootnoteRef;
                        push(i, re, start, close, std::move(kind));
                        if (!opaque) scan(start, close, depth + 1);
                        return re;
                    }
                }
            }
            push(i, after, start, close, ik_simple(InlineTag::Italic));
            scan(start, close, depth + 1);
            return after;
        }
        push(i, after, start, close, ik_simple(InlineTag::Italic));
        scan(start, close, depth + 1);
        return after;
    }

    size_t star(size_t i, size_t to, uint32_t depth) {
        size_t run = run_len(s, i, '*');
        auto next = char_at(s, i + run);
        if (run > 2 || !markup_may_start(s, i) || !next || is_unicode_whitespace(*next))
            return i + run;
        bool strong = run == 2;
        size_t cs = i + run;
        size_t j = cs;
        while (j < to) {
            if (j < s.size() && s[j] == '*') {
                size_t r = run_len(s, j, '*');
                if (r == run && glued(j) && markup_may_end(s, j + r)) {
                    push(i, j + r, cs, j, ik_simple(strong ? InlineTag::Bold : InlineTag::Italic));
                    scan(cs, j, depth + 1);
                    return j + r;
                }
                j += r;
            } else {
                ++j;
            }
        }
        return i + run;
    }

    // `:role:`text``.
    size_t role(size_t i, size_t to, uint32_t depth) {
        if (i + 1 > to) return i + 1;
        size_t off = s.substr(i + 1, to - (i + 1)).find(':');
        if (off == std::string_view::npos) return i + 1;
        std::string_view name = s.substr(i + 1, off);
        size_t close = i + 1 + off + 1;
        if (!is_role_name(name) || !(close < s.size() && s[close] == '`')) return i + 1;
        size_t start = close + 1;
        auto end_opt = single(start, to, '`');
        if (!end_opt) return i + 1;
        size_t end = *end_opt;
        if (end == start) return end + 1;
        InlineKind kind = role_kind(name, s.substr(start, end - start));
        bool opaque = kind.tag == InlineTag::Math || kind.tag == InlineTag::Code ||
                      kind.tag == InlineTag::FootnoteRef;
        push(i, end + 1, start, end, std::move(kind));
        if (!opaque) scan(start, end, depth + 1);
        return end + 1;
    }

    // `[label]_` footnote / citation reference.
    size_t bracket(size_t i, size_t to) {
        if (i + 1 > to) return i + 1;
        size_t off = s.substr(i + 1, to - (i + 1)).find(']');
        if (off == std::string_view::npos) return i + 1;
        size_t close = i + 1 + off;
        std::string_view label = s.substr(i + 1, close - (i + 1));
        if (label.empty() || label.find('[') != std::string_view::npos ||
            label.find('\n') != std::string_view::npos ||
            label.find(' ') != std::string_view::npos)
            return i + 1;
        if (close + 1 < s.size() && s[close + 1] == '_') {
            push(i, close + 2, i, close + 2, ik_footnote_ref(std::string(label)));
            return close + 2;
        }
        return close + 1;
    }

    // `word_` / `word__` reference.
    size_t trailing_reference(size_t i, size_t /*to*/) {
        auto prev = prev_char(s, i);
        if (!prev) return i + 1;
        if (is_unicode_whitespace(*prev) || is_punctuation(*prev)) return i + 1;
        size_t end = (i + 1 < s.size() && s[i + 1] == '_') ? i + 2 : i + 1;
        if (!markup_may_end(s, end)) return i + 1;
        size_t ws = i;
        size_t pos = i;
        while (pos > 0) {
            size_t prev_pos = utf8_prev_boundary(s, pos);
            char32_t c = 0;
            utf8_decode(s, prev_pos, c);
            if (is_word_char(c) || c == '-') {
                ws = prev_pos;
                pos = prev_pos;
            } else {
                break;
            }
        }
        if (ws == i || !markup_may_start(s, ws)) return i + 1;
        push(ws, end, ws, i, ik_link(LinkTarget::ref(normalise_ref(s.substr(ws, i - ws)))));
        return end;
    }

    // `|name|` substitution reference.
    size_t substitution(size_t i, size_t to) {
        if (i + 1 > to) return i + 1;
        size_t off = s.substr(i + 1, to - (i + 1)).find('|');
        if (off == std::string_view::npos) return i + 1;
        size_t close = i + 1 + off;
        if (close == i + 1 || s.substr(i + 1, close - (i + 1)).find('\n') != std::string_view::npos)
            return i + 1;
        push(i, close + 1, i, close + 1, ik_simple(InlineTag::Raw));
        return close + 1;
    }

    // End of a standalone URI starting at `i`, or `None`.
    std::optional<size_t> uri(size_t i, size_t to) const {
        std::string_view rest = s.substr(i, to - i);
        size_t min_len;
        if (rest.starts_with("https://"))
            min_len = 8;
        else if (rest.starts_with("http://") || rest.starts_with("mailto:"))
            min_len = 7;
        else if (rest.starts_with("ftp://"))
            min_len = 6;
        else if (rest.starts_with("www."))
            min_len = 4;
        else
            return std::nullopt;
        size_t end = i;
        size_t off = 0;
        while (off < rest.size()) {
            char32_t c = 0;
            size_t n = utf8_decode(rest, off, c);
            if (n == 0) break;
            if (is_unicode_whitespace(c) || c == '<' || c == '>' || c == '"' || c == '`' ||
                c == '|' || c == '*' || c == '\\')
                break;
            end = i + off + n;
            off += n;
        }
        std::string_view text = s.substr(i, end - i);
        while (!text.empty()) {
            size_t p = utf8_prev_boundary(text, text.size());
            char32_t c = 0;
            utf8_decode(text, p, c);
            size_t clen = text.size() - p;
            bool dangling_close = false;
            if (c == ')') {
                size_t opens = 0, closes = 0;
                for (char b : text) {
                    if (b == '(') ++opens;
                    else if (b == ')') ++closes;
                }
                dangling_close = opens < closes;
            }
            bool punct = c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' ||
                         c == '\'';
            if (punct || dangling_close) {
                text = text.substr(0, text.size() - clen);
            } else {
                break;
            }
        }
        end = i + text.size();
        if (end > i + min_len) return end;
        return std::nullopt;
    }
};

}  // namespace

InlineDoc parse_inline(std::string_view text, const DocDefs& /*defs*/) {
    Parser p;
    p.s = text;
    p.scan(0, text.size(), 0);
    std::stable_sort(p.spans.begin(), p.spans.end(), [](const InlineSpan& a, const InlineSpan& b) {
        if (a.start != b.start) return a.start < b.start;
        return a.end > b.end;
    });
    std::vector<uint32_t> line_starts{0};
    for (size_t k = 0; k < text.size(); ++k) {
        if (text[k] == '\n') line_starts.push_back((uint32_t)(k + 1));
    }
    uint32_t objects = 0;
    for (const auto& sp : p.spans) {
        if (sp.kind.tag == InlineTag::Math || sp.kind.tag == InlineTag::Image) ++objects;
    }
    InlineDoc doc;
    doc.text = std::string(text);
    doc.line_starts = std::move(line_starts);
    doc.spans = std::move(p.spans);
    doc.object_count = objects;
    return doc;
}

}  // namespace macabea::core::parse::rest
