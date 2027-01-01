// Scribble block tests, table tests, and unit tests of the Scribble parser
// (inline and scanner).

#include "test_util.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/buffer.h"
#include "core/model.h"
#include "core/parse.h"
#include "core/parse/scribble.h"
#include "core/textutil.h"

using namespace macabea::core;
namespace parse = macabea::core::parse;

namespace {

void check_msg(bool ok, const std::string& msg) {
    ++testutil::g_checks;
    if (!ok) testutil::fail(__FILE__, __LINE__, msg);
}

Structure parse_scr(std::string_view text) {
    TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
    return parse::parse_document(buf, DocLang::Scribble);
}

InlineDoc parse_inline_str(std::string_view text) {
    return parse::scribble::parse_inline(text, DocDefs{});
}

int data_tag(const Element& e) { return (int)e.data.index(); }

const TextKind& text_kind(const Element& el) { return std::get<TextEl>(el.data).kind; }

std::string u32s(const std::vector<uint32_t>& v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += ",";
        out += std::to_string(v[i]);
    }
    out += "]";
    return out;
}

std::string signature(const Structure& st) {
    std::string out;
    char buf[160];
    for (const auto& t : st.tops) {
        std::snprintf(buf, sizeof buf, "k%d %u..%u [", (int)t.kind, t.lines.start, t.lines.end);
        out += buf;
        for (const auto& e : t.elements) {
            std::snprintf(buf, sizeof buf, "%d %u..%u h", data_tag(e), e.lines.start, e.lines.end);
            out += buf;
            out += u32s(e.hidden_start);
            out += " e";
            out += u32s(e.hidden_end);
            out += " m";
            if (e.marker) {
                if (e.marker->kind == Marker::Kind::Bullet) {
                    out += "b";
                } else if (e.marker->kind == Marker::Kind::Number) {
                    out += "n" + std::to_string(e.marker->number);
                } else {
                    out += "t" + e.marker->text;
                }
            } else {
                out += "-";
            }
            out += " o";
            if (e.own) {
                out += std::to_string(e.own->start) + ".." + std::to_string(e.own->end);
            } else {
                out += "-";
            }
            std::snprintf(buf, sizeof buf, " i%.2f g%d ", e.indent_em, (int)e.gap_before);
            out += buf;
        }
        out += "]\n";
    }
    return out;
}

std::vector<TopKind> top_kinds(const Structure& st) {
    std::vector<TopKind> out;
    for (const auto& t : st.tops) out.push_back(t.kind);
    return out;
}

// Inline-parse the visible text of a text element the way the view does.
InlineDoc crate_inline(uint32_t base, const Element& el, const std::string& text) {
    std::vector<std::string> lines;
    size_t p = 0;
    for (;;) {
        size_t q = text.find('\n', p);
        if (q == std::string::npos) {
            lines.push_back(text.substr(p));
            break;
        }
        lines.push_back(text.substr(p, q - p));
        p = q + 1;
    }
    std::string visible;
    for (size_t i = 0; i < el.hidden_start.size() && i < el.hidden_end.size(); ++i) {
        uint32_t li = base + el.lines.start + (uint32_t)i;
        if (li >= lines.size()) break;
        const std::string& line = lines[li];
        if (i > 0) visible.push_back('\n');
        size_t hs = std::min<size_t>(el.hidden_start[i], line.size());
        size_t end = line.size() > el.hidden_end[i] ? line.size() - el.hidden_end[i] : 0;
        if (end > hs) visible.append(line, hs, end - hs);
    }
    return parse_inline_str(visible);
}

std::vector<InlineKind> span_kinds(const InlineDoc& d) {
    std::vector<InlineKind> out;
    for (const auto& s : d.spans) out.push_back(s.kind);
    return out;
}

std::string_view content_of(const InlineDoc& d, size_t i) {
    const InlineSpan& s = d.spans[i];
    return std::string_view(d.text).substr(s.content_start, s.content_end - s.content_start);
}

void check_hidden(const TextBuffer& buf, const Structure& st) {
    for (const auto& top : st.tops) {
        for (const auto& el : top.elements) {
            size_t n = std::min(el.hidden_start.size(), el.hidden_end.size());
            for (size_t i = 0; i < n; ++i) {
                std::string_view line =
                    buf.line_text(top.lines.start + el.lines.start + (uint32_t)i);
                check_msg((size_t)el.hidden_start[i] + (size_t)el.hidden_end[i] <= line.size(),
                          "hidden range exceeds its line");
            }
        }
    }
}

const std::string MOUSE = std::string(
    "#lang scribble/base\n"
    "\n"
    "@title{On the Cookie-Eating Habits of Mice}\n"
    "\n"
    "@author{Alice P. Racketeer}\n"
    "\n"
    "If you give @smaller{small} @|{a mouse}| a cookie, he's going to ask for a\n"
    "glass of milk.\n"
    "\n"
    "@section{The Consequences of Milk}\n"
    "\n"
    "That \x60\x60squeak'' was the mouse asking for milk---way too\n"
    "big. So, he'll probably @hyperlink[\"https://straw.example\"]{ask you for a straw}.\n"
    "\n"
    "@section[#:tag \"napkin\"]{Not the @italic{Last} Straw}\n"
    "\n"
    "For now, @; a trailing comment\n"
    "@; a comment on its own line\n"
    "to give him a napkin.\n");

void test_getting_started_document() {
    Structure st = parse_scr(MOUSE);
    T_EQ(top_kinds(st), (std::vector<TopKind>{
                            TopKind::Meta, TopKind::Gap, TopKind::Heading, TopKind::Gap,
                            TopKind::Paragraph, TopKind::Gap, TopKind::Paragraph, TopKind::Gap,
                            TopKind::Heading, TopKind::Gap, TopKind::Paragraph, TopKind::Gap,
                            TopKind::Heading, TopKind::Gap, TopKind::Paragraph, TopKind::Gap}));
    // Title.
    const Element& title = st.tops[2].elements[0];
    T_EQ(title.lines, (LineRange{0, 1}));
    T_EQ(title.hidden_start, (std::vector<uint32_t>{7}));
    T_EQ(title.hidden_end, (std::vector<uint32_t>{1}));
    T_EQ(text_kind(title), TextKind::title_k());

    const Element& author = st.tops[4].elements[0];
    T_EQ(text_kind(author), TextKind::author());
    T_EQ(author.hidden_start, (std::vector<uint32_t>{8}));

    // The paragraph keeps its two lines; @smaller / @|{...}| are inline.
    const Element& para = st.tops[6].elements[0];
    T_EQ(para.lines, (LineRange{0, 2}));
    T_EQ(para.hidden_start, (std::vector<uint32_t>{0, 0}));
    InlineDoc inline_doc = crate_inline(st.tops[6].lines.start, para, MOUSE);
    T_EQ(span_kinds(inline_doc),
         (std::vector<InlineKind>{ik_text(InlineTag::Command, "smaller"),
                                  ik_simple(InlineTag::Plain),
                                  ik_text(InlineTag::Symbol, "\xE2\x80\x99")}));

    T_EQ(text_kind(st.tops[8].elements[0]), TextKind::heading(1));
    T_EQ(text_kind(st.tops[12].elements[0]), TextKind::heading(1));
    // @; at the start of a line is a comment element of its own; a trailing
    // comment stays inside its paragraph.
    const auto& last = st.tops[14].elements;
    T_EQ(last.size(), (size_t)3);
    T_EQ(text_kind(last[0]), TextKind::paragraph());
    T_EQ(last[0].lines, (LineRange{0, 1}));
    InlineDoc trailing = crate_inline(st.tops[14].lines.start, last[0], MOUSE);
    T_CHECK(!trailing.spans.empty() && trailing.spans[0].kind.tag == InlineTag::Raw);
    T_EQ(text_kind(last[1]), TextKind::comment());
    T_EQ(last[1].lines, (LineRange{1, 2}));
    T_EQ(last[2].lines, (LineRange{2, 3}));
    T_EQ(last[2].gap_before, uint8_t{0});

    std::vector<std::pair<uint8_t, std::string>> levels;
    for (const auto& h : st.defs.headings) levels.emplace_back(h.level, h.text);
    T_EQ(levels, (std::vector<std::pair<uint8_t, std::string>>{
                     {0, "On the Cookie-Eating Habits of Mice"},
                     {1, "The Consequences of Milk"},
                     {1, "Not the Last Straw"}}));
}

void test_blocks_inside_paragraphs_are_split() {
    Structure st = parse_scr(std::string(
        "If a mouse eats all your cookies, put up a sign that says\n"
        "\n"
        "@centered{\n"
        "  @bold{Cookies Wanted}\n"
        "\n"
        "  @italic{Chocolate chip preferred!}\n"
        "}\n"
        "and see if anyone brings you more.\n"));
    T_EQ(top_kinds(st), (std::vector<TopKind>{TopKind::Paragraph, TopKind::Gap,
                                              TopKind::Paragraph, TopKind::Gap}));
    const auto& els = st.tops[2].elements;
    T_EQ(els.size(), (size_t)3);
    T_EQ(text_kind(els[0]), TextKind::centered());
    T_EQ(els[0].lines, (LineRange{0, 2}));
    T_EQ(els[0].hidden_start, (std::vector<uint32_t>{10, 2}));
    T_EQ(els[0].hidden_end, (std::vector<uint32_t>{0, 0}));
    T_EQ(text_kind(els[1]), TextKind::centered());
    T_EQ(els[1].gap_before, uint8_t{1});
    T_EQ(els[1].hidden_start, (std::vector<uint32_t>{2, 1}));
    // The closing } forms a fully hidden last line of the container.
    T_EQ(els[1].lines, (LineRange{3, 5}));
    T_EQ(els[1].hidden_end, (std::vector<uint32_t>{0, 0}));
    T_EQ(text_kind(els[2]), TextKind::paragraph());
    T_EQ(els[2].lines, (LineRange{5, 6}));
    T_EQ(els[2].hidden_start, (std::vector<uint32_t>{0}));
}

void test_an_item_without_text_is_an_item_of_its_list() {
    // What Enter leaves behind in an item: an item of its own, with the
    // list's marker.
    Structure st = parse_scr(std::string(
        "@itemlist[#:style 'ordered\n"
        "          @item{a}\n"
        "          @item{}]\n"
        "\n"
        "@itemlist[@item{} @item{b}]\n"));
    auto markers = [&](size_t t) {
        std::vector<std::optional<Marker>> out;
        for (const auto& e : st.tops[t].elements) out.push_back(e.marker);
        return out;
    };
    T_EQ(markers(0), (std::vector<std::optional<Marker>>{Marker::number_m(1), Marker::number_m(2)}));
    T_EQ(st.tops[0].elements[0].lines, (LineRange{0, 2}));
    T_EQ(st.tops[0].elements[1].lines, (LineRange{2, 3}));
    T_EQ(st.tops[0].elements[1].hidden_start, (std::vector<uint32_t>{16}));
    T_EQ(st.tops[0].elements[1].hidden_end, (std::vector<uint32_t>{2}));
    T_EQ(markers(2), (std::vector<std::optional<Marker>>{Marker::bullet(), Marker::bullet()}));
    T_EQ(st.tops[2].elements[0].hidden_start, (std::vector<uint32_t>{16}));
    T_EQ(st.tops[2].elements[1].hidden_start, (std::vector<uint32_t>{24}));
    // What each shows as markup while active: its command, the first from the
    // list's [, the last up to its ].
    auto own = [&](size_t t) {
        std::vector<std::optional<LineRange>> out;
        for (const auto& e : st.tops[t].elements) out.push_back(e.own);
        return out;
    };
    T_EQ(own(2), (std::vector<std::optional<LineRange>>{LineRange{0, 17}, LineRange{18, 27}}));
    // On lines of their own too, relative to the item's line.
    T_EQ(own(0), (std::vector<std::optional<LineRange>>{LineRange{0, 45}, LineRange{10, 18}}));
}

const std::string TABLES = std::string(
    "@itemlist[#:style 'ordered\n"
    "           @item{Eat cookie.}\n"
    "           @item{Drink @bold{milk}.\n"
    "\n"
    "                  And wipe.}]\n"
    "\n"
    "@itemlist[@item{We have cookies for you.}\n"
    "          @item{If you want to eat a cookie,\n"
    "                you must bring your own straw.}]\n"
    "\n"
    "@tabular[#:sep @hspace[1]\n"
    "         (list (list @bold{Animal} \"Food\")\n"
    "               (list \"mouse\"       \"cookie\")\n"
    "               (list \"moose\"       \"muffin\"))]\n"
    "\n"
    "@codeblock|{\n"
    "  #lang racket\n"
    "  (define (f x) x)\n"
    "}| \n"
    "\n"
    "This is @code[#:lang \"at-exp racket\"]|{@bold{Hi}}|'s result.\n"
    "\n"
    "@verbatim|{@(number->string (+ 1 2))}|\n"
    "\n"
    "@image[#:scale 0.5 \"straw.png\"]{A straw}\n"
    "\n"
    "Inline @image[\"x.png\"] image.\n"
    "\n"
    "@figure[\"straw\" @elem{A straw}]{@image[\"straw.png\"]}\n"
    "\n"
    "@math{x^2 + \\frac{1}{2}}\n"
    "\n"
    "Value @math{y} here.\n");

void test_lists_tables_code_images_math() {
    Structure st = parse_scr(TABLES);
    const TopBlock& ordered = st.tops[0];
    T_EQ(ordered.kind, TopKind::List);
    T_EQ(ordered.elements.size(), (size_t)3);
    T_EQ(ordered.elements[0].marker, std::optional<Marker>(Marker::number_m(1)));
    T_EQ(ordered.elements[0].lines, (LineRange{0, 2}));
    T_EQ(ordered.elements[0].hidden_start, (std::vector<uint32_t>{26, 17}));
    T_EQ(ordered.elements[0].hidden_end, (std::vector<uint32_t>{0, 1}));
    T_EQ(ordered.elements[1].marker, std::optional<Marker>(Marker::number_m(2)));
    T_EQ(ordered.elements[1].hidden_start, (std::vector<uint32_t>{17}));
    T_EQ(ordered.elements[2].lines, (LineRange{4, 5}));
    T_EQ(ordered.elements[2].hidden_start, (std::vector<uint32_t>{18}));
    T_EQ(ordered.elements[2].hidden_end, (std::vector<uint32_t>{2}));
    T_EQ(ordered.elements[2].gap_before, uint8_t{1});
    T_CHECK(std::fabs(ordered.elements[2].indent_em - 1.75f) < 1e-6f);

    const TopBlock& bullets = st.tops[2];
    T_EQ(bullets.elements.size(), (size_t)2);
    T_EQ(bullets.elements[0].marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(bullets.elements[0].hidden_start, (std::vector<uint32_t>{16}));
    T_EQ(bullets.elements[0].hidden_end, (std::vector<uint32_t>{1}));
    T_EQ(bullets.elements[1].lines, (LineRange{1, 3}));
    T_EQ(bullets.elements[1].hidden_start, (std::vector<uint32_t>{16, 16}));
    T_EQ(bullets.elements[1].hidden_end, (std::vector<uint32_t>{0, 2}));

    const Element& table_el = st.tops[4].elements[0];
    const TableEl* tp = table_el.table_el();
    T_CHECK(tp != nullptr);
    if (tp) {
        const TableEl& t = *tp;
        T_EQ(t.syntax, TableSyntax::ScribbleList);
        T_EQ(t.rows, (std::vector<std::vector<std::string>>{
                         {"@bold{Animal}", "Food"},
                         {"mouse", "cookie"},
                         {"moose", "muffin"}}));
        T_EQ(t.options,
             (std::vector<std::pair<std::string, std::string>>{{"#:sep", "@hspace[1]"}}));
        T_EQ(t.head, std::string("@tabular"));
    }
    T_EQ(table_el.lines, (LineRange{0, 4}));
    // Without a text body the whole form is hidden (the widget shows it).
    T_EQ(table_el.hidden_start, (std::vector<uint32_t>{25, 42, 44, 46}));
    T_EQ(table_el.hidden_end, (std::vector<uint32_t>{0, 0, 0, 0}));

    const Element& code = st.tops[6].elements[0];
    const CodeEl* cp = code.code_el();
    T_CHECK(cp != nullptr);
    if (cp) {
        T_EQ(cp->lang, std::string("racket"));
        T_EQ(cp->content, (LineRange{1, 3}));
        T_EQ(cp->style, CodeStyle::scribble("codeblock", ""));
    }
    T_EQ(code.lines, (LineRange{0, 4}));
    T_EQ(code.hidden_start, (std::vector<uint32_t>{12, 0, 0, 0}));
    T_EQ(code.hidden_end, (std::vector<uint32_t>{0, 0, 0, 3}));

    // @code inline; @verbatim alone is a code block.
    const Element& inline_code = st.tops[8].elements[0];
    InlineDoc doc = crate_inline(st.tops[8].lines.start, inline_code, TABLES);
    T_EQ(text_kind(inline_code), TextKind::paragraph());
    std::vector<InlineKind> codes;
    for (const auto& sp : doc.spans) {
        if (sp.kind.tag == InlineTag::Code) codes.push_back(sp.kind);
    }
    T_EQ(codes.size(), (size_t)1);

    const Element& verb = st.tops[10].elements[0];
    const CodeEl* vp = verb.code_el();
    T_CHECK(vp != nullptr);
    if (vp) {
        T_EQ(vp->lang, std::string(""));
        T_EQ(vp->style, CodeStyle::scribble("verbatim", ""));
        T_EQ(vp->content, (LineRange{0, 1}));
    }

    const Element& img = st.tops[12].elements[0];
    const ImagesEl* ip = img.images_el();
    T_CHECK(ip != nullptr);
    if (ip) {
        T_EQ(ip->items.size(), (size_t)1);
        T_EQ(ip->items[0].src, std::string("straw.png"));
        T_EQ(ip->items[0].alt, std::string("A straw"));
        T_EQ(ip->items[0].scale, std::optional<float>(0.5f));
    }
    T_EQ(img.hidden_start, (std::vector<uint32_t>{32}));
    T_EQ(img.hidden_end, (std::vector<uint32_t>{1}));

    // Inline image stays in the paragraph.
    const Element& inline_img = st.tops[14].elements[0];
    T_EQ(text_kind(inline_img), TextKind::paragraph());
    T_EQ(inline_img.hidden_start, (std::vector<uint32_t>{0}));

    const Element& fig = st.tops[16].elements[0];
    const ImagesEl* fp = fig.images_el();
    T_CHECK(fp != nullptr);
    if (fp) {
        T_EQ(fp->items[0].src, std::string("straw.png"));
        T_CHECK(fp->directive.has_value());
        if (fp->directive) T_EQ(fp->directive->name, std::string("figure"));
    }

    const Element& math = st.tops[18].elements[0];
    T_EQ(data_tag(math), 2);
    T_EQ(math.hidden_start, (std::vector<uint32_t>{6}));
    T_EQ(math.hidden_end, (std::vector<uint32_t>{1}));
    T_EQ(st.tops[20].kind, TopKind::Paragraph);
}

void test_margin_notes_are_collected() {
    const std::string text = std::string(
        "@title{Notes}\n"
        "\n"
        "A paragraph with a @margin-note{first note} inside.\n"
        "\n"
        "Another with @margin-note*[#:footnote? #t]{second} and @footnote{third}.\n"
        "\n"
        "@margin-note{standalone note}\n"
        "\n"
        "Last @bold{with @margin-note{nested}}.\n");
    TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
    Structure st = parse::parse_document(buf, DocLang::Scribble);
    std::vector<std::tuple<uint32_t, bool, std::string, std::string>> notes;
    for (const auto& n : st.defs.notes) {
        notes.emplace_back(n.line, n.footnote, n.command, n.text);
    }
    T_EQ(notes, (std::vector<std::tuple<uint32_t, bool, std::string, std::string>>{
                    {2u, false, "margin-note", "first note"},
                    {4u, true, "margin-note*", "second"},
                    {4u, true, "footnote", "third"},
                    {6u, false, "margin-note", "standalone note"},
                    {8u, false, "margin-note", "nested"}}));
    // Notes on one line are ordered by their column.
    std::vector<uint32_t> columns;
    for (const auto& n : st.defs.notes) columns.push_back(n.column);
    T_EQ(columns, (std::vector<uint32_t>{19, 13, 55, 0, 16}));
    // The paragraph keeps its shape (notes are inline anchors).
    T_EQ(st.tops[2].elements.size(), (size_t)1);
    T_EQ(st.tops[4].elements.size(), (size_t)1);
    T_EQ(st.tops[6].elements.size(), (size_t)1);
    T_EQ(st.tops[8].elements.size(), (size_t)1);
    T_EQ(text_kind(st.tops[6].elements[0]), TextKind::paragraph());

    // The sidebar can locate each note's source range.
    for (const auto& top : st.tops) {
        auto spans = parse::scribble::notes_in_block(buf, top.lines.start);
        for (const auto& s : spans) {
            std::string_view body = buf.slice(s.body.start, s.body.end);
            T_CHECK(!body.empty());
            size_t ps = s.body.start > 0 ? s.body.start - 1 : 0;
            T_CHECK(buf.slice(ps, s.body.start) == "{");
        }
    }
    auto spans = parse::scribble::notes_in_block(buf, st.tops[4].lines.start);
    T_EQ(spans.size(), (size_t)2);
    T_EQ(buf.slice(spans[0].body.start, spans[0].body.end), std::string_view("second"));
    T_CHECK(spans[0].footnote && spans[0].has_footnote_option);
    T_CHECK(spans[0].opts.has_value());
    if (spans[0].opts) {
        T_EQ(buf.slice(spans[0].opts->start, spans[0].opts->end),
             std::string_view("#:footnote? #t"));
    }
    T_EQ(spans[1].command, std::string("footnote"));
}

const std::string RACKET = std::string(
    "#lang scribble/base\n"
    "@;{ a block\n"
    "   comment }\n"
    "@(require scriblib/figure)\n"
    "(define x 10)\n"
    "(provide x)\n"
    "\n"
    "(not a form) just text\n"
    "\n"
    "@table-of-contents\n"
    "\n"
    "@include-section[\"milk.scrbl\"]\n"
    "\n"
    "text @; trailing comment\n"
    "more text\n");

void test_racket_forms_and_comments() {
    Structure st = parse_scr(RACKET);
    // The block comment and the three Racket forms share one paragraph block.
    T_EQ(top_kinds(st), (std::vector<TopKind>{
                            TopKind::Meta, TopKind::Comment, TopKind::Gap, TopKind::Paragraph,
                            TopKind::Gap, TopKind::Meta, TopKind::Gap, TopKind::Meta,
                            TopKind::Gap, TopKind::Paragraph, TopKind::Gap}));
    T_EQ(st.tops[1].elements.size(), (size_t)4);
    T_EQ(text_kind(st.tops[1].elements[0]), TextKind::comment());
    T_EQ(st.tops[1].elements[0].lines, (LineRange{0, 2}));
    for (size_t i = 1; i < st.tops[1].elements.size(); ++i) {
        T_EQ(text_kind(st.tops[1].elements[i]), TextKind::meta());
    }
    T_EQ(st.tops[1].elements[1].lines, (LineRange{2, 3}));
    T_EQ(st.tops[1].elements[2].lines, (LineRange{3, 4}));
    T_EQ(text_kind(st.tops[3].elements[0]), TextKind::paragraph());
    T_EQ(st.tops[3].elements[0].lines, (LineRange{0, 1}));
    InlineDoc inline_doc = crate_inline(st.tops[9].lines.start, st.tops[9].elements[0], RACKET);
    T_CHECK(!inline_doc.spans.empty() && inline_doc.spans[0].kind.tag == InlineTag::Raw);
}

void test_incremental_update_matches_full_reparse() {
    const std::string start = std::string(
        "#lang scribble/base\n\n@title{Doc}\n\nFirst para with @bold{bold}.\n\n"
        "@itemlist[@item{a}\n          @item{b}]\n\n@centered{\n  mid\n}\nafter\n");
    TextBuffer buf = TextBuffer::from_lf_text(start, LineBreak::Lf);
    Structure st = parse::parse_document(buf, DocLang::Scribble);
    // One-entry transactions: each edit is its own undo step.
    std::vector<EditOp> undo;
    struct Edit {
        size_t s;
        size_t e;
        const char* text;
    };
    size_t len0 = buf.len();
    const std::vector<Edit> edits = {
        {24, 24, "The "},
        {44, 44, "{"},
        {44, 45, ""},
        {len0 - 3, len0 - 3, "\n\n@margin-note{note}\n"},
        {len0, len0, "@tabular[#:sep @hspace[1]]{(list (list \"a\" \"b\"))}\n"},
        {len0, len0, "\n@codeblock|{\nfn main() {}\n}|\n"},
        {60, 61, "\n"},
    };
    for (const auto& ed : edits) {
        size_t s = ed.s < buf.len() ? ed.s : buf.len();
        size_t e = ed.e < buf.len() ? ed.e : buf.len();
        EditOp op = buf.replace(s, e, ed.text);
        undo.push_back(op);
        parse::update(st, buf, op.start, op.removed.size(), op.inserted.size());
        Structure full = parse::parse_document(buf, DocLang::Scribble);
        T_EQ(signature(st), signature(full));
        T_EQ(st.defs.headings, full.defs.headings);
        T_EQ(st.defs.notes, full.defs.notes);
    }
    for (auto it = undo.rbegin(); it != undo.rend(); ++it) {
        const EditOp& op = *it;
        EditOp inv = buf.replace(op.start, op.start + op.inserted.size(), op.removed);
        T_EQ(inv.inserted, op.removed);
        parse::update(st, buf, op.start, 0, op.removed.size());
        Structure full = parse::parse_document(buf, DocLang::Scribble);
        T_EQ(signature(st), signature(full));
    }
    T_EQ(buf.to_string(), start);
}

void test_malformed_input_never_loses_text() {
    const std::vector<std::string> samples = {
        "@centered{ never closed\n\nstill inside\n\n@title{X}\n",
        "@itemlist[@item{a]\n\n@item{b}\n",
        "@\n@ \n@@\n@|\n@|{x\n@tabular[\n@codeblock|{\nunclosed\n",
        "@section[#:tag \"x\"{title}\n@bold{text @italic{unclosed}\n",
        "@math{\n\n$$\n@image[]\n@figure\n\n@;{unclosed comment\n\nafter\n",
        "@nested{@nested{@nested{deep}}}\n@(a (b (c\n\n@2htdp/image\n",
    };
    for (const auto& text : samples) {
        TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
        Structure st = parse::parse_document(buf, DocLang::Scribble);
        uint32_t covered = 0;
        for (const auto& t : st.tops) covered += t.lines.len();
        T_EQ(covered, (uint32_t)buf.line_count());
        for (size_t li = 0; li < buf.line_count(); ++li) {
            std::string_view line = buf.line_text(li);
            if (trim(line).empty()) continue;
            uint32_t l32 = (uint32_t)li;
            auto top = st.top_at_line(l32);
            check_msg(top.has_value(), text + ": line " + std::to_string(li) + " has no top");
            if (top) {
                uint32_t rel = l32 - st.tops[*top].lines.start;
                bool found = false;
                for (const auto& e : st.tops[*top].elements) {
                    if (e.lines.contains(rel)) {
                        found = true;
                        break;
                    }
                }
                check_msg(found, text + ": line " + std::to_string(li) + " has no element");
            }
        }
        for (size_t end = 0; end < text.size(); ++end) {
            unsigned char b = (unsigned char)text[end];
            bool boundary = end == 0 || (b & 0xC0) != 0x80;
            if (!boundary) continue;
            TextBuffer cut =
                TextBuffer::from_lf_text(std::string_view(text).substr(0, end), LineBreak::Lf);
            Structure cut_st = parse::parse_document(cut, DocLang::Scribble);
            uint32_t ccovered = 0;
            for (const auto& t : cut_st.tops) ccovered += t.lines.len();
            T_EQ(ccovered, (uint32_t)cut.line_count());
        }
    }
    // Hidden ranges never exceed their lines.
    TextBuffer buf = TextBuffer::from_lf_text(MOUSE, LineBreak::Lf);
    Structure st = parse::parse_document(buf, DocLang::Scribble);
    check_hidden(buf, st);
}

void test_real_documents_parse_fully() {
    const char* names[] = {"scribble-1-getting-started-html.txt",
                           "scribble-3-1-base-document-format-html.txt",
                           "scribble-4-2-1-typesetting-code-html.txt"};
    for (const char* name : names) {
        std::string text;
        bool found = false;
        const std::string candidates[] = {
            std::string("docs/syntax-txt/") + name,
            std::string("../../2026-12/Macabea/docs/syntax-txt/") + name,
        };
        for (const auto& path : candidates) {
            std::ifstream in(path, std::ios::binary);
            if (!in) continue;
            std::ostringstream ss;
            ss << in.rdbuf();
            text = ss.str();
            found = true;
            break;
        }
        if (!found) continue;
        std::string norm;
        norm.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
            norm.push_back(text[i]);
        }
        TextBuffer buf = TextBuffer::from_lf_text(norm, LineBreak::Lf);
        Structure st = parse::parse_document(buf, DocLang::Scribble);
        uint32_t covered = 0;
        for (const auto& t : st.tops) covered += t.lines.len();
        T_EQ(covered, (uint32_t)buf.line_count());
        check_hidden(buf, st);
    }

    std::string big = "#lang scribble/base\n\n@title{Big}\n\n";
    for (int i = 0; i < 20000; ++i) {
        std::string n = std::to_string(i);
        big += "@section{Section " + n + "}\n\nParagraph " + n +
               " with @bold{bold} and @math{x^{" + n + "}}.\n\n@itemlist[@item{one} @item{two}]\n\n";
    }
    TextBuffer buf = TextBuffer::from_lf_text(big, LineBreak::Lf);
    auto t0 = std::chrono::steady_clock::now();
    Structure st = parse::parse_document(buf, DocLang::Scribble);
    auto t1 = std::chrono::steady_clock::now();
    double full = std::chrono::duration<double>(t1 - t0).count();
    auto t2 = std::chrono::steady_clock::now();
    size_t mid = buf.line_start(buf.line_count() / 2 + 1);
    EditOp op = buf.replace(mid, mid, "hello ");
    parse::update(st, buf, op.start, 0, op.inserted.size());
    auto t3 = std::chrono::steady_clock::now();
    double inc = std::chrono::duration<double>(t3 - t2).count();
    std::fprintf(stderr, "scribble full parse of %zu lines: %.4fs, incremental: %.6fs\n",
                 buf.line_count(), full, inc);
    Structure reparsed = parse::parse_document(buf, DocLang::Scribble);
    T_EQ(signature(st), signature(reparsed));
    T_EQ(st.defs.headings, reparsed.defs.headings);
    T_CHECK(inc < full / 5);
}

void test_code_language_option_spellings() {
    // The manual documents #:lang; #:language is taken as a synonym, and a
    // #lang line inside the body still wins when there is no option.
    const std::string text = std::string(
        "@codeblock[#:language \"ocaml\"]|{\n"
        "let x = 1\n"
        "}|\n"
        "\n"
        "@codeblock[#:lang \"prolog\"]|{\n"
        "member(X, [X|_]).\n"
        "}|\n"
        "\n"
        "@codeblock|{\n"
        "#lang racket\n"
        "(+ 1 2)\n"
        "}|\n");
    Structure st = parse_scr(text);
    std::vector<std::pair<std::string, std::string>> langs;
    for (const auto& top : st.tops) {
        if (top.elements.empty()) continue;
        const CodeEl* cp = top.elements[0].code_el();
        if (!cp) continue;
        check_msg(cp->style.tag == CodeStyle::Tag::Scribble, "expected scribble code style");
        langs.emplace_back(cp->lang, cp->style.options);
    }
    T_EQ(langs, (std::vector<std::pair<std::string, std::string>>{
                    {"ocaml", "#:language \"ocaml\""},
                    {"prolog", "#:lang \"prolog\""},
                    {"racket", ""}}));
}

// ---- Scribble table tests --------------------------------------------------

TableEl table_of(std::string_view text, DocLang lang) {
    TextBuffer buf = TextBuffer::from_text(text);
    Structure st = parse::parse_document(buf, lang);
    for (const auto& t : st.tops) {
        for (const auto& e : t.elements) {
            if (const TableEl* tb = e.table_el()) return *tb;
        }
    }
    check_msg(false, "no table found");
    return TableEl{};
}

TableEl make_table(TableSyntax syntax, std::vector<std::vector<std::string>> rows,
                   size_t header_rows, std::vector<Align> aligns) {
    TableEl t;
    t.syntax = syntax;
    t.rows = std::move(rows);
    t.header_rows = header_rows;
    t.aligns = std::move(aligns);
    return t;
}

std::string assert_round_trips(DocLang lang, const TableEl& table) {
    std::string text = parse::render_table(table);
    TableEl back = table_of(text + "\n", lang);
    T_EQ(back.syntax, table.syntax);
    T_EQ(back.rows, table.rows);
    T_EQ(back.header_rows, table.header_rows);
    T_EQ(back.aligns, table.aligns);
    return text;
}

void test_scribble_tables() {
    std::vector<std::vector<std::string>> rows = {{"a", "b"}, {"c", "d"}};
    TableEl list = make_table(TableSyntax::ScribbleList, rows, 0, {Align::None, Align::None});
    list.head = "@tabular";
    assert_round_trips(DocLang::Scribble, list);

    TableEl styled = make_table(TableSyntax::ScribbleList,
                                {{"@bold{Hi}", "there \"friend\""}, {"2", "3"}}, 0,
                                {Align::None, Align::None});
    styled.head = "@tabular";
    std::string text = assert_round_trips(DocLang::Scribble, styled);
    T_CHECK(text.find("@bold{Hi}") != std::string::npos);
    T_CHECK(text.find(R"(\"friend\")") != std::string::npos);

    TableEl row_form = make_table(TableSyntax::ScribbleRow, rows, 0, {Align::None, Align::None});
    row_form.head = "@tabular";
    text = assert_round_trips(DocLang::Scribble, row_form);
    T_CHECK(text.find("@row[@cell{a} @cell{b}]") != std::string::npos);

    TableEl with_options = make_table(TableSyntax::ScribbleList, {{"a", "b"}}, 0,
                                      {Align::Left, Align::Right});
    with_options.head = "@tabular";
    with_options.options = {{"#:sep", "@hspace[1]"}, {"#:column-properties", "'(left right)"}};
    text = assert_round_trips(DocLang::Scribble, with_options);
    T_CHECK(text.find("#:column-properties '(left right)") != std::string::npos);
}

// ---- Scribble inline unit tests ---------------------------------------------

void test_inline_styles_links_and_symbols() {
    InlineDoc d = parse_inline_str(
        "He's @smaller{small} and @bold{way @larger{too @larger{big}}}. "
        "@italic[\"Yummy!\"]");
    T_EQ(span_kinds(d), (std::vector<InlineKind>{
                            ik_text(InlineTag::Symbol, "\xE2\x80\x99"),
                            ik_text(InlineTag::Command, "smaller"),
                            ik_simple(InlineTag::Bold),
                            ik_text(InlineTag::Command, "larger"),
                            ik_text(InlineTag::Command, "larger"),
                            ik_simple(InlineTag::Italic)}));
    T_EQ(content_of(d, 2), std::string_view("way @larger{too @larger{big}}"));
    T_EQ(content_of(d, 5), std::string_view("Yummy!"));

    InlineDoc d2 = parse_inline_str(
        "See @hyperlink[\"https://x.y\"]{the site} and @url[\"https://z.z\"] plus "
        "@|{user@host}|.");
    T_EQ(span_kinds(d2), (std::vector<InlineKind>{ik_link(LinkTarget::url("https://x.y")),
                                                  ik_simple(InlineTag::Url),
                                                  ik_simple(InlineTag::Plain)}));
    T_EQ(content_of(d2, 0), std::string_view("the site"));
    T_EQ(content_of(d2, 1), std::string_view("https://z.z"));
    T_EQ(content_of(d2, 2), std::string_view("user@host"));

    InlineDoc d3 = parse_inline_str("a---b--c \x60\x60q'' \"open\" @~ @._ end");
    std::vector<std::string> syms;
    for (const auto& sp : d3.spans) {
        T_CHECK(sp.kind.tag == InlineTag::Symbol);
        if (sp.kind.tag == InlineTag::Symbol) syms.push_back(sp.kind.text);
    }
    T_EQ(syms, (std::vector<std::string>{"\xE2\x80\x94", "\xE2\x80\x93",
                                         "\xE2\x80\x9C", "\xE2\x80\x9D",
                                         "\xE2\x80\x9C", "\xE2\x80\x9D",
                                         "\xC2\xA0", "."}));
}

void test_inline_math_images_notes_comments() {
    InlineDoc d = parse_inline_str(
        "Value @math{x^2} and @image[\"a.png\"]{alt} with @margin-note{note text} and "
        "@footnote{fn} here @; eol\nnext");
    T_EQ(span_kinds(d),
         (std::vector<InlineKind>{ik_math(MathDelim::Scribble, false),
                                  ik_image("a.png", "alt"),
                                  ik_note(NoteRef{"margin-note", false, false}),
                                  ik_note(NoteRef{"footnote", true, false}),
                                  ik_simple(InlineTag::Raw)}));
    T_EQ(content_of(d, 0), std::string_view("x^2"));
    T_EQ(d.object_count, (uint32_t)2);
    InlineDoc eq = parse_inline_str("before @equation{\\sum_i i} after");
    T_CHECK(!eq.spans.empty());
    if (!eq.spans.empty()) {
        T_CHECK(eq.spans[0].kind.tag == InlineTag::Math && eq.spans[0].kind.display);
    }
    T_EQ(content_of(eq, 0), std::string_view("\\sum_i i"));
    InlineDoc mn = parse_inline_str("@margin-note[#:footnote? #t]{x}");
    T_CHECK(!mn.spans.empty());
    if (!mn.spans.empty()) {
        T_CHECK(mn.spans[0].kind.tag == InlineTag::Note && mn.spans[0].kind.note.footnote &&
                mn.spans[0].kind.note.has_footnote_option);
    }
    InlineDoc mix = parse_inline_str(
        "@bold{@tt{x}} @(number->string (+ 1 2)) @code[#:lang \"racket\"]|{(a b)}|");
    T_EQ(span_kinds(mix), (std::vector<InlineKind>{ik_simple(InlineTag::Bold),
                                                   ik_simple(InlineTag::Code),
                                                   ik_simple(InlineTag::Raw),
                                                   ik_simple(InlineTag::Code)}));
    T_EQ(content_of(mix, 3), std::string_view("(a b)"));
    InlineDoc plain = parse_inline_str("plain text, no markup; user@example.com");
    for (const auto& sp : plain.spans) T_CHECK(sp.kind.tag == InlineTag::Command);
}

// ---- Scribble scanner unit tests --------------------------------------------

void test_scanner_basics() {
    auto cmd = [](std::string_view t) { return parse::scribble::scan::command_at(t, 0, 0); };
    {
        std::string t = "@title{On the Cookie}";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) {
            T_EQ(c->name(t), std::string_view("title"));
            T_EQ(c->body_text(t), std::string_view("On the Cookie"));
            T_EQ(c->end, t.size());
            T_EQ(c->opener_len(), (size_t)7);
        }
    }
    {
        std::string t = "@italic[#:style 'x \"a]\"]{Yummy!} tail";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) {
            T_EQ(c->opts_text(t), std::string_view("#:style 'x \"a]\""));
            T_EQ(c->body_text(t), std::string_view("Yummy!"));
            T_EQ(c->end, t.size() - 5);
        }
    }
    {
        std::string t = "@bold{way @larger{too @larger{big}}}.";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) T_EQ(c->body_text(t), std::string_view("way @larger{too @larger{big}}"));
    }
    {
        std::string t = "@verbatim|{@(number->string (+ 1 2))}| rest";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) {
            T_CHECK(c->prefab);
            T_EQ(c->body_text(t), std::string_view("@(number->string (+ 1 2))"));
            T_EQ(c->closer, (size_t)2);
        }
    }
    {
        std::string t = "@|{literal @ stuff}|";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) {
            T_EQ(c->name(t), std::string_view(""));
            T_EQ(c->body_text(t), std::string_view("literal @ stuff"));
        }
    }
    {
        std::string t = "@(require scriblib/figure)";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) {
            T_CHECK(c->kind == parse::scribble::scan::CmdKind::Racket);
            T_EQ(c->end, t.size());
        }
    }
    {
        std::string t = "@;{ multi\nline {nested} } after";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) {
            T_CHECK(c->kind == parse::scribble::scan::CmdKind::BlockComment);
            T_CHECK(c->is_multiline(t));
            T_EQ(std::string_view(t).substr(c->end), std::string_view(" after"));
        }
    }
    {
        std::string t = "@; line comment } unbalanced";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) {
            T_CHECK(c->kind == parse::scribble::scan::CmdKind::LineComment);
            T_EQ(c->end, t.size());
        }
    }
    T_CHECK(!cmd("@ plain").has_value());
    T_CHECK(!cmd("@").has_value());
    T_CHECK(!cmd("@centered{never closed").has_value());
    T_CHECK(!cmd("x").has_value());
    {
        std::string t = "@item{two\nlines}";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) T_CHECK(c->is_multiline(t));
    }
    {
        std::string t = "@code[#:lang \"at-exp racket\"]|{@bold{Hi}}|";
        auto c = cmd(t);
        T_CHECK(c.has_value());
        if (c) {
            T_EQ(c->opts_text(t), std::string_view("#:lang \"at-exp racket\""));
            T_EQ(c->body_text(t), std::string_view("@bold{Hi}"));
        }
    }
}

void test_tracker_finds_paragraph_ends() {
    {
        parse::scribble::scan::Tracker tr;
        tr.push_line("@centered{");
        T_EQ(tr.depth(), (size_t)1);
        tr.push_line("  @bold{Cookies Wanted}");
        T_EQ(tr.depth(), (size_t)1);
        T_EQ(tr.depth(), (size_t)1);  // a blank line here must not end the block
        tr.push_line("");
        T_EQ(tr.depth(), (size_t)1);
        tr.push_line("}");
        T_EQ(tr.depth(), (size_t)0);
        tr.push_line("and see.");
        T_EQ(tr.depth(), (size_t)0);
    }
    {
        parse::scribble::scan::Tracker tr;
        tr.push_line("@itemlist[@item{a");
        T_EQ(tr.depth(), (size_t)2);
        tr.push_line("  b}]");
        T_EQ(tr.depth(), (size_t)0);
    }
    {
        parse::scribble::scan::Tracker tr;
        tr.push_line("@; a comment with { unbalanced [ brackets");
        T_EQ(tr.depth(), (size_t)0);
        tr.push_line("@;{ block");
        T_EQ(tr.depth(), (size_t)1);
        tr.push_line("comment }");
        T_EQ(tr.depth(), (size_t)0);
    }
    {
        parse::scribble::scan::Tracker tr;
        tr.push_line("@tabular[#:sep @hspace[1]");
        T_EQ(tr.depth(), (size_t)1);
        tr.push_line("       (list (list \"a;{b\") (list \"c\" \"d\"))]");
        T_EQ(tr.depth(), (size_t)0);
    }
    {
        parse::scribble::scan::Tracker tr;
        tr.push_line("@verbatim|{");
        T_EQ(tr.depth(), (size_t)1);
        tr.push_line("  if (x) { }");
        T_EQ(tr.depth(), (size_t)1);
        tr.push_line("}|");
        T_EQ(tr.depth(), (size_t)0);
    }
}

void test_tokenizer() {
    using parse::scribble::scan::Range;
    {
        std::string text = "#:sep @hspace[1] (list (list \"a\" @bold{B}) (list \"c\" \"d\"))";
        auto toks = parse::scribble::scan::racket_tokens(text, Range{0, (size_t)-1});
        bool any_sep = false;
        for (const auto& t : toks) {
            if (t.is_atom("#:sep")) any_sep = true;
        }
        T_CHECK(any_sep);
        T_EQ(parse::scribble::scan::strings(toks),
             (std::vector<std::string_view>{"a", "c", "d"}));
        T_EQ(parse::scribble::scan::commands(toks).size(), (size_t)2);
    }
    {
        std::string text = "[#:lang \"at-exp racket\"]";
        auto toks = parse::scribble::scan::racket_tokens(text, Range{1, text.size() - 1});
        auto lang = parse::scribble::scan::keyword_arg(toks, text, "#:lang");
        T_CHECK(lang.has_value());
        if (lang) T_EQ(*lang, std::string("at-exp racket"));
    }
    {
        std::string text = "[\"str.png\" @elem{A straw}]";
        auto toks = parse::scribble::scan::racket_tokens(text, Range{1, text.size() - 1});
        auto strs = parse::scribble::scan::strings(toks);
        T_EQ(strs.size(), (size_t)1);
        if (!strs.empty()) T_EQ(strs[0], std::string_view("str.png"));
    }
}

struct TestCase {
    const char* name;
    void (*fn)();
};

}  // namespace

int run_scribble_tests() {
    int before = testutil::g_failures;
    const TestCase cases[] = {
        {"getting_started_document", test_getting_started_document},
        {"blocks_inside_paragraphs_are_split", test_blocks_inside_paragraphs_are_split},
        {"an_item_without_text_is_an_item_of_its_list",
         test_an_item_without_text_is_an_item_of_its_list},
        {"lists_tables_code_images_math", test_lists_tables_code_images_math},
        {"margin_notes_are_collected", test_margin_notes_are_collected},
        {"racket_forms_and_comments", test_racket_forms_and_comments},
        {"incremental_update_matches_full_reparse", test_incremental_update_matches_full_reparse},
        {"malformed_input_never_loses_text", test_malformed_input_never_loses_text},
        {"real_documents_parse_fully", test_real_documents_parse_fully},
        {"code_language_option_spellings", test_code_language_option_spellings},
        {"scribble_tables", test_scribble_tables},
        {"inline_styles_links_and_symbols", test_inline_styles_links_and_symbols},
        {"inline_math_images_notes_comments", test_inline_math_images_notes_comments},
        {"scanner_basics", test_scanner_basics},
        {"tracker_finds_paragraph_ends", test_tracker_finds_paragraph_ends},
        {"tokenizer", test_tokenizer},
    };
    for (const auto& c : cases) {
        int f0 = testutil::g_failures;
        c.fn();
        if (testutil::g_failures != f0) {
            std::fprintf(stderr, "test %s: %d failure(s)\n", c.name, testutil::g_failures - f0);
        }
    }
    return testutil::g_failures - before;
}

int main() {
    int failures = run_scribble_tests();
    std::printf("scribble tests: %d checks, %d failures\n", testutil::g_checks, failures);
    return failures == 0 ? 0 : 1;
}
