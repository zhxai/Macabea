// Changing the shape of the table at the caret — rows and columns added and
// removed, the header, the alignment of a column, the whole table — and
// putting a new table in the document.
#include "app/editor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "app/doc.h"
#include "app/rows.h"
#include "app/style.h"
#include "app/table.h"
#include "core/model.h"
#include "core/parse.h"
#include "core/textutil.h"

namespace macabea::app {
namespace {

// Take the table out of the document, and with it the blank line that
// follows (or, at the end of the document, the one before), so that the
// paragraphs around it keep exactly one between them.
bool remove_table(Editor& editor, Document& doc, const Style& style, const TableContext& at) {
  size_t start = at.start;
  size_t end = start + at.source.size();
  std::string_view after = doc.buffer.slice(end, std::min(end + 2, doc.len()));
  if (after.size() > 0 && after[0] == '\n') {
    end += 1;
    if (after.size() > 1 && after[1] == '\n') end += 1;
  } else {
    size_t before = start >= 2 ? start - 2 : 0;
    if (doc.buffer.slice(before, start) == "\n\n") {
      // Last in the document: the blank line before goes instead.
      start -= 1;
    }
  }
  Range range = editor.with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(start, end, "");
    return Range{p.first, p.second};
  });
  editor.after_edit(range.start);
  return true;
}

}  // namespace

// ----- TableAt --------------------------------------------------------------

// Whether the syntax marks header rows at all.
bool TableAt::has_headers() const {
  return syntax == core::TableSyntax::Grid || syntax == core::TableSyntax::Simple ||
         syntax == core::TableSyntax::ListTable || syntax == core::TableSyntax::CsvTable ||
         syntax == core::TableSyntax::Psv;
}

// Alignment is part of the syntax of Markdown and AsciiDoc tables only.
bool TableAt::has_align() const {
  return syntax == core::TableSyntax::Pipe || syntax == core::TableSyntax::Psv;
}

// An empty table of `rows` by `columns` in the syntax new tables are
// written in for `lang`: a list-table for reStructuredText.
core::TableEl new_table(core::DocLang lang, size_t rows, size_t columns) {
  core::TableEl table;
  switch (lang) {
    case core::DocLang::Markdown: table.syntax = core::TableSyntax::Pipe; break;
    case core::DocLang::Rest: table.syntax = core::TableSyntax::ListTable; break;
    case core::DocLang::Scribble: table.syntax = core::TableSyntax::ScribbleList; break;
    case core::DocLang::AsciiDoc: table.syntax = core::TableSyntax::Psv; break;
  }
  table.rows.assign(rows, std::vector<std::string>(columns));
  table.header_rows = 1;
  table.aligns.assign(columns, core::Align::None);
  table.indent.clear();
  switch (table.syntax) {
    case core::TableSyntax::ListTable: table.head = ".. list-table::"; break;
    case core::TableSyntax::ScribbleList: table.head = "@tabular"; break;
    default: table.head.clear(); break;
  }
  table.options.clear();
  return table;
}

// ----- Editor: table shape --------------------------------------------------

// The table the caret is in.
std::optional<TableAt> Editor::table_at(const Document& doc) const {
  auto at = at_caret(doc);
  if (!at) return std::nullopt;
  auto pos = table_position(*at, caret);
  if (!pos) return std::nullopt;
  size_t row = std::get<0>(*pos);
  size_t column = std::get<1>(*pos);
  auto dims = at->located.dims();
  TableAt out;
  out.syntax = at->syntax;
  out.rows = dims.first;
  out.columns = dims.second;
  out.row = row;
  out.column = column;
  out.header = at->table.header_rows;
  out.align = column < at->table.aligns.size() ? at->table.aligns[column] : core::Align::None;
  return out;
}

// Change the shape of the table at the caret. False when there is none.
// The change is an undo step of its own.
bool Editor::table_op(Document& doc, const Style& style, TableOp op) {
  using Kind = TableOp::Kind;
  using Result = std::optional<std::tuple<size_t, size_t, size_t>>;
  auto at = at_caret(doc);
  if (!at) return false;
  auto pos = table_position(*at, caret);
  if (!pos) return false;
  size_t row = std::get<0>(*pos);
  size_t column = std::get<1>(*pos);
  size_t offset = std::get<2>(*pos);
  auto dims = at->located.dims();
  size_t rows = dims.first;
  size_t columns = dims.second;
  if (columns == 0) return false;
  // Neither continuing the change before nor merged with the one after.
  doc.break_merge();
  bool done = false;
  switch (op.kind) {
    case Kind::DeleteTable:
      done = remove_table(*this, doc, style, *at);
      break;
    case Kind::RowAbove:
    case Kind::RowBelow: {
      // Above a header row a row goes below the header: the header
      // stays what it was.
      size_t index = op.kind == Kind::RowAbove ? std::max(row, at->table.header_rows) : row + 1;
      done = change_table(doc, style, [&](TableChange& change) -> Result {
        auto& table_rows = change.table->rows;
        size_t at_index = std::min(index, table_rows.size());
        table_rows.insert(table_rows.begin() + (std::ptrdiff_t)at_index,
                          std::vector<std::string>(columns));
        return std::make_tuple(index, column, (size_t)0);
      });
      break;
    }
    case Kind::ColumnLeft:
    case Kind::ColumnRight: {
      size_t index = op.kind == Kind::ColumnLeft ? column : column + 1;
      done = change_table(doc, style, [&](TableChange& change) -> Result {
        for (auto& cells : change.table->rows) {
          size_t at_index = std::min(index, cells.size());
          cells.insert(cells.begin() + (std::ptrdiff_t)at_index, std::string());
        }
        size_t a = std::min(index, change.table->aligns.size());
        change.table->aligns.insert(change.table->aligns.begin() + (std::ptrdiff_t)a,
                                    core::Align::None);
        return std::make_tuple(row, index, (size_t)0);
      });
      break;
    }
    case Kind::DeleteRow:
      if (rows < 2) {
        done = remove_table(*this, doc, style, *at);
      } else {
        done = change_table(doc, style, [&](TableChange& change) -> Result {
          auto& table_rows = change.table->rows;
          if (row < table_rows.size()) table_rows.erase(table_rows.begin() + (std::ptrdiff_t)row);
          if (row < change.table->header_rows) change.table->header_rows -= 1;
          return std::make_tuple(std::min(row, rows - 2), std::min(column, columns - 1),
                                 (size_t)0);
        });
      }
      break;
    case Kind::DeleteColumn:
      if (columns < 2) {
        done = remove_table(*this, doc, style, *at);
      } else {
        done = change_table(doc, style, [&](TableChange& change) -> Result {
          for (auto& cells : change.table->rows) {
            if (column < cells.size()) cells.erase(cells.begin() + (std::ptrdiff_t)column);
          }
          if (column < change.table->aligns.size()) {
            change.table->aligns.erase(change.table->aligns.begin() + (std::ptrdiff_t)column);
          }
          return std::make_tuple(row, std::min(column, columns - 2), (size_t)0);
        });
      }
      break;
    case Kind::HeaderRow:
      done = change_table(doc, style, [&](TableChange& change) -> Result {
        // A table keeps a body: the last row does not become a header.
        if (row < change.table->header_rows) {
          change.table->header_rows = 0;
        } else {
          change.table->header_rows = rows > 0 ? std::min(row + 1, rows - 1) : 0;
        }
        return std::make_tuple(row, column, offset);
      });
      break;
    case Kind::Align:
      done = change_table(doc, style, [&](TableChange& change) -> Result {
        change.table->aligns.resize(columns, core::Align::None);
        change.table->aligns[column] = op.align;
        return std::make_tuple(row, column, offset);
      });
      break;
  }
  doc.break_merge();
  return done;
}

// Put a new, empty table of `rows_n` by `columns` at the caret, as a block
// of its own, and put the caret in its first body cell. False when
// the caret is in a table, in code, or in anything that is not prose.
bool Editor::insert_table(Document& doc, const Style& style, size_t rows_n, size_t columns) {
  if (rows_n == 0 || columns == 0 || at_caret(doc).has_value()) return false;
  auto w = where_caret(doc);
  if (!w) return false;
  if (w->kind != RowKind::Text && w->kind != RowKind::Blank) return false;
  size_t cursor = caret;
  size_t line = doc.buffer.line_of_offset(cursor);
  size_t line_start = doc.buffer.line_start(line);
  size_t line_end = doc.buffer.line_end(line);
  std::string_view before = doc.buffer.slice(line_start, cursor);
  std::string_view after = doc.buffer.slice(cursor, line_end);
  auto blank = [&](size_t n) -> bool {
    return core::trim(doc.buffer.line_text(n)).empty();
  };
  std::string text;
  if (!core::trim(before).empty()) {
    text += "\n\n";
  } else if (line > 0 && !blank(line - 1)) {
    text.push_back('\n');
  }
  text += core::parse::render_table(new_table(doc.lang, rows_n, columns));
  if (!core::trim(after).empty()) {
    text += "\n\n";
  } else if (line + 1 < doc.buffer.line_count() && !blank(line + 1)) {
    text.push_back('\n');
  }
  doc.break_merge();
  Range range = with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(cursor, cursor, text);
    return Range{p.first, p.second};
  });
  // The table that now starts where the text was inserted.
  size_t found_top = SIZE_MAX;
  size_t found_el = SIZE_MAX;
  for (size_t t = 0; t < doc.structure.tops.size(); ++t) {
    const TopBlock& top = doc.structure.tops[t];
    for (size_t e = 0; e < top.elements.size(); ++e) {
      const Element& el = top.elements[e];
      if (core::el_is_table(el.data) &&
          doc.buffer.line_start((size_t)top.lines.start + el.lines.start) >= range.start) {
        found_top = t;
        found_el = e;
        break;
      }
    }
    if (found_top != SIZE_MAX) break;
  }
  if (found_top == SIZE_MAX) {
    after_edit(range.start);
    return false;
  }
  const TopBlock& block = doc.structure.tops[found_top];
  size_t first = (size_t)block.lines.start + block.elements[found_el].lines.start;
  caret = doc.buffer.line_start(first);
  std::optional<size_t> placed;
  if (auto at = at_caret(doc)) {
    auto dims = at->located.dims();
    size_t row = std::min(dims.first, (size_t)1);
    if (auto anchor = at->located.anchor(row, 0, at->syntax, at->source, false)) {
      placed = at->start + *anchor;
    }
  }
  after_edit(placed ? *placed : range.start);
  return true;
}

}  // namespace macabea::app
