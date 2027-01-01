#include "test_util.h"

#include <array>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/format.h"
#include "core/inline.h"
#include "core/model.h"

using namespace macabea::core;

namespace {

constexpr DocLang MD = DocLang::Markdown;
constexpr DocLang RST = DocLang::Rest;
constexpr DocLang SCRB = DocLang::Scribble;
constexpr DocLang ADOC = DocLang::AsciiDoc;

// ---------------------------------------------------------------------------
// Helpers

const char* format_name(Format f) {
    switch (f) {
        case Format::Bold: return "Bold";
        case Format::Italic: return "Italic";
        case Format::Strikethrough: return "Strikethrough";
        case Format::Code: return "Code";
        case Format::Link: return "Link";
        case Format::Underline: return "Underline";
        case Format::Subscript: return "Subscript";
        case Format::Superscript: return "Superscript";
    }
    return "?";
}

// Debug-style quoting for a string literal (covers the ASCII URLs and labels in tests).
std::string debug_string(std::string_view s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    char buf[16];
                    std::snprintf(buf, sizeof(buf), "\\u{%x}", (unsigned)c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    out.push_back('"');
    return out;
}

std::string link_target_debug(const LinkTarget& t) {
    return (t.is_ref ? "Ref(" : "Url(") + debug_string(t.value) + ")";
}

// Debug-style rendering of InlineKind, as far as the tests read it.
std::string kind_debug(const InlineKind& kind) {
    switch (kind.tag) {
        case InlineTag::Bold: return "Bold";
        case InlineTag::Italic: return "Italic";
        case InlineTag::Strikethrough: return "Strikethrough";
        case InlineTag::Underline: return "Underline";
        case InlineTag::Code: return "Code";
        case InlineTag::Subscript: return "Subscript";
        case InlineTag::Superscript: return "Superscript";
        case InlineTag::Math: {
            const char* delim = "Dollar";
            switch (kind.delim) {
                case MathDelim::Dollar: delim = "Dollar"; break;
                case MathDelim::DollarDollar: delim = "DollarDollar"; break;
                case MathDelim::Paren: delim = "Paren"; break;
                case MathDelim::Bracket: delim = "Bracket"; break;
                case MathDelim::Directive: delim = "Directive"; break;
                case MathDelim::Role: delim = "Role"; break;
                case MathDelim::Scribble: delim = "Scribble"; break;
                case MathDelim::LatexMath: delim = "LatexMath"; break;
            }
            return std::string("Math { delim: ") + delim +
                   ", display: " + (kind.display ? "true" : "false") + " }";
        }
        case InlineTag::Link: return "Link(" + link_target_debug(kind.target) + ")";
        case InlineTag::Image:
            return "Image { src: " + debug_string(kind.src) + ", alt: " + debug_string(kind.alt) + " }";
        case InlineTag::FootnoteRef:
            return "FootnoteRef { label: " + debug_string(kind.label) + " }";
        case InlineTag::Url: return "Url";
        case InlineTag::Note:
            return "Note(NoteRef { command: " + debug_string(kind.note.command) +
                   ", footnote: " + (kind.note.footnote ? "true" : "false") +
                   ", has_footnote_option: " + (kind.note.has_footnote_option ? "true" : "false") +
                   " })";
        case InlineTag::Command: return "Command(" + debug_string(kind.text) + ")";
        case InlineTag::Symbol: return "Symbol(" + debug_string(kind.text) + ")";
        case InlineTag::Plain: return "Plain";
        case InlineTag::Raw: return "Raw";
        case InlineTag::Escape: return "Escape";
    }
    return "?";
}

std::vector<std::string> strs(std::initializer_list<std::string> xs) {
    return std::vector<std::string>(xs);
}

std::optional<Change> toggle_of(DocLang lang, std::string_view text, Range sel, Format format) {
    auto inline_doc = parse_inline_doc(lang, text, DocDefs{});
    return toggle(*inline_doc, sel, lang, format);
}

/// The text after the command, with the selection between `«` and `»`
/// (a caret is a `|`).
std::string run(DocLang lang, std::string_view text, Range sel, Format format) {
    auto inline_doc = parse_inline_doc(lang, text, DocDefs{});
    auto change = toggle(*inline_doc, sel, lang, format);
    if (!change) {
        ::testutil::fail(__FILE__, __LINE__, std::string("toggle refused: ") + format_name(format) +
                                             " in \"" + std::string(text) + "\"");
        return std::string();
    }
    auto result = macabea::core::apply(text, *change);
    const std::string& out = result.first;
    Range next = result.second;
    if (next.is_empty()) {
        return out.substr(0, next.start) + "|" + out.substr(next.start);
    }
    return out.substr(0, next.start) + "«" + out.substr(next.start, next.end - next.start) + "»" +
           out.substr(next.end);
}

/// The text styles a text parses into.
std::vector<std::string> parses(DocLang lang, std::string_view text) {
    auto inline_doc = parse_inline_doc(lang, text, DocDefs{});
    std::vector<std::string> out;
    for (const InlineSpan& s : inline_doc->spans) {
        if (s.kind.tag == InlineTag::Escape) continue;
        std::string content =
            inline_doc->text.substr(s.content_start, s.content_end - s.content_start);
        out.push_back(kind_debug(s.kind) + "`" + content + "`");
    }
    return out;
}

bool set(DocLang lang, std::string_view text, Range sel, Format format) {
    auto inline_doc = parse_inline_doc(lang, text, DocDefs{});
    return is_set(*inline_doc, sel, format);
}

std::string strip_marks(std::string s) {
    for (const char* mark : {"«", "»"}) {
        std::string m(mark);
        size_t pos = 0;
        while ((pos = s.find(m, pos)) != std::string::npos) s.erase(pos, m.size());
    }
    return s;
}

// ---------------------------------------------------------------------------
// Formatting tests

// ----- Markdown -------------------------------------------------------

static void a_word_at_the_caret_gains_and_loses_the_format() {
    T_EQ(run(MD, "hello world", Range{1, 1}, Format::Bold), std::string("**«hello»** world"));
    T_EQ(run(MD, "**hello** world", Range{3, 3}, Format::Bold), std::string("«hello» world"));
    T_EQ(run(MD, "**hello** world", Range{10, 10}, Format::Bold),
         std::string("**hello** **«world»**"));
    T_EQ(run(MD, "plain *emph* text", Range{7, 7}, Format::Italic), std::string("plain «emph» text"));
    // The caret is in the markers themselves.
    T_EQ(run(MD, "**hello** world", Range{1, 1}, Format::Bold), std::string("«hello» world"));
    T_EQ(run(MD, "hello _world_", Range{7, 7}, Format::Italic), std::string("hello «world»"));
    // Right after a word: that word.
    T_EQ(run(MD, "**hello** world", Range{7, 7}, Format::Bold), std::string("«hello» world"));
}

static void a_selection_is_wrapped_and_unwrapped() {
    T_EQ(run(MD, "one two three", Range{4, 7}, Format::Italic), std::string("one *«two»* three"));
    T_EQ(run(MD, "one *two* three", Range{5, 8}, Format::Italic), std::string("one «two» three"));
    T_EQ(run(MD, "one two", Range{0, 7}, Format::Strikethrough),
         std::string("~~«one two»~~"));
    T_EQ(run(MD, "x2 + y", Range{1, 2}, Format::Superscript), std::string("x^«2»^ + y"));
    T_EQ(run(MD, "H2O", Range{1, 2}, Format::Subscript), std::string("H~«2»~O"));
    // The results parse as intended.
    T_EQ(parses(MD, "one *two* three"), strs({"Italic`two`"}));
    T_EQ(parses(MD, "x ^2^ + y"), strs({"Superscript`2`"}));
    T_EQ(parses(MD, "E = mc^2^, so 2^10^ = 1024"),
         strs({"Superscript`2`", "Superscript`10`"}));
    T_EQ(parses(MD, "H~2~O"), strs({"Subscript`2`"}));
    T_EQ(parses(MD, "~~one two~~"), strs({"Strikethrough`one two`"}));
    // Tildes and carets inside words stay literal.
    T_EQ(parses(MD, "a~b 3~5天，6~8天 http://h/~u/~v"), strs({}));
    T_EQ(parses(MD, "H~2~O, x ~2~ y"), strs({"Subscript`2`", "Subscript`2`"}));
    T_EQ(parses(MD, "x^2^ is a power, ^3^ too"),
         strs({"Superscript`2`", "Superscript`3`"}));
}

static void whitespace_stays_outside_the_markup() {
    T_EQ(run(MD, "one two", Range{3, 8}, Format::Bold), std::string("one **«two»**"));
    T_EQ(run(MD, "one two", Range{0, 4}, Format::Bold), std::string("**«one»** two"));
    T_EQ(run(MD, "one  two", Range{3, 5}, Format::Italic), std::string("one  *|*two"));
    T_EQ(run(MD, "**a b**", Range{4, 4}, Format::Bold), std::string("**a** «b»"));
    T_EQ(run(MD, "**a b**", Range{3, 3}, Format::Bold), std::string("«a» **b**"));
}

static void partial_formatting_merges_into_one_span() {
    // One span reaches past the left end of the selection: it grows.
    T_EQ(run(MD, "**ab**cd", Range{2, 8}, Format::Bold), std::string("**«abcd»**"));
    T_EQ(run(MD, "**ab**cd", Range{3, 8}, Format::Bold), std::string("**a«bcd»**"));
    // The selection starts inside a span and ends inside another.
    T_EQ(run(MD, "**ab** cd **ef**", Range{3, 11}, Format::Bold),
         std::string("**a«b cd »ef**"));
    T_EQ(parses(MD, strip_marks(run(MD, "**ab** cd **ef**", Range{3, 11}, Format::Bold))),
         strs({"Bold`ab cd ef`"}));
    // Spans inside the selection.
    T_EQ(run(MD, "a **b** c", Range{0, 9}, Format::Bold), std::string("**«a b c»**"));
    T_EQ(parses(MD, "**ab**cd"), strs({"Bold`ab`"}));
    T_EQ(parses(MD, "**ab cd ef**"), strs({"Bold`ab cd ef`"}));
}

static void unformatting_a_middle_part_cuts_the_span() {
    T_EQ(run(MD, "**abc**", Range{3, 4}, Format::Bold), std::string("**a**«b»**c**"));
    T_EQ(run(MD, "**abc**", Range{3, 7}, Format::Bold), std::string("**a**«bc»"));
    // ... through the end of the span.
    T_EQ(run(MD, "x **abc**", Range{5, 9}, Format::Bold), std::string("x **a**«bc»"));
    T_EQ(run(MD, "**abc**", Range{2, 4}, Format::Bold), std::string("«ab»**c**"));
    T_EQ(run(MD, "**a b**", Range{4, 5}, Format::Bold), std::string("**a** «b»"));
    // The whole span, delimiters and all.
    T_EQ(run(MD, "x **abc** y", Range{2, 10}, Format::Bold), std::string("x «abc» y"));
    T_EQ(run(MD, "x __abc__ y", Range{2, 10}, Format::Bold), std::string("x «abc» y"));
}

static void an_empty_pair_appears_where_no_word_is() {
    T_EQ(run(MD, "()", Range{1, 1}, Format::Bold), std::string("(**|**)"));
    T_EQ(run(MD, "a  b", Range{2, 2}, Format::Bold), std::string("a **|** b"));
    T_EQ(run(MD, "x", Range{1, 1}, Format::Bold), std::string("**«x»**"));
}

static void code_spans_avoid_the_backticks_inside() {
    T_EQ(run(MD, "see x", Range{4, 5}, Format::Code), std::string("see `«x»`"));
    // Code inside the selection is already code: its markers go.
    T_EQ(run(MD, "a `q` b", Range{0, 7}, Format::Code), std::string("``«a q b»``"));
    T_EQ(run(MD, "a `q` b", Range{2, 5}, Format::Code), std::string("a «q» b"));
    T_EQ(run(MD, "a ``q`` b", Range{0, 9}, Format::Code), std::string("```«a q b»```"));
}

static void markup_inside_code_is_refused() {
    auto inline_doc = parse_inline_doc(MD, "a `code` b", DocDefs{});
    T_CHECK(!toggle(*inline_doc, Range{3, 7}, MD, Format::Bold).has_value());
    T_CHECK(!toggle(*inline_doc, Range{4, 4}, MD, Format::Bold).has_value());
    // Unformatting the code itself works.
    T_EQ(run(MD, "a `code` b", Range{4, 4}, Format::Code), std::string("a «code» b"));
    // The address of a link is not prose either.
    auto link_doc = parse_inline_doc(MD, "[t](http://x)", DocDefs{});
    T_CHECK(!toggle(*link_doc, Range{5, 5}, MD, Format::Bold).has_value());
}

static void links_put_the_caret_on_the_address() {
    T_EQ(run(MD, "see here", Range{4, 8}, Format::Link), std::string("see [here](|)"));
    T_EQ(run(MD, "see [here](http://x) now", Range{4, 20}, Format::Link),
         std::string("see «here» now"));
    T_EQ(run(MD, "see [here](http://x) now", Range{5, 9}, Format::Link),
         std::string("see «here» now"));
    T_EQ(run(MD, "see ()", Range{5, 5}, Format::Link), std::string("see ([]|())"));
    T_EQ(parses(MD, "see [here]()"), strs({"Link(Url(\"\"))`here`"}));
}

static void cjk_characters_are_words_of_their_own() {
    T_EQ(run(MD, "中文测试", Range{3, 3}, Format::Bold), std::string("**«中»**文测试"));
    T_EQ(run(MD, "中文测试", Range{0, 12}, Format::Bold), std::string("**«中文测试»**"));
    // A selection that ends in the middle of a word is kept as it is.
    T_EQ(run(MD, "中文ab", Range{0, 7}, Format::Bold), std::string("**«中文a»**b"));
}

static void edges_inside_the_markers_move_to_the_text() {
    // The selection starts inside the opening **.
    T_EQ(run(MD, "**ab**", Range{1, 4}, Format::Bold), std::string("«ab»"));
    // ... and ends inside the closing one, or right after it.
    T_EQ(run(MD, "x **ab** y", Range{2, 7}, Format::Bold), std::string("x «ab» y"));
    T_EQ(run(MD, "x **ab** y", Range{2, 8}, Format::Bold), std::string("x «ab» y"));
    T_EQ(run(MD, "x **ab** y", Range{4, 8}, Format::Bold), std::string("x «ab» y"));
    // Part of the text: that part loses the format.
    T_EQ(run(MD, "x **ab** y", Range{2, 5}, Format::Bold), std::string("x «a»**b** y"));
    T_EQ(run(MD, "x **ab** y", Range{5, 8}, Format::Bold), std::string("x **a**«b» y"));
    // Only markers were selected: nothing to do.
    auto inline_doc = parse_inline_doc(MD, "x **ab** y", DocDefs{});
    T_CHECK(!toggle(*inline_doc, Range{2, 4}, MD, Format::Bold).has_value());
}

static void formats_the_language_lacks_are_refused() {
    auto inline_doc = parse_inline_doc(MD, "text", DocDefs{});
    T_CHECK(!toggle(*inline_doc, Range{0, 4}, MD, Format::Underline).has_value());
    T_CHECK(!toggle(*inline_doc, Range{0, 4}, SCRB, Format::Strikethrough).has_value());
    T_CHECK(toggle(*inline_doc, Range{0, 4}, RST, Format::Underline).has_value());
}

static void state_follows_the_selection() {
    T_CHECK(set(MD, "a **b** c", Range{4, 5}, Format::Bold));
    T_CHECK(set(MD, "a **b** c", Range{3, 3}, Format::Bold));
    T_CHECK(!set(MD, "a **b** c", Range{0, 7}, Format::Bold));
    T_CHECK(!set(MD, "a **b** c", Range{1, 1}, Format::Bold));
    T_CHECK(!set(MD, "**a** **b**", Range{0, 10}, Format::Bold));
}

// ----- reStructuredText -----------------------------------------------

static void rest_markup_keeps_its_distance_from_the_neighbours() {
    T_EQ(run(RST, "hello world", Range{1, 1}, Format::Bold), std::string("**«hello»** world"));
    T_EQ(run(RST, "wordnext", Range{4, 8}, Format::Bold), std::string("word\\ **«next»**"));
    T_EQ(run(RST, "foobar", Range{0, 3}, Format::Bold), std::string("**«foo»**\\ bar"));
    T_EQ(run(RST, "wordnext", Range{4, 8}, Format::Italic), std::string("word\\ *«next»*"));
    // The glue lets the result parse.
    T_EQ(parses(RST, "word\\ **next**"), strs({"Bold`next`"}));
    T_EQ(parses(RST, "**foo**\\ bar"), strs({"Bold`foo`"}));
}

static void rest_roles_and_literals() {
    T_EQ(run(RST, "see x", Range{4, 5}, Format::Code), std::string("see ``«x»``"));
    T_EQ(run(RST, "see x", Range{4, 5}, Format::Strikethrough),
         std::string("see :strike:`«x»`"));
    T_EQ(run(RST, "see x", Range{4, 5}, Format::Underline),
         std::string("see :underline:`«x»`"));
    T_EQ(run(RST, "see x", Range{4, 5}, Format::Subscript), std::string("see :sub:`«x»`"));
    T_EQ(run(RST, "see x", Range{4, 5}, Format::Link), std::string("see `x <|>`_"));
    T_EQ(parses(RST, "see :strike:`x`"), strs({"Strikethrough`x`"}));
    T_EQ(parses(RST, "see :underline:`x`"), strs({"Underline`x`"}));
}

static void rest_unformatting() {
    T_EQ(run(RST, "**hello** world", Range{3, 3}, Format::Bold), std::string("«hello» world"));
    T_EQ(run(RST, "a ``b`` c", Range{3, 6}, Format::Code), std::string("a «b» c"));
    T_EQ(run(RST, ":strike:`abc`", Range{10, 11}, Format::Strikethrough),
         std::string(":strike:`a`«b»:strike:`c`"));
}

// ----- Scribble -------------------------------------------------------

static void scribble_commands() {
    T_EQ(run(SCRB, "hello world", Range{1, 1}, Format::Bold), std::string("@bold{«hello»} world"));
    T_EQ(run(SCRB, "@bold{hello} world", Range{3, 3}, Format::Bold),
         std::string("«hello» world"));
    T_EQ(run(SCRB, "@bold{ab}cd", Range{7, 13}, Format::Bold),
         std::string("@bold{a«bcd»}"));
    T_EQ(run(SCRB, "see x", Range{4, 5}, Format::Code), std::string("see @tt{«x»}"));
    T_EQ(run(SCRB, "see x", Range{4, 5}, Format::Italic), std::string("see @italic{«x»}"));
    T_EQ(run(SCRB, "see x", Range{4, 5}, Format::Underline),
         std::string("see @underline{«x»}"));
    T_EQ(run(SCRB, "see x", Range{4, 5}, Format::Link),
         std::string("see @hyperlink[|]{x}"));
    T_EQ(run(SCRB, "()", Range{1, 1}, Format::Link), std::string("(@hyperlink[|]{})"));
    T_EQ(parses(SCRB, "@underline{x}"), strs({"Underline`x`"}));
    T_EQ(parses(SCRB, "@hyperlink[]{x}"), strs({"Link(Url(\"\"))`x`"}));
}

// ----- AsciiDoc -------------------------------------------------------

static void asciidoc_markers() {
    T_EQ(run(ADOC, "hello world", Range{1, 1}, Format::Bold), std::string("*«hello»* world"));
    T_EQ(run(ADOC, "*hello* world", Range{3, 3}, Format::Bold),
         std::string("«hello» world"));
    T_EQ(run(ADOC, "one two three", Range{4, 7}, Format::Italic),
         std::string("one _«two»_ three"));
    T_EQ(run(ADOC, "one _two_ three", Range{5, 8}, Format::Italic),
         std::string("one «two» three"));
    T_EQ(run(ADOC, "see x", Range{4, 5}, Format::Code), std::string("see `«x»`"));
    T_EQ(run(ADOC, "see x", Range{4, 5}, Format::Strikethrough),
         std::string("see [line-through]#«x»#"));
    T_EQ(run(ADOC, "see x", Range{4, 5}, Format::Underline),
         std::string("see [underline]#«x»#"));
    // Inside a word, where a single marker would not count, the doubled ones are written.
    T_EQ(run(ADOC, "H2O", Range{1, 2}, Format::Bold), std::string("H**«2»**O"));
    T_EQ(run(ADOC, "H2O", Range{1, 2}, Format::Italic), std::string("H__«2»__O"));
    T_EQ(parses(ADOC, "H**2**O"), strs({"Bold`2`"}));
    T_EQ(parses(ADOC, "H__2__O"), strs({"Italic`2`"}));
    T_EQ(parses(ADOC, "*not bold *"), strs({}));
    T_EQ(parses(ADOC, "[line-through]#gone#"), strs({"Strikethrough`gone`"}));
    T_CHECK(set(ADOC, "a [line-through]#gone# b", Range{5, 8}, Format::Strikethrough));
    T_CHECK(!set(ADOC, "a [line-through]#gone# b", Range{5, 8}, Format::Underline));
}

static void asciidoc_links() {
    // link:[text]: the address goes before the brackets, so the caret lands there.
    T_EQ(run(ADOC, "see here", Range{4, 8}, Format::Link), std::string("see link:|[here]"));
    T_EQ(run(ADOC, "see ()", Range{5, 5}, Format::Link), std::string("see (link:|[])"));
    T_EQ(run(ADOC, "see link:https://x[here] now", Range{4, 23}, Format::Link),
         std::string("see «here» now"));
    T_EQ(run(ADOC, "see link:https://x[here] now", Range{19, 23}, Format::Link),
         std::string("see «here» now"));
    T_EQ(parses(ADOC, "link:https://example.com[the site]"),
         strs({"Link(Url(\"https://example.com\"))`the site`"}));
}

static void mapping_keeps_edges_on_their_side_of_inserted_text() {
    // ab -> a**b, an edge at 1 before and after the insertion.
    std::vector<std::pair<Range, std::string>> ops = {{Range{1, 1}, "**"}};
    T_EQ(map(2, ops, Edge{1, Bias::Before, 0}), size_t(1));
    T_EQ(map(2, ops, Edge{1, Bias::After, 0}), size_t(3));
    T_EQ(map(2, ops, Edge{2, Bias::Before, 0}), size_t(4));
    // A replacement ending at the edge moves it.
    ops = {{Range{0, 2}, "**x**"}};
    T_EQ(map(2, ops, Edge{2, Bias::Before, 0}), size_t(5));
    T_EQ(map(2, ops, Edge{2, Bias::Before, -2}), size_t(3));
}

// ---------------------------------------------------------------------------
// Additional coverage

static void format_list_order_is_fixed() {
    const std::array<Format, 8> expected = {
        Format::Bold, Format::Italic, Format::Strikethrough, Format::Code,
        Format::Link, Format::Underline, Format::Subscript, Format::Superscript,
    };
    T_EQ(FORMAT_ALL.size(), size_t(8));
    for (size_t i = 0; i < expected.size(); ++i) {
        T_EQ(FORMAT_ALL[i], expected[i]);
    }
}

static void supported_follows_the_languages() {
    const DocLang langs[] = {MD, RST, SCRB, ADOC};
    for (DocLang lang : langs) {
        T_CHECK(supported(Format::Bold, lang));
        T_CHECK(supported(Format::Italic, lang));
        T_CHECK(supported(Format::Code, lang));
        T_CHECK(supported(Format::Link, lang));
        T_CHECK(supported(Format::Subscript, lang));
        T_CHECK(supported(Format::Superscript, lang));
    }
    T_CHECK(!supported(Format::Underline, MD));
    T_CHECK(supported(Format::Underline, RST));
    T_CHECK(supported(Format::Underline, SCRB));
    T_CHECK(supported(Format::Underline, ADOC));
    T_CHECK(supported(Format::Strikethrough, MD));
    T_CHECK(supported(Format::Strikethrough, RST));
    T_CHECK(!supported(Format::Strikethrough, SCRB));
    T_CHECK(supported(Format::Strikethrough, ADOC));
}

static void every_supported_format_wraps_a_word_in_each_language() {
    struct Case {
        DocLang lang;
        Format fmt;
        const char* expected;
    };
    const Case cases[] = {
        {MD, Format::Bold, "**«hello»** world"},
        {MD, Format::Italic, "*«hello»* world"},
        {MD, Format::Strikethrough, "~~«hello»~~ world"},
        {MD, Format::Code, "`«hello»` world"},
        {MD, Format::Link, "[hello](|) world"},
        {MD, Format::Subscript, "~«hello»~ world"},
        {MD, Format::Superscript, "^«hello»^ world"},
        {RST, Format::Bold, "**«hello»** world"},
        {RST, Format::Italic, "*«hello»* world"},
        {RST, Format::Strikethrough, ":strike:`«hello»` world"},
        {RST, Format::Code, "``«hello»`` world"},
        {RST, Format::Link, "`hello <|>`_ world"},
        {RST, Format::Underline, ":underline:`«hello»` world"},
        {RST, Format::Subscript, ":sub:`«hello»` world"},
        {RST, Format::Superscript, ":sup:`«hello»` world"},
        {SCRB, Format::Bold, "@bold{«hello»} world"},
        {SCRB, Format::Italic, "@italic{«hello»} world"},
        {SCRB, Format::Code, "@tt{«hello»} world"},
        {SCRB, Format::Link, "@hyperlink[|]{hello} world"},
        {SCRB, Format::Underline, "@underline{«hello»} world"},
        {SCRB, Format::Subscript, "@subscript{«hello»} world"},
        {SCRB, Format::Superscript, "@superscript{«hello»} world"},
        {ADOC, Format::Bold, "*«hello»* world"},
        {ADOC, Format::Italic, "_«hello»_ world"},
        {ADOC, Format::Strikethrough, "[line-through]#«hello»# world"},
        {ADOC, Format::Code, "`«hello»` world"},
        {ADOC, Format::Link, "link:|[hello] world"},
        {ADOC, Format::Underline, "[underline]#«hello»# world"},
        {ADOC, Format::Subscript, "~«hello»~ world"},
        {ADOC, Format::Superscript, "^«hello»^ world"},
    };
    for (const Case& c : cases) {
        T_EQ(run(c.lang, "hello world", Range{0, 5}, c.fmt), std::string(c.expected));
    }
}

static void every_supported_format_unwraps_again_in_each_language() {
    const DocLang langs[] = {MD, RST, SCRB, ADOC};
    for (DocLang lang : langs) {
        for (Format fmt : FORMAT_ALL) {
            if (!supported(fmt, lang)) {
                T_CHECK(!toggle_of(lang, "hello world", Range{0, 5}, fmt).has_value());
                continue;
            }
            auto doc = parse_inline_doc(lang, "hello world", DocDefs{});
            T_CHECK(!is_set(*doc, Range{0, 5}, fmt));
            auto first = toggle(*doc, Range{0, 5}, lang, fmt);
            T_CHECK(first.has_value());
            if (!first) continue;
            auto wrapped = macabea::core::apply("hello world", *first);
            auto wdoc = parse_inline_doc(lang, wrapped.first, DocDefs{});
            if (fmt == Format::Link) {
                // The caret sits in the new link's empty address, and the
                // AsciiDoc parser does not recognise a link with an empty
                // target; unwrapping links is covered with real addresses in
                // links_unwrap_from_the_selection_inside_them().
                continue;
            }
            T_CHECK(is_set(*wdoc, wrapped.second, fmt));
            auto second = toggle(*wdoc, wrapped.second, lang, fmt);
            T_CHECK(second.has_value());
            if (!second) continue;
            auto back = macabea::core::apply(wrapped.first, *second);
            T_EQ(back.first, std::string("hello world"));
            T_EQ(back.second, (Range{0, 5}));
            auto bdoc = parse_inline_doc(lang, back.first, DocDefs{});
            T_CHECK(!is_set(*bdoc, back.second, fmt));
        }
    }
}

static void links_unwrap_from_the_selection_inside_them() {
    T_EQ(run(MD, "[hello](http://x) world", Range{1, 6}, Format::Link),
         std::string("«hello» world"));
    T_EQ(run(RST, "`hello <http://x>`_ world", Range{1, 6}, Format::Link),
         std::string("«hello» world"));
    T_EQ(run(SCRB, "@hyperlink[http://x]{hello} world", Range{21, 26}, Format::Link),
         std::string("«hello» world"));
    T_EQ(run(ADOC, "link:http://x[hello] world", Range{14, 19}, Format::Link),
         std::string("«hello» world"));
}

static void other_format_spans_are_wrapped_over_without_disturbing_them() {
    T_EQ(run(MD, "**a** b", Range{0, 7}, Format::Italic), std::string("*«**a** b»*"));
    T_EQ(run(MD, "~~a~~ b", Range{0, 7}, Format::Bold), std::string("**«~~a~~ b»**"));
    T_EQ(run(RST, "**a** b", Range{0, 7}, Format::Italic), std::string("*«**a** b»*"));
    T_EQ(run(SCRB, "@bold{a} b", Range{0, 10}, Format::Italic),
         std::string("@italic{«@bold{a} b»}"));
    T_EQ(run(ADOC, "*a* b", Range{0, 5}, Format::Italic), std::string("_«*a* b»_"));
    // Spans of the same kind merge instead of nesting.
    T_EQ(run(MD, "a **b** c **d** e", Range{0, 17}, Format::Bold),
         std::string("**«a b c d e»**"));
}

static void empty_pairs_use_each_languages_markers() {
    T_EQ(run(MD, "()", Range{1, 1}, Format::Italic), std::string("(*|*)"));
    T_EQ(run(RST, "()", Range{1, 1}, Format::Bold), std::string("(**|**)"));
    T_EQ(run(RST, "()", Range{1, 1}, Format::Strikethrough), std::string("(:strike:`|`)"));
    T_EQ(run(RST, "()", Range{1, 1}, Format::Link), std::string("(` <|>`_)"));
    T_EQ(run(SCRB, "()", Range{1, 1}, Format::Bold), std::string("(@bold{|})"));
    T_EQ(run(SCRB, "()", Range{1, 1}, Format::Code), std::string("(@tt{|})"));
    T_EQ(run(ADOC, "()", Range{1, 1}, Format::Bold), std::string("(*|*)"));
    T_EQ(run(ADOC, "()", Range{1, 1}, Format::Italic), std::string("(_|_)"));
    T_EQ(run(ADOC, "()", Range{1, 1}, Format::Strikethrough),
         std::string("([line-through]#|#)"));
    T_EQ(run(ADOC, "()", Range{1, 1}, Format::Underline), std::string("([underline]#|#)"));
}

static void markup_inside_verbatim_spans_is_refused_everywhere() {
    // reST literal.
    auto rst = parse_inline_doc(RST, "a ``code`` b", DocDefs{});
    T_CHECK(!toggle(*rst, Range{3, 7}, RST, Format::Bold).has_value());
    T_CHECK(!toggle(*rst, Range{4, 4}, RST, Format::Bold).has_value());
    T_EQ(run(RST, "a ``code`` b", Range{4, 4}, Format::Code), std::string("a «code» b"));
    // Scribble @tt.
    auto scrb = parse_inline_doc(SCRB, "a @tt{code} b", DocDefs{});
    T_CHECK(!toggle(*scrb, Range{5, 9}, SCRB, Format::Bold).has_value());
    T_CHECK(!toggle(*scrb, Range{7, 7}, SCRB, Format::Bold).has_value());
    // AsciiDoc monospace.
    auto adoc = parse_inline_doc(ADOC, "a `code` b", DocDefs{});
    T_CHECK(!toggle(*adoc, Range{4, 4}, ADOC, Format::Bold).has_value());
    // Formula source.
    auto math = parse_inline_doc(MD, "a $x+y$ b", DocDefs{});
    T_CHECK(!toggle(*math, Range{4, 4}, MD, Format::Bold).has_value());
}

static void word_at_handles_words_cjk_and_punctuation() {
    T_EQ(word_at("hello world", 1), std::optional<Range>(Range{0, 5}));
    T_EQ(word_at("hello world", 5), std::optional<Range>(Range{0, 5}));
    T_EQ(word_at("hello world", 6), std::optional<Range>(Range{6, 11}));
    T_EQ(word_at("hello world", 11), std::optional<Range>(Range{6, 11}));
    T_EQ(word_at("snake_case", 2), std::optional<Range>(Range{0, 10}));
    T_EQ(word_at("()", 1), std::optional<Range>());
    T_EQ(word_at("", 0), std::optional<Range>());
    T_EQ(word_at("hello", 99), std::optional<Range>());
    // CJK characters are words of their own; offsets inside a UTF-8 sequence floor to nothing.
    T_EQ(word_at("中文测试", 0), std::optional<Range>(Range{0, 3}));
    T_EQ(word_at("中文测试", 3), std::optional<Range>(Range{0, 3}));
    T_EQ(word_at("中文测试", 6), std::optional<Range>(Range{3, 6}));
    T_EQ(word_at("中文测试", 5), std::optional<Range>());
    T_EQ(word_at("ab中cd", 2), std::optional<Range>(Range{2, 5}));
    T_EQ(word_at("ab中cd", 5), std::optional<Range>(Range{2, 5}));
    T_EQ(word_at("ab中cd", 3), std::optional<Range>());
}

static void apply_handles_several_replacements_and_maps_both_edges() {
    Change change;
    change.ops = {{Range{0, 2}, "**"}, {Range{2, 2}, "~~"}, {Range{5, 7}, ""}};
    change.selection = {Edge{2, Bias::After, 0}, Edge{5, Bias::Before, 0}};
    auto result = macabea::core::apply("abcdefg", change);
    T_EQ(result.first, std::string("**~~cde"));
    T_EQ(result.second, (Range{4, 7}));
}

}  // namespace

int run_format_tests() {
    int before_f = testutil::g_failures;
    int before_c = testutil::g_checks;
    // Core formatting checks.
    a_word_at_the_caret_gains_and_loses_the_format();
    a_selection_is_wrapped_and_unwrapped();
    whitespace_stays_outside_the_markup();
    partial_formatting_merges_into_one_span();
    unformatting_a_middle_part_cuts_the_span();
    an_empty_pair_appears_where_no_word_is();
    code_spans_avoid_the_backticks_inside();
    markup_inside_code_is_refused();
    links_put_the_caret_on_the_address();
    cjk_characters_are_words_of_their_own();
    edges_inside_the_markers_move_to_the_text();
    formats_the_language_lacks_are_refused();
    state_follows_the_selection();
    rest_markup_keeps_its_distance_from_the_neighbours();
    rest_roles_and_literals();
    rest_unformatting();
    scribble_commands();
    asciidoc_markers();
    asciidoc_links();
    mapping_keeps_edges_on_their_side_of_inserted_text();
    // Additional coverage.
    format_list_order_is_fixed();
    supported_follows_the_languages();
    every_supported_format_wraps_a_word_in_each_language();
    every_supported_format_unwraps_again_in_each_language();
    links_unwrap_from_the_selection_inside_them();
    other_format_spans_are_wrapped_over_without_disturbing_them();
    empty_pairs_use_each_languages_markers();
    markup_inside_verbatim_spans_is_refused_everywhere();
    word_at_handles_words_cjk_and_punctuation();
    apply_handles_several_replacements_and_maps_both_edges();
    int checks = testutil::g_checks - before_c;
    int failures = testutil::g_failures - before_f;
    std::printf("format tests: %d checks, %d failures\n", checks, failures);
    return failures;
}

#ifndef FORMAT_NO_MAIN
int main() {
    return run_format_tests() == 0 ? 0 : 1;
}
#endif
