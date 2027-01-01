#include "test_util.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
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
namespace rest = macabea::core::parse::rest;

// ---------------------------------------------------------------------------
// Helpers

static Structure parse_rst(std::string_view text) {
    TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
    return parse::parse_document(buf, DocLang::Rest);
}

static LineRange rng(uint32_t a, uint32_t b) { return LineRange{a, b}; }

static TextKind text_kind(const Element& el) {
    const TextEl* te = el.text_el();
    if (!te) {
        T_CHECK(te != nullptr);
        return TextKind::paragraph();
    }
    return te->kind;
}

static std::vector<TopKind> kinds_of(const Structure& st) {
    std::vector<TopKind> out;
    for (const auto& t : st.tops) out.push_back(t.kind);
    return out;
}

static std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t p = text.find('\n', pos);
        if (p == std::string_view::npos) {
            if (pos < text.size()) out.emplace_back(text.substr(pos));
            break;
        }
        out.emplace_back(text.substr(pos, p - pos));
        pos = p + 1;
        if (pos == text.size()) break;
    }
    return out;
}

static size_t test_display_width(std::string_view s) {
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

static std::string top_kind_debug(TopKind k) {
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

template <typename T>
static void append_num_list(std::string& out, const std::vector<T>& v) {
    out.push_back('[');
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out.append(", ");
        out.append(std::to_string(v[i]));
    }
    out.push_back(']');
}

static std::string marker_debug(const std::optional<Marker>& m) {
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
    char buf[128];
    for (const auto& t : st.tops) {
        out += top_kind_debug(t.kind);
        std::snprintf(buf, sizeof(buf), "%u..%u[", t.lines.start, t.lines.end);
        out += buf;
        for (const auto& e : t.elements) {
            std::snprintf(buf, sizeof(buf), "%zu%u..%u", e.data.index(), e.lines.start, e.lines.end);
            out += buf;
            out += "h";
            append_num_list(out, e.hidden_start);
            out += "e";
            append_num_list(out, e.hidden_end);
            out += "m";
            out += marker_debug(e.marker);
            std::snprintf(buf, sizeof(buf), "q%ui%.2fg%u ", (unsigned)e.quote, (double)e.indent_em,
                          (unsigned)e.gap_before);
            out += buf;
        }
        out += "]\n";
    }
    return out;
}

// ---------------------------------------------------------------------------
// reST block tests

static void titles_transitions_literal_blocks() {
    Structure st = parse_rst(
        "=======\n Title\n=======\n\nTop\n===\n\nSub\n---\n\nIntro::\n\n    literal\n    code\n\nSub2\n---\n\n----\n\nlast\n");
    std::vector<TopKind> expected = {
        TopKind::Heading, TopKind::Gap, TopKind::Heading, TopKind::Gap, TopKind::Heading,
        TopKind::Gap, TopKind::Paragraph, TopKind::Gap, TopKind::Heading, TopKind::Gap,
        TopKind::Rule, TopKind::Gap, TopKind::Paragraph, TopKind::Gap};
    T_EQ(kinds_of(st), expected);

    const Element& t = st.tops[0].elements[0];
    T_EQ(t.lines, rng(0, 3));
    std::vector<uint32_t> hs{7, 0, 7};
    T_EQ(t.hidden_start, hs);
    T_EQ(text_kind(t), TextKind::heading_rest((uint16_t)(0x100 | (uint16_t)'=')));

    const Element& p = st.tops[6].elements[0];
    T_EQ(p.lines, rng(0, 1));
    std::vector<uint32_t> he{1};
    T_EQ(p.hidden_end, he);
    const Element& code = st.tops[6].elements[1];
    T_EQ(code.gap_before, (uint8_t)1);
    T_CHECK(code.code_el() != nullptr);
    if (const CodeEl* ce = code.code_el()) {
        T_EQ(ce->style, CodeStyle::literal());
        T_EQ(ce->content, rng(2, 4));
    }
    std::vector<uint32_t> chs{4, 4};
    T_EQ(code.hidden_start, chs);

    std::vector<uint8_t> levels;
    for (const auto& h : st.defs.headings) levels.push_back(h.level);
    std::vector<uint8_t> expected_levels{1, 2, 3, 3};
    T_EQ(levels, expected_levels);
    T_EQ(st.defs.headings[0].text, std::string("Title"));
    T_EQ(st.defs.headings[3].text, std::string("Sub2"));
    T_EQ(st.heading_styles.size(), (size_t)3);
}

static void directives_admonitions_images_math_code() {
    Structure st = parse_rst(
        ".. note:: Be careful\n\n   Body of the note.\n\n   Second paragraph.\n"
        "\n.. warning::\n\n.. image:: pic.png\n   :width: 200px\n   :alt: A picture\n"
        "\n.. figure:: f.png\n   :scale: 50\n\n   The caption.\n\n   Legend text.\n"
        "\n.. math::\n\n   x = \\frac{1}{2}\n"
        "\n.. code-block:: rust\n   :linenos:\n\n   fn main() {}\n"
        "\n.. _target: https://example.com\n"
        "\n.. this is a comment\n   continuing\n"
        "\nSee `target`_ and :math:`y^2`.\n");
    auto e = [&](size_t i) -> const TopBlock& { return st.tops[i]; };

    T_EQ(e(0).kind, TopKind::Directive);
    T_EQ(e(0).elements.size(), (size_t)3);
    {
        const Element& el = e(0).elements[0];
        T_CHECK(el.text_el() != nullptr);
        if (el.text_el()) {
            T_EQ(el.text_el()->kind, TextKind::admonition_title(Admonition::Note, "Be careful"));
        }
        T_CHECK(el.frame.has_value());
        if (el.frame) T_CHECK(el.frame->top && !el.frame->bottom);
    }
    std::vector<uint32_t> hs0{20, 0};
    T_EQ(e(0).elements[0].hidden_start, hs0);
    T_CHECK(e(0).elements[2].frame.has_value() && e(0).elements[2].frame->bottom);
    T_EQ(e(0).elements[2].gap_before, (uint8_t)1);
    std::vector<uint32_t> hs1{3};
    T_EQ(e(0).elements[1].hidden_start, hs1);

    const Element& w = e(2).elements[0];
    T_CHECK(w.frame.has_value() && w.frame->top && w.frame->bottom);

    const Element& img = e(4).elements[0];
    {
        T_CHECK(img.images_el() != nullptr);
        if (const ImagesEl* im = img.images_el()) {
            T_EQ(im->items[0].src, std::string("pic.png"));
            T_CHECK(im->items[0].width.has_value() && *im->items[0].width == 200u);
            T_EQ(im->items[0].alt, std::string("A picture"));
            T_CHECK(im->directive.has_value());
            if (im->directive) T_EQ(im->directive->options.size(), (size_t)2);
        }
    }
    T_EQ(img.lines, rng(0, 3));

    T_EQ(e(6).kind, TopKind::Images);
    T_EQ(e(6).elements.size(), (size_t)3);
    {
        const Element& fig0 = e(6).elements[0];
        T_CHECK(fig0.images_el() != nullptr);
        if (const ImagesEl* im = fig0.images_el()) {
            T_CHECK(im->items[0].scale.has_value());
            if (im->items[0].scale) T_CHECK(std::fabs(*im->items[0].scale - 0.5f) < 1e-5f);
            T_CHECK(im->directive.has_value());
            if (im->directive) {
                T_CHECK(im->directive->caption.has_value());
                if (im->directive->caption) T_EQ(*im->directive->caption, rng(3, 4));
            }
        }
    }
    std::vector<uint32_t> c1{3};
    T_EQ(e(6).elements[1].hidden_start, c1);
    T_EQ(text_kind(e(6).elements[1]), TextKind::caption());
    T_EQ(e(6).elements[2].gap_before, (uint8_t)1);

    const Element& m = e(8).elements[0];
    T_EQ(m.data.index(), (size_t)2);
    std::vector<uint32_t> mhs{9, 0, 3};
    T_EQ(m.hidden_start, mhs);

    const Element& c = e(10).elements[0];
    T_CHECK(c.code_el() != nullptr);
    if (const CodeEl* ce = c.code_el()) {
        T_EQ(ce->lang, std::string("rust"));
        T_EQ(ce->content, rng(3, 4));
    }
    std::vector<uint32_t> chs{20, 12, 0, 3};
    T_EQ(c.hidden_start, chs);

    T_EQ(st.defs.links.size(), (size_t)1);
    T_EQ(st.defs.links[0].url, std::string("https://example.com"));
    T_EQ(e(14).kind, TopKind::Comment);
    T_EQ(e(14).elements[0].lines, rng(0, 2));
    T_EQ(e(16).kind, TopKind::Paragraph);
}

static void directives_of_the_document_are_boxes() {
    Structure st = parse_rst(
        ".. theorem:: Pythagoras\n\n   a^2 + b^2 = c^2\n\n.. remark::\n\n   Short.\n\n.. contents::\n\nAfter.\n");
    auto e = [&](size_t i) -> const TopBlock& { return st.tops[i]; };
    auto title = [](const Element& el) { return text_kind(el); };

    T_EQ(e(0).kind, TopKind::Directive);
    T_EQ(title(e(0).elements[0]), TextKind::admonition_title(Admonition::Other, "Theorem: Pythagoras"));
    T_CHECK(e(0).elements[0].frame.has_value());
    if (e(0).elements[0].frame) {
        T_CHECK(e(0).elements[0].frame->top && !e(0).elements[0].frame->bottom);
    }
    T_EQ(e(0).elements.size(), (size_t)2);
    T_CHECK(e(0).elements[1].frame.has_value());
    if (e(0).elements[1].frame) {
        const FrameEdge& b = *e(0).elements[1].frame;
        T_EQ(b.kind, Admonition::Other);
        T_CHECK(!b.top && b.bottom);
    }
    std::vector<uint32_t> hs{3};
    T_EQ(e(0).elements[1].hidden_start, hs);
    T_EQ(e(0).elements[1].indent_em, 1.0f);
    T_EQ(title(e(2).elements[0]), TextKind::admonition_title(Admonition::Other, "Remark"));
    T_EQ(e(2).elements.size(), (size_t)2);
    T_EQ(title(e(4).elements[0]), TextKind::admonition_title(Admonition::Other, "Contents"));
    T_CHECK(e(4).elements[0].frame.has_value() && e(4).elements[0].frame->top &&
            e(4).elements[0].frame->bottom);
    T_EQ(e(6).kind, TopKind::Paragraph);

    Structure st2 = parse_rst(".. table::\n\n   +--+\n   |x|\n   +--+\n");
    T_EQ(st2.tops[0].kind, TopKind::Table);
    T_EQ(title(st2.tops[0].elements[0]), TextKind::meta());
}

static void an_enumerated_item_may_be_empty_after_its_space() {
    Structure st = parse_rst("1. one\n2. \n\n#. auto\n#. \n\na) alpha\nb) \n\n1.\n\n2. \n");
    auto numbered = [&](size_t i) {
        std::vector<std::optional<Marker>> out;
        for (const auto& el : st.tops[i].elements) out.push_back(el.marker);
        return out;
    };
    std::vector<std::optional<Marker>> n0{Marker::number_m(1), Marker::number_m(2)};
    T_EQ(numbered(0), n0);
    T_EQ(st.tops[0].elements[1].lines, rng(1, 2));
    std::vector<uint32_t> hs{3};
    T_EQ(st.tops[0].elements[1].hidden_start, hs);
    T_EQ(st.tops[2].elements.size(), (size_t)2);
    T_CHECK(st.tops[2].elements[1].marker.has_value());
    if (st.tops[2].elements[1].marker) {
        T_EQ(st.tops[2].elements[1].marker->kind, Marker::Kind::Text);
        T_EQ(st.tops[2].elements[1].marker->text, std::string("#."));
    }
    T_EQ(st.tops[4].elements.size(), (size_t)2);
    T_CHECK(st.tops[4].elements[1].marker.has_value());
    if (st.tops[4].elements[1].marker) {
        T_EQ(st.tops[4].elements[1].marker->kind, Marker::Kind::Text);
        T_EQ(st.tops[4].elements[1].marker->text, std::string("b)"));
    }
    T_EQ(st.tops[6].kind, TopKind::Paragraph);

    Structure st2 = parse_rst("1.\n   text\n");
    T_EQ(st2.tops[0].kind, TopKind::List);
    bool any_marker = false;
    for (const auto& el : st2.tops[0].elements) any_marker = any_marker || el.marker.has_value();
    T_CHECK(!any_marker);
}

static void tables_in_all_syntaxes() {
    Structure st = parse_rst(
        "+-----+-----+\n| a   | b   |\n+=====+=====+\n| 1   | 2   |\n+-----+-----+\n\n"
        "=====  =====\nh1     h2\n=====  =====\nx      y\n\n"
        ".. list-table::\n   :header-rows: 1\n\n   * - k\n     - v\n   * - k2\n     - v2\n\n"
        ".. csv-table::\n   :header: \"a\", \"b\"\n\n   1, 2\n   3, 4\n");
    size_t table_count = 0;
    for (TopKind k : kinds_of(st))
        if (k == TopKind::Table) ++table_count;
    T_EQ(table_count, (size_t)4);
    auto rows_of = [&](size_t i) {
        const TableEl* t = st.tops[i].elements[0].table_el();
        T_CHECK(t != nullptr);
        if (!t) return std::tuple<TableSyntax, std::vector<std::vector<std::string>>, size_t>{
                    TableSyntax::Pipe, {}, 0};
        return std::make_tuple(t->syntax, t->rows, t->header_rows);
    };
    std::vector<std::vector<std::string>> r_grid{{"a", "b"}, {"1", "2"}};
    T_EQ(rows_of(0), std::make_tuple(TableSyntax::Grid, r_grid, (size_t)1));
    std::vector<std::vector<std::string>> r_simple{{"h1", "h2"}, {"x", "y"}};
    T_EQ(rows_of(2), std::make_tuple(TableSyntax::Simple, r_simple, (size_t)1));
    std::vector<std::vector<std::string>> r_list{{"k", "v"}, {"k2", "v2"}};
    T_EQ(rows_of(4), std::make_tuple(TableSyntax::ListTable, r_list, (size_t)1));
    std::vector<std::vector<std::string>> r_csv{{"a", "b"}, {"1", "2"}, {"3", "4"}};
    T_EQ(rows_of(6), std::make_tuple(TableSyntax::CsvTable, r_csv, (size_t)1));

    const TableEl* lt = st.tops[4].elements[0].table_el();
    T_CHECK(lt != nullptr);
    if (lt) {
        std::string out = rest::render_list_table(lt->rows, lt->header_rows, "", ".. list-table::", {});
        T_EQ(out, std::string(".. list-table::\n   :header-rows: 1\n\n   * - k\n     - v\n   * - k2\n     - v2"));
    }

    Structure st2 = parse_rst(".. table::\n\n   +--+\n   |x|\n   +--+\n");
    const TableEl* nested = st2.tops[0].elements[1].table_el();
    T_CHECK(nested != nullptr);
    if (nested) {
        T_EQ(nested->indent, std::string("   "));
        std::vector<std::vector<std::string>> expected{{"x"}};
        T_EQ(nested->rows, expected);
    }
}

static void lists_quotes_definitions_footnotes() {
    Structure st = parse_rst(
        "  quoted text\n\n  more quoted\n"
        "\n- item one\n  continued\n\n  second para\n"
        "\nterm\n    definition line\n\nnext term\n    other definition\n"
        "\n.. [1] First note.\n\n   With a second paragraph.\n"
        "\n.. [CIT] Citation.\n"
        "\n1. one\n2. two\n   1) nested\n\nI. roman\nII. two\n\n(3) paren\n(4) again\n"
        "\n>>> print(1)\n"
        "\n:Author: me\n:Date: today\n"
        "\n| line one\n| line two\n  continued\n"
        "\nSee [1]_ and [CIT]_.\n"
        "\n-\n  text below\n\n-\n"
        "\n- item\n\n      quote inside the item\n"
        "\n.. [e]\n");
    T_EQ(st.tops[0].kind, TopKind::Quote);
    T_EQ(st.tops[0].elements.size(), (size_t)2);
    T_EQ(st.tops[0].elements[0].quote, (uint8_t)1);
    std::vector<uint32_t> qhs{2};
    T_EQ(st.tops[0].elements[0].hidden_start, qhs);

    const TopBlock& list_top = st.tops[2];
    T_EQ(list_top.kind, TopKind::List);
    T_EQ(list_top.elements.size(), (size_t)2);
    {
        std::optional<Marker> expected_marker = Marker::bullet();
        T_EQ(list_top.elements[0].marker, expected_marker);
    }
    std::vector<uint32_t> lhs{2, 2};
    T_EQ(list_top.elements[0].hidden_start, lhs);
    T_EQ(list_top.elements[1].gap_before, (uint8_t)1);

    const TopBlock& dl = st.tops[4];
    T_EQ(dl.elements.size(), (size_t)4);
    T_EQ(text_kind(dl.elements[0]), TextKind::term());
    T_EQ(text_kind(dl.elements[1]), TextKind::definition());
    T_EQ(text_kind(dl.elements[2]), TextKind::term());
    T_EQ(dl.elements[2].gap_before, (uint8_t)1);
    T_EQ(dl.elements[3].gap_before, (uint8_t)0);

    T_EQ(st.defs.footnotes.size(), (size_t)3);
    if (st.defs.footnotes.size() == 3) {
        T_EQ(st.defs.footnotes[0].label, std::string("1"));
        T_EQ(st.defs.footnotes[0].line, 15u);
        T_EQ(st.defs.footnotes[1].label, std::string("CIT"));
        T_EQ(st.defs.footnotes[1].line, 19u);
        T_EQ(st.defs.footnotes[2].label, std::string("e"));
        T_EQ(st.defs.footnotes[2].line, 51u);
    }
    {
        auto n = st.defs.footnote_number("1");
        T_CHECK(n.has_value() && *n == 1);
    }
    const auto& note = st.tops[6].elements;
    T_EQ(text_kind(note[0]), TextKind::footnote_def("1"));
    std::vector<uint32_t> nhs{7};
    T_EQ(note[0].hidden_start, nhs);
    T_EQ(note[1].lines, rng(2, 3));

    const TopBlock& ordered = st.tops[10];
    T_EQ(ordered.elements.size(), (size_t)3);
    {
        std::optional<Marker> m1 = Marker::number_m(1);
        std::optional<Marker> m2 = Marker::number_m(2);
        std::optional<Marker> m3 = Marker::text_m("1)");
        T_EQ(ordered.elements[0].marker, m1);
        T_EQ(ordered.elements[1].marker, m2);
        T_EQ(ordered.elements[2].marker, m3);
    }
    T_EQ(ordered.elements[2].indent_em, 3.5f);
    std::vector<uint32_t> ohs{6};
    T_EQ(ordered.elements[2].hidden_start, ohs);

    const TopBlock& roman = st.tops[12];
    {
        std::optional<Marker> mi = Marker::text_m("I.");
        T_EQ(roman.elements[0].marker, mi);
    }
    T_EQ(roman.elements.size(), (size_t)2);

    const TopBlock& paren = st.tops[14];
    {
        std::optional<Marker> mp = Marker::text_m("(3)");
        T_EQ(paren.elements[0].marker, mp);
    }
    T_EQ(paren.elements.size(), (size_t)2);

    T_EQ(st.tops[16].kind, TopKind::Code);
    T_EQ(st.tops[18].kind, TopKind::Meta);
    T_EQ(st.tops[18].elements[0].lines, rng(0, 2));
    const auto& lb = st.tops[20].elements;
    T_EQ(lb.size(), (size_t)2);
    T_EQ(lb[1].lines, rng(1, 3));
    std::vector<uint32_t> lbhs{2, 2};
    T_EQ(lb[1].hidden_start, lbhs);

    const TopBlock& items = st.tops[24];
    T_EQ(items.lines, rng(42, 50));
    T_EQ(items.elements.size(), (size_t)4);
    T_EQ(items.elements[0].lines, rng(0, 2));
    std::vector<uint32_t> i0hs{1, 2};
    T_EQ(items.elements[0].hidden_start, i0hs);
    T_EQ(items.elements[1].lines, rng(3, 4));
    std::vector<uint32_t> i1hs{1};
    T_EQ(items.elements[1].hidden_start, i1hs);
    {
        std::optional<Marker> mb = Marker::bullet();
        T_EQ(items.elements[2].marker, mb);
    }
    T_EQ(items.elements[2].indent_em, 1.75f);
    T_EQ(items.elements[3].quote, (uint8_t)1);
    T_EQ(items.elements[3].gap_before, (uint8_t)1);
    std::vector<uint32_t> i3hs{6};
    T_EQ(items.elements[3].hidden_start, i3hs);

    const Element& empty_note = st.tops[26].elements[0];
    T_EQ(text_kind(empty_note), TextKind::footnote_def("e"));
    T_EQ(empty_note.lines, rng(0, 1));
}

static void incremental_update_matches_full_reparse() {
    std::string start =
        "Title\n=====\n\nIntro::\n\n    code\n\n.. note:: Hi\n\n   body\n\n- a\n- b\n\nterm\n  def\n";
    TextBuffer buf = TextBuffer::from_lf_text(start, LineBreak::Lf);
    Structure st = parse::parse_document(buf, DocLang::Rest);
    size_t orig_len = buf.len();
    struct Edit {
        size_t s;
        size_t e;
        std::string text;
    };
    std::vector<Edit> edits = {
        {0, 0, "# "},
        {2, 4, ""},
        {20, 20, "\n\n   more::\n\n       lit"},
        {40, 40, "s"},
        {orig_len - 2, orig_len - 2, "\n- c\n- d\n"},
        {orig_len, orig_len, "\n\n.. image:: x.png\n\n.. [f] note\n"},
        {orig_len, orig_len, "\n\n+--+\n|t|\n+--+\n"},
    };
    std::vector<EditOp> undo_stack;
    for (const Edit& ed : edits) {
        size_t s = std::min(ed.s, buf.len());
        size_t e = std::min(ed.e, buf.len());
        EditOp op = buf.replace(s, e, ed.text);
        undo_stack.push_back(op);
        parse::update(st, buf, op.start, op.removed.size(), op.inserted.size());
        Structure full = parse::parse_document(buf, DocLang::Rest);
        T_EQ(signature(st), signature(full));
        T_CHECK(st.defs.headings == full.defs.headings);
        T_CHECK(st.defs.links == full.defs.links);
        T_CHECK(st.defs.footnotes == full.defs.footnotes);
    }
    while (!undo_stack.empty()) {
        EditOp op = undo_stack.back();
        undo_stack.pop_back();
        EditOp inv = op.inverse();
        buf.replace(inv.start, inv.start + inv.removed.size(), inv.inserted);
        parse::update(st, buf, inv.start, 0, inv.inserted.size());
        Structure full = parse::parse_document(buf, DocLang::Rest);
        T_EQ(signature(st), signature(full));
    }
    T_EQ(buf.to_string(), start);
}

static void real_documents_parse_fully() {
    const char* candidates[] = {
        "docs/syntax-txt/restructuredtext-primer-sphinx-documentation-html.txt",
        "../../2026-12/Macabea/docs/syntax-txt/restructuredtext-primer-sphinx-documentation-html.txt",
    };
    std::string text;
    bool found = false;
    for (const char* path : candidates) {
        std::ifstream in(path, std::ios::binary);
        if (!in) continue;
        text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        found = true;
        break;
    }
    if (!found) return;
    std::string norm;
    norm.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        norm.push_back(text[i]);
    }
    TextBuffer buf = TextBuffer::from_lf_text(norm, LineBreak::Lf);
    auto t0 = std::chrono::steady_clock::now();
    Structure st = parse::parse_document(buf, DocLang::Rest);
    auto t1 = std::chrono::steady_clock::now();
    uint32_t covered = 0;
    for (const auto& t : st.tops) covered += t.lines.len();
    T_EQ(covered, (uint32_t)buf.line_count());
    std::vector<std::pair<TopKind, size_t>> counts;
    for (const auto& t : st.tops) {
        bool done = false;
        for (auto& c : counts) {
            if (c.first == t.kind) {
                c.second += 1;
                done = true;
                break;
            }
        }
        if (!done) counts.emplace_back(t.kind, 1);
    }
    std::printf("primer: %zu lines in %lld us, %zu tops, headings=%zu\n", buf.line_count(),
                (long long)std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count(),
                st.tops.size(), st.defs.headings.size());

    std::string big;
    big.reserve(20000 * 110);
    for (int i = 0; i < 20000; ++i) {
        big += "Section " + std::to_string(i) + "\n=========\n\nParagraph " + std::to_string(i) +
               " with `link`_ and :math:`x^{" + std::to_string(i) + "}`.\n\n- item\n\n.. note:: n\n\n   body\n\n";
    }
    TextBuffer big_buf = TextBuffer::from_lf_text(big, LineBreak::Lf);
    auto b0 = std::chrono::steady_clock::now();
    Structure bst = parse::parse_document(big_buf, DocLang::Rest);
    auto b1 = std::chrono::steady_clock::now();
    auto b2 = std::chrono::steady_clock::now();
    size_t mid = big_buf.line_start(big_buf.line_count() / 2 + 1);
    EditOp op = big_buf.replace(mid, mid, "hello ");
    parse::update(bst, big_buf, op.start, 0, op.inserted.size());
    auto b3 = std::chrono::steady_clock::now();
    Structure reparsed = parse::parse_document(big_buf, DocLang::Rest);
    auto full = b1 - b0;
    auto inc = b3 - b2;
    std::printf("reST full parse of %zu lines: %lld us; incremental: %lld us\n", big_buf.line_count(),
                (long long)std::chrono::duration_cast<std::chrono::microseconds>(full).count(),
                (long long)std::chrono::duration_cast<std::chrono::microseconds>(inc).count());
    T_EQ(signature(bst), signature(reparsed));
    T_CHECK(bst.defs.headings == reparsed.defs.headings);
    T_CHECK(inc * 5 < full);
}

static void malformed_input_never_loses_text() {
    const char* samples[] = {
        "..\n.. [unclosed\n.. _target\n.. unknown:: x\n.. code-block::\n| orphan\n===== alone\n1. \n- \n@not a command\n",
        ".. note::\n.. image::\n.. math::\n   \n- \n  \n..\n",
        "===\n\n   \n.. [x]\n.. _a:\n.. |s|\n1)\n(#)\na.\nI)\n",
    };
    for (const char* text : samples) {
        TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
        Structure st = parse::parse_document(buf, DocLang::Rest);
        uint32_t covered = 0;
        for (const auto& t : st.tops) covered += t.lines.len();
        T_EQ(covered, (uint32_t)buf.line_count());
        std::vector<std::string> lines = split_lines(text);
        for (size_t li = 0; li < lines.size(); ++li) {
            if (trim(lines[li]).empty()) continue;
            uint32_t line = (uint32_t)li;
            auto top = st.top_at_line(line);
            T_CHECK(top.has_value());
            if (top) {
                uint32_t rel = line - st.tops[*top].lines.start;
                bool covered_by_el = false;
                for (const auto& e : st.tops[*top].elements) {
                    if (e.lines.contains(rel)) {
                        covered_by_el = true;
                        break;
                    }
                }
                T_CHECK(covered_by_el);
            }
        }
        size_t n = std::char_traits<char>::length(text);
        for (size_t end = 0; end < n; ++end) {
            if (!utf8_is_boundary(std::string_view(text, n), end)) continue;
            TextBuffer cut = TextBuffer::from_lf_text(std::string_view(text, end), LineBreak::Lf);
            (void)parse::parse_document(cut, DocLang::Rest);
        }
    }
}

// ---------------------------------------------------------------------------
// reST table tests

static TableEl table_of(std::string_view text, DocLang lang) {
    TextBuffer buf = TextBuffer::from_text(text);
    Structure st = parse::parse_document(buf, lang);
    for (const auto& t : st.tops) {
        for (const auto& e : t.elements) {
            if (const TableEl* te = e.table_el()) return *te;
        }
    }
    T_CHECK(false);
    return TableEl{};
}

static TableEl make_table(TableSyntax syntax, std::vector<std::vector<std::string>> rows,
                          size_t header_rows, std::vector<Align> aligns) {
    TableEl t;
    t.syntax = syntax;
    t.rows = std::move(rows);
    t.header_rows = header_rows;
    t.aligns = std::move(aligns);
    return t;
}

static std::string assert_round_trips(DocLang lang, const TableEl& table) {
    std::string text = parse::render_table(table);
    TableEl back = table_of(text + "\n", lang);
    T_EQ(back.syntax, table.syntax);
    T_EQ(back.rows, table.rows);
    T_EQ(back.header_rows, table.header_rows);
    T_EQ(back.aligns, table.aligns);
    return text;
}

static void rest_tables() {
    std::vector<std::vector<std::string>> rows{{"名称", "b"}, {"x y", "z"}};
    for (TableSyntax syntax : {TableSyntax::Grid, TableSyntax::Simple}) {
        TableEl t = make_table(syntax, rows, 1, {Align::None, Align::None});
        std::string text = assert_round_trips(DocLang::Rest, t);
        T_CHECK(text.find("---|") == std::string::npos);
    }
    TableEl grid_ml = make_table(TableSyntax::Grid, {{"a\ncont", "b"}, {"c", "d"}}, 1,
                                 {Align::None, Align::None});
    assert_round_trips(DocLang::Rest, grid_ml);

    TableEl grid = make_table(TableSyntax::Grid, rows, 1, {Align::None, Align::None});
    std::string text = assert_round_trips(DocLang::Rest, grid);
    std::vector<std::string> glines = split_lines(text);
    std::vector<size_t> widths;
    for (const auto& l : glines) widths.push_back(test_display_width(l));
    bool all_equal = true;
    for (size_t w : widths) all_equal = all_equal && w == widths[0];
    T_CHECK(all_equal);
    std::vector<std::string> expected_lines{"+------+---+", "| 名称 | b |", "+======+===+",
                                            "| x y  | z |", "+------+---+"};
    T_EQ(glines, expected_lines);

    TableEl list = make_table(TableSyntax::ListTable, rows, 1, {Align::None, Align::None});
    list.head = ".. list-table::";
    list.indent = std::string();
    assert_round_trips(DocLang::Rest, list);

    TableEl csv = make_table(TableSyntax::CsvTable, {{"x, y", "plain"}, {"a\nb", "q\"z"}}, 1,
                             {Align::None, Align::None});
    csv.head = ".. csv-table::";
    std::string ctext = assert_round_trips(DocLang::Rest, csv);
    T_CHECK(ctext.find(":header: \"x, y\",plain") != std::string::npos);
}

static void simple_tables_are_cut_by_display_column() {
    std::string text = "=====  =====  ======\n名称   说明   备注\n=====  =====  ======\n甲     1      ok\n";
    TableEl parsed = table_of(text, DocLang::Rest);
    std::vector<std::vector<std::string>> expected{{"名称", "说明", "备注"}, {"甲", "1", "ok"}};
    T_EQ(parsed.rows, expected);
    T_EQ(parsed.header_rows, (size_t)1);

    TableEl simple = make_table(TableSyntax::Simple, {{"名称", "b"}, {"x y", "z"}}, 1,
                                {Align::None, Align::None});
    T_EQ(parse::render_table(simple), std::string("====  =\n名称  b\n====  =\nx y   z\n====  ="));
    std::string by_chars = "===== =\n名称 b\n===== =\nx y z\n";
    TableEl parsed2 = table_of(by_chars, DocLang::Rest);
    std::vector<std::vector<std::string>> expected2{{"名称 b", ""}, {"x y z", ""}};
    T_EQ(parsed2.rows, expected2);
}

static void rest_tables_keep_their_place_in_the_document() {
    std::string text =
        ".. list-table:: T\n   :header-rows: 1\n\n   * - a\n     - b\n   * - c\n     - d\n";
    TableEl t = table_of(text, DocLang::Rest);
    T_EQ(t.indent, std::string(""));
    std::string written = parse::render_table(t);
    TableEl back = table_of(written + "\n", DocLang::Rest);
    T_EQ(back.rows, t.rows);
    bool any = false;
    for (const auto& l : split_lines(written)) {
        if (l.rfind("   * - a", 0) == 0) any = true;
    }
    T_CHECK(any);
}

// ---------------------------------------------------------------------------
// reST table unit tests (through the public API)

static void tables_unit_round_trips() {
    {
        std::string src =
            "+--------+-----+\n| Header | col |\n+========+=====+\n| a      | 1   |\n| cont   |     |\n+--------+-----+\n| b      | 2   |\n+--------+-----+";
        TableEl t = table_of(src, DocLang::Rest);
        T_EQ(t.header_rows, (size_t)1);
        std::vector<std::vector<std::string>> expected{{"Header", "col"}, {"a\ncont", "1"}, {"b", "2"}};
        T_EQ(t.rows, expected);
        std::string out = rest::render_grid_table(t.rows, t.header_rows, "");
        T_EQ(out, src);
        TableEl back = table_of(out, DocLang::Rest);
        T_EQ(back.rows, t.rows);
        T_EQ(back.header_rows, (size_t)1);
    }
    {
        std::string src = "=====  =====\nA      B\n=====  =====\n1      2\n       3\n4      5";
        TableEl t = table_of(src, DocLang::Rest);
        T_EQ(t.header_rows, (size_t)1);
        std::vector<std::vector<std::string>> expected{{"A", "B"}, {"1", "2 3"}, {"4", "5"}};
        T_EQ(t.rows, expected);
        std::string out = rest::render_simple_table(t.rows, t.header_rows, "");
        TableEl back = table_of(out, DocLang::Rest);
        T_EQ(back.rows, t.rows);
        T_EQ(back.header_rows, (size_t)1);
    }
    {
        Structure st = parse_rst(
            ".. list-table::\n\n   * - a\n     - b\n   * - c\n     - d\n");
        const TableEl* t = st.tops[0].elements[0].table_el();
        T_CHECK(t != nullptr);
        if (t) {
            std::vector<std::vector<std::string>> expected{{"a", "b"}, {"c", "d"}};
            T_EQ(t->rows, expected);
        }
        std::string out = rest::render_list_table({{"a", "b"}}, 1, "", ".. list-table::", {});
        T_CHECK(out.find(":header-rows: 1") != std::string::npos);
        Structure st2 = parse_rst(out + "\n");
        const TableEl* t2 = st2.tops[0].elements[0].table_el();
        T_CHECK(t2 != nullptr);
        if (t2) {
            std::vector<std::vector<std::string>> expected{{"a", "b"}};
            T_EQ(t2->rows, expected);
        }

        Structure sc = parse_rst(
            ".. csv-table::\n\n   \"x, y\",plain\n   \"a\n   b\",\"q\"\"z\"\n");
        const TableEl* ct = sc.tops[0].elements[0].table_el();
        T_CHECK(ct != nullptr);
        if (ct) {
            std::vector<std::vector<std::string>> expected{{"x, y", "plain"}, {"a\nb", "q\"z"}};
            T_EQ(ct->rows, expected);
        }
        std::vector<std::vector<std::string>> csv_rows{{"x, y", "plain"}, {"a\nb", "q\"z"}};
        std::string cout = rest::render_csv_table(csv_rows, 1, "", ".. csv-table::", {});
        T_CHECK(cout.find(":header: \"x, y\",plain") != std::string::npos);
    }
}

// ---------------------------------------------------------------------------
// reST inline unit tests

static InlineDoc parse_il(std::string_view text) {
    DocDefs defs;
    return rest::parse_inline(text, defs);
}

static std::vector<InlineKind> il_kinds(const InlineDoc& d) {
    std::vector<InlineKind> out;
    for (const auto& s : d.spans) out.push_back(s.kind);
    return out;
}

static std::string il_content(const InlineDoc& d, size_t i) {
    const InlineSpan& s = d.spans[i];
    return d.text.substr(s.content_start, s.content_end - s.content_start);
}

static void inline_basic_markup() {
    InlineDoc d = parse_il("**bold** and *em* and ``code`` and `ref`_ and `t <u>`_ and [1]_ and Python_");
    std::vector<InlineKind> expected{
        ik_simple(InlineTag::Bold), ik_simple(InlineTag::Italic), ik_simple(InlineTag::Code),
        ik_link(LinkTarget::ref("ref")), ik_link(LinkTarget::url("u")), ik_footnote_ref("1"),
        ik_link(LinkTarget::ref("python"))};
    T_EQ(il_kinds(d), expected);
    T_EQ(il_content(d, 4), std::string("t"));

    InlineDoc d2 = parse_il("**bold *em* x**");
    std::vector<InlineKind> expected2{ik_simple(InlineTag::Bold), ik_simple(InlineTag::Italic)};
    T_EQ(il_kinds(d2), expected2);
    T_EQ(il_content(d2, 1), std::string("em"));

    InlineDoc d3 = parse_il("2 * 3 = 6 and snake*case*name");
    T_CHECK(d3.spans.empty());
    InlineDoc d4 = parse_il("don`t");
    T_CHECK(d4.spans.empty());
}

static void inline_roles_escapes_uris() {
    InlineDoc d = parse_il(
        "see :math:`x^2` and :strong:`s` and :unknown:`u` and :footnote-reference:`n`");
    std::vector<InlineKind> expected{ik_math(MathDelim::Role, false), ik_simple(InlineTag::Bold),
                                     ik_text(InlineTag::Command, "unknown"),
                                     ik_footnote_ref("n")};
    T_EQ(il_kinds(d), expected);

    InlineDoc d2 = parse_il("`x`:math: and \\*not\\* and |sub|");
    std::vector<InlineKind> expected2{ik_math(MathDelim::Role, false), ik_simple(InlineTag::Escape),
                                      ik_simple(InlineTag::Escape), ik_simple(InlineTag::Raw)};
    T_EQ(il_kinds(d2), expected2);

    InlineDoc d3 = parse_il("go to https://example.com/a. then (www.x.y) mailto:a@b.c");
    std::vector<std::string> urls;
    for (const auto& s : d3.spans) urls.push_back(d3.text.substr(s.start, s.end - s.start));
    std::vector<std::string> expected_urls{"https://example.com/a", "www.x.y", "mailto:a@b.c"};
    T_EQ(urls, expected_urls);
}

static void inline_markup_next_to_punctuation_of_any_script() {
    InlineDoc d = parse_il("定理：**粗体**，以及（**括号**）和 **«Hola»**, sí.");
    std::vector<InlineKind> expected{ik_simple(InlineTag::Bold), ik_simple(InlineTag::Bold),
                                     ik_simple(InlineTag::Bold)};
    T_EQ(il_kinds(d), expected);
    T_EQ(il_content(d, 0), std::string("粗体"));
    T_EQ(il_content(d, 1), std::string("括号"));
    T_EQ(il_content(d, 2), std::string("«Hola»"));
    T_CHECK(parse_il("a**b**c").spans.empty());
    T_CHECK(parse_il("2**3**2").spans.empty());
}

static void inline_dollar_math_in_rest() {
    InlineDoc d = parse_il("energy $E=mc^2$ and \\(x\\) and \\[y\\]");
    std::vector<InlineKind> expected{ik_math(MathDelim::Dollar, false),
                                     ik_math(MathDelim::Paren, false),
                                     ik_math(MathDelim::Bracket, true)};
    T_EQ(il_kinds(d), expected);
    T_CHECK(parse_il("costs $5 and $10").spans.empty());
    T_CHECK(parse_il("costs $5-$10").spans.empty());
    InlineDoc d2 = parse_il("由 $1$ 与 $3$（命题）得 $0\\ln0=0$");
    T_EQ(il_content(d2, 0), std::string("1"));
    T_EQ(il_content(d2, 1), std::string("3"));
    T_EQ(il_content(d2, 2), std::string("0\\ln0=0"));
}

// ---------------------------------------------------------------------------

int run_rest_tests() {
    int before_f = testutil::g_failures;
    int before_c = testutil::g_checks;
    titles_transitions_literal_blocks();
    directives_admonitions_images_math_code();
    directives_of_the_document_are_boxes();
    an_enumerated_item_may_be_empty_after_its_space();
    tables_in_all_syntaxes();
    lists_quotes_definitions_footnotes();
    incremental_update_matches_full_reparse();
    real_documents_parse_fully();
    malformed_input_never_loses_text();
    rest_tables();
    simple_tables_are_cut_by_display_column();
    rest_tables_keep_their_place_in_the_document();
    tables_unit_round_trips();
    inline_basic_markup();
    inline_roles_escapes_uris();
    inline_markup_next_to_punctuation_of_any_script();
    inline_dollar_math_in_rest();
    int checks = testutil::g_checks - before_c;
    int failures = testutil::g_failures - before_f;
    std::printf("rest tests: %d checks, %d failures\n", checks, failures);
    return failures;
}

int main() { return run_rest_tests() == 0 ? 0 : 1; }
