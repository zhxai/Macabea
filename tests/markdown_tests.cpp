#include "test_util.h"

#include <algorithm>
#include <chrono>
#include <cmath>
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

namespace md = macabea::core::parse::markdown;
namespace cparse = macabea::core::parse;

namespace macabea::core::parse::markdown::detail {
std::optional<std::vector<ImageItem>> image_only(std::string_view text);
}  // namespace macabea::core::parse::markdown::detail

// ---------------------------------------------------------------------------
// Helpers

static Structure parse_md(std::string_view text) {
    TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
    return cparse::parse_document(buf, DocLang::Markdown);
}

static std::string range_debug(LineRange r) {
    return std::to_string(r.start) + ".." + std::to_string(r.end);
}

static std::string vec_debug(const std::vector<uint32_t>& v) {
    std::string s = "[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) s += ", ";
        s += std::to_string(v[i]);
    }
    s += "]";
    return s;
}

static std::string marker_debug(const std::optional<Marker>& m) {
    if (!m) return "None";
    switch (m->kind) {
        case Marker::Kind::Bullet: return "Some(Bullet)";
        case Marker::Kind::Number: return "Some(Number(" + std::to_string(m->number) + "))";
        case Marker::Kind::Text: return "Some(Text(\"" + m->text + "\"))";
    }
    return "?";
}

static std::string data_tag_str(const ElData& d) {
    if (std::holds_alternative<TextEl>(d)) return "0";
    if (std::holds_alternative<CodeEl>(d)) return "1";
    if (std::holds_alternative<MathEl>(d)) return "2";
    if (std::holds_alternative<TableEl>(d)) return "3";
    if (std::holds_alternative<ImagesEl>(d)) return "4";
    if (std::holds_alternative<RuleData>(d)) return "5";
    return "?";
}

static const char* top_kind_name(TopKind k) {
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

// Compact structural signature used to compare an incrementally updated
// structure with a from-scratch parse.
static std::string signature(const Structure& st) {
    std::string out;
    for (const auto& t : st.tops) {
        out += top_kind_name(t.kind);
        out += range_debug(t.lines);
        out += "[";
        for (const auto& e : t.elements) {
            out += data_tag_str(e.data);
            out += range_debug(e.lines);
            out += "h" + vec_debug(e.hidden_start);
            out += "e" + vec_debug(e.hidden_end);
            out += "m" + marker_debug(e.marker);
            out += "q" + std::to_string(e.quote);
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", (double)e.indent_em);
            out += "i";
            out += buf;
            out += " ";
        }
        out += "]\n";
    }
    return out;
}

static std::vector<TopKind> kinds(const Structure& st) {
    std::vector<TopKind> out;
    out.reserve(st.tops.size());
    for (const auto& t : st.tops) out.push_back(t.kind);
    return out;
}

struct MathShape {
    LineRange lines;
    MathDelim delim = MathDelim::DollarDollar;
    std::vector<uint32_t> hidden_start;
    std::vector<uint32_t> hidden_end;
    bool operator==(const MathShape&) const = default;
};

static std::vector<MathShape> math_shapes(const Structure& st) {
    std::vector<MathShape> out;
    for (const auto& t : st.tops) {
        for (const auto& e : t.elements) {
            const auto* m = e.math_el();
            if (m) out.push_back(MathShape{e.lines, m->delim, e.hidden_start, e.hidden_end});
        }
    }
    return out;
}

static std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == '\n') {
            if (i == s.size() && start == s.size()) break;
            out.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

static size_t display_width_of(std::string_view s) {
    size_t w = 0;
    size_t i = 0;
    while (i < s.size()) {
        char32_t c = 0;
        size_t n = utf8_decode(s, i, c);
        w += is_cjk(c) ? 2 : 1;
        i += n;
    }
    return w;
}

static TableEl table_of(std::string_view text, DocLang lang) {
    TextBuffer buf = TextBuffer::from_text(text);
    Structure st = cparse::parse_document(buf, lang);
    for (const auto& t : st.tops) {
        for (const auto& e : t.elements) {
            if (const auto* te = e.table_el()) return *te;
        }
    }
    T_CHECK(false && "no table in text");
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
    std::string text = cparse::render_table(table);
    TableEl back = table_of(text + "\n", lang);
    T_EQ(back.syntax, table.syntax);
    T_EQ(back.rows, table.rows);
    T_EQ(back.header_rows, table.header_rows);
    T_EQ(back.aligns, table.aligns);
    return text;
}

// ---------------------------------------------------------------------------
// Markdown block tests

static void test_basic_blocks() {
    Structure st = parse_md(
        "# Title\n\nFirst paragraph\nspans two lines.\n\n- one\n- two\n  continued\n\n| a | b |\n|---|:-:|\n| 1 | 2 |\n\n```rust\nfn main() {}\n```\n\n---\n\n> quoted\n> more\n");
    T_EQ(kinds(st),
         (std::vector<TopKind>{
             TopKind::Heading, TopKind::Gap, TopKind::Paragraph, TopKind::Gap, TopKind::List,
             TopKind::Gap, TopKind::Table, TopKind::Gap, TopKind::Code, TopKind::Gap,
             TopKind::Rule, TopKind::Gap, TopKind::Quote, TopKind::Gap}));

    const Element& heading = st.tops[0].elements[0];
    T_EQ(heading.lines, (LineRange{0, 1}));
    T_EQ(heading.hidden_start, (std::vector<uint32_t>{2}));
    T_CHECK(el_is_text(heading.data));
    T_EQ(data_tag_str(heading.data), std::string("0"));

    const TopBlock& list = st.tops[4];
    T_EQ(list.elements.size(), (size_t)2);
    T_EQ(list.elements[0].marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(list.elements[0].lines, (LineRange{0, 1}));
    T_EQ(list.elements[0].hidden_start, (std::vector<uint32_t>{2}));
    T_EQ(list.elements[1].lines, (LineRange{1, 3}));
    T_EQ(list.elements[1].hidden_start, (std::vector<uint32_t>{2, 2}));
    T_CHECK(std::fabs(list.elements[1].indent_em - 1.75f) < 1e-6f);

    const Element& table_el = st.tops[6].elements[0];
    const TableEl* te = table_el.table_el();
    T_CHECK(te != nullptr);
    if (te) {
        T_EQ(te->rows, (std::vector<std::vector<std::string>>{{"a", "b"}, {"1", "2"}}));
        T_EQ(te->aligns, (std::vector<Align>{Align::None, Align::Center}));
    }

    const Element& code_el = st.tops[8].elements[0];
    const CodeEl* ce = code_el.code_el();
    T_CHECK(ce != nullptr);
    if (ce) {
        T_EQ(ce->lang, std::string("rust"));
        T_EQ(ce->content, (LineRange{1, 2}));
        T_EQ(code_el.hidden_start, (std::vector<uint32_t>{7, 0, 3}));
    }

    const TopBlock& quote = st.tops[12];
    T_EQ(quote.elements.size(), (size_t)1);
    T_EQ(quote.elements[0].quote, (uint8_t)1);
    T_EQ(quote.elements[0].hidden_start, (std::vector<uint32_t>{2, 2}));
    T_EQ(st.defs.headings.size(), (size_t)1);
    if (!st.defs.headings.empty()) {
        T_EQ(st.defs.headings[0].line, (uint32_t)0);
        T_EQ(st.defs.headings[0].level, (uint8_t)1);
        T_EQ(st.defs.headings[0].text, std::string("Title"));
    }
}

static void test_malformed_display_math_is_recovered_or_left_as_text() {
    // The shape from the bug report: $$ glued to the text, blank line, code.
    Structure st = parse_md("Previous prose line.\n$$\n\nx = y + \\frac{a}{b}\n$$\n");
    std::vector<const Element*> math;
    for (const auto& t : st.tops)
        for (const auto& e : t.elements)
            if (el_is_math(e.data)) math.push_back(&e);
    T_EQ(math.size(), (size_t)1);
    if (!math.empty()) T_EQ(math[0]->lines, (LineRange{1, 5}));

    // A stray $$ in front of prose must not swallow the prose.
    st = parse_md("text\n$$\n\n这是一段普通的中文说明文字，不是公式。\n$$\n");
    bool any_math = false;
    for (const auto& t : st.tops)
        for (const auto& e : t.elements)
            if (el_is_math(e.data)) any_math = true;
    T_CHECK(!any_math);

    // Well-formed blocks in all three styles.
    st = parse_md("$$\na^2\n$$\n\n\\[b^2\\]\n\n$$c^2$$\n");
    std::vector<MathShape> maths = math_shapes(st);
    T_EQ(maths.size(), (size_t)3);
    if (maths.size() == 3) {
        T_EQ(maths[0].delim, MathDelim::DollarDollar);
        T_EQ(maths[1].delim, MathDelim::Bracket);
        T_CHECK(maths[2] == (MathShape{LineRange{0, 1}, MathDelim::DollarDollar, {2}, {2}}));
    }

    // Bracket blocks: on one line, and with each delimiter on its own line.
    st = parse_md("\\[b^2\\]\n\n\\[\nc^2\n\\]\n");
    maths = math_shapes(st);
    T_EQ(maths, (std::vector<MathShape>{
                    MathShape{LineRange{0, 1}, MathDelim::Bracket, {2}, {2}},
                    MathShape{LineRange{0, 3}, MathDelim::Bracket, {2, 0, 0}, {0, 0, 2}},
                }));
}

static void test_text_after_the_closing_delimiter_is_shown() {
    Structure st = parse_md("$$a^2$$ trailing one\n\n$$\nb^2\n$$ trailing two\ncontinues here\n\nafter\n");
    T_EQ(kinds(st), (std::vector<TopKind>{TopKind::Math, TopKind::Gap, TopKind::Math,
                                          TopKind::Gap, TopKind::Paragraph, TopKind::Gap}));
    const TopBlock& first = st.tops[0];
    T_EQ(first.elements.size(), (size_t)2);
    if (first.elements.size() == 2) {
        T_CHECK(el_is_math(first.elements[0].data));
        T_EQ(first.elements[0].hidden_end, (std::vector<uint32_t>{15}));
        T_EQ(first.elements[1].lines, (LineRange{0, 1}));
        T_EQ(first.elements[1].hidden_start, (std::vector<uint32_t>{8}));
        const TextEl* tx = first.elements[1].text_el();
        T_CHECK(tx != nullptr);
        if (tx) T_CHECK(tx->kind == TextKind::paragraph());
    }

    const TopBlock& second = st.tops[2];
    T_EQ(second.elements.size(), (size_t)2);
    if (second.elements.size() == 2) {
        T_EQ(second.elements[0].lines, (LineRange{0, 3}));
        T_EQ(second.elements[0].hidden_start, (std::vector<uint32_t>{2, 0, 0}));
        T_EQ(second.elements[0].hidden_end, (std::vector<uint32_t>{0, 0, 15}));
        T_EQ(second.elements[1].lines, (LineRange{2, 4}));
        T_EQ(second.elements[1].hidden_start, (std::vector<uint32_t>{3, 0}));
    }

    // The same with brackets, and a block that starts on the next line.
    st = parse_md("\\[x\\] tail\n$$y$$\n");
    T_EQ(kinds(st), (std::vector<TopKind>{TopKind::Math, TopKind::Math, TopKind::Gap}));
    T_EQ(st.tops[0].lines, (LineRange{0, 1}));
    T_EQ(st.tops[1].lines, (LineRange{1, 2}));
    T_EQ(st.tops[0].elements.size(), (size_t)2);
    if (st.tops[0].elements.size() == 2) {
        T_EQ(st.tops[0].elements[0].hidden_end, (std::vector<uint32_t>{7}));
        T_EQ(st.tops[0].elements[1].lines, (LineRange{0, 1}));
        T_EQ(st.tops[0].elements[1].hidden_start, (std::vector<uint32_t>{6}));
    }
    T_EQ(st.tops[1].kind, TopKind::Math);

    // Only whitespace after the closer: no empty paragraph appears.
    st = parse_md("$$a$$   \n\nnext\n");
    T_EQ(st.tops[0].elements.size(), (size_t)1);
    if (!st.tops[0].elements.empty())
        T_EQ(st.tops[0].elements[0].hidden_end, (std::vector<uint32_t>{5}));

    // A setext underline under that text makes it a heading.
    st = parse_md("$$a$$ tail\n===\n");
    T_EQ(st.tops[0].elements.size(), (size_t)2);
    if (st.tops[0].elements.size() == 2) {
        T_EQ(st.tops[0].elements[1].lines, (LineRange{0, 2}));
        T_EQ(st.tops[0].elements[1].hidden_start, (std::vector<uint32_t>{6, 3}));
        T_EQ(st.tops[0].elements[1].hidden_end, (std::vector<uint32_t>{0, 0}));
        const TextEl* tx = st.tops[0].elements[1].text_el();
        T_CHECK(tx != nullptr && tx->kind == TextKind::heading(1));
    }
    T_EQ(st.defs.headings.size(), (size_t)1);
}

static void test_display_math_beginning_on_the_opener_line() {
    Structure st = parse_md("prose\n\n$$\\begin{aligned}\nx &= 1 \\\\\ny &= 2\n\\end{aligned}$$\n\nafter\n");
    T_EQ(kinds(st), (std::vector<TopKind>{TopKind::Paragraph, TopKind::Gap, TopKind::Math,
                                          TopKind::Gap, TopKind::Paragraph, TopKind::Gap}));
    T_EQ(math_shapes(st),
         (std::vector<MathShape>{MathShape{LineRange{0, 4}, MathDelim::DollarDollar,
                                           {2, 0, 0, 0}, {0, 0, 0, 2}}}));

    // The same with brackets.
    st = parse_md("\\[x\n+ y\n\\]\n");
    T_EQ(math_shapes(st),
         (std::vector<MathShape>{MathShape{LineRange{0, 3}, MathDelim::Bracket,
                                           {2, 0, 0}, {0, 0, 2}}}));

    // Words after that closer are a paragraph of their own, as after any other.
    st = parse_md("$$\\begin{aligned}\nx\n\\end{aligned}$$ tail\n");
    T_EQ(kinds(st), (std::vector<TopKind>{TopKind::Math, TopKind::Gap}));
    T_EQ(st.tops[0].elements.size(), (size_t)2);
    if (st.tops[0].elements.size() == 2) {
        T_EQ(st.tops[0].elements[0].hidden_end, (std::vector<uint32_t>{0, 0, 7}));
        T_EQ(st.tops[0].elements[1].lines, (LineRange{2, 3}));
    }

    // No closer anywhere: the opener stays ordinary text.
    st = parse_md("$$\\begin{aligned}\nx = 1\n\nnext paragraph\n");
    std::vector<TopKind> ks = kinds(st);
    T_CHECK(std::find(ks.begin(), ks.end(), TopKind::Math) == ks.end());
}

static void test_an_empty_list_item_is_an_item_not_a_setext_underline() {
    // What Enter writes at the end of an item: the item above must stay a list item.
    Structure st = parse_md("- 列表1\n- 列表2\n- \n");
    const TopBlock& list = st.tops[0];
    T_EQ(list.kind, TopKind::List);
    std::vector<TextKind> text_kinds;
    for (const auto& e : list.elements) {
        const TextEl* tx = e.text_el();
        T_CHECK(tx != nullptr);
        if (tx) text_kinds.push_back(tx->kind);
    }
    T_EQ(text_kinds, (std::vector<TextKind>{TextKind::list_item(), TextKind::list_item(),
                                            TextKind::list_item()}));
    T_EQ(list.elements[1].lines, (LineRange{1, 2}));
    T_EQ(list.elements[2].lines, (LineRange{2, 3}));
    T_EQ(list.elements[2].hidden_start, (std::vector<uint32_t>{2}));

    // An empty item in the middle, and the same with ordered markers.
    st = parse_md("- a\n- \n- b\n");
    T_EQ(st.tops[0].elements.size(), (size_t)3);
    T_EQ(st.tops[0].elements[1].marker, std::optional<Marker>(Marker::bullet()));
    st = parse_md("1. one\n2. \n");
    const TopBlock& ordered = st.tops[0];
    T_EQ(ordered.elements.size(), (size_t)2);
    if (ordered.elements.size() == 2) {
        T_EQ(ordered.elements[0].marker, std::optional<Marker>(Marker::number_m(1)));
        T_EQ(ordered.elements[1].marker, std::optional<Marker>(Marker::number_m(2)));
        const TextEl* tx = ordered.elements[0].text_el();
        T_CHECK(tx != nullptr && tx->kind == TextKind::list_item());
    }

    // After a list item a line of dashes is a rule, not an underline.
    st = parse_md("- a\n---\n");
    T_EQ(st.tops.size(), (size_t)3);
    T_EQ(kinds(st), (std::vector<TopKind>{TopKind::List, TopKind::Rule, TopKind::Gap}));
    // In a paragraph of its own, a lone dash after text is a setext heading.
    st = parse_md("foo\n- \n");
    T_EQ(st.tops[0].kind, TopKind::Heading);
    // Lazy continuation still works for text.
    st = parse_md("- a\ncontinued\n");
    T_EQ(st.tops[0].elements.size(), (size_t)1);
    T_EQ(st.tops[0].elements[0].lines, (LineRange{0, 2}));
}

static void test_ordered_lists_are_one_list() {
    Structure st = parse_md("1. one\n2. two\n3. three\n");
    T_EQ(st.tops.size(), (size_t)2);
    T_EQ(st.tops[0].elements.size(), (size_t)3);
    std::vector<std::optional<Marker>> numbers;
    for (const auto& e : st.tops[0].elements) numbers.push_back(e.marker);
    T_EQ(numbers, (std::vector<std::optional<Marker>>{
                      std::optional<Marker>(Marker::number_m(1)),
                      std::optional<Marker>(Marker::number_m(2)),
                      std::optional<Marker>(Marker::number_m(3))}));

    // Starting number, and numbering that goes on after a blank line.
    st = parse_md("3. three\n4. four\n\n5. five\n");
    T_EQ(st.tops[0].elements.size(), (size_t)3);

    // Another kind of marker begins another list.
    st = parse_md("1. one\n1) one\n- bullet\n");
    T_EQ(st.tops.size(), (size_t)4);
    std::vector<size_t> counts;
    for (const auto& t : st.tops) counts.push_back(t.elements.size());
    T_EQ(counts, (std::vector<size_t>{1, 1, 1, 0}));
}

static void test_display_math_between_paragraph_lines_keeps_their_order() {
    auto order = [](const Structure& st, size_t top) {
        std::vector<std::pair<std::string, LineRange>> out;
        for (const auto& e : st.tops[top].elements) {
            if (el_is_math(e.data)) {
                out.emplace_back("math", e.lines);
            } else if (const TextEl* tx = e.text_el()) {
                if (tx->kind == TextKind::paragraph()) out.emplace_back("text", e.lines);
                else out.emplace_back("other", e.lines);
            } else {
                out.emplace_back("other", e.lines);
            }
        }
        return out;
    };

    Structure st = parse_md("before the formula\n$$x^2$$\nafter the formula\n\nnext block\n");
    T_EQ(kinds(st), (std::vector<TopKind>{TopKind::Math, TopKind::Paragraph, TopKind::Gap,
                                          TopKind::Paragraph, TopKind::Gap}));
    T_EQ(order(st, 0), (std::vector<std::pair<std::string, LineRange>>{
                           {"text", LineRange{0, 1}}, {"math", LineRange{1, 2}}}));
    T_EQ(st.tops[1].lines, (LineRange{2, 3}));
    T_EQ(order(st, 1), (std::vector<std::pair<std::string, LineRange>>{
                           {"text", LineRange{0, 1}}}));

    // The same when the formula runs over several lines.
    st = parse_md("before\n$$\nx = 1\n$$\nafter\n");
    T_EQ(order(st, 0), (std::vector<std::pair<std::string, LineRange>>{
                           {"text", LineRange{0, 1}}, {"math", LineRange{1, 4}}}));
    T_EQ(st.tops[1].lines, (LineRange{4, 5}));
    T_EQ(order(st, 1), (std::vector<std::pair<std::string, LineRange>>{
                           {"text", LineRange{0, 1}}}));

    // An opener that pairs with nothing ends the paragraph before it, as before.
    st = parse_md("before\n$$x^2\n\nnext\n");
    T_EQ(kinds(st), (std::vector<TopKind>{TopKind::Paragraph, TopKind::Paragraph, TopKind::Gap,
                                          TopKind::Paragraph, TopKind::Gap}));
    T_EQ(order(st, 0), (std::vector<std::pair<std::string, LineRange>>{
                           {"text", LineRange{0, 1}}}));
    // The opener that paired with nothing is a paragraph of its own.
    T_EQ(order(st, 1), (std::vector<std::pair<std::string, LineRange>>{
                           {"text", LineRange{0, 1}}}));
}

static void test_footnotes_and_link_definitions_are_collected() {
    Structure st = parse_md("See [^a] and [x].\n\n[x]: https://example.com \"E\"\n\n[^a]: the note\n");
    T_EQ(st.defs.links.size(), (size_t)1);
    if (!st.defs.links.empty()) T_EQ(st.defs.links[0].url, std::string("https://example.com"));
    T_EQ(st.defs.footnotes.size(), (size_t)1);
    if (!st.defs.footnotes.empty()) {
        T_EQ(st.defs.footnotes[0].label, std::string("a"));
        T_EQ(st.defs.footnotes[0].line, (uint32_t)4);
    }
    T_EQ(st.defs.footnote_number("a"), std::optional<size_t>(1));
    const TextEl* tx = st.tops[4].elements[0].text_el();
    T_CHECK(tx != nullptr);
    if (tx) T_CHECK(tx->kind == TextKind::footnote_def("a"));
}

static void test_incremental_update_matches_full_reparse() {
    const std::string start =
        "# Head\n\none two three\n\n- a\n- b\n\n| h |\n|---|\n| c |\n\n```rust\nlet x = 1;\n```\n\n$$\ny = x\n$$\n\nlast paragraph\n";
    TextBuffer buf = TextBuffer::from_lf_text(start, LineBreak::Lf);
    Structure st = cparse::parse_document(buf, DocLang::Markdown);
    std::vector<EditOp> undo_stack;

    const std::vector<std::tuple<size_t, size_t, std::string>> edits = {
        {11, 11, "X"},          // type inside paragraph
        {11, 12, ""},           // delete it again
        {9, 9, "very "},        // type at paragraph start
        {27, 27, "\n  nested"}, // new line inside list item
        {47, 47, "|"},          // extend the table row
        {48, 48, " d |"},       // add a cell
        {75, 76, "\n\n"},       // replace closing fence -> opens a bigger block
        {76, 78, "\n```\n"}, // close it again
        {start.size(), start.size(), "\n\n$$\nz\n$$"}, // append a formula
    };

    for (const auto& ed : edits) {
        size_t s = std::min(std::get<0>(ed), buf.len());
        size_t e = std::min(std::get<1>(ed), buf.len());
        EditOp op = buf.replace(s, e, std::get<2>(ed));
        undo_stack.push_back(op);
        cparse::update(st, buf, op.start, op.removed.size(), op.inserted_len());
        Structure full = cparse::parse_document(buf, DocLang::Markdown);
        T_EQ(signature(st), signature(full));
        T_EQ(st.defs, full.defs);
    }

    // Undo everything and keep checking.
    while (!undo_stack.empty()) {
        EditOp op = undo_stack.back();
        undo_stack.pop_back();
        buf.replace(op.start, op.start + op.inserted.size(), op.removed);
        cparse::update(st, buf, op.start, 0, op.removed.size());
        Structure full = cparse::parse_document(buf, DocLang::Markdown);
        T_EQ(signature(st), signature(full));
    }
    T_EQ(buf.to_string(), start);
    st = cparse::parse_document(buf, DocLang::Markdown);
    T_EQ(signature(st), signature(cparse::parse_document(buf, DocLang::Markdown)));
}

static void test_large_document_parses_quickly_and_stays_bounded() {
    std::string text;
    text.reserve(20000 * 64);
    for (int i = 0; i < 20000; ++i) {
        text += "## Section " + std::to_string(i) + "\n\nParagraph " + std::to_string(i) +
                " with $x^{" + std::to_string(i) + "}$ math.\n\n- item " + std::to_string(i) +
                "\n\n";
    }
    TextBuffer buf = TextBuffer::from_lf_text(text, LineBreak::Lf);
    auto t0 = std::chrono::steady_clock::now();
    Structure st = cparse::parse_document(buf, DocLang::Markdown);
    auto full = std::chrono::steady_clock::now() - t0;
    // Heading, gap, paragraph, gap, list, gap per section.
    T_EQ(st.tops.size(), (size_t)20000 * 6);

    auto t1 = std::chrono::steady_clock::now();
    // Edit in the middle of the document.
    size_t mid = buf.line_start(buf.line_count() / 2 + 1);
    EditOp op = buf.replace(mid, mid, "hello ");
    cparse::update(st, buf, op.start, 0, op.inserted_len());
    auto inc = std::chrono::steady_clock::now() - t1;
    Structure reparsed = cparse::parse_document(buf, DocLang::Markdown);
    T_EQ(signature(st), signature(reparsed));
    T_CHECK(inc < full / 5);
}

// ---------------------------------------------------------------------------
// Markdown pipe-table tests

static void test_pipe_table() {
    std::vector<std::vector<std::string>> rows = {{"名称", "a|b", "c"}, {"x", "y", "zz zz"}};
    std::vector<Align> aligns = {Align::None, Align::Center, Align::Right};
    std::string text =
        assert_round_trips(DocLang::Markdown, make_table(TableSyntax::Pipe, rows, 1, aligns));
    T_CHECK(text.find("a\\|b") != std::string::npos);
    // Columns line up and the delimiter row carries the alignment.
    std::vector<std::string> lines = split_lines(text);
    T_EQ(lines.size(), (size_t)3);
    if (lines.size() == 3) {
        T_CHECK(lines[1].find(":--:") != std::string::npos);
        T_CHECK(lines[1].find("---:") != std::string::npos);
        std::vector<size_t> widths;
        for (const auto& l : lines) widths.push_back(display_width_of(l));
        T_EQ(widths[0], widths[1]);
        T_EQ(widths[0], widths[2]);
    }
    // A short cell is padded out to a column made wide by CJK text.
    T_CHECK(text.find("| x    |") != std::string::npos);
}

static void test_no_header_pipe_table_keeps_every_row() {
    std::vector<std::vector<std::string>> rows = {{"a", "b"}, {"c", "d"}};
    std::string text = assert_round_trips(
        DocLang::Markdown,
        make_table(TableSyntax::Pipe, rows, 1, {Align::None, Align::None}));
    T_EQ(split_lines(text).size(), (size_t)3);
}

static void test_tables_keep_their_place_in_the_document() {
    // A pipe table inside a list item stays indented when rewritten.
    std::string text = "- item\n\n  | a | b |\n  | - | - |\n  | c | d |\n";
    TableEl t = table_of(text, DocLang::Markdown);
    T_EQ(t.indent, std::string("  "));
    std::string written = cparse::render_table(t);
    for (const auto& l : split_lines(written)) T_CHECK(l.rfind("  |", 0) == 0);
}

static void test_an_edited_cell_comes_back_as_the_table() {
    // What the editor does on a keystroke: change a cell, write the table.
    TableEl t = make_table(TableSyntax::Pipe, {{"a", "b"}, {"c", "d"}}, 1,
                           {Align::None, Align::None});
    t.rows[1][0].push_back('x');
    std::string text = cparse::render_table(t);
    TableEl back = table_of(text + "\n", DocLang::Markdown);
    T_EQ(back.rows[1][0], std::string("cx"));
    // A row added at the end.
    t.rows.push_back({"e", "f"});
    TableEl back2 = table_of(cparse::render_table(t) + "\n", DocLang::Markdown);
    T_EQ(back2.rows.size(), (size_t)3);
    if (back2.rows.size() >= 3)
        T_EQ(back2.rows[2], (std::vector<std::string>{"e", "f"}));
}

// ---------------------------------------------------------------------------
// Markdown inline unit tests

static InlineDoc parse_inline_false(std::string_view text) {
    return md::parse_inline(text, [](std::string_view) { return false; });
}

static std::vector<InlineKind> inline_kinds(const InlineDoc& d) {
    std::vector<InlineKind> out;
    for (const auto& s : d.spans) out.push_back(s.kind);
    return out;
}

static std::string inline_content(const InlineDoc& d, size_t i) {
    const InlineSpan& s = d.spans[i];
    return d.text.substr(s.content_start, s.content_end - s.content_start);
}

static void test_inline_emphasis_and_code() {
    InlineDoc d = parse_inline_false("**bold** and *em* and `code` and ~~gone~~");
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{
                              ik_simple(InlineTag::Bold), ik_simple(InlineTag::Italic),
                              ik_simple(InlineTag::Code), ik_simple(InlineTag::Strikethrough)}));
    T_EQ(inline_content(d, 0), std::string("bold"));
    T_EQ(inline_content(d, 2), std::string("code"));
    // Intraword underscores do not emphasise.
    d = parse_inline_false("snake_case_name");
    T_CHECK(d.spans.empty());
}

static void test_inline_links_images_footnotes() {
    InlineDoc d = md::parse_inline(
        "see [text](https://x.y \"T\") and ![alt](img.png) plus [^n1]",
        [](std::string_view) { return false; });
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{
                              ik_link(LinkTarget::url("https://x.y")),
                              ik_image("img.png", "alt"),
                              ik_footnote_ref("n1"),
                          }));
    T_EQ(d.object_count, (uint32_t)1);
    d = md::parse_inline("[a [ref] and [b]", [](std::string_view l) {
        return l == "ref" || l == "b";
    });
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{
                              ik_link(LinkTarget::ref("ref")),
                              ik_link(LinkTarget::ref("b")),
                          }));
}

static void test_inline_links_leave_earlier_emphasis_alone() {
    // A link later in the paragraph used to take every earlier delimiter out of the run.
    InlineDoc d = parse_inline_false("a **b** c *d* ~~e~~ then [x](https://x.y) and [^n]");
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{
                              ik_simple(InlineTag::Bold), ik_simple(InlineTag::Italic),
                              ik_simple(InlineTag::Strikethrough),
                              ik_link(LinkTarget::url("https://x.y")),
                              ik_footnote_ref("n"),
                          }));
    d = md::parse_inline("a **b** [c][r]", [](std::string_view l) { return l == "r"; });
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{
                              ik_simple(InlineTag::Bold),
                              ik_link(LinkTarget::ref("r")),
                          }));
    d = md::parse_inline("**a** [r]", [](std::string_view l) { return l == "r"; });
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{
                              ik_simple(InlineTag::Bold),
                              ik_link(LinkTarget::ref("r")),
                          }));
    // Delimiters inside the link text pair only with each other.
    d = parse_inline_false("*a [b *c*](u) d*");
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{
                              ik_simple(InlineTag::Italic),
                              ik_link(LinkTarget::url("u")),
                              ik_simple(InlineTag::Italic),
                          }));
    T_EQ(inline_content(d, 0), std::string("a [b *c*](u) d"));
    T_EQ(inline_content(d, 2), std::string("c"));
    d = parse_inline_false("[*a](u) b*");
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{ik_link(LinkTarget::url("u"))}));
}

static void test_inline_delimiters_that_open_and_close_stay_openers() {
    // Right after a word the run can close as well as open; failing to
    // find an opener behind it must not stop it from opening.
    InlineDoc d = parse_inline_false("甲~~删除线~~ a、~~乙~~ b");
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{ik_simple(InlineTag::Strikethrough),
                                                   ik_simple(InlineTag::Strikethrough)}));
    d = parse_inline_false("x*甲*y *z*");
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{ik_simple(InlineTag::Italic),
                                                   ik_simple(InlineTag::Italic)}));
    // Nearest delimiters still pair first.
    d = parse_inline_false("*foo *bar*");
    T_EQ(inline_content(d, 0), std::string("bar"));
}

static void test_inline_math_delimiters() {
    InlineDoc d = parse_inline_false(
        R"(inline $x^2$ and \(y_1\) and display \[z\] and $$w$$)");
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{
                              ik_math(MathDelim::Dollar, false),
                              ik_math(MathDelim::Paren, false),
                              ik_math(MathDelim::Bracket, true),
                              ik_math(MathDelim::DollarDollar, true),
                          }));
    T_EQ(inline_content(d, 0), std::string("x^2"));
    T_EQ(inline_content(d, 2), std::string("z"));
    // Prices and stray dollars stay literal.
    auto no_math = [](std::string_view t) {
        InlineDoc doc = parse_inline_false(t);
        for (const auto& s : doc.spans)
            if (s.kind.is_math()) return false;
        return true;
    };
    T_CHECK(no_math("costs $5 and $10"));
    T_CHECK(no_math("$ x $"));
    // The digit rule is about the closer: $20,000 and $30,000 is money
    // and $5-$10 a range of prices, but a formula may begin with a digit.
    T_CHECK(no_math("costs $5 and $6 today"));
    T_CHECK(no_math("prices $5-$10 each"));
    T_CHECK(no_math("$20,000 and $30,000"));
    T_CHECK(no_math("花了 $5 元"));
    d = parse_inline_false(R"($1-c_1e^{-c_2n}$ and $3$（命题 $0\ln0=0$，$99%$ or $10^6$ 个 $1$)");
    InlineKind dollar_inline = ik_math(MathDelim::Dollar, false);
    T_EQ(inline_kinds(d), (std::vector<InlineKind>(6, dollar_inline)));
    T_EQ(inline_content(d, 0), std::string("1-c_1e^{-c_2n}"));
    T_EQ(inline_content(d, 1), std::string("3"));
    T_EQ(inline_content(d, 2), std::string("0\\ln0=0"));
    T_EQ(inline_content(d, 3), std::string("99%"));
    T_EQ(inline_content(d, 4), std::string("10^6"));
    T_EQ(inline_content(d, 5), std::string("1"));
    T_CHECK(no_math("a $ b"));
    T_CHECK(no_math(R"(escaped \$x\$ ok)"));
    // An unmatched opener never swallows the rest.
    d = parse_inline_false("a $b c d e f");
    T_CHECK(d.spans.empty());
}

static void test_inline_emphasis_between_chinese_punctuation() {
    auto bold_content = [](std::string_view t) -> std::optional<std::string> {
        InlineDoc d = parse_inline_false(t);
        T_EQ(inline_kinds(d), (std::vector<InlineKind>{ik_simple(InlineTag::Bold)}));
        if (d.spans.empty()) return std::nullopt;
        return inline_content(d, 0);
    };
    // As LLMs write it: a colon, then bold that opens with a quote.
    T_EQ(bold_content("红线：**“奖励集中”“分布变尖”是命题。** 报告"),
         std::optional<std::string>("“奖励集中”“分布变尖”是命题。"));
    // Bold that ends with a bracket, glued to the next word.
    T_EQ(bold_content("由**分组熵恒等式（chain rule）**精确连接"),
         std::optional<std::string>("分组熵恒等式（chain rule）"));
    T_EQ(bold_content("形式化的**偏好坍缩（preference collapse）**概念"),
         std::optional<std::string>("偏好坍缩（preference collapse）"));
    // A quote inside bold, between Chinese characters.
    T_EQ(bold_content("他说**“好”**就走"), std::optional<std::string>("“好”"));
    T_EQ(bold_content("注意**“把不同策略压成同一奖励值”**恰恰"),
         std::optional<std::string>("“把不同策略压成同一奖励值”"));
    // CommonMark still: punctuation before the closer wants a word side after it.
    T_CHECK(parse_inline_false("**foo.**bar").spans.empty());
    T_EQ(bold_content("**foo.** bar"), std::optional<std::string>("foo."));
    T_CHECK(parse_inline_false("a_b_c").spans.empty());
    // The punctuation test itself.
    for (char32_t c : utf8_chars("，。：（）「」『』【】《》、；！？—…“”‘’"))
        T_CHECK(is_punctuation(c));
    for (char32_t c : utf8_chars("汉字×→￥￡")) T_CHECK(!is_punctuation(c));
}

static void test_inline_punctuation_of_every_script_is_punctuation() {
    InlineDoc d = parse_inline_false("¿**Qué**? —**¡Hola!** —dijo— **«Bien»**, sí.");
    T_EQ(inline_kinds(d), (std::vector<InlineKind>{ik_simple(InlineTag::Bold),
                                                   ik_simple(InlineTag::Bold),
                                                   ik_simple(InlineTag::Bold)}));
    T_EQ(inline_content(d, 0), std::string("Qué"));
    T_EQ(inline_content(d, 1), std::string("¡Hola!"));
    T_EQ(inline_content(d, 2), std::string("«Bien»"));
    // German: the low quote opens, the high one closes.
    T_EQ(inline_content(parse_inline_false("„**Wort**“"), 0), std::string("Wort"));
    for (char32_t c : utf8_chars("¿¡«»„“”‚‘’、。：「」，；：！？（）؟،؛۔।॥·։።"))
        T_CHECK(is_punctuation(c));
    for (char32_t c : utf8_chars("×÷→←±≤≈€¥£￥℃°")) T_CHECK(!is_punctuation(c));
    // A subscript may end before punctuation of any script.
    T_EQ(inline_content(parse_inline_false("x ~a~，y"), 0), std::string("a"));
}

static void test_inline_image_only_paragraphs() {
    auto items = md::detail::image_only("![a](x.png)\n![b](y.png)");
    T_CHECK(items.has_value());
    if (items) {
        T_EQ(items->size(), (size_t)2);
        if (items->size() >= 2) T_EQ((*items)[1].src, std::string("y.png"));
    }
    T_CHECK(!md::detail::image_only("text ![a](x.png)").has_value());
    T_CHECK(!md::detail::image_only("![a](x.png) trailing").has_value());
}

// ---------------------------------------------------------------------------
// Markdown scan unit tests (exercised through the public entry points)

static void test_scan_headings() {
    Structure st = parse_md("## Title ##\n");
    T_EQ(st.tops[0].elements.size(), (size_t)1);
    if (!st.tops[0].elements.empty()) {
        const Element& h = st.tops[0].elements[0];
        T_CHECK(h.text_el() != nullptr && h.text_el()->kind == TextKind::heading(2));
        T_EQ(h.hidden_start, (std::vector<uint32_t>{3}));
        T_EQ(h.hidden_end, (std::vector<uint32_t>{2}));
    }
    st = parse_md("#\n");
    T_CHECK(!st.tops[0].elements.empty());
    if (!st.tops[0].elements.empty()) {
        T_CHECK(st.tops[0].elements[0].text_el() != nullptr &&
                st.tops[0].elements[0].text_el()->kind == TextKind::heading(1));
        T_EQ(st.tops[0].elements[0].hidden_start, (std::vector<uint32_t>{1}));
    }
    T_EQ(parse_md("#hashtag\n").tops[0].kind, TopKind::Paragraph);
    T_EQ(parse_md("####### seven\n").tops[0].kind, TopKind::Paragraph);
    T_EQ(parse_md("    # indented\n").tops[0].kind, TopKind::Code);
}

static void test_scan_lists_and_breaks() {
    T_EQ(parse_md("- - -\n").tops[0].kind, TopKind::Rule);
    T_EQ(parse_md("***\n").tops[0].kind, TopKind::Rule);
    T_EQ(parse_md("-- text\n").tops[0].kind, TopKind::Paragraph);
    Structure st = parse_md("- item\n");
    T_EQ(st.tops[0].elements[0].marker, std::optional<Marker>(Marker::bullet()));
    T_EQ(st.tops[0].elements[0].hidden_start, (std::vector<uint32_t>{2}));
    st = parse_md("10) ten\n");
    T_EQ(st.tops[0].elements[0].marker, std::optional<Marker>(Marker::number_m(10)));
    T_EQ(st.tops[0].elements[0].hidden_start, (std::vector<uint32_t>{4}));
    T_EQ(parse_md("    - too indented\n").tops[0].kind, TopKind::Code);
    T_EQ(parse_md("-no space\n").tops[0].kind, TopKind::Paragraph);
    st = parse_md("> quoted\n");
    T_EQ(st.tops[0].kind, TopKind::Quote);
    T_EQ(st.tops[0].elements[0].hidden_start, (std::vector<uint32_t>{2}));
    st = parse_md("  > quoted\n");
    T_EQ(st.tops[0].elements[0].hidden_start, (std::vector<uint32_t>{4}));
    st = parse_md(">quoted\n");
    T_EQ(st.tops[0].elements[0].hidden_start, (std::vector<uint32_t>{1}));
    T_EQ(parse_md("nope\n").tops[0].kind, TopKind::Paragraph);
    T_EQ(parse_md("Title\n===\n").tops[0].kind, TopKind::Heading);
    T_EQ(parse_md("Title\n===\n").tops[0].elements[0].text_el()->kind, TextKind::heading(1));
    T_EQ(parse_md("Title\n---\n").tops[0].elements[0].text_el()->kind, TextKind::heading(2));
    T_EQ(parse_md("Title\n-x-\n").tops[0].kind, TopKind::Paragraph);
}

static void test_scan_tables() {
    // A row without a delimiter row stays a paragraph.
    T_EQ(parse_md("| text |\n").tops[0].kind, TopKind::Paragraph);
    Structure st = parse_md("| h | h | h | h |\n| :--- | ---: | :---: | --- |\n| a | b | c | d |\n");
    T_EQ(st.tops[0].kind, TopKind::Table);
    const TableEl* t = st.tops[0].elements.empty() ? nullptr : st.tops[0].elements[0].table_el();
    T_CHECK(t != nullptr);
    if (t) T_EQ(t->aligns, (std::vector<Align>{Align::Left, Align::Right, Align::Center, Align::None}));
    st = parse_md("| h1 | h2 | h3 |\n|---|:-:|--:|\n| a | b\\|c | d |\n");
    t = st.tops[0].elements.empty() ? nullptr : st.tops[0].elements[0].table_el();
    T_CHECK(t != nullptr);
    if (t) {
        T_EQ(t->rows, (std::vector<std::vector<std::string>>{{"h1", "h2", "h3"}, {"a", "b|c", "d"}}));
    }
    st = parse_md("a | b\n--- | ---\n");
    t = st.tops[0].elements.empty() ? nullptr : st.tops[0].elements[0].table_el();
    T_CHECK(t != nullptr);
    if (t) T_EQ(t->rows, (std::vector<std::vector<std::string>>{{"a", "b"}}));
}

static void test_scan_definitions() {
    Structure st = parse_md("[foo]: https://example.com \"The Title\"\n");
    T_EQ(st.defs.links.size(), (size_t)1);
    if (!st.defs.links.empty()) {
        T_EQ(st.defs.links[0].label, std::string("foo"));
        T_EQ(st.defs.links[0].url, std::string("https://example.com"));
        T_EQ(st.defs.links[0].title, std::string("The Title"));
    }
    st = parse_md("[foo] bar\n");
    T_EQ(st.defs.links.size(), (size_t)0);
    T_EQ(st.tops[0].kind, TopKind::Paragraph);
    st = parse_md("[^note]: body text\n");
    T_EQ(st.defs.footnotes.size(), (size_t)1);
    T_EQ(st.tops[0].elements[0].hidden_start, (std::vector<uint32_t>{8}));
    st = parse_md("[^]: no label\n");
    T_EQ(st.defs.footnotes.size(), (size_t)0);
    T_EQ(st.tops[0].kind, TopKind::Paragraph);
    T_EQ(parse_md("<div class=\"x\">\n").tops[0].kind, TopKind::Raw);
    T_EQ(parse_md("<!-- comment -->\n").tops[0].kind, TopKind::Raw);
    T_EQ(parse_md("a < b\n").tops[0].kind, TopKind::Paragraph);
}

static void test_scan_fences() {
    Structure st = parse_md("```rust,ignore\nx\n```\n");
    T_EQ(st.tops[0].kind, TopKind::Code);
    const CodeEl* ce = st.tops[0].elements.empty() ? nullptr : st.tops[0].elements[0].code_el();
    T_CHECK(ce != nullptr);
    if (ce) {
        T_EQ(ce->lang, std::string("rust,ignore"));
        T_EQ(ce->info, std::string(""));
        T_EQ(ce->style.ch, (uint8_t)'`');
        T_EQ(ce->style.len, (uint8_t)3);
        T_CHECK(ce->style.closed);
    }
    // A shorter run does not close the fence.
    st = parse_md("```\nx\n``\n");
    ce = st.tops[0].elements.empty() ? nullptr : st.tops[0].elements[0].code_el();
    T_CHECK(ce != nullptr);
    if (ce) {
        T_CHECK(!ce->style.closed);
        // Unclosed: the fence runs to the end of the buffer (4 lines here).
        T_EQ(ce->content, (LineRange{1, 4}));
        T_EQ(st.tops[0].lines, (LineRange{0, 4}));
    }
    st = parse_md("~~~~\n");
    ce = st.tops[0].elements.empty() ? nullptr : st.tops[0].elements[0].code_el();
    T_CHECK(ce != nullptr);
    if (ce) {
        T_EQ(ce->style.ch, (uint8_t)'~');
        T_EQ(ce->style.len, (uint8_t)4);
    }
    T_EQ(parse_md("``x``\n").tops[0].kind, TopKind::Paragraph);
    // Fence language and info splitting.
    st = parse_md("``` rust meta one\nbody\n```\n");
    ce = st.tops[0].elements.empty() ? nullptr : st.tops[0].elements[0].code_el();
    T_CHECK(ce != nullptr);
    if (ce) {
        T_EQ(ce->lang, std::string("rust"));
        T_EQ(ce->info, std::string("meta one"));
    }
}

// ---------------------------------------------------------------------------

struct TestCase {
    const char* name;
    void (*fn)();
};

static const TestCase kCases[] = {
    {"basic_blocks", test_basic_blocks},
    {"malformed_display_math_is_recovered_or_left_as_text",
     test_malformed_display_math_is_recovered_or_left_as_text},
    {"text_after_the_closing_delimiter_is_shown", test_text_after_the_closing_delimiter_is_shown},
    {"display_math_beginning_on_the_opener_line", test_display_math_beginning_on_the_opener_line},
    {"an_empty_list_item_is_an_item_not_a_setext_underline",
     test_an_empty_list_item_is_an_item_not_a_setext_underline},
    {"ordered_lists_are_one_list", test_ordered_lists_are_one_list},
    {"display_math_between_paragraph_lines_keeps_their_order",
     test_display_math_between_paragraph_lines_keeps_their_order},
    {"footnotes_and_link_definitions_are_collected",
     test_footnotes_and_link_definitions_are_collected},
    {"incremental_update_matches_full_reparse", test_incremental_update_matches_full_reparse},
    {"large_document_parses_quickly_and_stays_bounded",
     test_large_document_parses_quickly_and_stays_bounded},
    {"pipe_table", test_pipe_table},
    {"no_header_pipe_table_keeps_every_row", test_no_header_pipe_table_keeps_every_row},
    {"tables_keep_their_place_in_the_document", test_tables_keep_their_place_in_the_document},
    {"an_edited_cell_comes_back_as_the_table", test_an_edited_cell_comes_back_as_the_table},
    {"inline_emphasis_and_code", test_inline_emphasis_and_code},
    {"inline_links_images_footnotes", test_inline_links_images_footnotes},
    {"inline_links_leave_earlier_emphasis_alone", test_inline_links_leave_earlier_emphasis_alone},
    {"inline_delimiters_that_open_and_close_stay_openers",
     test_inline_delimiters_that_open_and_close_stay_openers},
    {"inline_math_delimiters", test_inline_math_delimiters},
    {"inline_emphasis_between_chinese_punctuation",
     test_inline_emphasis_between_chinese_punctuation},
    {"inline_punctuation_of_every_script_is_punctuation",
     test_inline_punctuation_of_every_script_is_punctuation},
    {"inline_image_only_paragraphs", test_inline_image_only_paragraphs},
    {"scan_headings", test_scan_headings},
    {"scan_lists_and_breaks", test_scan_lists_and_breaks},
    {"scan_tables", test_scan_tables},
    {"scan_definitions", test_scan_definitions},
    {"scan_fences", test_scan_fences},
};

int run_markdown_tests() {
    int start_failures = testutil::g_failures;
    int failures_reported = 0;
    size_t total = sizeof(kCases) / sizeof(kCases[0]);
    for (size_t i = 0; i < total; ++i) {
        int before = testutil::g_failures;
        kCases[i].fn();
        int failed = testutil::g_failures - before;
        if (failed > 0) {
            ++failures_reported;
            std::fprintf(stderr, "markdown test %s: %d failure(s)\n", kCases[i].name, failed);
        }
    }
    int failures = testutil::g_failures - start_failures;
    std::printf("run_markdown_tests: %zu tests, %d failing tests, %d failures\n", total,
                failures_reported, failures);
    return failures;
}

#ifndef MARKDOWN_NO_MAIN
int main() {
    int failures = run_markdown_tests();
    std::printf("markdown tests: %s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
#endif
