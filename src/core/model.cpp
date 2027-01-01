#include "core/model.h"

#include <algorithm>

namespace macabea::core {

namespace lang {

static std::string ext_of(std::string_view path) {
    size_t dot = path.rfind('.');
    size_t slash = std::max(path.find_last_of('/'), path.find_last_of('\\'));
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return {};
    return to_ascii_lower(path.substr(dot + 1));
}

std::optional<DocLang> from_extension(std::string_view ext) {
    std::string e = to_ascii_lower(ext);
    if (e == "md" || e == "markdown" || e == "mkd" || e == "mdown" || e == "mdx" || e == "mmd" ||
        e == "text" || e == "txt")
        return DocLang::Markdown;
    if (e == "rst" || e == "rest") return DocLang::Rest;
    if (e == "scrbl" || e == "scrb" || e == "scribble") return DocLang::Scribble;
    if (e == "adoc" || e == "asciidoc" || e == "asc" || e == "adoc3") return DocLang::AsciiDoc;
    return std::nullopt;
}

std::optional<DocLang> from_path(std::string_view path) {
    size_t dot = path.rfind('.');
    size_t slash = std::max(path.find_last_of('/'), path.find_last_of('\\'));
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
        return std::nullopt;
    return from_extension(path.substr(dot + 1));
}

std::optional<DocLang> from_name(std::string_view name) {
    std::string n = to_ascii_lower(trim(name));
    if (n == "markdown" || n == "md" || n == "pandoc" || n == "gfm") return DocLang::Markdown;
    if (n == "rst" || n == "rest" || n == "restructuredtext" || n == "restructured-text" ||
        n == "restructured text")
        return DocLang::Rest;
    if (n == "scribble" || n == "scrbl" || n == "scrb") return DocLang::Scribble;
    if (n == "asciidoc" || n == "adoc" || n == "asciidoc3" || n == "asciidoc 3") return DocLang::AsciiDoc;
    return std::nullopt;
}

const char* config_name(DocLang l) {
    switch (l) {
        case DocLang::Markdown: return "markdown";
        case DocLang::Rest: return "rest";
        case DocLang::Scribble: return "scribble";
        case DocLang::AsciiDoc: return "asciidoc";
    }
    return "markdown";
}

const char* extension(DocLang l) {
    switch (l) {
        case DocLang::Markdown: return "md";
        case DocLang::Rest: return "rst";
        case DocLang::Scribble: return "scrbl";
        case DocLang::AsciiDoc: return "adoc";
    }
    return "md";
}

bool is_document_file(std::string_view path) { return from_path(path).has_value(); }

}  // namespace lang

std::string math_source_of(const InlineKind& kind, std::string_view raw) {
    if (kind.tag == InlineTag::Math && kind.delim == MathDelim::LatexMath &&
        raw.find("\\]") != std::string_view::npos) {
        std::string out;
        out.reserve(raw.size());
        for (size_t i = 0; i < raw.size();) {
            if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == ']') {
                out.push_back(']');
                i += 2;
            } else {
                out.push_back(raw[i++]);
            }
        }
        return out;
    }
    return std::string(raw);
}

std::pair<uint32_t, uint32_t> InlineDoc::to_relative_line_offset(
    uint32_t offset, const std::vector<uint32_t>& hidden) const {
    auto it = std::upper_bound(line_starts.begin(), line_starts.end(), offset);
    size_t row = it == line_starts.begin() ? 0 : (size_t)(it - line_starts.begin()) - 1;
    uint32_t col = offset - line_starts[row];
    uint32_t base = 0;
    for (size_t i = 0; i < row && i < hidden.size(); ++i) base += hidden[i];
    return {(uint32_t)row, base + col};
}

std::optional<Admonition> admonition_from_name(std::string_view name) {
    std::string n = to_ascii_lower(name);
    if (n == "attention") return Admonition::Attention;
    if (n == "caution") return Admonition::Caution;
    if (n == "danger") return Admonition::Danger;
    if (n == "error") return Admonition::Error;
    if (n == "hint") return Admonition::Hint;
    if (n == "important") return Admonition::Important;
    if (n == "note") return Admonition::Note;
    if (n == "tip") return Admonition::Tip;
    if (n == "warning") return Admonition::Warning;
    if (n == "topic" || n == "sidebar" || n == "container" || n == "compound") return Admonition::Other;
    return std::nullopt;
}

const char* admonition_default_title(Admonition a) {
    switch (a) {
        case Admonition::Attention: return "Attention";
        case Admonition::Caution: return "Caution";
        case Admonition::Danger: return "Danger";
        case Admonition::Error: return "Error";
        case Admonition::Hint: return "Hint";
        case Admonition::Important: return "Important";
        case Admonition::Note: return "Note";
        case Admonition::Tip: return "Tip";
        case Admonition::Warning: return "Warning";
        case Admonition::Other: return "";
    }
    return "";
}

uint8_t admonition_index(Admonition a) {
    switch (a) {
        case Admonition::Attention: return 0;
        case Admonition::Caution: return 1;
        case Admonition::Danger: return 2;
        case Admonition::Error: return 3;
        case Admonition::Hint: return 4;
        case Admonition::Important: return 5;
        case Admonition::Note: return 6;
        case Admonition::Tip: return 7;
        case Admonition::Warning: return 8;
        case Admonition::Other: return 9;
    }
    return 9;
}

Element Element::text(LineRange lines, TextKind kind) {
    Element el;
    el.lines = lines;
    el.data = TextEl{std::move(kind), nullptr};
    el.hidden_start.assign(lines.len(), 0);
    el.hidden_end.assign(lines.len(), 0);
    return el;
}

Element Element::text_with_prefix(LineRange lines, TextKind kind, uint32_t hidden) {
    Element el = Element::text(lines, std::move(kind));
    if (!el.hidden_start.empty()) el.hidden_start[0] = hidden;
    return el;
}

Element Element::with_data(LineRange lines, ElData data) {
    Element el;
    el.lines = lines;
    el.data = std::move(data);
    el.hidden_start.assign(lines.len(), 0);
    el.hidden_end.assign(lines.len(), 0);
    return el;
}

void Element::hide_line(uint32_t rel, uint32_t len) {
    if (rel < hidden_start.size()) hidden_start[rel] = len;
}

uint32_t Element::row_count() const {
    if (is_text()) return lines.len();
    return 1;
}

bool Element::reveals_source() const {
    return el_is_math(data) || el_is_images(data) || el_is_rule(data);
}

const LinkDef* DocDefs::link(std::string_view label) const {
    std::string wanted = to_ascii_lower(trim(label));
    for (const auto& l : links) {
        if (to_ascii_lower(l.label) == wanted) return &l;
    }
    return nullptr;
}

std::optional<size_t> DocDefs::footnote_number(std::string_view label) const {
    for (size_t i = 0; i < footnotes.size(); ++i) {
        if (iequals_ascii(footnotes[i].label, label)) return i + 1;
    }
    return std::nullopt;
}

std::optional<uint32_t> DocDefs::footnote_line(std::string_view label) const {
    for (const auto& f : footnotes) {
        if (iequals_ascii(f.label, label)) return f.line;
    }
    return std::nullopt;
}

Structure Structure::empty(DocLang l) {
    Structure s;
    s.lang = l;
    s.top_row_start.push_back(0);
    return s;
}

uint8_t Structure::heading_level(uint16_t style) const {
    for (size_t i = 0; i < heading_styles.size(); ++i) {
        if (heading_styles[i] == style) return (uint8_t)std::min<size_t>(i + 1, 6);
    }
    return 1;
}

std::optional<size_t> Structure::top_at_line(uint32_t line) const {
    size_t lo = 0, hi = tops.size();
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (tops[mid].lines.end <= line) lo = mid + 1;
        else hi = mid;
    }
    if (lo < tops.size() && tops[lo].lines.start <= line) return lo;
    return std::nullopt;
}

std::optional<std::pair<size_t, uint32_t>> Structure::top_at_row(uint32_t row) const {
    auto it = std::upper_bound(top_row_start.begin(), top_row_start.end(), row);
    if (it == top_row_start.begin()) return std::nullopt;
    size_t idx = (size_t)(it - top_row_start.begin()) - 1;
    if (idx < tops.size() && row < top_row_start[idx + 1]) return {{idx, row - top_row_start[idx]}};
    return std::nullopt;
}

std::optional<std::tuple<size_t, size_t, uint32_t>> Structure::element_at_row(uint32_t row) const {
    auto t = top_at_row(row);
    if (!t) return std::nullopt;
    size_t top = t->first;
    uint32_t off = t->second;
    const auto& els = tops[top].elements;
    for (size_t ei = 0; ei < els.size(); ++ei) {
        uint32_t rows = els[ei].row_count();
        if (off < rows) return std::make_tuple(top, ei, off);
        off -= rows;
    }
    return std::nullopt;
}

void Structure::reindex() {
    top_row_start.clear();
    top_row_start.push_back(0);
    uint32_t acc = 0;
    for (const auto& t : tops) {
        acc += t.row_count;
        top_row_start.push_back(acc);
    }
    row_count = acc;

    DocDefs d;
    std::vector<uint16_t> styles;
    for (const auto& t : tops) {
        if (!t.defs) continue;
        const BlockDefs& bd = *t.defs;
        uint32_t base = t.lines.start;
        for (const auto& h : bd.headings) {
            uint8_t level = h.level;
            if (h.style != 0) {
                if (std::find(styles.begin(), styles.end(), h.style) == styles.end())
                    styles.push_back(h.style);
                size_t pos = (size_t)(std::find(styles.begin(), styles.end(), h.style) - styles.begin());
                level = (uint8_t)std::min<size_t>(pos + 1, 6);
            }
            d.headings.push_back({base + h.line, level, h.text});
        }
        for (const auto& l : bd.links) d.links.push_back(l);
        for (const auto& f : bd.footnotes) d.footnotes.push_back({f.label, base + f.line});
        for (const auto& n : bd.notes) {
            d.notes.push_back({base + n.line, n.column, n.footnote, n.command, n.text});
        }
    }
    defs = std::move(d);
    heading_styles = std::move(styles);
}

void shift_range(LineRange& r, int64_t shift) {
    int64_t s = (int64_t)r.start + shift;
    int64_t e = (int64_t)r.end + shift;
    r.start = (uint32_t)std::max<int64_t>(s, 0);
    r.end = (uint32_t)std::max<int64_t>(e, 0);
}

}  // namespace macabea::core
