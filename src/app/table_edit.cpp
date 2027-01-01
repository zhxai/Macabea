// Editing inside a table: every change goes through the table model, and
// the table is written back as a whole (one undo step with the typing it
// continues).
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
#include "app/layout.h"
#include "app/rows.h"
#include "app/style.h"
#include "app/table.h"
#include "core/model.h"
#include "core/parse.h"
#include "core/textutil.h"

namespace macabea::app {
namespace {

// Unicode White_Space.
bool is_space_cp(char32_t c) {
  return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
         (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
         c == 0x205F || c == 0x3000;
}

// UTF-8 length of one character.
size_t utf8_len(char32_t c) {
  if (c < 0x80) return 1;
  if (c < 0x800) return 2;
  if (c < 0x10000) return 3;
  return 4;
}

// The next (or previous) character boundary of `text` from `at`.
size_t next_boundary(std::string_view text, size_t at) {
  if (at >= text.size()) return at;
  char32_t c = 0;
  size_t n = core::utf8_decode(text, at, c);
  return n == 0 ? at : at + n;
}

size_t prev_boundary(std::string_view text, size_t at) {
  if (at == 0) return at;
  return core::utf8_prev_boundary(text, at);
}

// Start of the next word after `at` (`forward`), or of the word before
// `at`: a run of characters of one class, the end of a cell being a stop.
// None at the cell's edge.
std::optional<size_t> word_edge(std::string_view text, size_t at, bool forward) {
  std::vector<char32_t> chars = core::utf8_chars(text);
  size_t i = core::utf8_count(text.substr(0, std::min(at, text.size())));
  auto cls = [](char32_t c) -> int {
    if (core::is_cjk(c)) return 2;
    if (core::is_word_char(c)) return 1;
    if (is_space_cp(c)) return 0;
    return 3;
  };
  auto kind_at = [&](size_t k) -> int { return k < chars.size() ? cls(chars[k]) : 0; };
  if (forward) {
    if (i >= chars.size()) return std::nullopt;
    // Skip the spaces of the end of a word, as in ordinary text.
    if (kind_at(i) == 0 && i > 0 && kind_at(i - 1) != 0) {
      while (i < chars.size() && kind_at(i) == 0) ++i;
    }
    int kind = kind_at(i);
    if (kind == 2) {
      i += 1;
    } else {
      while (i < chars.size() && kind_at(i) == kind) ++i;
    }
  } else {
    if (i == 0) return std::nullopt;
    --i;
    while (i > 0 && kind_at(i) == 0) --i;
    int kind = kind_at(i);
    if (kind == 2) {
      // Each CJK character is a word.
    } else {
      while (i > 0 && kind_at(i - 1) == kind) --i;
    }
  }
  size_t bytes = 0;
  for (size_t k = 0; k < i; ++k) bytes += utf8_len(chars[k]);
  return bytes;
}

// Char index relative to the start of `layout.lines[index]` nearest to x
// (x relative to the layout's text origin), like egui's Row::char_at.
size_t line_char_at(const RowLayout& layout, size_t index, float x) {
  if (layout.lines.empty()) return 0;
  const LaidLine& line = layout.lines[std::min(index, layout.lines.size() - 1)];
  if (line.xs.empty()) return 0;
  if (x <= line.xs.front()) return 0;
  size_t k = 0;
  for (size_t i = 1; i < line.xs.size(); ++i) {
    if (line.xs[i] <= x) k = i;
    else break;
  }
  if (k + 1 < line.xs.size()) {
    float dl = x - line.xs[k];
    float dr = line.xs[k + 1] - x;
    if (dr < dl) ++k;
  }
  if (k >= line.xs.size()) k = line.xs.size() - 1;
  size_t visible = line.char_end > line.char_start ? line.char_end - line.char_start : 0;
  return std::min(k, visible);
}

// Number of chars of `layout` before visual line `index`, newlines counted.
size_t line_char_start(const RowLayout& layout, size_t index) {
  size_t start = 0;
  for (size_t i = 0; i < index && i < layout.lines.size(); ++i) {
    const LaidLine& line = layout.lines[i];
    start += (line.char_end > line.char_start ? line.char_end - line.char_start : 0) +
             (line.has_newline ? 1 : 0);
  }
  return start;
}

}  // namespace

// ----- TableChange ----------------------------------------------------------

std::string TableChange::text(size_t row, size_t col) const {
  return located->cell_text(row, col, syntax, source);
}

void TableChange::replace(size_t row, size_t col, std::pair<size_t, size_t> range, std::string_view text) {
  std::string cell = this->text(row, col);
  size_t start = std::min(range.first, cell.size());
  size_t end = std::min(range.second, cell.size());
  if (end < start) end = start;
  cell.replace(start, end - start, text.data(), text.size());
  (*table).rows[row][col] = std::move(cell);
}

// ----- Editor: locating the table and the cell at the caret -----------------

std::optional<TableContext> Editor::at_caret(const Document& doc) const {
  return table_around(doc, caret);
}

std::optional<TableContext> Editor::table_around(const Document& doc, size_t caret) const {
  uint32_t line = (uint32_t)doc.buffer.line_of_offset(std::min(caret, doc.len()));
  auto top_opt = doc.structure.top_at_line(line);
  if (!top_opt) return std::nullopt;
  const TopBlock& block = doc.structure.tops[*top_opt];
  uint32_t rel = line - block.lines.start;
  size_t index = SIZE_MAX;
  for (size_t i = 0; i < block.elements.size(); ++i) {
    const Element& e = block.elements[i];
    if (e.lines.start <= rel && rel < e.lines.end && core::el_is_table(e.data)) {
      index = i;
      break;
    }
  }
  if (index == SIZE_MAX) return std::nullopt;
  const Element& el = block.elements[index];
  const core::TableEl* table = std::get_if<core::TableEl>(&el.data);
  if (!table) return std::nullopt;
  size_t first = (size_t)block.lines.start + el.lines.start;
  std::string source;
  for (uint32_t i = 0; i < el.lines.len(); ++i) {
    if (i > 0) source.push_back('\n');
    source.append(doc.buffer.line_text(first + i));
  }
  auto located = locate(*table, source);
  if (!located) return std::nullopt;
  TableContext out;
  out.syntax = table->syntax;
  out.start = doc.buffer.line_start(first);
  out.table = *table;
  out.located = std::move(*located);
  out.source = std::move(source);
  return out;
}

// The cell `caret` is in, and the byte in the cell's text it stands on.
// Goes by the source alone, so it holds within a frame of several edits,
// before anything is laid out again.
std::optional<std::tuple<size_t, size_t, size_t>> Editor::table_position(const TableContext& at,
                                                                         size_t caret) const {
  size_t rel = caret > at.start ? caret - at.start : 0;
  auto cell = at.located.cell_at(rel);
  if (!cell) return std::nullopt;
  size_t row = cell->first;
  size_t column = cell->second;
  size_t offset = at.located.cell_offset(row, column, at.syntax, at.source, rel);
  return std::make_tuple(row, column, offset);
}

// Where the caret goes when it enters cell (row, column): before its text,
// or after it.
std::optional<size_t> Editor::cell_start(const TableContext& at, size_t row, size_t column,
                                         bool last) const {
  if (auto offset = at.located.anchor(row, column, at.syntax, at.source, last)) {
    return at.start + *offset;
  }
  const DrawnRow* d = caret_row();
  if (!d || !d->layout.table) return std::nullopt;
  const Segment* segment = d->layout.table->cell_anchor(row, column, last);
  if (!segment) return std::nullopt;
  return last ? segment->layout.end() : segment->layout.start;
}

// Change the table at the caret. `change` returns where the caret goes
// afterwards: the cell, and the byte in its new text.
bool Editor::change_table(Document& doc, const Style& style, const TableChangeFn& change) {
  auto at = at_caret(doc);
  if (!at) return false;
  core::TableEl model = at->table;
  TableChange ctx;
  ctx.syntax = at->syntax;
  ctx.table = &model;
  ctx.located = &at->located;
  ctx.source = at->source;
  auto pos = change(ctx);
  if (!pos) return false;
  size_t row = std::get<0>(*pos);
  size_t column = std::get<1>(*pos);
  size_t offset = std::get<2>(*pos);
  std::string written = core::parse::render_table(model);
  auto after = locate(model, written);
  if (!after) return false;
  size_t caret_after = at->start + after->source_offset(row, column, at->syntax, written, offset);
  size_t before = caret;
  with_edit(doc, style, [&](Document& d) {
    auto p = d.rewrite(at->start, at->start + at->source.size(), written, before, caret_after, TABLE_GROUP);
    return Range{p.first, p.second};
  });
  after_edit(caret_after);
  return true;
}

// Whether the caret is in a table whose cells can be edited.
bool Editor::in_table(const Document& doc) const { return at_caret(doc).has_value(); }

// ----- typing ---------------------------------------------------------------

// Type into the cell at the caret, replacing the selection (in whatever
// cells it spans). False when the caret is not in an editable table.
bool Editor::table_type(Document& doc, const Style& style, std::string_view text) {
  if (text.empty() && !has_selection()) return in_table(doc);
  auto at = at_caret(doc);
  if (!at) return false;
  auto pos = table_position(*at, caret);
  if (!pos) return false;
  size_t row = std::get<0>(*pos);
  size_t column = std::get<1>(*pos);
  size_t offset = std::get<2>(*pos);
  Range sel = selection();
  size_t a = std::max(sel.start, at->start) - at->start;
  size_t b = std::max(sel.end, at->start) - at->start;
  auto [rows, cols] = at->located.dims();
  // The cells the selection touches, with the part of each it covers.
  std::vector<std::tuple<size_t, size_t, size_t, size_t>> touched;
  if (a < b) {
    for (size_t r = 0; r < rows; ++r) {
      for (size_t c = 0; c < cols; ++c) {
        auto span = at->located.cell_span(r, c);
        if (!span) continue;
        size_t cs = span->first;
        size_t ce = span->second;
        size_t lo = std::max(a, cs);
        size_t hi = std::min(b, ce);
        const auto& ranges = at->located.cell(r, c);
        bool empty_cell = ranges.size() == 1 && ranges[0].first == ranges[0].second;
        if (lo < hi || (lo == hi && lo >= cs && lo <= ce && empty_cell)) {
          size_t from = at->located.cell_offset(r, c, at->syntax, at->source, lo);
          size_t to = at->located.cell_offset(r, c, at->syntax, at->source, hi);
          touched.emplace_back(r, c, from, to);
        }
      }
    }
  }
  core::TableSyntax syntax = at->syntax;
  return change_table(
      doc, style,
      [&](TableChange& change) -> std::optional<std::tuple<size_t, size_t, size_t>> {
        std::string insert = sanitize_cells(syntax, text);
        if (touched.empty()) {
          change.replace(row, column, {offset, offset}, insert);
          return std::make_tuple(row, column, offset + insert.size());
        }
        std::optional<std::tuple<size_t, size_t, size_t>> first;
        for (const auto& t : touched) {
          size_t r = std::get<0>(t);
          size_t c = std::get<1>(t);
          size_t from = std::get<2>(t);
          size_t to = std::get<3>(t);
          std::string_view extra;
          if (!first) {
            first = std::make_tuple(r, c, from + insert.size());
            extra = insert;
          }
          change.replace(r, c, {from, to}, extra);
        }
        return first;
      });
}

// Backspace / Delete inside a cell. The cell's edges are kept: the key
// does nothing there.
bool Editor::table_delete(Document& doc, const Style& style, bool forward, bool word) {
  if (has_selection()) return table_type(doc, style, "");
  auto at = at_caret(doc);
  if (!at) return false;
  auto pos = table_position(*at, caret);
  if (!pos) return false;
  size_t row = std::get<0>(*pos);
  size_t column = std::get<1>(*pos);
  size_t offset = std::get<2>(*pos);
  std::string text = at->located.cell_text(row, column, at->syntax, at->source);
  std::optional<size_t> edge;
  if (word) {
    edge = word_edge(text, offset, forward);
  } else if (forward) {
    if (offset < text.size()) edge = next_boundary(text, offset);
  } else {
    if (offset > 0) edge = prev_boundary(text, offset);
  }
  if (!edge) return true;
  size_t from = forward ? offset : *edge;
  size_t to = forward ? *edge : offset;
  return change_table(
      doc, style,
      [&](TableChange& change) -> std::optional<std::tuple<size_t, size_t, size_t>> {
        change.replace(row, column, {from, to}, "");
        return std::make_tuple(row, column, from);
      });
}

// ----- moving ---------------------------------------------------------------

// Left / Right inside a table: within the cell's text, then on to the
// neighbouring cell. None when the move leaves the table.
std::optional<size_t> Editor::table_horizontal(const Document& doc, bool forward, bool word) const {
  auto at = at_caret(doc);
  if (!at) return std::nullopt;
  auto pos = table_position(*at, caret);
  if (!pos) return std::nullopt;
  size_t row = std::get<0>(*pos);
  size_t column = std::get<1>(*pos);
  size_t offset = std::get<2>(*pos);
  std::string text = at->located.cell_text(row, column, at->syntax, at->source);
  core::TableSyntax syntax = at->syntax;
  auto in_cell = [&](size_t off) -> size_t {
    return at->start + at->located.source_offset(row, column, syntax, at->source, off);
  };
  std::optional<size_t> next;
  if (word) {
    next = word_edge(text, offset, forward);
  } else if (forward) {
    if (offset < text.size()) next = next_boundary(text, offset);
  } else {
    if (offset > 0) next = prev_boundary(text, offset);
  }
  if (next) return in_cell(*next);
  bool at_edge = offset == (forward ? text.size() : (size_t)0);
  if (word && !at_edge) {
    // First to the cell's edge, as to the end of any word.
    return in_cell(forward ? text.size() : (size_t)0);
  }
  auto [rows, cols] = at->located.dims();
  size_t r = 0;
  size_t c = 0;
  if (forward) {
    if (column + 1 < cols) {
      r = row;
      c = column + 1;
    } else if (row + 1 < rows) {
      r = row + 1;
      c = 0;
    } else {
      return std::nullopt;
    }
  } else if (column > 0) {
    r = row;
    c = column - 1;
  } else if (row > 0) {
    r = row - 1;
    c = cols - 1;
  } else {
    return std::nullopt;
  }
  return cell_start(*at, r, c, !forward);
}

// Up / Down inside a table: the wrapped line above or below in the cell,
// then the cell's other lines, then the cell above or below. None when the
// move leaves the table.
std::optional<size_t> Editor::table_vertical(bool forward) const {
  const DrawnRow* d = caret_row();
  if (!d || !d->layout.table) return std::nullopt;
  const TableGrid* grid = d->layout.table.get();
  auto hit = grid->segment_at(caret);
  if (!hit || !hit->segment) return std::nullopt;
  const Segment* segment = hit->segment;
  size_t row = hit->row;
  size_t column = hit->col;
  size_t clamped = std::min(caret, segment->layout.end());
  if (clamped < segment->layout.start) clamped = segment->layout.start;
  float x = goal_x ? *goal_x
                   : d->x + segment->origin_x + segment->layout.caret_pos(clamped).x;
  const RowLayout& layout = segment->layout;
  size_t c = layout.doc_to_char(clamped);
  size_t cur_line = layout.char_pos(c).line;
  long long target = (long long)cur_line + (forward ? 1 : -1);
  auto in_segment = [&](const Segment* seg, size_t index) -> std::optional<size_t> {
    const RowLayout& seg_layout = seg->layout;
    if (seg_layout.lines.empty()) return std::nullopt;
    size_t idx = std::min(index, seg_layout.lines.size() - 1);
    size_t start = line_char_start(seg_layout, idx);
    size_t ch = line_char_at(seg_layout, idx, x - d->x - seg->origin_x);
    return seg_layout.char_to_doc(start + ch);
  };
  if (target >= 0 && (size_t)target < layout.lines.size()) {
    return in_segment(segment, (size_t)target);
  }
  // Another line of the same cell, or the cell above / below.
  const Cell& cell = grid->cells[row][column];
  size_t index = SIZE_MAX;
  for (size_t i = 0; i < cell.segments.size(); ++i) {
    if (cell.segments[i].layout.start == segment->layout.start) {
      index = i;
      break;
    }
  }
  if (index == SIZE_MAX) return std::nullopt;
  auto dims = grid->dims();
  size_t rows_count = dims.first;
  const Segment* next_segment = nullptr;
  std::pair<size_t, size_t> next_cell{0, 0};
  bool has_next = false;
  if (forward) {
    if (index + 1 < cell.segments.size()) {
      next_segment = &cell.segments[index + 1];
      next_cell = {row, column};
      has_next = true;
    } else if (row + 1 < rows_count) {
      next_cell = {row + 1, column};
      has_next = true;
    }
  } else if (index > 0) {
    next_segment = &cell.segments[index - 1];
    next_cell = {row, column};
    has_next = true;
  } else if (row > 0) {
    next_cell = {row - 1, column};
    has_next = true;
  }
  if (!has_next) return std::nullopt;
  const Segment* seg = next_segment;
  if (!seg) {
    seg = grid->cell_anchor(next_cell.first, next_cell.second, !forward);
    if (!seg) return std::nullopt;
  }
  return in_segment(seg, forward ? 0 : SIZE_MAX);
}

// Home / End: the start or end of the caret's display line in its cell.
std::optional<size_t> Editor::table_line_edge(bool end) const {
  const DrawnRow* d = caret_row();
  if (!d || !d->layout.table) return std::nullopt;
  auto hit = d->layout.table->segment_at(caret);
  if (!hit || !hit->segment) return std::nullopt;
  const Segment* segment = hit->segment;
  const RowLayout& layout = segment->layout;
  size_t c = layout.doc_to_char(std::min(caret, layout.end()));
  if (layout.lines.empty()) return std::nullopt;
  size_t line = layout.char_pos(c).line;
  const LaidLine& ln = layout.lines[line];
  size_t target = end ? ln.char_end : ln.char_start;
  return layout.char_to_doc(target);
}

// Tab / Enter inside a table. True when handled.
bool Editor::table_cell_move(Document& doc, const Style& style, CellMove kind) {
  auto at = at_caret(doc);
  if (!at) return false;
  auto pos = table_position(*at, caret);
  if (!pos) return false;
  size_t row = std::get<0>(*pos);
  size_t column = std::get<1>(*pos);
  auto [rows, cols] = at->located.dims();
  std::optional<size_t> plain;
  if (kind == CellMove::Next) {
    if (column + 1 < cols) {
      plain = cell_start(*at, row, column + 1, false);
    } else if (row + 1 < rows) {
      plain = cell_start(*at, row + 1, 0, false);
    }
  } else if (kind == CellMove::Previous) {
    if (column > 0) {
      plain = cell_start(*at, row, column - 1, true);
    } else if (row > 0) {
      plain = cell_start(*at, row - 1, cols - 1, true);
    } else {
      return true;
    }
  } else {  // CellMove::Below
    if (row + 1 < rows) plain = cell_start(*at, row + 1, column, false);
  }
  if (plain) {
    set_caret(*plain, false);
    return true;
  }
  // Past the last cell / row: a row of empty cells is added.
  bool last = kind == CellMove::Next && row + 1 == rows && column + 1 == cols;
  if (!last && !(kind == CellMove::Below && row + 1 == rows)) return true;
  size_t new_row = rows;
  size_t new_column = kind == CellMove::Next ? 0 : column;
  // A new row is an undo step of its own, neither continuing the typing
  // before it nor merged with the typing that follows.
  doc.break_merge();
  bool added = change_table(
      doc, style,
      [&](TableChange& change) -> std::optional<std::tuple<size_t, size_t, size_t>> {
        change.table->rows.push_back(std::vector<std::string>(cols));
        return std::make_tuple(new_row, new_column, (size_t)0);
      });
  doc.break_merge();
  return added;
}

// A triple click in a table selects the cell.
std::optional<Range> Editor::table_cell_range(const Document& doc, size_t off) const {
  auto at = at_caret(doc);
  if (!at) return std::nullopt;
  const DrawnRow* d = caret_row();
  if (!d || !d->layout.table) return std::nullopt;
  auto hit = d->layout.table->segment_at(off);
  if (!hit) return std::nullopt;
  auto span = at->located.cell_span(hit->row, hit->col);
  if (!span) return std::nullopt;
  return Range{at->start + span->first, at->start + span->second};
}

// A word in a cell, for a double click.
std::optional<Range> Editor::table_word_range(const Document& doc, size_t off) const {
  auto at = at_caret(doc);
  if (!at) return std::nullopt;
  const DrawnRow* d = caret_row();
  if (!d || !d->layout.table) return std::nullopt;
  auto hit = d->layout.table->segment_at(off);
  if (!hit) return std::nullopt;
  size_t row = hit->row;
  size_t column = hit->col;
  std::string text = at->located.cell_text(row, column, at->syntax, at->source);
  size_t rel = off > at->start ? off - at->start : 0;
  size_t offset = at->located.cell_offset(row, column, at->syntax, at->source, rel);
  auto a = word_edge(text, offset, false);
  if (!a) return std::nullopt;
  auto b = word_edge(text, offset, true);
  if (!b) return std::nullopt;
  core::TableSyntax syntax = at->syntax;
  return Range{at->start + at->located.source_offset(row, column, syntax, at->source, *a),
               at->start + at->located.source_offset(row, column, syntax, at->source, *b)};
}

}  // namespace macabea::app
