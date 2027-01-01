#include "core/parse.h"

#include <algorithm>

#include "core/textutil.h"

namespace macabea::core::parse {

std::string VecLines::join(LineRange range) const {
    std::string out;
    for (uint32_t i = range.start; i < range.end; ++i) {
        if (i >= lines.size()) break;
        if (!out.empty()) out.push_back('\n');
        out += lines[i];
    }
    return out;
}

static void relativize_element(Element& el, uint32_t start) {
    el.lines.start = el.lines.start > start ? el.lines.start - start : 0;
    el.lines.end = el.lines.end > start ? el.lines.end - start : 0;
    if (auto* c = el.code_el()) {
        c->content.start = c->content.start > start ? c->content.start - start : 0;
        c->content.end = c->content.end > start ? c->content.end - start : 0;
    } else if (auto* im = el.images_el()) {
        if (im->directive && im->directive->caption) {
            auto& cap = *im->directive->caption;
            cap.start = cap.start > start ? cap.start - start : 0;
            cap.end = cap.end > start ? cap.end - start : 0;
        }
    }
}

TopBlock finish(Ctx ctx, uint32_t start, uint32_t next) {
    for (auto& el : ctx.els) relativize_element(el, start);
    for (auto& h : ctx.defs.headings) h.line = h.line > start ? h.line - start : 0;
    for (auto& f : ctx.defs.footnotes) f.line = f.line > start ? f.line - start : 0;
    for (auto& n : ctx.defs.notes) n.line = n.line > start ? n.line - start : 0;
    uint32_t rows = 0;
    for (const auto& el : ctx.els) rows += el.row_count();
    TopBlock b;
    b.lines = {start, next};
    b.kind = ctx.kind;
    b.elements = std::move(ctx.els);
    b.row_count = rows;
    if (!ctx.defs.is_empty()) b.defs = std::move(ctx.defs);
    return b;
}

Structure parse_document(const TextBuffer& buf, DocLang lang) {
    BufLines lines(buf);
    Structure st = Structure::empty(lang);
    uint32_t count = lines.count();
    uint32_t line = 0;
    while (line < count) {
        auto [top, next] = parse_top(lines, lang, line);
        if (next <= line) next = line + 1;
        line = next;
        st.tops.push_back(std::move(top));
    }
    st.reindex();
    st.version += 1;
    return st;
}

std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, DocLang lang, uint32_t start) {
    if (is_blank(lines.get(start))) return gap_block(lines, start);
    switch (lang) {
        case DocLang::Markdown: return markdown::parse_top(lines, start);
        case DocLang::Rest: return rest::parse_top(lines, start);
        case DocLang::Scribble: return scribble::parse_top(lines, start);
        case DocLang::AsciiDoc: return asciidoc::parse_top(lines, start);
    }
    return gap_block(lines, start);
}

std::pair<TopBlock, uint32_t> gap_block(const Lines& lines, uint32_t start) {
    uint32_t end = start + 1;
    while (end < lines.count() && is_blank(lines.get(end))) ++end;
    TopBlock b;
    b.lines = {start, end};
    b.kind = TopKind::Gap;
    b.row_count = 0;
    return {std::move(b), end};
}

uint32_t parse_block(const Lines& lines, DocLang lang, uint32_t start, Ctx& ctx) {
    switch (lang) {
        case DocLang::Markdown: return markdown::parse_block(lines, start, ctx);
        case DocLang::Rest: return rest::parse_block(lines, start, ctx);
        case DocLang::Scribble: return scribble::parse_block(lines, start, ctx);
        case DocLang::AsciiDoc: return asciidoc::parse_block(lines, start, ctx);
    }
    return start + 1;
}

void parse_range(const Lines& lines, DocLang lang, uint32_t start, uint32_t limit, Ctx& ctx) {
    uint32_t line = start;
    uint32_t blanks = 0;
    while (line < limit) {
        if (is_blank(lines.get(line))) {
            ++blanks;
            ++line;
            continue;
        }
        size_t before = ctx.els.size();
        uint32_t next = parse_block(lines, lang, line, ctx);
        if (next <= line) break;
        if (ctx.els.size() == before) {
            ctx.push(Element::text({line, next}, TextKind::meta()));
        }
        if (blanks > 0) {
            ctx.els[before].gap_before = (uint8_t)std::min<uint32_t>(blanks, 255);
            blanks = 0;
        }
        line = next;
    }
}

Splice update(Structure& st, const TextBuffer& buf, size_t edit_start, size_t removed_len,
              size_t inserted_len) {
    uint32_t new_count = (uint32_t)buf.line_count();
    uint32_t old_count = st.tops.empty() ? 0 : st.tops.back().lines.end;
    int64_t delta = (int64_t)new_count - (int64_t)old_count;

    bool big = buf.len() > (1u << 20) && inserted_len + removed_len > buf.len() / 2;
    if (st.tops.empty() || big) {
        st = parse_document(buf, st.lang);
        return Splice{0, st.tops.size(), true};
    }

    BufLines lines(buf);
    uint32_t edit_line = (uint32_t)buf.line_of_offset(edit_start);
    uint32_t edit_end_line = (uint32_t)buf.line_of_offset(edit_start + inserted_len);

    size_t first = 0;
    while (first < st.tops.size() && st.tops[first].lines.end <= edit_line) ++first;
    size_t restart = std::min(first, st.tops.size() - 1);
    while (restart > 0 &&
           (st.tops[restart].kind == TopKind::Gap ||
            (st.tops[restart].lines.start == edit_line && st.tops[restart - 1].kind == TopKind::Gap))) {
        --restart;
    }
    uint32_t start_line = st.tops[restart].lines.start;

    std::vector<TopBlock> new_tops;
    std::optional<size_t> tail_from;
    uint32_t line = start_line;
    while (line < new_count) {
        auto [top, next] = parse_top(lines, st.lang, line);
        if (next <= line) next = line + 1;
        bool covers_edit = next > edit_end_line;
        new_tops.push_back(std::move(top));
        line = next;
        if (covers_edit) {
            int64_t want = (int64_t)line - delta;
            if (want >= 0) {
                size_t j = restart;
                while (j < st.tops.size() && (int64_t)st.tops[j].lines.start < want) ++j;
                if (j < st.tops.size() && (int64_t)st.tops[j].lines.start == want) {
                    tail_from = j;
                    break;
                }
            }
        }
    }

    size_t tail_start = tail_from.value_or(st.tops.size());
    size_t new_len = new_tops.size();
    if (tail_start < st.tops.size() && delta != 0) {
        for (size_t i = tail_start; i < st.tops.size(); ++i) shift_range(st.tops[i].lines, delta);
    }
    st.tops.erase(st.tops.begin() + (ptrdiff_t)restart, st.tops.begin() + (ptrdiff_t)tail_start);
    st.tops.insert(st.tops.begin() + (ptrdiff_t)restart, std::make_move_iterator(new_tops.begin()),
                   std::make_move_iterator(new_tops.end()));

    size_t start = restart;
    if (start > 0 && st.tops[start].kind == TopKind::Gap && st.tops[start - 1].kind == TopKind::Gap) {
        st.tops[start - 1].lines.end = st.tops[start].lines.end;
        st.tops.erase(st.tops.begin() + (ptrdiff_t)start);
        --start;
        --new_len;
    }
    size_t join = start + new_len;
    if (new_len > 0 && join < st.tops.size() && st.tops[join - 1].kind == TopKind::Gap &&
        st.tops[join].kind == TopKind::Gap) {
        st.tops[join - 1].lines.end = st.tops[join].lines.end;
        st.tops.erase(st.tops.begin() + (ptrdiff_t)join);
        --new_len;
    }
    st.reindex();
    st.version += 1;
    return Splice{start, new_len, false};
}

void lift(std::vector<Element>& els, uint32_t base, const std::vector<uint32_t>& stripped) {
    for (auto& el : els) {
        el.lines.start += base;
        el.lines.end += base;
        if (auto* c = el.code_el()) {
            c->content.start += base;
            c->content.end += base;
        } else if (auto* im = el.images_el()) {
            if (im->directive && im->directive->caption) {
                im->directive->caption->start += base;
                im->directive->caption->end += base;
            }
        } else if (auto* t = el.table_el()) {
            size_t first = (size_t)(el.lines.start - base);
            uint32_t n = first < stripped.size() ? stripped[first] : 0;
            t->indent.assign(n, ' ');
        }
        for (size_t i = 0; i < el.hidden_start.size(); ++i) {
            size_t phys = (size_t)(el.lines.start + i) - base;
            if (phys < stripped.size()) el.hidden_start[i] += stripped[phys];
        }
    }
}

void absorb_marker_line(std::vector<Element>& els, uint32_t item_line,
                        const std::vector<uint32_t>& stripped) {
    if (els.empty()) return;
    Element& first = els.front();
    uint32_t k = first.lines.start > item_line ? first.lines.start - item_line : 0;
    if (k == 0 || k >= stripped.size()) return;
    for (uint32_t idx = 0; idx < k; ++idx) {
        first.hidden_start.insert(first.hidden_start.begin() + idx, stripped[idx]);
        first.hidden_end.insert(first.hidden_end.begin() + idx, 0);
    }
    first.lines.start = item_line;
}

void lift_defs(BlockDefs& defs, uint32_t base) {
    for (auto& h : defs.headings) h.line += base;
    for (auto& f : defs.footnotes) f.line += base;
    for (auto& n : defs.notes) n.line += base;
}

void merge_defs(Ctx& ctx, BlockDefs defs) {
    for (auto& h : defs.headings) ctx.defs.headings.push_back(std::move(h));
    for (auto& l : defs.links) ctx.defs.links.push_back(std::move(l));
    for (auto& f : defs.footnotes) ctx.defs.footnotes.push_back(std::move(f));
    for (auto& n : defs.notes) ctx.defs.notes.push_back(std::move(n));
}

std::string render_table(const TableEl& table) {
    switch (table.syntax) {
        case TableSyntax::Pipe:
            return markdown::render_pipe_table(table.rows, table.aligns, table.header_rows, table.indent);
        case TableSyntax::Grid:
            return rest::render_grid_table(table.rows, table.header_rows, table.indent);
        case TableSyntax::Simple:
            return rest::render_simple_table(table.rows, table.header_rows, table.indent);
        case TableSyntax::ListTable:
            return rest::render_list_table(table.rows, table.header_rows, table.indent, table.head, table.options);
        case TableSyntax::CsvTable:
            return rest::render_csv_table(table.rows, table.header_rows, table.indent, table.head, table.options);
        case TableSyntax::ScribbleList:
        case TableSyntax::ScribbleRow:
            return scribble::render_tabular(table.rows, table.syntax, table.head, table.options);
        case TableSyntax::Psv:
            return asciidoc::render_psv_table(table);
    }
    return {};
}

}  // namespace macabea::core::parse
