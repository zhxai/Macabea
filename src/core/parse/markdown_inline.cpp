#include "core/parse.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/model.h"
#include "core/textutil.h"

namespace macabea::core::parse::markdown {
namespace {

// ---- local helpers (Unicode whitespace and friends) -----------------------

// Unicode White_Space.
bool unicode_ws(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

// ASCII whitespace (no vertical tab).
bool ascii_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

bool ascii_alpha(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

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

std::optional<char32_t> char_before(std::string_view text, size_t i) {
    if (i == 0) return std::nullopt;
    size_t p = utf8_prev_boundary(text, i);
    return utf8_char_at(text, p);
}

std::optional<char32_t> char_at_opt(std::string_view text, size_t i) {
    if (i >= text.size()) return std::nullopt;
    return utf8_char_at(text, i);
}

// ---- inline scanner state -------------------------------------------------

struct Run {
    size_t pos = 0;
    size_t len = 0;
    size_t orig_len = 0;
    unsigned char ch = 0;
    bool can_open = false;
    bool can_close = false;
    bool removed = false;
};

struct Bracket {
    size_t pos = 0;
    bool image = false;
};

size_t run_len(std::string_view b, size_t i, unsigned char ch) {
    size_t k = i;
    while (k < b.size() && (unsigned char)b[k] == ch) ++k;
    return k - i;
}

struct MathScan {
    size_t cs = 0;
    size_t ce = 0;
    size_t end = 0;
    MathDelim delim = MathDelim::Dollar;
};

struct AngleScan {
    size_t cs = 0;
    size_t ce = 0;
    size_t end = 0;
    InlineKind kind;
};

struct DestTitle {
    LinkTarget target;
    std::string title;
    size_t end = 0;
};

// Pandoc subscript ~x~ and superscript ^x^ starting at i.
std::optional<std::tuple<size_t, size_t, size_t>> script_span(std::string_view text, size_t i,
                                                              unsigned char delim) {
    auto boundary = [](std::optional<char32_t> c) {
        return !c.has_value() || unicode_ws(*c) || is_punctuation(*c);
    };
    auto alnum = [](std::optional<char32_t> c) {
        return c.has_value() && is_ascii_alphanumeric(*c);
    };
    std::optional<char32_t> before = char_before(text, i);
    if (delim == '~') {
        bool before_ok = !before.has_value() || unicode_ws(*before) ||
                         is_ascii_alphanumeric(*before) || (is_punctuation(*before) && *before != '/');
        if (!before_ok) return std::nullopt;
    }
    if (i + 1 >= text.size()) return std::nullopt;
    unsigned char next_byte = (unsigned char)text[i + 1];
    if (next_byte == delim || ascii_ws(next_byte)) return std::nullopt;
    size_t base = i + 1;
    size_t off = 0;
    while (base + off < text.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(text, base + off, c);
        if ((char32_t)delim == c) {
            size_t end = i + 2 + off;
            std::optional<char32_t> after = char_at_opt(text, end);
            bool inside_word = off <= 4;
            if (inside_word) {
                for (size_t k = 0; k < off; ++k) {
                    if (!is_ascii_alphanumeric((unsigned char)text[base + k])) {
                        inside_word = false;
                        break;
                    }
                }
            }
            if (delim == '~' && !(boundary(after) || (inside_word && alnum(after))))
                return std::nullopt;
            return std::tuple<size_t, size_t, size_t>{i + 1, i + 1 + off, end};
        }
        if (unicode_ws(c) || c == '/' || c == '\\' || c == '`' || c == '$' || c == '<' ||
            c == '>' || c == '[' || c == ']' || c == '*' || c == '_' || c == '!' || c == '@')
            return std::nullopt;
        off += n;
    }
    return std::nullopt;
}

// CommonMark left/right flanking rules for a delimiter run at i..i+len.
std::pair<bool, bool> flanking(std::string_view text, size_t i, size_t len, bool underscore) {
    std::optional<char32_t> prev = char_before(text, i);
    std::optional<char32_t> next = char_at_opt(text, i + len);
    bool before_ws = !prev.has_value() || unicode_ws(*prev);
    bool after_ws = !next.has_value() || unicode_ws(*next);
    bool before_edge = before_ws || (prev.has_value() && is_cjk_letter(*prev));
    bool after_edge = after_ws || (next.has_value() && is_cjk_letter(*next));
    bool before_punct = prev.has_value() && is_punctuation(*prev);
    bool after_punct = next.has_value() && is_punctuation(*next);
    bool left = !after_ws && (!after_punct || before_edge || before_punct);
    bool right = !before_ws && (!before_punct || after_edge || after_punct);
    if (underscore) {
        return {left && (!right || before_punct), right && (!left || after_punct)};
    }
    return {left, right};
}

// \(...\) / \[...\], never crossing a blank line.
std::optional<MathScan> scan_bracket_math(std::string_view text, size_t i) {
    const char* close = nullptr;
    MathDelim delim = MathDelim::Paren;
    if (text[i + 1] == '(') {
        close = "\\)";
        delim = MathDelim::Paren;
    } else {
        close = "\\]";
        delim = MathDelim::Bracket;
    }
    size_t j = i + 2;
    while (j <= text.size()) {
        size_t at = text.find(close, j);
        if (at == std::string_view::npos) break;
        if (text.substr(i + 2, at - (i + 2)).find("\n\n") != std::string_view::npos)
            return std::nullopt;
        size_t backslashes = 0;
        size_t k = at;
        while (k > i + 2 && text[k - 1] == '\\') {
            ++backslashes;
            --k;
        }
        if (backslashes % 2 == 0) return MathScan{i + 2, at, at + 2, delim};
        j = at + 1;
    }
    return std::nullopt;
}

// $...$ (inline) and $$...$$ (display), with pandoc's whitespace/digit rules.
std::optional<MathScan> dollar_math(std::string_view text, size_t i, size_t run) {
    if (run > 2) return std::nullopt;
    size_t n = text.size();
    size_t start = i + run;
    if (start >= n || ascii_ws((unsigned char)text[start])) return std::nullopt;
    size_t j = start;
    while (j < n) {
        unsigned char c = (unsigned char)text[j];
        if (c == '\n' && j + 1 < n && text[j + 1] == '\n') return std::nullopt;
        if (c == '\\') {
            j += 2;
        } else if (c == '$') {
            size_t r = run_len(text, j, '$');
            if (r == run) {
                bool digit_after = run == 1 && j + 1 < n && text[j + 1] >= '0' && text[j + 1] <= '9';
                if (j > start && !ascii_ws((unsigned char)text[j - 1]) && !digit_after) {
                    MathDelim delim = run == 1 ? MathDelim::Dollar : MathDelim::DollarDollar;
                    return MathScan{start, j, j + run, delim};
                }
                return std::nullopt;
            }
            j += r;
        } else {
            j += 1;
        }
    }
    return std::nullopt;
}

std::optional<std::tuple<size_t, size_t, size_t>> code_span(std::string_view text, size_t i,
                                                            size_t run) {
    size_t n = text.size();
    size_t j = i + run;
    while (j < n) {
        if (text[j] == '`') {
            size_t r = run_len(text, j, '`');
            if (r == run) {
                size_t cs = i + run;
                size_t ce = j;
                if (ce - cs >= 2 && text[cs] == ' ' && text[ce - 1] == ' ' &&
                    text.substr(cs, ce - cs) != "  ") {
                    cs += 1;
                    ce -= 1;
                }
                return std::tuple<size_t, size_t, size_t>{cs, ce, j + run};
            }
            j += r;
        } else {
            ++j;
        }
    }
    return std::nullopt;
}

// Autolinks (<https://...>, <me@example.com>) and inline HTML.
std::optional<AngleScan> angle_span(std::string_view text, size_t i) {
    std::string_view rest = text.substr(i + 1);
    size_t end = rest.find('>');
    if (end == std::string_view::npos) return std::nullopt;
    std::string_view inner = rest.substr(0, end);
    if (inner.empty() || inner.find('<') != std::string_view::npos ||
        inner.find('\n') != std::string_view::npos)
        return std::nullopt;
    size_t colon = inner.find(':');
    if (colon != std::string_view::npos) {
        std::string_view scheme = inner.substr(0, colon);
        std::string_view after = inner.substr(colon + 1);
        bool valid_scheme = !scheme.empty() && ascii_alpha((unsigned char)scheme[0]) &&
                            scheme.size() <= 32;
        if (valid_scheme) {
            for (char c : scheme) {
                if (!(is_ascii_alphanumeric((unsigned char)c) || c == '+' || c == '-' || c == '.')) {
                    valid_scheme = false;
                    break;
                }
            }
        }
        if (valid_scheme && !after.empty() && after[0] != ' ')
            return AngleScan{i + 1, i + 1 + end, i + end + 2, ik_simple(InlineTag::Url)};
    }
    if (inner.find(' ') == std::string_view::npos && inner.find('@') != std::string_view::npos &&
        inner.find(':') == std::string_view::npos) {
        return AngleScan{i + 1, i + 1 + end, i + end + 2, ik_simple(InlineTag::Url)};
    }
    bool html = starts_with(inner, "!--") || starts_with(inner, "?") || starts_with(inner, "!") ||
                (starts_with(inner, "/") && inner.size() >= 2 && ascii_alpha((unsigned char)inner[1])) ||
                (!inner.empty() && ascii_alpha((unsigned char)inner[0]));
    if (html) return AngleScan{i, i + end + 2, i + end + 2, ik_simple(InlineTag::Raw)};
    return std::nullopt;
}

std::optional<std::pair<std::string, size_t>> footnote_ref(std::string_view text, size_t i) {
    size_t n = text.size();
    size_t j = i + 2;
    while (j < n && j - i < 202) {
        unsigned char c = (unsigned char)text[j];
        if (c == ']') {
            if (j == i + 2 || (j + 1 < n && text[j + 1] == ':')) return std::nullopt;
            return std::pair<std::string, size_t>{std::string(text.substr(i + 2, j - (i + 2))), j + 1};
        }
        if (ascii_ws(c) || c == '[') return std::nullopt;
        ++j;
    }
    return std::nullopt;
}

std::string normalise_label(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    std::string_view t = trim_unicode(s);
    bool last_space = false;
    size_t i = 0;
    while (i < t.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(t, i, c);
        if (unicode_ws(c)) {
            if (!last_space) out.push_back(' ');
            last_space = true;
        } else {
            out += cp_lower(c);
            last_space = false;
        }
        i += n;
    }
    return out;
}

std::optional<size_t> reference_link_end(std::string_view text, size_t open) {
    size_t n = text.size();
    size_t j = open + 1;
    while (j < n && j - open < 1000) {
        unsigned char c = (unsigned char)text[j];
        if (c == '\\') {
            j += 2;
        } else if (c == ']') {
            return j + 1;
        } else if (c == '[') {
            return std::nullopt;
        } else {
            ++j;
        }
    }
    return std::nullopt;
}

std::optional<size_t> find_closing_quote(std::string_view text, size_t from, char close) {
    size_t i = from;
    while (i < text.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(text, i, c);
        if (c == '\\') {
            i += n;
            if (i < text.size()) {
                char32_t d = 0;
                i += utf8_decode(text, i, d);
            }
            continue;
        }
        if (c == (char32_t)close) return i;
        i += n;
    }
    return std::nullopt;
}

// (destination "title") starting at '('.
std::optional<DestTitle> parse_destination_title(std::string_view text, size_t open) {
    size_t n = text.size();
    size_t j = open + 1;
    while (j < n && ascii_ws((unsigned char)text[j])) ++j;
    std::string url;
    if (j < n && text[j] == '<') {
        size_t start = j + 1;
        size_t k = start;
        while (k < n && text[k] != '>' && text[k] != '\n') ++k;
        if (!(k < n && text[k] == '>')) return std::nullopt;
        url = unescape_markup(text.substr(start, k - start));
        j = k + 1;
    } else {
        size_t start = j;
        size_t depth = 0;
        while (j < n) {
            unsigned char c = (unsigned char)text[j];
            if (c == '\\' && j + 1 < n &&
                is_ascii_punctuation((char32_t)(unsigned char)text[j + 1])) {
                j += 2;
                continue;
            }
            if (ascii_ws(c) && depth == 0) break;
            if (c == '(') depth += 1;
            if (c == ')') {
                if (depth == 0) break;
                depth -= 1;
            }
            ++j;
        }
        if (depth != 0 || (j == start && !(j < n && text[j] == ')'))) return std::nullopt;
        url = unescape_markup(text.substr(start, j - start));
    }
    std::string title;
    size_t k = j;
    size_t ws_start = k;
    while (k < n && ascii_ws((unsigned char)text[k])) ++k;
    if (k > ws_start && k < n && (text[k] == '"' || text[k] == '\'' || text[k] == '(')) {
        char close = text[k] == '"' ? '"' : (text[k] == '\'' ? '\'' : ')');
        auto end = find_closing_quote(text, k + 1, close);
        if (end) {
            std::string t;
            size_t p = k + 1;
            while (p < *end) {
                if (text[p] == '\\' && p + 1 < *end && text[p + 1] == close) {
                    t.push_back(close);
                    p += 2;
                } else {
                    t.push_back(text[p]);
                    ++p;
                }
            }
            title = std::move(t);
            k = *end + 1;
        }
    }
    while (k < n && ascii_ws((unsigned char)text[k])) ++k;
    if (!(k < n && text[k] == ')')) return std::nullopt;
    return DestTitle{LinkTarget::url(std::move(url)), std::move(title), k + 1};
}

void process_emphasis(Run* runs, size_t count, std::vector<InlineSpan>& spans) {
    size_t k = 0;
    while (k < count) {
        if (runs[k].removed || !runs[k].can_close || runs[k].len == 0) {
            ++k;
            continue;
        }
        std::optional<size_t> opener;
        for (size_t jj = k; jj-- > 0;) {
            const Run& o = runs[jj];
            if (o.removed || o.len == 0 || o.ch != runs[k].ch || !o.can_open) continue;
            if ((o.can_close || runs[k].can_open) &&
                (o.orig_len + runs[k].orig_len) % 3 == 0 &&
                !(o.orig_len % 3 == 0 && runs[k].orig_len % 3 == 0))
                continue;
            opener = jj;
            break;
        }
        if (opener) {
            size_t j = *opener;
            bool strong = runs[j].len >= 2 && runs[k].len >= 2;
            InlineTag tag = runs[k].ch == '~' ? InlineTag::Strikethrough
                                              : (strong ? InlineTag::Bold : InlineTag::Italic);
            size_t used = strong ? 2 : 1;
            size_t cs = runs[j].pos + runs[j].len;
            size_t ce = runs[k].pos;
            InlineSpan sp;
            sp.start = (uint32_t)(cs - used);
            sp.end = (uint32_t)(ce + used);
            sp.content_start = (uint32_t)cs;
            sp.content_end = (uint32_t)ce;
            sp.kind = ik_simple(tag);
            spans.push_back(std::move(sp));
            runs[j].len -= used;
            runs[k].len -= used;
            runs[k].pos += used;
            for (size_t r = j + 1; r < k; ++r) runs[r].removed = true;
            if (runs[j].len == 0) runs[j].removed = true;
        } else {
            ++k;
        }
    }
}

size_t close_bracket(std::string_view text, size_t i, std::vector<Bracket>& brackets,
                     std::vector<InlineSpan>& spans, std::vector<Run>& runs,
                     const std::function<bool(std::string_view)>& is_link_defined) {
    if (brackets.empty()) return i + 1;
    Bracket op = brackets.back();
    size_t inner_start = op.pos + (op.image ? 2 : 1);
    size_t n = text.size();
    size_t after = i + 1;

    auto settle_inner = [&]() {
        std::optional<size_t> first;
        for (size_t k = 0; k < runs.size(); ++k) {
            if (runs[k].pos > op.pos) {
                first = k;
                break;
            }
        }
        if (!first) return;
        size_t a = *first;
        std::optional<size_t> last;
        for (size_t k = runs.size(); k-- > 0;) {
            if (runs[k].pos < i) {
                last = k;
                break;
            }
        }
        size_t z = (last && *last >= a) ? *last : a;
        process_emphasis(runs.data() + a, z - a + 1, spans);
        for (size_t k = a; k <= z; ++k) runs[k].removed = true;
    };

    auto succeed = [&](LinkTarget target, std::string alt, size_t end) {
        InlineSpan sp;
        sp.start = (uint32_t)op.pos;
        sp.end = (uint32_t)end;
        sp.content_start = (uint32_t)inner_start;
        sp.content_end = (uint32_t)i;
        if (op.image) {
            sp.kind = ik_image(target.value, std::move(alt));
        } else {
            sp.kind = ik_link(std::move(target));
        }
        spans.push_back(std::move(sp));
    };

    if (after < n && text[after] == '(') {
        auto dt = parse_destination_title(text, after);
        if (dt) {
            std::string alt;
            if (op.image) alt.assign(text.substr(inner_start, i - inner_start));
            succeed(std::move(dt->target), std::move(alt), dt->end);
            brackets.pop_back();
            settle_inner();
            return dt->end;
        }
    }
    if (after < n && text[after] == '[') {
        auto end = reference_link_end(text, after);
        if (end) {
            std::string_view raw = text.substr(after + 1, (*end - 1) - (after + 1));
            std::string_view label_src =
                raw.empty() ? text.substr(inner_start, i - inner_start) : raw;
            std::string norm = normalise_label(label_src);
            if (is_link_defined(norm)) {
                std::string_view trimmed = trim_unicode(norm);
                succeed(LinkTarget::ref(std::string(trimmed)), std::string(), *end);
                brackets.pop_back();
                settle_inner();
                return *end;
            }
        }
    }
    std::string_view inner = text.substr(inner_start, i - inner_start);
    if (inner.find('[') == std::string_view::npos && inner.find(']') == std::string_view::npos) {
        std::string_view label = trim_unicode(inner);
        if (!label.empty() && is_link_defined(normalise_label(label))) {
            succeed(LinkTarget::ref(std::string(label)), std::string(), after);
            brackets.pop_back();
            settle_inner();
            return after;
        }
    }
    brackets.pop_back();
    return i + 1;
}

}  // namespace

namespace detail {

std::optional<std::vector<ImageItem>> image_only(std::string_view text) {
    std::vector<ImageItem> items;
    size_t n = text.size();
    size_t i = 0;
    while (true) {
        while (i < n && unicode_ws((char32_t)(unsigned char)text[i])) ++i;
        if (i >= n) break;
        if (!(i + 1 < n && text[i] == '!' && text[i + 1] == '[')) return std::nullopt;
        size_t close_rel = text.substr(i + 2).find(']');
        if (close_rel == std::string_view::npos) return std::nullopt;
        size_t close = close_rel + i + 2;
        std::string alt(text.substr(i + 2, close - (i + 2)));
        if (!(close + 1 < n && text[close + 1] == '(')) return std::nullopt;
        auto dt = parse_destination_title(text, close + 1);
        if (!dt) return std::nullopt;
        ImageItem item;
        item.src = dt->target.value;
        item.alt = std::move(alt);
        item.title = dt->title;
        items.push_back(std::move(item));
        i = dt->end;
    }
    if (items.empty()) return std::nullopt;
    return items;
}

}  // namespace detail

InlineDoc parse_inline(std::string_view text,
                       const std::function<bool(std::string_view)>& is_link_defined) {
    const unsigned char* b = (const unsigned char*)text.data();
    size_t n = text.size();
    std::vector<InlineSpan> spans;
    std::vector<Run> runs;
    std::vector<Bracket> brackets;

    auto push_span = [&](size_t start, size_t end, size_t cs, size_t ce, InlineKind kind) {
        InlineSpan sp;
        sp.start = (uint32_t)start;
        sp.end = (uint32_t)end;
        sp.content_start = (uint32_t)cs;
        sp.content_end = (uint32_t)ce;
        sp.kind = std::move(kind);
        spans.push_back(std::move(sp));
    };

    size_t i = 0;
    while (i < n) {
        unsigned char c = b[i];
        if (c == '\\' && i + 1 < n && (b[i + 1] == '(' || b[i + 1] == '[')) {
            auto m = scan_bracket_math(text, i);
            if (m) {
                push_span(i, m->end, m->cs, m->ce,
                          ik_math(m->delim, m->delim == MathDelim::Bracket));
                i = m->end;
            } else {
                i += 2;
            }
        } else if (c == '\\' && i + 1 < n && is_ascii_punctuation((char32_t)b[i + 1])) {
            push_span(i, i + 2, i + 1, i + 2, ik_simple(InlineTag::Escape));
            i += 2;
        } else if (c == '`') {
            size_t run = run_len(text, i, '`');
            auto cs = code_span(text, i, run);
            if (cs) {
                push_span(i, std::get<2>(*cs), std::get<0>(*cs), std::get<1>(*cs),
                          ik_simple(InlineTag::Code));
                i = std::get<2>(*cs);
            } else {
                i += run;
            }
        } else if (c == '<') {
            auto a = angle_span(text, i);
            if (a) {
                push_span(i, a->end, a->cs, a->ce, std::move(a->kind));
                i = a->end;
            } else {
                i += 1;
            }
        } else if (c == '!' && i + 1 < n && b[i + 1] == '[') {
            brackets.push_back(Bracket{i, true});
            i += 2;
        } else if (c == '[') {
            if (i + 1 < n && b[i + 1] == '^') {
                auto fr = footnote_ref(text, i);
                if (fr) {
                    push_span(i, fr->second, i, fr->second, ik_footnote_ref(fr->first));
                    i = fr->second;
                    continue;
                }
            }
            brackets.push_back(Bracket{i, false});
            i += 1;
        } else if (c == ']') {
            i = close_bracket(text, i, brackets, spans, runs, is_link_defined);
        } else if (c == '*' || c == '_') {
            size_t len = run_len(text, i, c);
            auto fl = flanking(text, i, len, c == '_');
            Run r;
            r.pos = i;
            r.len = len;
            r.orig_len = len;
            r.ch = c;
            r.can_open = fl.first;
            r.can_close = fl.second;
            r.removed = false;
            runs.push_back(r);
            i += len;
        } else if (c == '~') {
            size_t len = run_len(text, i, '~');
            if (len == 2) {
                bool next_ws = (i + 2 >= n) || ascii_ws(b[i + 2]);
                bool prev_ws = i == 0 || ascii_ws(b[i - 1]);
                Run r;
                r.pos = i;
                r.len = 2;
                r.orig_len = 2;
                r.ch = '~';
                r.can_open = !next_ws;
                r.can_close = !prev_ws;
                r.removed = false;
                runs.push_back(r);
            } else {
                auto sc = script_span(text, i, '~');
                if (sc) {
                    push_span(i, std::get<2>(*sc), std::get<0>(*sc), std::get<1>(*sc),
                              ik_simple(InlineTag::Subscript));
                    i = std::get<2>(*sc);
                    continue;
                }
            }
            i += len;
        } else if (c == '^') {
            auto sc = script_span(text, i, '^');
            if (sc) {
                push_span(i, std::get<2>(*sc), std::get<0>(*sc), std::get<1>(*sc),
                          ik_simple(InlineTag::Superscript));
                i = std::get<2>(*sc);
            } else {
                i += 1;
            }
        } else if (c == '$') {
            size_t len = run_len(text, i, '$');
            auto m = dollar_math(text, i, len);
            if (m) {
                push_span(i, m->end, m->cs, m->ce,
                          ik_math(m->delim, m->delim == MathDelim::DollarDollar));
                i = m->end;
            } else {
                i += len;
            }
        } else {
            i += 1;
            while (i < n && !utf8_is_boundary(text, i)) ++i;
        }
    }

    process_emphasis(runs.data(), runs.size(), spans);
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
        kept.push_back(std::move(s));
    }

    InlineDoc doc;
    doc.text = std::string(text);
    doc.line_starts.push_back(0);
    for (size_t k = 0; k < text.size(); ++k) {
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

}  // namespace macabea::core::parse::markdown
