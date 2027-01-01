// Scribble inline markup: @bold{...}-style text commands, links, inline
// images and math, margin-note anchors, comments, Racket escapes, @|{...}|
// literal groups and the decoded punctuation (---, quotes, @~).

#include "core/parse.h"
#include "core/parse/scribble.h"
#include "core/textutil.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace macabea::core::parse::scribble {

namespace {

using scan::Cmd;
using scan::CmdKind;
using scan::Range;
using scan::Tok;

// Unicode White_Space characters.
bool is_char_ws(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20:
        case 0x85: case 0xA0: case 0x1680:
        case 0x2000: case 0x2001: case 0x2002: case 0x2003: case 0x2004:
        case 0x2005: case 0x2006: case 0x2007: case 0x2008: case 0x2009:
        case 0x200A: case 0x2028: case 0x2029: case 0x202F: case 0x205F:
        case 0x3000:
            return true;
    }
    return false;
}

// Trim Unicode whitespace on both ends.
std::string_view str_trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b) {
        char32_t c = 0;
        size_t n = utf8_decode(s, a, c);
        if (n == 0 || !is_char_ws(c)) break;
        a += n;
    }
    while (b > a) {
        size_t p = utf8_prev_boundary(s, b);
        if (p >= b) break;
        char32_t c = 0;
        utf8_decode(s, p, c);
        if (!is_char_ws(c)) break;
        b = p;
    }
    return s.substr(a, b - a);
}

bool contains_ws(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        if (n == 0) break;
        if (is_char_ws(c)) return true;
        i += n;
    }
    return false;
}

std::optional<size_t> parse_usize(std::string_view s) {
    if (s.empty()) return std::nullopt;
    size_t i = 0;
    if (s[0] == '+') i = 1;
    if (i >= s.size()) return std::nullopt;
    size_t value = 0;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c < '0' || c > '9') return std::nullopt;
        size_t d = (size_t)(c - '0');
        if (value > (SIZE_MAX - d) / 10) return std::nullopt;
        value = value * 10 + d;
    }
    return value;
}

struct InlineParser {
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

    // The character before byte offset i, when i is a character boundary.
    std::optional<char32_t> prev_char(size_t i) const {
        if (i > s.size() || !utf8_is_boundary(s, i)) return std::nullopt;
        if (i == 0) return std::nullopt;
        size_t p = utf8_prev_boundary(s, i);
        char32_t c = 0;
        utf8_decode(s, p, c);
        return c;
    }

    // Advance over one character and return the new position.
    size_t step(size_t i) const {
        if (i >= s.size() || !utf8_is_boundary(s, i)) return i + 1;
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        return i + (n == 0 ? 1 : n);
    }

    std::string first_string(const std::vector<Tok>& toks) const {
        for (const auto& t : toks) {
            if (t.kind == scan::TokKind::Str) return t.text;
        }
        return {};
    }

    void scan(size_t from, size_t to, uint32_t depth) {
        if (to > s.size()) to = s.size();
        size_t i = from;
        while (i < to) {
            unsigned char c = (unsigned char)s[i];
            if (c == '@') {
                auto cmd = scan::command_at(s, i, depth);
                if (cmd && cmd->end <= to) {
                    i = command(*cmd, depth);
                } else {
                    i = step(i);
                }
            } else if (c == '-' && i + 1 < s.size() && s[i + 1] == '-') {
                size_t run = 0;
                while (i + run < to && s[i + run] == '-') ++run;
                size_t take = run >= 3 ? 3 : 2;
                push(i, i + take, i, i,
                     ik_text(InlineTag::Symbol, take == 3 ? "\xE2\x80\x94" : "\xE2\x80\x93"));
                i += take;
            } else if (c == 0x60 && i + 1 < s.size() && s[i + 1] == 0x60) {
                push(i, i + 2, i, i, ik_text(InlineTag::Symbol, "\xE2\x80\x9C"));
                i += 2;
            } else if (c == '\'' && i + 1 < s.size() && s[i + 1] == '\'') {
                push(i, i + 2, i, i, ik_text(InlineTag::Symbol, "\xE2\x80\x9D"));
                i += 2;
            } else if (c == '"' || c == '\'') {
                bool open = true;
                auto prev = prev_char(i);
                if (prev) {
                    char32_t p = *prev;
                    open = is_char_ws(p) || p == '(' || p == '[' || p == '{' || p == 0x2014 || p == 0x2013;
                }
                const char* decoded;
                if (c == '"') {
                    decoded = open ? "\xE2\x80\x9C" : "\xE2\x80\x9D";
                } else {
                    decoded = open ? "\xE2\x80\x98" : "\xE2\x80\x99";
                }
                push(i, i + 1, i, i, ik_text(InlineTag::Symbol, decoded));
                ++i;
            } else {
                i = step(i);
            }
        }
    }

    size_t command(const Cmd& cmd, uint32_t depth) {
        std::string name(cmd.name(s));
        std::optional<Range> body = cmd.body;
        std::vector<Tok> opts_toks;
        if (cmd.opts) opts_toks = scan::racket_tokens(s, *cmd.opts);
        enum class Content { Text, Verbatim, None };
        Content content = Content::Text;
        InlineKind kind;
        if (cmd.kind == CmdKind::LineComment || cmd.kind == CmdKind::BlockComment ||
            cmd.kind == CmdKind::Racket) {
            content = Content::None;
            kind = ik_simple(InlineTag::Raw);
        } else if (name.empty()) {
            // `@|{...}|`: literal text.
            content = Content::Verbatim;
            kind = ik_simple(InlineTag::Plain);
        } else if (name == "bold") {
            kind = ik_simple(InlineTag::Bold);
        } else if (name == "italic" || name == "emph") {
            kind = ik_simple(InlineTag::Italic);
        } else if (name == "tt" || name == "literal" || name == "code") {
            content = Content::Verbatim;
            kind = ik_simple(InlineTag::Code);
        } else if (name == "subscript") {
            kind = ik_simple(InlineTag::Subscript);
        } else if (name == "superscript") {
            kind = ik_simple(InlineTag::Superscript);
        } else if (name == "underline") {
            kind = ik_simple(InlineTag::Underline);
        } else if (name == "hyperlink") {
            kind = ik_link(LinkTarget::url(first_string(opts_toks)));
        } else if (name == "url") {
            // The address itself is the visible text.
            if (!opts_toks.empty() && opts_toks[0].kind == scan::TokKind::Str) {
                Range r = opts_toks[0].range;
                push(cmd.start, cmd.end, r.start, r.end, ik_simple(InlineTag::Url));
                return cmd.end;
            }
            content = Content::None;
            kind = ik_simple(InlineTag::Raw);
        } else if (name == "secref" || name == "seclink" || name == "elemref" ||
                   name == "other-doc") {
            std::string tag = first_string(opts_toks);
            if (name == "seclink") {
                kind = ik_link(LinkTarget::ref(std::move(tag)));
            } else {
                content = Content::None;
                kind = ik_text(InlineTag::Command, name);
            }
        } else if (name == "image") {
            content = Content::Verbatim;
            std::string src = first_string(opts_toks);
            std::string alt(str_trim(cmd.body_text(s)));
            if (src.empty() && !alt.empty() && !contains_ws(alt)) {
                src = std::move(alt);
                alt.clear();
            }
            kind = ik_image(std::move(src), std::move(alt));
        } else if (name == "math") {
            kind = ik_math(MathDelim::Scribble, false);
        } else if (name == "equation" || name == "align" || name == "equation*" ||
                   name == "align*") {
            kind = ik_math(MathDelim::Scribble, true);
        } else if (name == "margin-note" || name == "margin-note*" || name == "footnote") {
            bool has_option = false;
            bool on = false;
            for (const auto& t : opts_toks) {
                if (t.is_atom("#:footnote?")) has_option = true;
                if (t.is_atom("#t") || t.is_atom("#true")) on = true;
            }
            std::string cmd_name;
            if (name == "footnote") cmd_name = "footnote";
            else if (name == "margin-note*") cmd_name = "margin-note*";
            else cmd_name = "margin-note";
            NoteRef nr;
            nr.command = cmd_name;
            nr.footnote = cmd_name == "footnote" || (has_option && on);
            nr.has_footnote_option = has_option;
            kind = ik_note(std::move(nr));
        } else if (name == "~") {
            content = Content::None;
            kind = ik_text(InlineTag::Symbol, "\xC2\xA0");
        } else if (name == "-~-") {
            content = Content::None;
            kind = ik_text(InlineTag::Symbol, "\xE2\x80\x91");
        } else if (name == "?-") {
            content = Content::None;
            kind = ik_text(InlineTag::Symbol, "\xC2\xAD");
        } else if (name == "._" || name == ".__") {
            content = Content::None;
            kind = ik_text(InlineTag::Symbol, ".");
        } else if (name == "linebreak") {
            content = Content::None;
            kind = ik_text(InlineTag::Symbol, "\n");
        } else if (name == "hspace") {
            content = Content::None;
            std::string_view arg;
            if (!opts_toks.empty()) {
                const Tok& t = opts_toks[0];
                if (t.kind == scan::TokKind::Atom) {
                    arg = t.text;
                    while (!arg.empty() && arg.front() == '\'') arg.remove_prefix(1);
                } else if (t.kind == scan::TokKind::Str) {
                    arg = t.text;
                }
            }
            size_t n = 1;
            if (auto v = parse_usize(arg)) n = *v;
            if (n < 1) n = 1;
            if (n > 64) n = 64;
            kind = ik_text(InlineTag::Symbol, std::string(n, ' '));
        } else {
            kind = ik_text(InlineTag::Command, name);
        }

        size_t cs = cmd.start;
        size_t ce = cmd.start;
        bool has_nonempty_body = body.has_value() && body->end > body->start;
        if ((content == Content::Text || content == Content::Verbatim) && has_nonempty_body) {
            cs = body->start;
            ce = body->end;
        } else if (content == Content::Text) {
            Range v = cmd.visible(s);
            cs = v.start;
            ce = v.end;
        }
        push(cmd.start, cmd.end, cs, ce, std::move(kind));
        if (content == Content::Text && body.has_value()) {
            scan(cs, ce, depth + 1);
        }
        return cmd.end;
    }
};

}  // namespace

InlineDoc parse_inline(std::string_view text, const DocDefs&) {
    InlineParser p;
    p.s = text;
    p.scan(0, text.size(), 0);
    std::stable_sort(p.spans.begin(), p.spans.end(),
                     [](const InlineSpan& a, const InlineSpan& b) {
                         if (a.start != b.start) return a.start < b.start;
                         return a.end > b.end;
                     });
    InlineDoc doc;
    doc.text = std::string(text);
    doc.line_starts.push_back(0);
    for (size_t k = 0; k < text.size(); ++k) {
        if (text[k] == '\n') doc.line_starts.push_back((uint32_t)(k + 1));
    }
    uint32_t objects = 0;
    for (const auto& sp : p.spans) {
        if (sp.kind.tag == InlineTag::Math || sp.kind.tag == InlineTag::Image) ++objects;
    }
    doc.spans = std::move(p.spans);
    doc.object_count = objects;
    return doc;
}

}  // namespace macabea::core::parse::scribble
