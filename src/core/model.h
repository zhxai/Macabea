// Block-level document model shared by the Markdown, reStructuredText,
// Scribble and AsciiDoc parsers.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "core/textutil.h"

namespace macabea::core {

struct LineRange {
    uint32_t start = 0;
    uint32_t end = 0;
    uint32_t len() const { return end > start ? end - start : 0; }
    bool contains(uint32_t line) const { return line >= start && line < end; }
    bool operator==(const LineRange&) const = default;
};

// ---------------------------------------------------------------------------
// Languages
enum class DocLang { Markdown, Rest, Scribble, AsciiDoc };

namespace lang {
std::optional<DocLang> from_path(std::string_view path);
std::optional<DocLang> from_extension(std::string_view ext);
std::optional<DocLang> from_name(std::string_view name);
const char* config_name(DocLang lang);
const char* extension(DocLang lang);
bool is_document_file(std::string_view path);
}  // namespace lang

enum class MathDelim { Dollar, DollarDollar, Paren, Bracket, Directive, Role, Scribble, LatexMath };
inline bool math_delim_is_display(MathDelim d) {
    return d == MathDelim::DollarDollar || d == MathDelim::Bracket || d == MathDelim::Directive ||
           d == MathDelim::Scribble;
}

struct LinkTarget {
    bool is_ref = false;
    std::string value;
    static LinkTarget url(std::string u) { return LinkTarget{false, std::move(u)}; }
    static LinkTarget ref(std::string r) { return LinkTarget{true, std::move(r)}; }
    const std::string& display() const { return value; }
    bool operator==(const LinkTarget&) const = default;
};

struct NoteRef {
    std::string command;
    bool footnote = false;
    bool has_footnote_option = false;
    bool operator==(const NoteRef&) const = default;
};

enum class InlineTag {
    Bold, Italic, Strikethrough, Underline, Code, Subscript, Superscript,
    Math, Link, Image, FootnoteRef, Url, Note, Command, Symbol, Plain, Raw, Escape
};

struct InlineKind {
    InlineTag tag = InlineTag::Plain;
    MathDelim delim = MathDelim::Dollar;
    bool display = false;
    LinkTarget target;
    std::string src;
    std::string alt;
    std::string label;
    std::string text;  // Command name / Symbol replacement / Raw text
    NoteRef note;

    bool is_revealable() const { return tag != InlineTag::Escape; }
    bool is_math() const { return tag == InlineTag::Math; }
    bool is_note() const { return tag == InlineTag::Note; }
    bool is_image() const { return tag == InlineTag::Image; }
    bool operator==(const InlineKind&) const = default;
};

inline InlineKind ik_simple(InlineTag t) {
    InlineKind k;
    k.tag = t;
    return k;
}
inline InlineKind ik_math(MathDelim delim, bool display) {
    InlineKind k;
    k.tag = InlineTag::Math;
    k.delim = delim;
    k.display = display;
    return k;
}
inline InlineKind ik_link(LinkTarget target) {
    InlineKind k;
    k.tag = InlineTag::Link;
    k.target = std::move(target);
    return k;
}
inline InlineKind ik_image(std::string src, std::string alt) {
    InlineKind k;
    k.tag = InlineTag::Image;
    k.src = std::move(src);
    k.alt = std::move(alt);
    return k;
}
inline InlineKind ik_footnote_ref(std::string label) {
    InlineKind k;
    k.tag = InlineTag::FootnoteRef;
    k.label = std::move(label);
    return k;
}
inline InlineKind ik_note(NoteRef note) {
    InlineKind k;
    k.tag = InlineTag::Note;
    k.note = std::move(note);
    return k;
}
inline InlineKind ik_text(InlineTag tag, std::string text) {
    InlineKind k;
    k.tag = tag;
    k.text = std::move(text);
    return k;
}

// The formula source between the delimiters, as the math engine reads it.
std::string math_source_of(const InlineKind& kind, std::string_view raw);

struct InlineSpan {
    uint32_t start = 0;
    uint32_t end = 0;
    uint32_t content_start = 0;
    uint32_t content_end = 0;
    InlineKind kind;
    LineRange range() const { return {start, end}; }
    LineRange content() const { return {content_start, content_end}; }
    bool operator==(const InlineSpan&) const = default;
};

struct InlineDoc {
    std::string text;
    std::vector<uint32_t> line_starts;
    std::vector<InlineSpan> spans;
    uint32_t object_count = 0;

    std::pair<uint32_t, uint32_t> to_relative_line_offset(uint32_t offset,
                                                          const std::vector<uint32_t>& hidden) const;
    bool operator==(const InlineDoc&) const = default;
};

// ---------------------------------------------------------------------------
// Block model
struct Marker {
    enum class Kind { Bullet, Number, Text };
    Kind kind = Kind::Bullet;
    uint32_t number = 0;
    std::string text;
    static Marker bullet() { return Marker{}; }
    static Marker number_m(uint32_t n) { return Marker{Kind::Number, n, {}}; }
    static Marker text_m(std::string t) { return Marker{Kind::Text, 0, std::move(t)}; }
    bool operator==(const Marker&) const = default;
};

enum class Admonition {
    Attention, Caution, Danger, Error, Hint, Important, Note, Tip, Warning, Other
};
std::optional<Admonition> admonition_from_name(std::string_view name);
const char* admonition_default_title(Admonition a);
uint8_t admonition_index(Admonition a);

struct FrameEdge {
    Admonition kind = Admonition::Other;
    bool top = false;
    bool bottom = false;
    uint16_t indent = 0;
    bool operator==(const FrameEdge&) const = default;
};

struct TextKind {
    enum class Tag {
        Paragraph, Heading, HeadingRest, Title, ListItem, FootnoteDef,
        AdmonitionTitle, Caption, Author, Abstract, Comment, Meta, LineBlock,
        Term, Definition, Centered
    };
    Tag tag = Tag::Paragraph;
    uint8_t level = 0;
    uint16_t style = 0;
    std::string label;
    Admonition adm = Admonition::Other;
    std::string title;

    static TextKind paragraph() { return TextKind{}; }
    static TextKind heading(uint8_t lv) { TextKind k; k.tag = Tag::Heading; k.level = lv; return k; }
    static TextKind heading_rest(uint16_t st) { TextKind k; k.tag = Tag::HeadingRest; k.style = st; return k; }
    static TextKind title_k() { TextKind k; k.tag = Tag::Title; return k; }
    static TextKind list_item() { TextKind k; k.tag = Tag::ListItem; return k; }
    static TextKind footnote_def(std::string lb) { TextKind k; k.tag = Tag::FootnoteDef; k.label = std::move(lb); return k; }
    static TextKind admonition_title(Admonition a, std::string t) {
        TextKind k; k.tag = Tag::AdmonitionTitle; k.adm = a; k.title = std::move(t); return k;
    }
    static TextKind caption() { TextKind k; k.tag = Tag::Caption; return k; }
    static TextKind author() { TextKind k; k.tag = Tag::Author; return k; }
    static TextKind abstract_k() { TextKind k; k.tag = Tag::Abstract; return k; }
    static TextKind comment() { TextKind k; k.tag = Tag::Comment; return k; }
    static TextKind meta() { TextKind k; k.tag = Tag::Meta; return k; }
    static TextKind line_block() { TextKind k; k.tag = Tag::LineBlock; return k; }
    static TextKind term() { TextKind k; k.tag = Tag::Term; return k; }
    static TextKind definition() { TextKind k; k.tag = Tag::Definition; return k; }
    static TextKind centered() { TextKind k; k.tag = Tag::Centered; return k; }
    bool operator==(const TextKind&) const = default;
};

struct TextEl {
    TextKind kind;
    mutable std::shared_ptr<const InlineDoc> inline_doc;
    bool operator==(const TextEl& o) const { return kind == o.kind && inline_doc == o.inline_doc; }
};

struct CodeStyle {
    enum class Tag { Fence, Indented, Literal, Directive, Scribble, Delimited };
    Tag tag = Tag::Indented;
    uint8_t ch = 0;
    uint8_t len = 0;
    uint8_t indent = 0;
    bool closed = false;
    std::string command;  // Directive name / Scribble command
    std::string options;  // Scribble options / Delimited attrs
    std::string attrs;
    static CodeStyle fence(char c, int l, int ind, bool cl) {
        CodeStyle s; s.tag = Tag::Fence; s.ch = (uint8_t)c; s.len = (uint8_t)l; s.indent = (uint8_t)ind; s.closed = cl; return s;
    }
    static CodeStyle indented() { CodeStyle s; s.tag = Tag::Indented; return s; }
    static CodeStyle literal() { CodeStyle s; s.tag = Tag::Literal; return s; }
    static CodeStyle directive(std::string name) { CodeStyle s; s.tag = Tag::Directive; s.command = std::move(name); return s; }
    static CodeStyle scribble(std::string command, std::string options) {
        CodeStyle s; s.tag = Tag::Scribble; s.command = std::move(command); s.options = std::move(options); return s;
    }
    static CodeStyle delimited(char c, int l, std::string attrs) {
        CodeStyle s; s.tag = Tag::Delimited; s.ch = (uint8_t)c; s.len = (uint8_t)l; s.attrs = std::move(attrs); return s;
    }
    bool operator==(const CodeStyle&) const = default;
};

struct CodeEl {
    LineRange content;
    std::string lang;
    std::string info;
    CodeStyle style;
    bool operator==(const CodeEl&) const = default;
};

struct MathEl {
    MathDelim delim = MathDelim::DollarDollar;
    bool operator==(const MathEl&) const = default;
};

enum class Align { None, Left, Center, Right };

enum class TableSyntax { Pipe, Grid, Simple, ListTable, CsvTable, ScribbleList, ScribbleRow, Psv };
inline bool table_supports_multiline_cells(TableSyntax s) {
    return s == TableSyntax::Grid || s == TableSyntax::ListTable || s == TableSyntax::Psv;
}

struct TableEl {
    TableSyntax syntax = TableSyntax::Pipe;
    std::vector<std::vector<std::string>> rows;
    size_t header_rows = 0;
    std::vector<Align> aligns;
    std::string indent;
    std::string head;
    std::vector<std::pair<std::string, std::string>> options;
    bool operator==(const TableEl&) const = default;
};

struct ImageItem {
    std::string src;
    std::string alt;
    std::string title;
    std::optional<uint32_t> width;
    std::optional<float> scale;
    bool operator==(const ImageItem&) const = default;
};

struct DirectiveInfo {
    std::string name;
    std::string head;
    std::vector<std::pair<std::string, std::string>> options;
    std::optional<LineRange> caption;
    bool operator==(const DirectiveInfo&) const = default;
};

struct ImagesEl {
    std::vector<ImageItem> items;
    std::optional<DirectiveInfo> directive;
    bool operator==(const ImagesEl&) const = default;
};

struct RuleData {
    bool operator==(const RuleData&) const = default;
};

using ElData = std::variant<TextEl, CodeEl, MathEl, TableEl, ImagesEl, RuleData>;

inline bool el_is_text(const ElData& d) { return std::holds_alternative<TextEl>(d); }
inline bool el_is_code(const ElData& d) { return std::holds_alternative<CodeEl>(d); }
inline bool el_is_math(const ElData& d) { return std::holds_alternative<MathEl>(d); }
inline bool el_is_table(const ElData& d) { return std::holds_alternative<TableEl>(d); }
inline bool el_is_images(const ElData& d) { return std::holds_alternative<ImagesEl>(d); }
inline bool el_is_rule(const ElData& d) { return std::holds_alternative<RuleData>(d); }

struct Element {
    LineRange lines;
    ElData data;
    std::vector<uint32_t> hidden_start;
    std::vector<uint32_t> hidden_end;
    float indent_em = 0.0f;
    std::optional<Marker> marker;
    uint8_t quote = 0;
    std::optional<FrameEdge> frame;
    uint8_t gap_before = 0;
    std::optional<LineRange> own;
    bool operator==(const Element&) const = default;

    static Element text(LineRange lines, TextKind kind);
    static Element text_with_prefix(LineRange lines, TextKind kind, uint32_t hidden);
    static Element with_data(LineRange lines, ElData data);

    void hide_line(uint32_t rel, uint32_t len);
    Element& set_indent(float em) { indent_em = em; return *this; }
    uint32_t row_count() const;
    bool is_text() const { return el_is_text(data); }
    bool reveals_source() const;
    TextEl* text_el() { return std::get_if<TextEl>(&data); }
    const TextEl* text_el() const { return std::get_if<TextEl>(&data); }
    CodeEl* code_el() { return std::get_if<CodeEl>(&data); }
    const CodeEl* code_el() const { return std::get_if<CodeEl>(&data); }
    MathEl* math_el() { return std::get_if<MathEl>(&data); }
    const MathEl* math_el() const { return std::get_if<MathEl>(&data); }
    TableEl* table_el() { return std::get_if<TableEl>(&data); }
    const TableEl* table_el() const { return std::get_if<TableEl>(&data); }
    ImagesEl* images_el() { return std::get_if<ImagesEl>(&data); }
    const ImagesEl* images_el() const { return std::get_if<ImagesEl>(&data); }
};

enum class TopKind {
    Gap, Paragraph, Heading, Code, Math, Table, Images, Rule, Quote, List, Directive, Comment, Raw, Meta
};

struct HeadingDef {
    uint32_t line = 0;
    uint8_t level = 0;
    std::string text;
    uint16_t style = 0;
    bool operator==(const HeadingDef&) const = default;
};

struct LinkDef {
    std::string label;
    std::string url;
    std::string title;
    bool operator==(const LinkDef&) const = default;
};

struct FootnoteDef {
    std::string label;
    uint32_t line = 0;
    bool operator==(const FootnoteDef&) const = default;
};

struct NoteDef {
    uint32_t line = 0;
    uint32_t column = 0;
    bool footnote = false;
    std::string command;
    std::string text;
    bool operator==(const NoteDef&) const = default;
};

struct BlockDefs {
    std::vector<HeadingDef> headings;
    std::vector<LinkDef> links;
    std::vector<FootnoteDef> footnotes;
    std::vector<NoteDef> notes;
    bool is_empty() const {
        return headings.empty() && links.empty() && footnotes.empty() && notes.empty();
    }
    bool operator==(const BlockDefs&) const = default;
};

struct TopBlock {
    LineRange lines;
    TopKind kind = TopKind::Gap;
    std::vector<Element> elements;
    uint32_t row_count = 0;
    std::optional<BlockDefs> defs;
    bool operator==(const TopBlock&) const = default;
};

struct HeadingEntry {
    uint32_t line = 0;
    uint8_t level = 0;
    std::string text;
    bool operator==(const HeadingEntry&) const = default;
};

struct FootnoteEntry {
    std::string label;
    uint32_t line = 0;
    bool operator==(const FootnoteEntry&) const = default;
};

struct DocNote {
    uint32_t line = 0;
    uint32_t column = 0;
    bool footnote = false;
    std::string command;
    std::string text;
    bool operator==(const DocNote&) const = default;
};

struct DocDefs {
    std::vector<HeadingEntry> headings;
    std::vector<LinkDef> links;
    std::vector<FootnoteEntry> footnotes;
    std::vector<DocNote> notes;

    const LinkDef* link(std::string_view label) const;
    std::optional<size_t> footnote_number(std::string_view label) const;
    std::optional<uint32_t> footnote_line(std::string_view label) const;
    bool operator==(const DocDefs&) const = default;
};

struct Structure {
    DocLang lang = DocLang::Markdown;
    std::vector<TopBlock> tops;
    std::vector<uint32_t> top_row_start;
    uint32_t row_count = 0;
    DocDefs defs;
    std::vector<uint16_t> heading_styles;
    uint64_t version = 0;

    static Structure empty(DocLang lang);
    uint8_t heading_level(uint16_t style) const;
    std::optional<size_t> top_at_line(uint32_t line) const;
    std::optional<std::pair<size_t, uint32_t>> top_at_row(uint32_t row) const;
    std::optional<std::tuple<size_t, size_t, uint32_t>> element_at_row(uint32_t row) const;
    void reindex();
    bool operator==(const Structure&) const = default;
};

void shift_range(LineRange& r, int64_t shift);

}  // namespace macabea::core
