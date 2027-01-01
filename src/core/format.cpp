#include "core/format.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/model.h"
#include "core/textutil.h"

namespace macabea::core {
namespace {

// ---------------------------------------------------------------------------
// Character helpers

// Unicode White_Space.
bool is_unicode_whitespace(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

// The character at byte offset i, when i is a character boundary.
std::optional<char32_t> char_after(std::string_view s, size_t i) {
    if (i >= s.size() || !utf8_is_boundary(s, i)) return std::nullopt;
    char32_t c = 0;
    utf8_decode(s, i, c);
    return c;
}

// The character right before byte offset i, when i is a character boundary.
std::optional<char32_t> char_before(std::string_view s, size_t i) {
    if (i == 0 || i > s.size() || !utf8_is_boundary(s, i)) return std::nullopt;
    size_t p = utf8_prev_boundary(s, i);
    char32_t c = 0;
    utf8_decode(s, p, c);
    return c;
}

// reST's own rule, by which files are written: inline markup starts at the
// beginning, after whitespace or after one of - : ' " < [ { / (, and ends at
// the end, before whitespace or before one of - . , : ; ! ? \ ) ] } > /.
// The same rule as parse::markdown::inline::{can_open_markup,
// can_close_markup}; those helpers are private to parse/rest_inline.cpp,
// so equivalent local copies live here.
bool can_open_markup(std::string_view s, size_t i) {
    auto c = char_before(s, i);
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
    auto c = char_after(s, j);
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

// Trim Unicode whitespace from the end or the start.
std::string_view trim_end_ws(std::string_view s) {
    size_t b = s.size();
    while (b > 0) {
        size_t p = utf8_prev_boundary(s, b);
        char32_t c = 0;
        utf8_decode(s, p, c);
        if (!is_unicode_whitespace(c)) break;
        b = p;
    }
    return s.substr(0, b);
}

std::string_view trim_start_ws(std::string_view s) {
    size_t a = 0;
    while (a < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, a, c);
        if (n == 0 || !is_unicode_whitespace(c)) break;
        a += n;
    }
    return s.substr(a);
}

// ---------------------------------------------------------------------------
// Format facts

// The characters the format's marker is made of in the language, when it has
// one that must stand apart from a word.
std::optional<char> marker(Format format, DocLang lang) {
    if (lang == DocLang::AsciiDoc && format == Format::Bold) return '*';
    if (lang == DocLang::AsciiDoc && format == Format::Italic) return '_';
    return std::nullopt;
}

bool applies_to(Format format, const InlineKind& kind) {
    switch (format) {
        case Format::Bold: return kind.tag == InlineTag::Bold;
        case Format::Italic: return kind.tag == InlineTag::Italic;
        case Format::Strikethrough: return kind.tag == InlineTag::Strikethrough;
        case Format::Code: return kind.tag == InlineTag::Code;
        case Format::Link: return kind.tag == InlineTag::Link;
        case Format::Underline: return kind.tag == InlineTag::Underline;
        case Format::Subscript: return kind.tag == InlineTag::Subscript;
        case Format::Superscript: return kind.tag == InlineTag::Superscript;
    }
    return false;
}

// Whether a span's content is not prose, so that markup inside it would be
// taken literally (code) or is the source of something else (math, an image,
// a footnote mark).
bool verbatim(const InlineKind& kind) {
    switch (kind.tag) {
        case InlineTag::Bold:
        case InlineTag::Italic:
        case InlineTag::Strikethrough:
        case InlineTag::Underline:
        case InlineTag::Subscript:
        case InlineTag::Superscript:
        case InlineTag::Link:
            return false;
        default:
            return true;
    }
}

struct Bounds {
    size_t start;
    size_t cs;
    size_t ce;
    size_t end;
};

Bounds bounds(const InlineSpan& s) {
    return Bounds{(size_t)s.start, (size_t)s.content_start, (size_t)s.content_end, (size_t)s.end};
}

// The delimiters the format is written with. content is the text they will
// enclose (empty when an empty pair is inserted).
std::pair<std::string, std::string> delimiters(DocLang lang, Format format, std::string_view content) {
    switch (lang) {
        case DocLang::Markdown:
            switch (format) {
                case Format::Bold: return {"**", "**"};
                case Format::Italic: return {"*", "*"};
                case Format::Strikethrough: return {"~~", "~~"};
                case Format::Code: {
                    // A run one backtick longer than any inside, padded when
                    // the text itself starts or ends with one.
                    size_t longest = 0;
                    size_t run = 0;
                    for (char c : content) {
                        if (c == '`') {
                            ++run;
                            if (run > longest) longest = run;
                        } else {
                            run = 0;
                        }
                    }
                    std::string ticks(longest + 1, '`');
                    if (!content.empty() && (content.front() == '`' || content.back() == '`')) {
                        return {ticks + " ", " " + ticks};
                    }
                    return {ticks, ticks};
                }
                case Format::Link: return {"[", "]()"};
                case Format::Subscript: return {"~", "~"};
                case Format::Superscript: return {"^", "^"};
                case Format::Underline: break;
            }
            break;
        case DocLang::Rest:
            switch (format) {
                case Format::Bold: return {"**", "**"};
                case Format::Italic: return {"*", "*"};
                case Format::Strikethrough: return {":strike:`", "`"};
                case Format::Code: return {"``", "``"};
                case Format::Link: return {"`", " <>`_"};
                case Format::Underline: return {":underline:`", "`"};
                case Format::Subscript: return {":sub:`", "`"};
                case Format::Superscript: return {":sup:`", "`"};
            }
            break;
        case DocLang::Scribble:
            switch (format) {
                case Format::Bold: return {"@bold{", "}"};
                case Format::Italic: return {"@italic{", "}"};
                case Format::Code: return {"@tt{", "}"};
                case Format::Link: return {"@hyperlink[]{", "}"};
                case Format::Underline: return {"@underline{", "}"};
                case Format::Subscript: return {"@subscript{", "}"};
                case Format::Superscript: return {"@superscript{", "}"};
                case Format::Strikethrough: break;
            }
            break;
        case DocLang::AsciiDoc:
            switch (format) {
                case Format::Bold: return {"*", "*"};
                case Format::Italic: return {"_", "_"};
                case Format::Strikethrough: return {"[line-through]#", "#"};
                case Format::Code: return {"`", "`"};
                case Format::Link: return {"link:[", "]"};
                case Format::Underline: return {"[underline]#", "#"};
                case Format::Subscript: return {"~", "~"};
                case Format::Superscript: return {"^", "^"};
            }
            break;
    }
    return {"", ""};  // unreachable: the format has no markup in the language
}

// Whether a character is a word's character: letters, digits and the marks
// that join them (a doubled marker is needed inside a word for AsciiDoc's
// constrained emphasis).
bool word_char(std::optional<char32_t> c) {
    return c.has_value() && (is_word_char(*c) || is_cjk(*c));
}

// Where the caret goes in a link just written: on its empty address. The
// address is part of the closing delimiter in Markdown and reST, an option
// of the opening one in Scribble. start and end bound the text the link
// wraps; empty tells whether an empty pair was inserted at start.
Edge link_caret(DocLang lang, size_t start, size_t end, bool empty) {
    size_t at = start;
    std::ptrdiff_t extra = 0;
    switch (lang) {
        case DocLang::Markdown:
            // "[" + text + "]()": caret between "(" and ")".
            if (empty) { at = start; extra = 2 - 4; }
            else { at = end; extra = 2 - 3; }
            break;
        case DocLang::Rest:
            // "`" + text + " <>`_": caret between "<" and ">".
            if (empty) { at = start; extra = 3 - 6; }
            else { at = end; extra = 2 - 5; }
            break;
        case DocLang::Scribble:
            // "@hyperlink[]{" + text + "}": caret between "[" and "]".
            if (empty) { at = start; extra = 11 - 14; }
            else { at = start; extra = 11 - 13; }
            break;
        case DocLang::AsciiDoc:
            // "link:[" + text + "]": caret between ":" and "[".
            if (empty) { at = start; extra = 5 - 7; }
            else { at = start; extra = 5 - 6; }
            break;
    }
    return Edge{at, Bias::After, extra};
}

// ---------------------------------------------------------------------------
// Selection geometry

size_t floor_pos(std::string_view text, size_t at) {
    at = std::min(at, text.size());
    while (!utf8_is_boundary(text, at)) --at;
    return at;
}

// Move selection edges that sit inside the format's delimiters out to the
// text, and trim the whitespace at the ends of the selection.
std::pair<size_t, size_t> trimmed(std::string_view text, size_t a, size_t b) {
    while (a < b) {
        char32_t c = 0;
        size_t n = utf8_decode(text, a, c);
        if (n == 0 || !is_unicode_whitespace(c)) break;
        a += n;
    }
    while (a < b) {
        size_t p = utf8_prev_boundary(text, b);
        char32_t c = 0;
        utf8_decode(text, p, c);
        if (!is_unicode_whitespace(c)) break;
        b = p;
    }
    return {a, b};
}

std::pair<size_t, size_t> normalise(std::string_view text, const std::vector<const InlineSpan*>& spans,
                                    size_t a, size_t b) {
    auto t = trimmed(text, a, b);
    a = t.first;
    b = t.second;
    for (const InlineSpan* s : spans) {
        Bounds bd = bounds(*s);
        auto adjust = [&](size_t& p) {
            if (bd.start <= p && p < bd.cs) {
                p = bd.cs;
            } else if (bd.ce <= p && p <= bd.end) {
                p = bd.ce;
            }
        };
        adjust(a);
        adjust(b);
    }
    return trimmed(text, a, b);
}

// The spans of the format whose content meets a..b, in order.
std::vector<const InlineSpan*> hits(const std::vector<const InlineSpan*>& spans, size_t a, size_t b) {
    std::vector<const InlineSpan*> out;
    for (const InlineSpan* s : spans) {
        size_t cs = (size_t)s->content_start;
        size_t ce = (size_t)s->content_end;
        if (cs < ce && cs <= b && a <= ce) out.push_back(s);
    }
    return out;
}

// Whether the format's spans cover a..b without gaps.
bool covered(const std::vector<const InlineSpan*>& hits, size_t a, size_t b) {
    size_t pos = a;
    for (const InlineSpan* s : hits) {
        size_t cs = (size_t)s->content_start;
        if (cs > pos) return false;
        pos = std::max(pos, (size_t)s->content_end);
        if (pos >= b) return true;
    }
    return false;
}

// The innermost span of the format whose content holds the position.
const InlineSpan* enclosing(const std::vector<const InlineSpan*>& spans, size_t at) {
    const InlineSpan* best = nullptr;
    for (const InlineSpan* s : spans) {
        if (s->content_start < s->content_end && (size_t)s->content_start <= at &&
            at <= (size_t)s->content_end) {
            // Spans are nested or disjoint: the latest start is the innermost.
            if (!best || s->start >= best->start) best = s;
        }
    }
    return best;
}

// An empty pair at at, the caret between the delimiters.
Change pair(DocLang lang, Format format, size_t at) {
    auto delim = delimiters(lang, format, "");
    const std::string& open = delim.first;
    const std::string& close = delim.second;
    Edge caret;
    if (format == Format::Link) {
        caret = link_caret(lang, at, at, true);
    } else {
        caret = Edge{at, Bias::After, -(std::ptrdiff_t)close.size()};
    }
    Change change;
    change.ops.push_back({Range{at, at}, open + close});
    change.selection = {caret, caret};
    return change;
}

// Take the format off a..b: each span is cut, and the parts of its content
// outside the selection keep their markup with delimiters of their own.
// Whitespace next to the cut stays out of the markup.
Change remove(const std::vector<const InlineSpan*>& hits, size_t a, size_t b, std::string_view text) {
    Change change;
    change.ops.reserve(hits.size() * 2);
    for (const InlineSpan* sp : hits) {
        Bounds bd = bounds(*sp);
        std::string_view open = text.substr(bd.start, bd.cs - bd.start);
        std::string_view close = text.substr(bd.ce, bd.end - bd.ce);
        std::string before;
        if (bd.cs < a) {
            std::string_view part = text.substr(bd.cs, a - bd.cs);
            std::string_view inner = trim_end_ws(part);
            if (!inner.empty()) {
                before.append(open);
                before.append(inner);
                before.append(close);
            }
            before.append(part.substr(inner.size()));
        }
        change.ops.push_back({Range{bd.start, std::max(a, bd.cs)}, std::move(before)});
        std::string after;
        if (bd.ce > b) {
            std::string_view part = text.substr(b, bd.ce - b);
            std::string_view inner = trim_start_ws(part);
            after.append(part.substr(0, part.size() - inner.size()));
            if (!inner.empty()) {
                after.append(open);
                after.append(inner);
                after.append(close);
            }
        }
        change.ops.push_back({Range{std::min(b, bd.ce), bd.end}, std::move(after)});
    }
    change.selection = {Edge{a, Bias::After, 0}, Edge{b, Bias::Before, 0}};
    return change;
}

// Put the format on all of a..b. Spans of the same kind that meet the
// selection are merged into the new one: their delimiters inside it go, so
// no markup ever nests in itself.
Change wrap(const std::vector<const InlineSpan*>& hits, size_t a, size_t b, std::string_view text,
            DocLang lang, Format format) {
    auto delim = delimiters(lang, format, text.substr(a, b - a));
    // A span reaching past an end of the selection provides its delimiter.
    bool left = false;
    bool right = false;
    for (const InlineSpan* s : hits) {
        if ((size_t)s->content_start < a) left = true;
        if ((size_t)s->content_end > b) right = true;
    }
    Change change;
    change.ops.reserve(hits.size() + 2);
    for (const InlineSpan* sp : hits) {
        Bounds bd = bounds(*sp);
        if (bd.cs >= a) change.ops.push_back({Range{bd.start, bd.cs}, ""});
        if (bd.ce <= b) change.ops.push_back({Range{bd.ce, bd.end}, ""});
    }
    std::string first = delim.first;
    std::string last = delim.second;
    if (auto ch = marker(format, lang)) {
        // AsciiDoc's single markers count only at word boundaries; inside a
        // word (H*2*O) the doubled ones are written.
        // The opening marker needs a word's end before it, the closing one a
        // word's start after it.
        if (word_char(char_before(text, a))) first.insert(first.begin(), *ch);
        if (word_char(char_after(text, b))) last.push_back(*ch);
    }
    if (lang == DocLang::Rest) {
        // Inline markup must stand apart from the text around it; an escaped
        // space glues it to a neighbouring word.
        if (!left && !can_open_markup(text, a)) first.insert(0, "\\ ");
        if (!right && !can_close_markup(text, b)) last.append("\\ ");
    }
    if (!left) change.ops.push_back({Range{a, a}, first});
    if (!right) change.ops.push_back({Range{b, b}, last});
    std::stable_sort(change.ops.begin(), change.ops.end(),
                     [](const std::pair<Range, std::string>& x, const std::pair<Range, std::string>& y) {
                         return x.first.start < y.first.start;
                     });
    if (format == Format::Link) {
        Edge caret = link_caret(lang, a, b, false);
        change.selection = {caret, caret};
    } else {
        change.selection = {Edge{a, left ? Bias::Before : Bias::After, 0}, Edge{b, Bias::Before, 0}};
    }
    return change;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API

std::optional<Range> word_at(std::string_view text, size_t at) {
    auto before = char_before(text, at);
    auto after = char_after(text, at);
    if (before && is_cjk(*before)) {
        return Range{utf8_prev_boundary(text, at), at};
    }
    if (after && is_cjk(*after)) {
        char32_t c = 0;
        size_t n = utf8_decode(text, at, c);
        return Range{at, at + n};
    }
    size_t start = at;
    while (auto c = char_before(text, start)) {
        if (!is_word_char(*c)) break;
        start = utf8_prev_boundary(text, start);
    }
    size_t end = at;
    while (auto c = char_after(text, end)) {
        if (!is_word_char(*c)) break;
        char32_t decoded = 0;
        size_t n = utf8_decode(text, end, decoded);
        if (n == 0) break;
        end += n;
    }
    if (start < end) return Range{start, end};
    return std::nullopt;
}

bool is_set(const InlineDoc& inline_doc, Range sel, Format format) {
    std::string_view text = inline_doc.text;
    std::vector<const InlineSpan*> spans;
    spans.reserve(inline_doc.spans.size());
    for (const InlineSpan& s : inline_doc.spans) {
        if (applies_to(format, s.kind)) spans.push_back(&s);
    }
    auto norm = normalise(text, spans, floor_pos(text, std::min(sel.start, sel.end)),
                          floor_pos(text, std::max(sel.start, sel.end)));
    size_t a = norm.first;
    size_t b = norm.second;
    if (a == b) return enclosing(spans, a) != nullptr;
    return covered(hits(spans, a, b), a, b);
}

std::optional<Change> toggle(const InlineDoc& inline_doc, Range sel, DocLang lang, Format format) {
    if (!supported(format, lang)) return std::nullopt;
    std::string_view text = inline_doc.text;
    size_t lo = floor_pos(text, std::min(sel.start, sel.end));
    size_t hi = floor_pos(text, std::max(sel.start, sel.end));
    bool empty = lo == hi;
    bool spaces = false;
    if (!empty) {
        spaces = true;
        for (size_t i = lo; i < hi;) {
            char32_t c = 0;
            size_t n = utf8_decode(text, i, c);
            if (n == 0 || !is_unicode_whitespace(c)) {
                spaces = false;
                break;
            }
            i += n;
        }
    }
    std::vector<const InlineSpan*> spans;
    spans.reserve(inline_doc.spans.size());
    for (const InlineSpan& s : inline_doc.spans) {
        if (applies_to(format, s.kind)) spans.push_back(&s);
    }
    auto norm = normalise(text, spans, lo, hi);
    size_t a = norm.first;
    size_t b = norm.second;
    if (a > b) {
        // Nothing but the format's own markers were selected.
        return std::nullopt;
    }

    if (a == b) {
        if (!empty) {
            // Only whitespace was selected.
            if (spaces) return pair(lang, format, a);
            return std::nullopt;
        }
        // Inside something that is not prose, or in the markers of another
        // style: nothing to format.
        bool foreign = false;
        for (const InlineSpan& s : inline_doc.spans) {
            Bounds bd = bounds(s);
            if (!applies_to(format, s.kind) && verbatim(s.kind)) {
                if (bd.start <= a && a < bd.end) {
                    foreign = true;
                    break;
                }
            } else if ((bd.start < a && a < bd.cs) || (bd.ce < a && a < bd.end)) {
                foreign = true;
                break;
            }
        }
        if (foreign) return std::nullopt;
        if (auto word = word_at(text, a)) {
            a = word->start;
            b = word->end;
        } else if (const InlineSpan* s = enclosing(spans, a)) {
            // Between words, inside the format's markup: the whole span.
            a = (size_t)s->content_start;
            b = (size_t)s->content_end;
        } else {
            return pair(lang, format, a);
        }
        auto norm2 = normalise(text, spans, a, b);
        a = norm2.first;
        b = norm2.second;
    }
    for (const InlineSpan& s : inline_doc.spans) {
        if (!applies_to(format, s.kind) && verbatim(s.kind) && (size_t)s.start <= a &&
            b <= (size_t)s.end) {
            return std::nullopt;
        }
    }
    auto h = hits(spans, a, b);
    if (covered(h, a, b)) return remove(h, a, b, text);
    return wrap(h, a, b, text, lang, format);
}

std::pair<std::string, Range> apply(std::string_view text, const Change& change) {
    std::string out;
    out.reserve(text.size() + 16);
    size_t pos = 0;
    for (const auto& [range, rep] : change.ops) {
        if (range.start > pos && pos <= text.size()) {
            out.append(text.substr(pos, std::min(range.start, text.size()) - pos));
        }
        out.append(rep);
        pos = range.end;
    }
    if (pos < text.size()) out.append(text.substr(pos));
    size_t sel_start = map(text.size(), change.ops, change.selection.first);
    size_t sel_end = map(text.size(), change.ops, change.selection.second);
    return {std::move(out), Range{sel_start, sel_end}};
}

size_t map(size_t len, const std::vector<std::pair<Range, std::string>>& ops, const Edge& edge) {
    std::ptrdiff_t shift = 0;
    for (const auto& [range, rep] : ops) {
        if (range.end < edge.at ||
            (range.end == edge.at && (!range.is_empty() || edge.bias == Bias::After))) {
            shift += (std::ptrdiff_t)rep.size() - (std::ptrdiff_t)range.len();
        }
    }
    std::ptrdiff_t total = (std::ptrdiff_t)len;
    for (const auto& [range, rep] : ops) {
        total += (std::ptrdiff_t)rep.size() - (std::ptrdiff_t)range.len();
    }
    std::ptrdiff_t pos = (std::ptrdiff_t)std::min(edge.at, len) + shift + edge.extra;
    if (total < 0) total = 0;
    if (pos < 0) pos = 0;
    if (pos > total) pos = total;
    return (size_t)pos;
}

}  // namespace macabea::core
