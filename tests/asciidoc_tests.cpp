#include "test_util.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/buffer.h"
#include "core/model.h"
#include "core/parse.h"
#include "core/textutil.h"

using namespace macabea::core;
namespace adoc = macabea::core::parse::asciidoc;

namespace macabea::core::parse::asciidoc::tables {
using ByteRange = std::pair<size_t, size_t>;
std::vector<std::vector<std::vector<ByteRange>>> layout(
    const std::vector<std::string_view>& lines, const std::vector<size_t>& starts,
    std::optional<size_t> cols);
std::string cell_text(std::string_view raw);
std::string escape_cell(std::string_view text);
}  // namespace macabea::core::parse::asciidoc::tables

namespace tables = macabea::core::parse::asciidoc::tables;

namespace {

// ---------------------------------------------------------------------------
// Helpers

static LineRange L(uint32_t a, uint32_t b) { return LineRange{a, b}; }

static Structure parse_adoc(std::string_view text) {
    TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
    return parse::parse_document(buf, DocLang::AsciiDoc);
}

static int data_tag(const ElData& d) {
    if (el_is_text(d)) return 0;
    if (el_is_code(d)) return 1;
    if (el_is_math(d)) return 2;
    if (el_is_table(d)) return 3;
    if (el_is_images(d)) return 4;
    if (el_is_rule(d)) return 5;
    return -1;
}

static std::string top_kind_name(TopKind k) {
    switch (k) {
        case TopKind::Gap: return "Gap";
        case TopKind::Paragraph: return "Paragraph";
        case TopKind::Heading: return "Heading";
        case TopKind::Code: return "Code";
        case TopKind::Math: return "Math";
        case TopKind::Table: return "Table";
        case TopKind::Images: return "Images";
        case TopKind::Rule: return "Rule";
        case TopKind::Quote: return "Quote";
        case TopKind::List: return "List";
        case TopKind::Directive: return "Directive";
        case TopKind::Comment: return "Comment";
        case TopKind::Raw: return "Raw";
        case TopKind::Meta: return "Meta";
    }
    return "?";
}

static std::string range_str(LineRange r) {
    return std::to_string(r.start) + ".." + std::to_string(r.end);
}

static std::string u32_vec_str(const std::vector<uint32_t>& v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += ", ";
        out += std::to_string(v[i]);
    }
    out += "]";
    return out;
}

static std::string marker_str(const std::optional<Marker>& m) {
    if (!m) return "None";
    switch (m->kind) {
        case Marker::Kind::Bullet: return "Some(Bullet)";
        case Marker::Kind::Number: return "Some(Number(" + std::to_string(m->number) + "))";
        case Marker::Kind::Text: return "Some(Text(" + m->text + "))";
    }
    return "None";
}

static std::string signature(const Structure& st) {
    std::string out;
    char buf[64];
    for (const auto& t : st.tops) {
        out += top_kind_name(t.kind);
        out += range_str(t.lines);
        out += "[";
        for (const auto& e : t.elements) {
            out += std::to_string(data_tag(e.data));
            out += range_str(e.lines);
            out += "h" + u32_vec_str(e.hidden_start);
            out += "e" + u32_vec_str(e.hidden_end);
            out += "m" + marker_str(e.marker);
            out += "q" + std::to_string((int)e.quote);
            std::snprintf(buf, sizeof(buf), "i%.2f", (double)e.indent_em);
            out += buf;
            out += "g" + std::to_string((int)e.gap_before) + " ";
        }
        out += "]\n";
    }
    return out;
}

static std::vector<TopKind> kinds(const Structure& st) {
    std::vector<TopKind> out;
    for (const auto& t : st.tops) out.push_back(t.kind);
    return out;
}

static TextKind text_kind(const Element& el) {
    const TextEl* te = el.text_el();
    if (!te) {
        T_CHECK(te != nullptr);
        return TextKind::paragraph();
    }
    return te->kind;
}

static const CodeEl& code(const Element& el) {
    const CodeEl* c = el.code_el();
    if (!c) {
        T_CHECK(c != nullptr);
        static const CodeEl dummy{};
        return dummy;
    }
    return *c;
}

static const TableEl& table_of(const Element& el) {
    const TableEl* t = el.table_el();
    if (!t) {
        T_CHECK(t != nullptr);
        static const TableEl dummy{};
        return dummy;
    }
    return *t;
}

static bool frame_is(const Element& el, Admonition kind, bool top, bool bottom, uint16_t indent) {
    return el.frame.has_value() && el.frame->kind == kind && el.frame->top == top &&
           el.frame->bottom == bottom && el.frame->indent == indent;
}

using SpanRec = std::tuple<size_t, size_t, InlineKind>;

static SpanRec sp(size_t a, size_t b, InlineKind k) { return SpanRec{a, b, std::move(k)}; }

static InlineDoc parse_inline_doc(std::string_view text) {
    return adoc::parse_inline(text, DocDefs{});
}

static std::vector<SpanRec> spans(std::string_view text) {
    InlineDoc doc = parse_inline_doc(text);
    std::vector<SpanRec> out;
    for (const auto& s : doc.spans) out.push_back(sp((size_t)s.start, (size_t)s.end, s.kind));
    return out;
}

static std::string kind_name(const InlineKind& k) {
    switch (k.tag) {
        case InlineTag::Symbol: return "Symbol";
        case InlineTag::Math: return "Math";
        case InlineTag::Link: return "Link";
        case InlineTag::Image: return "Image";
        case InlineTag::Bold: return "Bold";
        case InlineTag::Italic: return "Italic";
        case InlineTag::Strikethrough: return "Strikethrough";
        case InlineTag::Underline: return "Underline";
        case InlineTag::Code: return "Code";
        case InlineTag::Subscript: return "Subscript";
        case InlineTag::Superscript: return "Superscript";
        case InlineTag::FootnoteRef: return "FootnoteRef";
        case InlineTag::Url: return "Url";
        case InlineTag::Note: return "Note";
        case InlineTag::Command: return "Command";
        case InlineTag::Plain: return "Plain";
        case InlineTag::Raw: return "Raw";
        case InlineTag::Escape: return "Escape";
    }
    return "?";
}

static std::vector<std::string> shown(std::string_view text) {
    InlineDoc doc = parse_inline_doc(text);
    std::vector<std::string> out;
    for (const auto& s : doc.spans) {
        if (s.kind.tag == InlineTag::Symbol) {
            out.push_back("Symbol`" + s.kind.text + "`");
        } else {
            std::string content = doc.text.substr(s.content_start, s.content_end - s.content_start);
            out.push_back(kind_name(s.kind) + "`" + content + "`");
        }
    }
    return out;
}

static std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) {
            std::string_view l = text.substr(pos);
            if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
            out.push_back(l);
            break;
        }
        std::string_view l = text.substr(pos, nl - pos);
        if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
        out.push_back(l);
        pos = nl + 1;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Tests

static void test_the_language_is_known_by_its_file_names() {
    T_EQ(lang::from_extension("adoc"), std::optional<DocLang>(DocLang::AsciiDoc));
    T_EQ(lang::from_extension("ADOC"), std::optional<DocLang>(DocLang::AsciiDoc));
    T_EQ(lang::from_path("docs/manual.adoc"), std::optional<DocLang>(DocLang::AsciiDoc));
    T_EQ(lang::from_path("docs/manual.asciidoc"), std::optional<DocLang>(DocLang::AsciiDoc));
    T_EQ(lang::from_path("README.adoc"), std::optional<DocLang>(DocLang::AsciiDoc));
    T_EQ(lang::from_name("AsciiDoc"), std::optional<DocLang>(DocLang::AsciiDoc));
    T_EQ(lang::from_name("adoc"), std::optional<DocLang>(DocLang::AsciiDoc));
    T_EQ(std::string(lang::config_name(DocLang::AsciiDoc)), std::string("asciidoc"));
    T_EQ(std::string(lang::extension(DocLang::AsciiDoc)), std::string("adoc"));
    T_CHECK(lang::is_document_file("notes.adoc"));
    T_FALSE(lang::is_document_file("notes.doc"));
}

static void test_titles_sections_and_underlined_titles() {
    Structure st = parse_adoc(
        "= Document Title\n\n"
        "== Level 1\n\n"
        "=== Level 2\n\n"
        "==== L3\n\n"
        "===== L4\n\n"
        "====== L5\n\n"
        "Level 1b\n---------\n\n"
        "Level 2b\n~~~~~~~~\n\n"
        "Text\n\n"
        "=Not a title\n");
    std::vector<TopKind> want_kinds = {
        TopKind::Heading, TopKind::Gap, TopKind::Heading, TopKind::Gap,
        TopKind::Heading, TopKind::Gap, TopKind::Heading, TopKind::Gap,
        TopKind::Heading, TopKind::Gap, TopKind::Heading, TopKind::Gap,
        TopKind::Heading, TopKind::Gap, TopKind::Heading, TopKind::Gap,
        TopKind::Paragraph, TopKind::Gap, TopKind::Paragraph, TopKind::Gap};
    T_EQ(kinds(st), want_kinds);
    const Element& title = st.tops[0].elements[0];
    T_EQ(title.lines, L(0, 1));
    T_EQ(text_kind(title), TextKind::title_k());
    T_EQ(title.hidden_start, (std::vector<uint32_t>{2}));
    T_EQ(title.hidden_end, (std::vector<uint32_t>{0}));
    T_EQ(text_kind(st.tops[2].elements[0]), TextKind::heading(1));
    T_EQ(text_kind(st.tops[4].elements[0]), TextKind::heading(2));
    T_EQ(text_kind(st.tops[10].elements[0]), TextKind::heading(5));
    const Element& under = st.tops[12].elements[0];
    T_EQ(under.lines, L(0, 2));
    T_EQ(text_kind(under), TextKind::heading(1));
    T_EQ(under.hidden_start, (std::vector<uint32_t>{0, 9}));
    T_EQ(under.hidden_end, (std::vector<uint32_t>{0, 0}));
    T_EQ(text_kind(st.tops[14].elements[0]), TextKind::heading(2));
    T_EQ(text_kind(st.tops[16].elements[0]), TextKind::paragraph());
    std::vector<std::pair<uint8_t, std::string>> headings;
    for (const auto& h : st.defs.headings) headings.emplace_back(h.level, h.text);
    std::vector<std::pair<uint8_t, std::string>> want_headings = {
        {0, "Document Title"}, {1, "Level 1"}, {2, "Level 2"}, {3, "L3"},
        {4, "L4"}, {5, "L5"}, {1, "Level 1b"}, {2, "Level 2b"}};
    T_EQ(headings, want_headings);
}

static void test_an_underline_makes_a_title_only_when_it_fits_it() {
    Structure st = parse_adoc("Title\n=====\n\nHi\n----\ncode\n----\n\n介绍\n----\n\nLong title\n-\n");
    T_EQ(text_kind(st.tops[0].elements[0]), TextKind::title_k());
    T_EQ(text_kind(st.tops[2].elements[0]), TextKind::paragraph());
    const CodeEl& c = code(st.tops[3].elements[0]);
    T_CHECK(c.style.tag == CodeStyle::Tag::Delimited && c.style.ch == '-' && c.style.len == 4);
    T_EQ(text_kind(st.tops[5].elements[0]), TextKind::heading(1));
    T_EQ(text_kind(st.tops[7].elements[0]), TextKind::paragraph());
    Structure st2 = parse_adoc(".Title\n------\n\n");
    T_EQ(kinds(st2), (std::vector<TopKind>{TopKind::Code}));
}

static void test_paragraphs_with_titles_attributes_and_anchors() {
    Structure st = parse_adoc(
        ".Optional title\nParagraph with *bold*.\n\n"
        "[quote, Author, Source]\nQuoted paragraph.\n\n"
        "[source,python]\nprint('hello again')\n\n"
        "  literal paragraph\n  second line\n\n"
        "[[anchor]]\n[#second]\nAnchored paragraph.\n\n"
        "[width=\"40%\"]\nA paragraph with a named attribute.\n");
    std::vector<TopKind> want_kinds = {
        TopKind::Paragraph, TopKind::Gap, TopKind::Paragraph, TopKind::Gap,
        TopKind::Code, TopKind::Gap, TopKind::Code, TopKind::Gap,
        TopKind::Paragraph, TopKind::Gap, TopKind::Paragraph, TopKind::Gap};
    T_EQ(kinds(st), want_kinds);
    const TopBlock& top0 = st.tops[0];
    T_EQ(top0.elements[0].lines, L(0, 1));
    T_EQ(text_kind(top0.elements[0]), TextKind::caption());
    T_EQ(top0.elements[0].hidden_start, (std::vector<uint32_t>{1}));
    T_EQ(top0.elements[1].lines, L(1, 2));
    T_EQ(text_kind(top0.elements[1]), TextKind::paragraph());

    const TopBlock& top2 = st.tops[2];
    T_EQ(top2.elements.size(), (size_t)1);
    T_EQ(text_kind(top2.elements[0]), TextKind::paragraph());
    T_EQ(top2.elements[0].quote, (uint8_t)1);
    T_EQ(top2.elements[0].lines, L(0, 2));
    T_EQ(top2.elements[0].hidden_start, (std::vector<uint32_t>{23, 0}));

    const CodeEl& c4 = code(st.tops[4].elements[0]);
    T_EQ(st.tops[4].elements[0].lines, L(0, 2));
    T_EQ(c4.content, L(1, 2));
    T_EQ(c4.lang, std::string("python"));
    T_EQ(c4.style, CodeStyle::delimited('-', 0, "[source,python]"));
    T_EQ(st.tops[4].elements[0].hidden_start, (std::vector<uint32_t>{15, 0}));

    const CodeEl& c6 = code(st.tops[6].elements[0]);
    T_EQ(c6.lang, std::string(""));
    T_EQ(c6.style, CodeStyle::delimited('.', 0, ""));
    T_EQ(st.tops[6].elements[0].hidden_start, (std::vector<uint32_t>{2, 2}));

    const TopBlock& top8 = st.tops[8];
    T_EQ(top8.elements[0].lines, L(0, 2));
    T_EQ(text_kind(top8.elements[0]), TextKind::meta());
    T_EQ(top8.elements[1].lines, L(2, 3));
    T_EQ(text_kind(top8.elements[1]), TextKind::paragraph());
    const TopBlock& top10 = st.tops[10];
    T_EQ(top10.elements[0].lines, L(0, 1));
    T_EQ(text_kind(top10.elements[0]), TextKind::meta());
    T_EQ(top10.elements[1].lines, L(1, 2));
    T_EQ(text_kind(top10.elements[1]), TextKind::paragraph());
    T_EQ(top10.elements[1].quote, (uint8_t)0);
}

static void test_delimited_blocks() {
    Structure st = parse_adoc(
        "[source,python]\n----\nprint(\"hi\")\n----\n\n"
        "[literal]\n....\n  kept   as is\n....\n\n"
        ".Example title\n====\nInside the example.\n\n* bullet\n====\n\n"
        "[quote, Author, Source]\n____\nQuoted text.\n____\n\n"
        "****\nSidebar text.\n****\n\n"
        "////\nhidden\n////\n\n"
        "++++\n<b>raw</b>\n++++\n\n"
        "--\nopen block\n--\n\n"
        "[caption=\"Custom: \"]\n=====\ncontent\n=====\n");
    std::vector<TopKind> want_kinds = {
        TopKind::Code, TopKind::Gap, TopKind::Code, TopKind::Gap,
        TopKind::Directive, TopKind::Gap, TopKind::Quote, TopKind::Gap,
        TopKind::Directive, TopKind::Gap, TopKind::Comment, TopKind::Gap,
        TopKind::Raw, TopKind::Gap, TopKind::Paragraph, TopKind::Gap,
        TopKind::Directive, TopKind::Gap};
    T_EQ(kinds(st), want_kinds);

    const Element& el0 = st.tops[0].elements[0];
    const CodeEl& c0 = code(el0);
    T_EQ(el0.lines, L(0, 4));
    T_EQ(c0.content, L(2, 3));
    T_EQ(c0.lang, std::string("python"));
    T_EQ(c0.info, std::string(""));
    T_EQ(c0.style, CodeStyle::delimited('-', 4, "[source,python]"));
    T_EQ(el0.hidden_start, (std::vector<uint32_t>{15, 4, 0, 4}));
    T_EQ(el0.hidden_end, (std::vector<uint32_t>{0, 0, 0, 0}));

    const Element& el2 = st.tops[2].elements[0];
    const CodeEl& c2 = code(el2);
    T_EQ(c2.lang, std::string(""));
    T_EQ(c2.content, L(2, 3));
    T_EQ(c2.style, CodeStyle::delimited('.', 4, "[literal]"));
    T_EQ(el2.hidden_start, (std::vector<uint32_t>{9, 4, 0, 4}));

    const TopBlock& top4 = st.tops[4];
    T_EQ(text_kind(top4.elements[0]),
         TextKind::admonition_title(Admonition::Other, "Example title"));
    T_EQ(top4.elements[0].lines, L(0, 2));
    T_EQ(top4.elements[0].hidden_start, (std::vector<uint32_t>{14, 4}));
    T_CHECK(frame_is(top4.elements[0], Admonition::Other, true, false, 0));
    T_EQ(top4.elements[1].lines, L(2, 3));
    T_EQ(text_kind(top4.elements[1]), TextKind::paragraph());
    T_EQ(top4.elements[1].indent_em, 1.0f);
    T_EQ(top4.elements[1].quote, (uint8_t)0);
    T_CHECK(top4.elements[1].frame.has_value() && !top4.elements[1].frame->top &&
            !top4.elements[1].frame->bottom);
    T_EQ(top4.elements[2].lines, L(4, 5));
    T_EQ(text_kind(top4.elements[2]), TextKind::list_item());
    T_EQ(top4.elements[2].marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(top4.elements[2].indent_em, 2.75f);
    T_CHECK(top4.elements[2].frame.has_value() && top4.elements[2].frame->bottom);
    T_EQ(top4.elements[3].lines, L(5, 6));
    T_EQ(text_kind(top4.elements[3]), TextKind::meta());
    T_EQ(top4.elements[3].hidden_start, (std::vector<uint32_t>{4}));

    const TopBlock& top6 = st.tops[6];
    T_EQ(top6.elements[0].lines, L(0, 2));
    T_EQ(top6.elements[0].hidden_start, (std::vector<uint32_t>{23, 4}));
    T_EQ(top6.elements[1].quote, (uint8_t)1);
    T_EQ(top6.elements[1].indent_em, 1.0f);
    T_EQ(top6.elements[2].lines, L(3, 4));
    T_EQ(top6.elements[2].hidden_start, (std::vector<uint32_t>{4}));

    const TopBlock& top8 = st.tops[8];
    T_EQ(text_kind(top8.elements[0]),
         TextKind::admonition_title(Admonition::Other, "Sidebar"));
    T_EQ(top8.elements[1].lines, L(1, 2));
    T_EQ(text_kind(top8.elements[1]), TextKind::paragraph());

    const TopBlock& top10 = st.tops[10];
    T_EQ(top10.elements[0].lines, L(0, 3));
    T_EQ(text_kind(top10.elements[0]), TextKind::comment());
    T_EQ(top10.elements[0].hidden_start, (std::vector<uint32_t>{0, 0, 0}));
    const TopBlock& top12 = st.tops[12];
    T_EQ(top12.elements[0].lines, L(0, 3));
    T_EQ(text_kind(top12.elements[0]), TextKind::meta());

    const TopBlock& top14 = st.tops[14];
    T_EQ(top14.elements[0].lines, L(0, 1));
    T_EQ(top14.elements[0].hidden_start, (std::vector<uint32_t>{2}));
    T_EQ(top14.elements[1].lines, L(1, 2));
    T_EQ(text_kind(top14.elements[1]), TextKind::paragraph());

    const TopBlock& top16 = st.tops[16];
    T_EQ(text_kind(top16.elements[0]),
         TextKind::admonition_title(Admonition::Other, "Custom: "));
    T_EQ(top16.elements[0].lines, L(0, 2));
}

static void test_admonitions() {
    Structure st = parse_adoc(
        "NOTE: Single paragraph note.\n\n"
        ".Optional Title\nTIP: Tip with a title.\n\n"
        "[IMPORTANT]\nBlock form.\n\n"
        "[WARNING]\n====\nwarning in example\n====\n\n"
        ".Caution title\n[CAUTION]\nCaution paragraph.\n\n"
        "normal text\n");
    std::vector<TopKind> want_kinds = {
        TopKind::Directive, TopKind::Gap, TopKind::Directive, TopKind::Gap,
        TopKind::Directive, TopKind::Gap, TopKind::Directive, TopKind::Gap,
        TopKind::Directive, TopKind::Gap, TopKind::Paragraph, TopKind::Gap};
    T_EQ(kinds(st), want_kinds);

    const Element& el = st.tops[0].elements[0];
    T_EQ(el.lines, L(0, 1));
    T_EQ(text_kind(el), TextKind::paragraph());
    T_EQ(el.hidden_start, (std::vector<uint32_t>{6}));
    T_EQ(el.marker, std::optional<Marker>(Marker::text_m("Note")));
    T_CHECK(frame_is(el, Admonition::Note, true, true, 0));

    const TopBlock& top2 = st.tops[2];
    T_EQ(text_kind(top2.elements[0]),
         TextKind::admonition_title(Admonition::Tip, "Optional Title"));
    T_EQ(top2.elements[0].lines, L(0, 1));
    T_EQ(top2.elements[0].hidden_start, (std::vector<uint32_t>{15}));
    T_EQ(top2.elements[1].lines, L(1, 2));
    T_EQ(top2.elements[1].hidden_start, (std::vector<uint32_t>{5}));
    T_CHECK(!top2.elements[1].marker.has_value());
    T_CHECK(frame_is(top2.elements[1], Admonition::Tip, false, true, 0));

    const TopBlock& top4 = st.tops[4];
    T_EQ(text_kind(top4.elements[0]),
         TextKind::admonition_title(Admonition::Important, ""));
    T_EQ(top4.elements[0].lines, L(0, 1));
    T_EQ(top4.elements[0].hidden_start, (std::vector<uint32_t>{11}));
    T_EQ(top4.elements[1].lines, L(1, 2));
    T_EQ(top4.elements[1].indent_em, 1.0f);
    T_CHECK(frame_is(top4.elements[1], Admonition::Important, false, true, 0));

    const TopBlock& top6 = st.tops[6];
    T_EQ(top6.elements[0].lines, L(0, 2));
    T_EQ(top6.elements[0].hidden_start, (std::vector<uint32_t>{9, 4}));
    T_EQ(top6.elements[1].lines, L(2, 3));
    T_EQ(top6.elements[1].indent_em, 1.0f);
    T_CHECK(top6.elements[1].frame.has_value() && top6.elements[1].frame->bottom);
    T_EQ(top6.elements[2].lines, L(3, 4));
    T_EQ(top6.elements[2].hidden_start, (std::vector<uint32_t>{4}));
    T_CHECK(top6.elements[2].frame.has_value() && top6.elements[2].frame->bottom);

    const TopBlock& top8 = st.tops[8];
    T_EQ(text_kind(top8.elements[0]),
         TextKind::admonition_title(Admonition::Caution, "Caution title"));
    T_EQ(top8.elements[0].lines, L(0, 2));
    T_EQ(top8.elements[0].hidden_start, (std::vector<uint32_t>{14, 9}));
    T_EQ(top8.elements[1].lines, L(2, 3));
}

static void test_lists_of_every_kind() {
    Structure st = parse_adoc(
        "* bullet\n"
        "* second bullet\n  continued lazily\n"
        "* third\n\n  with a second paragraph\n\n"
        "- dash item\n- another\n\n"
        ". ordered\n. second\n.. nested ordered\n\n"
        "1. numbered\n2. numbered two\na) lettered\niv. roman\n\n"
        "* item with a listing\n+\n----\ncode\n----\n+\n  and a continuation\n\n"
        "plain\n");
    std::vector<TopKind> want_kinds = {
        TopKind::List, TopKind::Gap, TopKind::List, TopKind::Gap, TopKind::List,
        TopKind::Gap, TopKind::List, TopKind::Gap, TopKind::Paragraph, TopKind::Gap};
    T_EQ(kinds(st), want_kinds);

    const TopBlock& top = st.tops[0];
    const Element& e0 = top.elements[0];
    T_EQ(e0.lines, L(0, 1));
    T_EQ(e0.hidden_start, (std::vector<uint32_t>{2}));
    T_EQ(e0.marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(e0.indent_em, 1.75f);
    T_EQ(e0.gap_before, (uint8_t)0);
    const Element& e1 = top.elements[1];
    T_EQ(e1.lines, L(1, 3));
    T_EQ(e1.hidden_start, (std::vector<uint32_t>{2, 2}));
    T_EQ(e1.marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(e1.indent_em, 1.75f);
    T_EQ(e1.gap_before, (uint8_t)0);
    const Element& e2 = top.elements[2];
    T_EQ(e2.lines, L(3, 4));
    T_EQ(e2.hidden_start, (std::vector<uint32_t>{2}));
    T_EQ(e2.marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(e2.indent_em, 1.75f);
    T_EQ(e2.gap_before, (uint8_t)0);
    const Element& e3 = top.elements[3];
    T_EQ(e3.lines, L(5, 6));
    T_EQ(text_kind(e3), TextKind::paragraph());
    T_CHECK(!e3.marker.has_value());
    T_EQ(e3.indent_em, 1.75f);
    T_EQ(e3.gap_before, (uint8_t)1);
    const Element& e4 = top.elements[4];
    T_EQ(e4.lines, L(7, 8));
    T_EQ(e4.hidden_start, (std::vector<uint32_t>{2}));
    T_EQ(e4.marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(e4.indent_em, 1.75f);
    T_EQ(e4.gap_before, (uint8_t)0);
    const Element& e5 = top.elements[5];
    T_EQ(e5.lines, L(8, 9));
    T_EQ(e5.hidden_start, (std::vector<uint32_t>{2}));
    T_EQ(e5.marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(e5.indent_em, 1.75f);
    T_EQ(e5.gap_before, (uint8_t)0);

    const TopBlock& top2 = st.tops[2];
    std::vector<std::optional<Marker>> markers2;
    std::vector<float> indents2;
    for (const auto& e : top2.elements) {
        markers2.push_back(e.marker);
        indents2.push_back(e.indent_em);
    }
    T_EQ(markers2, (std::vector<std::optional<Marker>>{
                       Marker::number_m(1), Marker::number_m(2), Marker::number_m(1)}));
    T_EQ(indents2, (std::vector<float>{1.75f, 1.75f, 3.5f}));
    T_EQ(top2.elements[2].lines, L(2, 3));

    const TopBlock& top4 = st.tops[4];
    std::vector<std::optional<Marker>> markers4;
    for (const auto& e : top4.elements) markers4.push_back(e.marker);
    T_EQ(markers4, (std::vector<std::optional<Marker>>{
                       Marker::number_m(1), Marker::number_m(2), Marker::text_m("a)"),
                       Marker::text_m("iv.")}));

    const TopBlock& top6 = st.tops[6];
    auto shape = [&](size_t i) {
        const Element& e = top6.elements[i];
        return std::make_tuple(data_tag(e.data), e.lines, e.hidden_start, e.indent_em);
    };
    T_EQ(shape(0), std::make_tuple(0, L(0, 1), std::vector<uint32_t>{2}, 1.75f));
    T_EQ(top6.elements[0].marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(text_kind(top6.elements[0]), TextKind::list_item());
    T_EQ(shape(1), std::make_tuple(0, L(1, 2), std::vector<uint32_t>{1}, 1.75f));
    T_EQ(text_kind(top6.elements[1]), TextKind::meta());
    T_EQ(shape(2), std::make_tuple(1, L(2, 5), std::vector<uint32_t>{4, 0, 4}, 1.75f));
    T_EQ(code(top6.elements[2]).content, L(3, 4));
    T_EQ(shape(3), std::make_tuple(0, L(5, 6), std::vector<uint32_t>{1}, 1.75f));
    T_EQ(shape(4), std::make_tuple(0, L(6, 7), std::vector<uint32_t>{2}, 1.75f));
    T_EQ(text_kind(st.tops[8].elements[0]), TextKind::paragraph());
}

static void test_labeled_lists() {
    Structure st = parse_adoc(
        "term 1:: definition one\n\n"
        "term 2::\n  definition two\n  second line\n\n"
        "term 3;; def 3\n\n"
        "term 4::: def 4\n\n"
        "after\n");
    T_EQ(kinds(st), (std::vector<TopKind>{TopKind::List, TopKind::Gap, TopKind::Paragraph,
                                          TopKind::Gap}));
    const TopBlock& top = st.tops[0];
    const Element& el0 = top.elements[0];
    T_EQ(el0.lines, L(0, 1));
    T_EQ(text_kind(el0), TextKind::paragraph());
    T_EQ(spans("term 1:: definition one"),
         (std::vector<SpanRec>{sp(0, 6, ik_simple(InlineTag::Bold)),
                               sp(6, 8, ik_text(InlineTag::Symbol, ": "))}));

    const Element& el1 = top.elements[1];
    T_EQ(el1.lines, L(2, 3));
    T_EQ(text_kind(el1), TextKind::term());
    T_EQ(el1.gap_before, (uint8_t)1);
    T_EQ(el1.hidden_start, (std::vector<uint32_t>{0}));
    T_EQ(el1.hidden_end, (std::vector<uint32_t>{2}));
    const Element& el2 = top.elements[2];
    T_EQ(el2.lines, L(3, 5));
    T_EQ(text_kind(el2), TextKind::definition());
    T_EQ(el2.hidden_start, (std::vector<uint32_t>{2, 2}));
    T_EQ(el2.indent_em, 1.75f);

    const Element& el3 = top.elements[3];
    T_EQ(el3.lines, L(6, 7));
    T_EQ(text_kind(el3), TextKind::paragraph());
    T_EQ(el3.gap_before, (uint8_t)1);
    {
        std::vector<SpanRec> s3 = spans("term 3;; def 3");
        T_CHECK(!s3.empty());
        if (!s3.empty()) T_CHECK(std::get<2>(s3[0]) == ik_simple(InlineTag::Bold));
    }
    const Element& el4 = top.elements[4];
    T_EQ(el4.lines, L(8, 9));
    T_EQ(text_kind(el4), TextKind::paragraph());
    T_EQ(el4.gap_before, (uint8_t)1);
    T_EQ(spans("term 4::: def 4"),
         (std::vector<SpanRec>{sp(0, 6, ik_simple(InlineTag::Bold)),
                               sp(6, 9, ik_text(InlineTag::Symbol, ": "))}));

    Structure ind = parse_adoc(
        "[horizontal]\n    Term 2.1;;\n        Definition 2.1\n    Term 2.2;;\n        Definition 2.2\n");
    int terms = 0, defs = 0;
    for (const auto& t : ind.tops) {
        for (const auto& e : t.elements) {
            TextKind k = text_kind(e);
            if (k == TextKind::term()) ++terms;
            if (k == TextKind::definition()) ++defs;
        }
    }
    T_EQ(terms, 2);
    T_EQ(defs, 2);
    for (const auto& t : ind.tops) T_CHECK(t.kind != TopKind::Code);
    T_EQ(text_kind(st.tops[2].elements[0]), TextKind::paragraph());
}

static void test_psv_tables() {
    Structure st = parse_adoc(
        "[cols=\"1,1\",options=\"header\"]\n|===\n|Name |Age\n|Alice |30\n|Bob |25\n|===\n\n"
        ".Widths\n[width=\"45%\"]\n|=======\n|1 |2 |A\n|3 |4 |B\n|=======\n\n"
        "[cols=\"<,^,>\"]\n|===\n|a\n|b\n|c\n|===\n\n"
        "[cols=\"1,1\"]\n|===\n|multi\nline cell |x\n|\\|escaped |y\n|===\n\n"
        "|===\n|1 |2\n|===\n");
    int table_tops = 0;
    for (TopKind k : kinds(st)) {
        if (k == TopKind::Table) ++table_tops;
    }
    T_EQ(table_tops, 5);

    const Element& el = st.tops[0].elements[0];
    T_EQ(el.lines, L(0, 6));
    T_EQ(el.hidden_start, (std::vector<uint32_t>{29, 4, 10, 10, 8, 4}));
    const TableEl& t0 = table_of(el);
    T_EQ(t0.syntax, TableSyntax::Psv);
    T_EQ(t0.rows, (std::vector<std::vector<std::string>>{
                      {"Name", "Age"}, {"Alice", "30"}, {"Bob", "25"}}));
    T_EQ(t0.header_rows, (size_t)1);
    T_EQ(t0.aligns, (std::vector<Align>{Align::None, Align::None}));
    T_EQ(t0.options, (std::vector<std::pair<std::string, std::string>>{
                         {"cols", "1,1"}, {"options", "header"}}));

    T_EQ(text_kind(st.tops[2].elements[0]), TextKind::caption());
    const TableEl& t2 = table_of(st.tops[2].elements[1]);
    T_EQ(t2.rows, (std::vector<std::vector<std::string>>{{"1", "2", "A"}, {"3", "4", "B"}}));
    T_EQ(t2.header_rows, (size_t)0);
    T_EQ(t2.aligns, (std::vector<Align>{}));
    T_EQ(t2.options, (std::vector<std::pair<std::string, std::string>>{{"width", "45%"}}));

    const TableEl& t4 = table_of(st.tops[4].elements[0]);
    T_EQ(t4.aligns, (std::vector<Align>{Align::Left, Align::Center, Align::Right}));
    T_EQ(t4.rows, (std::vector<std::vector<std::string>>{{"a", "b", "c"}}));

    const TableEl& t6 = table_of(st.tops[6].elements[0]);
    T_EQ(t6.rows, (std::vector<std::vector<std::string>>{
                      {"multi\nline cell", "x"}, {"|escaped", "y"}}));
    const TableEl& t8 = table_of(st.tops[8].elements[0]);
    T_EQ(t8.rows, (std::vector<std::vector<std::string>>{{"1", "2"}}));

    TableEl t;
    t.syntax = TableSyntax::Psv;
    t.rows = {{"a|b", "c\nd"}};
    t.header_rows = 1;
    t.aligns = {Align::Left, Align::None};
    t.options = {{"width", "45%"}, {"options", "header,footer"}};
    std::string written = adoc::render_psv_table(t);
    T_EQ(written,
         std::string("[width=\"45%\"]\n[cols=\"<,1\"]\n[options=\"header,footer\"]\n|===\n|a\\|b |c\nd\n|==="));
    Structure reread = parse_adoc(written + "\n");
    const TableEl& rt = table_of(reread.tops[0].elements[0]);
    T_EQ(rt.rows, (std::vector<std::vector<std::string>>{{"a|b", "c\nd"}}));
    T_EQ(rt.header_rows, (size_t)1);
    T_EQ(rt.aligns, (std::vector<Align>{Align::Left, Align::None}));
    T_EQ(rt.options, (std::vector<std::pair<std::string, std::string>>{
                         {"width", "45%"}, {"cols", "<,1"}, {"options", "header,footer"}}));
    T_CHECK(table_supports_multiline_cells(TableSyntax::Psv));
}

static void test_images_formulas_rules_and_comments() {
    Structure st = parse_adoc(
        "image::tiger.png[Tiger image,120,align=\"right\"]\n\n"
        "The inline image:tiger.png[alt=\"Tiger\",width=100] comes along.\n\n"
        "[latexmath]\n++++\n\\sqrt{4} = 2\n++++\n\n"
        "Inline latexmath:[x^2] formula.\n\n"
        "[stem]\n++++\ny = x\n++++\n\n"
        "''''\n\n<<<\n\n'''\n\n// Comment line\n\n////\nblock\ncomment\n////\n");
    std::vector<TopKind> want_kinds = {
        TopKind::Images, TopKind::Gap, TopKind::Paragraph, TopKind::Gap,
        TopKind::Math, TopKind::Gap, TopKind::Paragraph, TopKind::Gap,
        TopKind::Math, TopKind::Gap, TopKind::Rule, TopKind::Gap,
        TopKind::Rule, TopKind::Gap, TopKind::Rule, TopKind::Gap,
        TopKind::Comment, TopKind::Gap, TopKind::Comment, TopKind::Gap};
    T_EQ(kinds(st), want_kinds);

    const Element& el = st.tops[0].elements[0];
    const ImagesEl* img = el.images_el();
    T_CHECK(img != nullptr);
    if (img) {
        T_EQ(img->items.size(), (size_t)1);
        T_EQ(img->items[0].src, std::string("tiger.png"));
        T_EQ(img->items[0].alt, std::string("Tiger image"));
        T_EQ(img->items[0].width, std::optional<uint32_t>(120));
        T_CHECK(!img->items[0].scale.has_value());
        T_CHECK(img->directive.has_value());
        if (img->directive) {
            T_EQ(img->directive->name, std::string("image"));
            T_EQ(img->directive->head,
                 std::string("image::tiger.png[Tiger image,120,align=\"right\"]"));
            T_EQ(img->directive->options,
                 (std::vector<std::pair<std::string, std::string>>{{"align", "right"}}));
        }
    }
    T_EQ(el.hidden_start, (std::vector<uint32_t>{47}));

    const Element& el4 = st.tops[4].elements[0];
    T_CHECK(el4.data == ElData{MathEl{MathDelim::Directive}});
    T_EQ(el4.lines, L(0, 4));
    T_EQ(el4.hidden_start, (std::vector<uint32_t>{11, 4, 0, 4}));
    const Element& el8 = st.tops[8].elements[0];
    T_EQ(el8.lines, L(0, 4));
    T_EQ(el8.hidden_start, (std::vector<uint32_t>{6, 4, 0, 4}));

    T_CHECK(std::holds_alternative<RuleData>(st.tops[10].elements[0].data));
    T_EQ(st.tops[10].elements[0].hidden_start, (std::vector<uint32_t>{4}));
    T_CHECK(std::holds_alternative<RuleData>(st.tops[12].elements[0].data));
    T_CHECK(std::holds_alternative<RuleData>(st.tops[14].elements[0].data));
    T_EQ(st.tops[14].elements[0].hidden_start, (std::vector<uint32_t>{3}));
    T_EQ(st.tops[16].elements[0].lines, L(0, 1));
    T_EQ(text_kind(st.tops[16].elements[0]), TextKind::comment());
    T_EQ(st.tops[18].elements[0].lines, L(0, 4));
    T_EQ(text_kind(st.tops[18].elements[0]), TextKind::comment());
}

static void test_inline_markup() {
    T_EQ(spans("normal, _italic_, *bold*, +mono+."),
         (std::vector<SpanRec>{sp(8, 16, ik_simple(InlineTag::Italic)),
                               sp(18, 24, ik_simple(InlineTag::Bold)),
                               sp(26, 32, ik_simple(InlineTag::Code))}));
    T_CHECK(spans("* not bold *").empty());
    T_CHECK(spans("H*2*O stays").empty());
    T_EQ(shown("Chars: n__i__**b**++m++[red]##r##"),
         (std::vector<std::string>{"Italic`i`", "Bold`b`",
                                   "Code`m`", "Plain`r`"}));
    T_EQ(shown("[red]#red text# [yellow-background]#on yellow# [big]*all bold* "
               "[blue line-through]*bold blue and line-through* [underline]#Underline text#"),
         (std::vector<std::string>{"Plain`red text`", "Plain`on yellow`",
                                   "Bold`all bold`",
                                   "Strikethrough`bold blue and line-through`",
                                   "Underline`Underline text`"}));
    T_EQ(shown("^super^ and ~sub~ and `ls -al` and +mono *bold*+ and "
               "`passthru *bold*`"),
         (std::vector<std::string>{"Superscript`super`", "Subscript`sub`",
                                   "Code`ls -al`", "Code`mono *bold*`",
                                   "Code`passthru *bold*`"}));
    T_EQ(shown("x^2^ and H~2~O"),
         (std::vector<std::string>{"Superscript`2`", "Subscript`2`"}));
    T_EQ(shown("Path: '/some/filez.txt', '.b'"),
         (std::vector<std::string>{"Italic`/some/filez.txt`", "Italic`.b`"}));
    {
        InlineDoc doc = parse_inline_doc("image:tiger.png[alt=\"Tiger\",width=100]");
        T_CHECK(!doc.spans.empty());
        if (!doc.spans.empty()) {
            T_CHECK(doc.spans[0].kind.tag == InlineTag::Image);
            T_EQ(doc.spans[0].kind.src, std::string("tiger.png"));
            T_EQ(doc.spans[0].kind.alt, std::string("Tiger"));
        }
    }
    T_EQ(shown("``double quoted'' and `single quoted' and it's and -- x --- y "
               "... a -> b <- c => d <= e (C) (R) (TM) &#65;"),
         (std::vector<std::string>{"Symbol`“`", "Symbol`”`",
                                   "Symbol`‘`", "Symbol`’`",
                                   "Symbol`’`", "Symbol`—`",
                                   "Symbol`—`", "Symbol`…`",
                                   "Symbol`→`", "Symbol`←`",
                                   "Symbol`⇒`", "Symbol`⇐`",
                                   "Symbol`©`", "Symbol`®`",
                                   "Symbol`™`", "Symbol`A`"}));
    {
        InlineDoc hb = parse_inline_doc("forced +\nline break");
        T_EQ(hb.spans.size(), (size_t)1);
        if (!hb.spans.empty()) {
            T_EQ(hb.spans[0].start, (uint32_t)7);
            T_EQ(hb.spans[0].end, (uint32_t)9);
            T_EQ(hb.spans[0].kind, ik_text(InlineTag::Symbol, "\n"));
        }
    }
    T_EQ(shown("\\*not bold\\* and +++_italic_+++ and t\\__e__st"),
         (std::vector<std::string>{"Escape`*`", "Escape`*`",
                                   "Plain`_italic_`", "Escape`_`"}));
    T_EQ(spans("See link:https://example.com[the site] and https://example.org/docs."),
         (std::vector<SpanRec>{
             sp(4, 38, ik_link(LinkTarget::url("https://example.com"))),
             sp(43, 67, ik_link(LinkTarget::url("https://example.org/docs")))}));
    T_EQ(spans("the image:tiger.png[Tiger,100] inline"),
         (std::vector<SpanRec>{sp(4, 30, ik_image("tiger.png", "Tiger,100"))}));
    {
        InlineDoc doc = parse_inline_doc("x latexmath:[\\frac{1}{2}] y stem:[z]");
        std::vector<std::tuple<size_t, size_t, std::string>> maths;
        int math_spans = 0;
        for (const auto& s : doc.spans) {
            if (s.kind.tag == InlineTag::Math) {
                ++math_spans;
                maths.emplace_back((size_t)s.start, (size_t)s.end,
                                   doc.text.substr(s.content_start, s.content_end - s.content_start));
                T_EQ(s.kind, ik_math(MathDelim::LatexMath, false));
            }
        }
        std::vector<std::tuple<size_t, size_t, std::string>> want_maths = {
            std::make_tuple((size_t)2, (size_t)25, std::string("\\frac{1}{2}")),
            std::make_tuple((size_t)28, (size_t)36, std::string("z"))};
        T_EQ(maths, want_maths);
        T_EQ(math_spans, 2);
        T_EQ(doc.object_count, (uint32_t)2);
    }
    {
        std::string a = "latexmath:[x\\in[0,1\\]]";
        std::string b = "latexmath:[\\mathbf 1[y\\in M\\]]";
        std::string text = a + " and " + b;
        InlineDoc doc = parse_inline_doc(text);
        std::vector<std::pair<uint32_t, uint32_t>> ends;
        for (const auto& s : doc.spans) ends.emplace_back(s.start, s.end);
        std::vector<std::pair<uint32_t, uint32_t>> want_ends = {
            {0, (uint32_t)a.size()}, {(uint32_t)(a.size() + 5), (uint32_t)text.size()}};
        T_EQ(ends, want_ends);
        std::vector<std::string> sources;
        for (const auto& s : doc.spans) {
            sources.push_back(
                math_source_of(s.kind, doc.text.substr(s.content_start, s.content_end - s.content_start)));
        }
        std::vector<std::string> want_sources = {"x\\in[0,1]", "\\mathbf 1[y\\in M]"};
        T_EQ(sources, want_sources);
    }
    {
        std::vector<std::string> texts = {"latexmath:[x\\in[0,1]]",
                                          "latexmath:[\\text{a \\] b}] end",
                                          "latexmath:[x\\in[0,1)] then latexmath:[y]"};
        std::vector<std::string> contents;
        for (const auto& t : texts) {
            InlineDoc d = parse_inline_doc(t);
            T_CHECK(!d.spans.empty());
            if (d.spans.empty()) continue;
            const InlineSpan& s = d.spans[0];
            T_CHECK(s.kind.tag == InlineTag::Math);
            contents.push_back(
                math_source_of(s.kind, d.text.substr(s.content_start, s.content_end - s.content_start)));
        }
        std::vector<std::string> want_contents = {"x\\in[0,1]", "\\text{a ] b}", "x\\in[0,1)"};
        T_EQ(contents, want_contents);
    }
    T_EQ(shown("a footnote:[note] and xref:[anchor] and pass:[raw]"),
         (std::vector<std::string>{"Raw`footnote:[note]`",
                                   "Raw`xref:[anchor]`", "Raw`pass:[raw]`"}));
    T_EQ(shown("Text // hidden\nmore"), (std::vector<std::string>{"Symbol``"}));
    T_EQ(spans("CPU:: The brain"),
         (std::vector<SpanRec>{sp(0, 3, ik_simple(InlineTag::Bold)),
                               sp(3, 5, ik_text(InlineTag::Symbol, ": "))}));
}

static void test_a_titled_quote_shows_its_title_once() {
    Structure st = parse_adoc(".Optional Title\n[quote, author, source]\n____\n*Quote* Block\n____\n");
    int captions = 0;
    for (const auto& el : st.tops[0].elements) {
        if (text_kind(el) == TextKind::caption()) ++captions;
    }
    T_EQ(captions, 1);
    bool has_quote = false;
    for (const auto& el : st.tops[0].elements) {
        if (el.quote == 1) has_quote = true;
    }
    T_CHECK(has_quote);
}

static void test_continuation_lines_lose_their_indentation() {
    Structure st = parse_adoc(
        "NOTE: This is an example\n      single-paragraph note.\n\none\n   two\n\n");
    const Element& el = st.tops[0].elements[0];
    T_EQ(el.lines, L(0, 2));
    T_EQ(el.hidden_start[1], (uint32_t)6);
    const Element& el2 = st.tops[2].elements[0];
    T_EQ(el2.lines, L(0, 2));
    T_EQ(el2.hidden_start, (std::vector<uint32_t>{0, 3}));
}

static void test_table_layout_finds_the_cells() {
    using BR = std::pair<size_t, size_t>;
    {
        std::vector<std::string_view> lines = {"|1 |2 |A", "  continued", "|3 |4 |B"};
        std::vector<size_t> starts = {0, 9, 20};
        auto rows = tables::layout(lines, starts, std::nullopt);
        std::vector<std::vector<std::vector<BR>>> want = {
            {{BR{1, 2}}, {BR{4, 5}}, {BR{7, 8}, BR{11, 20}}},
            {{BR{21, 22}}, {BR{24, 25}}, {BR{27, 28}}},
        };
        T_EQ(rows, want);
    }
    {
        std::vector<std::string_view> lines = {"|a |b", "c |d"};
        std::vector<size_t> starts = {0, 6};
        auto rows = tables::layout(lines, starts, (size_t)2);
        std::vector<std::vector<std::vector<BR>>> want = {
            {{BR{1, 2}}, {BR{4, 5}, BR{6, 7}}},
            {{BR{9, 10}}},
        };
        T_EQ(rows, want);
    }
    {
        std::vector<std::string_view> lines = {"|1 >s|2", "2.2+^.^|6"};
        std::vector<size_t> starts = {0, 8};
        auto rows = tables::layout(lines, starts, std::nullopt);
        std::vector<std::vector<std::vector<BR>>> want = {
            {{BR{1, 2}}, {BR{6, 7}}},
            {{BR{16, 17}}},
        };
        T_EQ(rows, want);
    }
    T_EQ(tables::escape_cell("a|b \\| c"), std::string("a\\|b \\| c"));
    T_EQ(tables::cell_text("a\\|b"), std::string("a|b"));
}

static void test_incremental_update_matches_full_reparse() {
    const std::string start =
        "= Title\n\n== Intro\n\nPara *bold*.\n\n[source]\n----\ncode\n----\n\n* a\n** b\n\nterm::\n  def\n\n|===\n|x |y\n|===\n";
    TextBuffer buf = TextBuffer::from_lf_text(start, LineBreak::Lf);
    Structure st = parse::parse_document(buf, DocLang::AsciiDoc);
    size_t base = buf.len();
    struct Edit {
        size_t s;
        size_t e;
        std::string text;
    };
    std::vector<Edit> edits = {
        {0, 0, "# "},
        {2, 4, "="},
        {20, 20, "\n\n[NOTE]\n====\nboxed\n====\n"},
        {40, 40, "s"},
        {base - 5, base - 5, "\nNOTE: careful\n"},
        {base, base, "\n\n[latexmath]\n++++\nx^2\n++++\n"},
        {base, base, "\n\nimage::pic.png[Pic]\n\n[literal]\n....\n  lit\n....\n"},
    };
    std::vector<EditOp> history;
    for (const auto& ed : edits) {
        size_t s = std::min(ed.s, buf.len());
        size_t e = std::min(ed.e, buf.len());
        EditOp op = buf.replace(s, e, ed.text);
        history.push_back(op);
        parse::update(st, buf, op.start, op.removed.size(), op.inserted.size());
        Structure full = parse::parse_document(buf, DocLang::AsciiDoc);
        T_EQ(signature(st), signature(full));
        T_EQ(st.defs.headings, full.defs.headings);
    }
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        EditOp back = buf.replace(it->start, it->start + it->inserted.size(), it->removed);
        parse::update(st, buf, back.start, 0, back.inserted.size());
        Structure full = parse::parse_document(buf, DocLang::AsciiDoc);
        T_EQ(signature(st), signature(full));
    }
    T_EQ(buf.to_string(), start);

    std::string big;
    big.reserve((size_t)20000 * 120);
    for (int i = 0; i < 20000; ++i) {
        std::string si = std::to_string(i);
        big += "Section " + si + "\n~~~~~~~~~~~~~\n\nParagraph " + si +
               " with *bold* and latexmath:[x^{" + si + "}].\n\n* item\n** nested\n\nNOTE: be careful " +
               si + "\n\n";
    }
    TextBuffer buf2 = TextBuffer::from_lf_text(big, LineBreak::Lf);
    auto t0 = std::chrono::steady_clock::now();
    Structure st2 = parse::parse_document(buf2, DocLang::AsciiDoc);
    auto full = std::chrono::steady_clock::now() - t0;
    t0 = std::chrono::steady_clock::now();
    size_t mid = buf2.line_start(buf2.line_count() / 2 + 1);
    EditOp op = buf2.replace(mid, mid, "hello ");
    parse::update(st2, buf2, op.start, 0, op.inserted.size());
    auto inc = std::chrono::steady_clock::now() - t0;
    Structure reparsed = parse::parse_document(buf2, DocLang::AsciiDoc);
    T_EQ(signature(st2), signature(reparsed));
    T_CHECK(inc < full / 5);
}

static void test_malformed_input_never_loses_text() {
    std::vector<std::string> samples = {
        "----\nunclosed listing\n\n=====\n\n....\nx\n\n____\n\n--\n\n++++\n\n//\n\n|===\n|a\n|b\n\n",
        "[NOTE]\n[unclosed\n[source\n[[id]\n.TITLE\n= \n==\n===  \n\n=====\n\n|\n||\n|a|\n",
        "* \n** \n. \n.. \n1. \na)\n+\n++\n+\n\nterm::\n::\n:: x\n;; y\n",
        "  indented\n   more\n\ttabbed\n\n\\|escape\n\\||\n[[[deep]]]\n[cols=\n|====\n|x\n",
        "'''\n''''\n'''''\n<<<\n<<\nimage::\nimage::x[\nimage::x[]\nlatexmath:[\nlatexmath:[]\n\nCAUTION:\n\nx\n+\n",
    };
    for (const auto& text : samples) {
        TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
        Structure st = parse::parse_document(buf, DocLang::AsciiDoc);
        uint32_t covered = 0;
        for (const auto& t : st.tops) covered += t.lines.len();
        T_EQ(covered, (uint32_t)buf.line_count());
        std::vector<std::string_view> lines = split_lines(text);
        for (size_t li = 0; li < lines.size(); ++li) {
            if (trim(lines[li]).empty()) continue;
            auto top = st.top_at_line((uint32_t)li);
            T_CHECK(top.has_value());
            if (!top) continue;
            uint32_t rel = (uint32_t)li - st.tops[*top].lines.start;
            bool found = false;
            for (const auto& e : st.tops[*top].elements) {
                if (e.lines.contains(rel)) {
                    found = true;
                    break;
                }
            }
            T_CHECK(found);
        }
        for (const auto& t : st.tops) {
            for (size_t k = 0; k + 1 < t.elements.size(); ++k) {
                T_CHECK(t.elements[k].lines.end <= t.elements[k + 1].lines.start);
            }
        }
        for (size_t end = 0; end < text.size(); ++end) {
            if (!utf8_is_boundary(text, end)) continue;
            TextBuffer cut =
                TextBuffer::from_lf_text(std::string_view(text).substr(0, end), LineBreak::Lf);
            (void)parse::parse_document(cut, DocLang::AsciiDoc);
        }
    }
}

}  // namespace

int run_asciidoc_tests() {
    int before_f = testutil::g_failures;
    int before_c = testutil::g_checks;
    test_the_language_is_known_by_its_file_names();
    test_titles_sections_and_underlined_titles();
    test_an_underline_makes_a_title_only_when_it_fits_it();
    test_paragraphs_with_titles_attributes_and_anchors();
    test_delimited_blocks();
    test_admonitions();
    test_lists_of_every_kind();
    test_labeled_lists();
    test_psv_tables();
    test_images_formulas_rules_and_comments();
    test_inline_markup();
    test_a_titled_quote_shows_its_title_once();
    test_continuation_lines_lose_their_indentation();
    test_table_layout_finds_the_cells();
    test_incremental_update_matches_full_reparse();
    test_malformed_input_never_loses_text();
    int checks = testutil::g_checks - before_c;
    int failures = testutil::g_failures - before_f;
    std::printf("asciidoc tests: %d checks, %d failures\n", checks, failures);
    return failures;
}

int main() { return run_asciidoc_tests() == 0 ? 0 : 1; }
