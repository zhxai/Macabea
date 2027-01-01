// Tables: the laid-out grid of cells and the source locations of each cell.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "app/layout.h"
#include "core/inline.h"
#include "core/model.h"

namespace macabea::app {

struct Segment {
  // Where the text starts, relative to the table's top-left corner.
  float origin_x = 0.0f;
  float origin_y = 0.0f;
  RowLayout layout;
};

struct Cell {
  // The cell's box (padding included).
  RectF rect;
  // The cell's source lines, top to bottom.
  std::vector<Segment> segments;
};

class TableGrid {
 public:
  // Left edge of every column and the right edge of the last one.
  std::vector<float> cols;
  // Top edge of every row and the bottom edge of the last one.
  std::vector<float> rows;
  std::vector<std::vector<Cell>> cells;
  size_t header = 0;
  float width = 0.0f;
  float height = 0.0f;
  // Thickness of the lines between cells.
  float line = 1.0f;

  std::pair<size_t, size_t> dims() const;
  bool is_header(size_t row) const { return row < header; }

  struct Hit {
    const Segment* segment = nullptr;
    size_t row = 0;
    size_t col = 0;
  };
  // The cell text that holds document offset off (absolute). On markup between
  // cells it is the text after; in an empty cell's padding the empty text.
  std::optional<Hit> segment_at(size_t off) const;
  // The cell text under a point relative to the table's corner.
  std::optional<Hit> segment_near(float x, float y) const;
  // Boxes (relative to the table) where the document range [abs_start, abs_end] shows.
  std::vector<RectF> range_rects(size_t abs_start, size_t abs_end) const;
  // Where to put the caret for cell (row, column): its first (or last) text;
  // for a cell the source does not have, the end of the cell before it or the
  // start of the one after.
  const Segment* cell_anchor(size_t row, size_t column, bool last) const;
  // The outer rectangle, relative to the table's corner.
  RectF rect() const { return RectF::xywh(0.0f, 0.0f, width, height); }
};

// ---------------------------------------------------------------------------
// Locate: where the cells of a table are in its source.

// What joins the lines of a cell that spans several source lines.
enum class Joiner { Newline, Space };
Joiner joiner(core::TableSyntax syntax);

struct Decoded {
  std::string text;
  // raw[i] = source offset (relative to the decoded range start) of text byte i;
  // size == text.size() + 1.
  std::vector<size_t> raw;
  // Byte in the source for a byte in the decoded text.
  size_t to_raw(size_t d) const;
  size_t to_text(size_t at) const;
  size_t len() const { return text.size(); }
  bool is_empty() const { return text.empty(); }
};

Decoded decode(core::TableSyntax syntax, std::string_view raw);

struct Located {
  // cells[row][col]: the cell's text, one range per source line it occupies
  // (byte offsets from the start of the table's first line). An empty cell has
  // one empty range, where its text would go; a cell the source does not have
  // at all has none.
  std::vector<std::vector<std::vector<std::pair<size_t, size_t>>>> cells;

  // Number of rows, and of columns in the widest row.
  std::pair<size_t, size_t> dims() const;
  const std::vector<std::pair<size_t, size_t>>& cell(size_t row, size_t col) const;
  std::string cell_text(size_t row, size_t col, core::TableSyntax syntax, std::string_view source) const;
  std::optional<std::pair<size_t, size_t>> cell_at(size_t at) const;
  std::optional<size_t> anchor(size_t row, size_t col, core::TableSyntax syntax, std::string_view source,
                               bool last) const;
  std::optional<std::pair<size_t, size_t>> cell_span(size_t row, size_t col) const;
  size_t cell_offset(size_t row, size_t col, core::TableSyntax syntax, std::string_view source, size_t at) const;
  size_t source_offset(size_t row, size_t col, core::TableSyntax syntax, std::string_view source,
                       size_t offset) const;
};

std::optional<Located> locate(const core::TableEl& table, std::string_view source);
std::pair<size_t, size_t> trimmed(std::string_view text, std::pair<size_t, size_t> range);
std::vector<std::pair<size_t, size_t>> pipe_cells(std::string_view line);

// ---------------------------------------------------------------------------
// Layout: a grid of cells laid out for a page width.

constexpr float TABLE_NATURAL = 100000.0f;

TableGrid table_layout(const LayoutCtx& ctx, const core::Structure& st, core::InlineCache& cache, size_t start,
                       uint32_t first_line, std::string_view source, const Located& located,
                       const core::TableEl& table, float width);

// Text a keystroke may put into a cell, in a form syntax can hold.
std::string sanitize_cells(core::TableSyntax syntax, std::string_view text);

// ---------------------------------------------------------------------------
// Editing inside a table.

// Undo group of edits inside a table.
inline constexpr uint64_t TABLE_GROUP = 2;

// Where the caret goes with Tab / Enter in a cell.
enum class CellMove { Next, Previous, Below };

// The table a document offset is in.
struct TableContext {
  core::TableSyntax syntax = core::TableSyntax::Pipe;
  // Document offset of the table's first line.
  size_t start = 0;
  core::TableEl table;
  Located located;
  std::string source;
};

struct TableChange {
  core::TableSyntax syntax = core::TableSyntax::Pipe;
  core::TableEl* table = nullptr;
  const Located* located = nullptr;
  std::string_view source;
  // The text of a cell as it is shown.
  std::string text(size_t row, size_t col) const;
  // Replace bytes range of a cell's text.
  void replace(size_t row, size_t col, std::pair<size_t, size_t> range, std::string_view text);
};

// A change to the table at the caret.
struct TableOp {
  enum class Kind : uint8_t {
    RowAbove,
    RowBelow,
    ColumnLeft,
    ColumnRight,
    DeleteRow,
    DeleteColumn,
    DeleteTable,
    // Make the caret's row a header row, or stop the rows above it being ones.
    HeaderRow,
    // How the caret's column is aligned; Align::None and Align::Left both write
    // a left-aligned column.
    Align,
  };
  Kind kind = Kind::RowAbove;
  core::Align align = core::Align::None;
  static TableOp of(Kind k) {
    TableOp op;
    op.kind = k;
    return op;
  }
  static TableOp align_op(core::Align a) {
    TableOp op;
    op.kind = Kind::Align;
    op.align = a;
    return op;
  }
  bool operator==(const TableOp&) const = default;
};

// The table around the caret: what a menu needs to know to offer changes.
struct TableAt {
  core::TableSyntax syntax = core::TableSyntax::Pipe;
  size_t rows = 0;
  size_t columns = 0;
  // Where the caret is.
  size_t row = 0;
  size_t column = 0;
  // Number of header rows, at the top.
  size_t header = 0;
  core::Align align = core::Align::None;

  bool has_headers() const;
  bool has_align() const;
  bool in_header() const { return row < header; }
};

core::TableEl new_table(core::DocLang lang, size_t rows, size_t columns);

}  // namespace macabea::app
