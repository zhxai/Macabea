// One row laid out: visual lines, styled runs, objects and the mapping
// between document offsets and positions on the page.
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/fonts.h"
#include "app/rows.h"
#include "app/style.h"
#include "app/theme.h"
#include "core/inline.h"
#include "core/model.h"
#include "highlight/highlight.h"

namespace macabea::app {

struct RectF {
  float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
  float left() const { return x; }
  float top() const { return y; }
  float right() const { return x + w; }
  float bottom() const { return y + h; }
  bool contains(float px, float py) const { return px >= x && px <= x + w && py >= y && py <= y + h; }
  static RectF xywh(float x, float y, float w, float h) { return RectF{x, y, w, h}; }
};

struct ObjectSize {
  float width = 0.0f;
  float height = 0.0f;
  float ascent = 0.0f;
};

struct ImageSpec {
  std::string src;
  std::string alt;
  std::optional<uint32_t> width;
  std::optional<float> scale;
  bool operator==(const ImageSpec&) const = default;
};

struct ObjKind {
  enum class Type : uint8_t { Math, Image, Images } type = Type::Math;
  bool display = false;
  std::string src;
  std::string alt;
  std::vector<ImageSpec> items;
  bool center = false;
  bool operator==(const ObjKind&) const = default;

  static std::optional<ObjKind> of_inline(const core::InlineKind& k);
};

struct Fit {
  bool sized = false;
  ObjectSize size{};
  bool has_error = false;
  std::string error;
  static Fit source() { return Fit{}; }
  static Fit sized_box(float w, float h, float asc) {
    Fit f;
    f.sized = true;
    f.size = ObjectSize{w, h, asc};
    return f;
  }
  static Fit failed(std::string msg) {
    Fit f;
    f.has_error = true;
    f.error = std::move(msg);
    return f;
  }
};

struct PaintCtx;

// Renders formulas and images where the text left room for them.
class Objects {
 public:
  virtual ~Objects() = default;
  virtual Fit measure(const ObjKind& kind, std::string_view source, float width, float scale,
                      const Style& style) = 0;
  virtual void paint(PaintCtx& ctx, RectF rect, const ObjKind& kind, std::string_view source,
                     float scale, const Style& style) = 0;
  virtual uint64_t generation() const { return 0; }
  virtual bool is_failure_script(std::string_view /*msg*/) const { return false; }
};

class CodeHighlight {
 public:
  virtual ~CodeHighlight() = default;
  virtual std::shared_ptr<const std::vector<std::vector<highlight::Span>>> block(
      const std::string& lang, const std::vector<std::string>& lines) = 0;
};

enum class PieceKind : uint8_t { Text, Replaced, Virtual };

struct Piece {
  PieceKind kind = PieceKind::Text;
  uint32_t job_char = 0;
  uint32_t doc = 0;      // relative to RowLayout::start
  uint32_t out_chars = 0;
  uint32_t src_len = 0;
};

struct ObjectRun {
  core::InlineKind kind;
  size_t doc_start = 0, doc_end = 0;
  size_t content_start = 0, content_end = 0;
  uint32_t job_char = 0;
  float width = 0.0f, height = 0.0f, ascent = 0.0f;
  float scale = 1.0f;
};

struct Badge {
  uint32_t doc_start = 0, doc_end = 0;  // relative to RowLayout::start
  std::string label;
  std::string shown;
  bool definition = false;
};

struct LaidRun {
  float x = 0.0f;        // relative to the row's text origin
  float baseline = 0.0f; // relative to the row's top
  float width = 0.0f;
  uint32_t char_start = 0;
  uint32_t char_count = 0;
  FontFace face = FontFace::Body;
  float px = 16.0f;
  Rgba color{};
  bool has_bg = false;
  Rgba background{};
  bool underline = false;
  bool strike = false;
  bool is_virtual = false;
  std::string text;  // UTF-8 shown for these chars
};

struct LaidLine {
  float y = 0.0f;       // top relative to the row's top
  float height = 0.0f;
  float baseline = 0.0f;
  float x_offset = 0.0f;  // left edge of text on this line (centering)
  float width = 0.0f;
  uint32_t char_start = 0;
  uint32_t char_end = 0;  // exclusive, visible chars
  bool has_newline = false;
  // x of each char boundary on the line; xs[k] is the caret x of char_start + k
  // (k == char_end - char_start is the end of the line).
  std::vector<float> xs;
  std::vector<LaidRun> runs;
  float line_left() const { return x_offset + xs.empty() ? 0.0f : x_offset + xs[0]; }
};

struct TableGrid;
struct Segment;

struct RowLayout {
  std::string text;
  size_t start = 0;
  std::vector<Piece> pieces;
  std::vector<ObjectRun> objects;
  struct ByteRange {
    uint32_t start = 0, end = 0;
  };
  std::vector<ByteRange> hidden;  // ranges no caret can stand in (escapes)
  std::vector<Badge> badges;
  uint32_t chars = 0;
  float line_height = 0.0f;
  float height = 0.0f;
  float width = 0.0f;  // width of the whole laid-out text
  bool centered = false;
  std::shared_ptr<TableGrid> table;
  std::vector<LaidLine> lines;

  size_t end() const { return start + text.size(); }
  bool contains(size_t off) const { return off >= start && off <= end(); }

  size_t doc_to_char(size_t off) const;
  size_t char_to_doc(size_t c) const;

  struct CharPos {
    size_t line = 0;
    float x = 0.0f;
  };
  CharPos char_pos(size_t c) const;
  struct CaretPos {
    size_t line = 0;
    float x = 0.0f;
    float y_top = 0.0f;
    float height = 0.0f;
    float baseline = 0.0f;
  };
  CaretPos caret_pos_for_char(size_t c) const;
  // Caret geometry for a document offset, relative to the row's text origin.
  CaretPos caret_pos(size_t off) const;
  // Galley char index nearest to a point relative to the row's text origin.
  size_t char_at(float x, float y) const;
  // Rectangles relative to the row's text origin covered by a doc range.
  std::vector<RectF> range_rects(size_t a, size_t b) const;
  // Box of an inline object relative to the row's text origin.
  RectF object_rect(const ObjectRun& o) const;
  // (visual line, char column) of a document offset.
  std::pair<size_t, size_t> row_column(size_t off) const;

  // Table delegation helpers (implemented in table.cpp / table_layout.cpp).
  struct TableHit {
    const Segment* segment = nullptr;
    size_t row = 0, col = 0;
  };
  std::optional<TableHit> table_segment_at(size_t off) const;
  std::optional<TableHit> table_segment_near(float x, float y) const;
};

struct LayoutCtx {
  const Style* style = nullptr;
  float width = 0.0f;
  size_t caret = 0;
  size_t anchor = 0;
  std::string_view preedit;
  Objects* objects = nullptr;
  float nbsp = 0.0f;
  float ascent = 0.0f;

  LayoutCtx() = default;
  LayoutCtx(const Style* st, float w, size_t c, size_t a, std::string_view pre, Objects* obj);

  float fit_width() const { return width - 1.0f > 40.0f ? width - 1.0f : 40.0f; }
  LayoutCtx at_width(float w) const;

  RowLayout blank(size_t start, float height) const;
  RowLayout verbatim(const std::string& text, size_t start, const Props& props, float line_height,
                     const std::vector<highlight::Span>& tokens) const;
  RowLayout standing_for(const std::string& source, const std::string& shown, size_t start,
                         const Props& props, float line_height) const;
  RowLayout text_row(const core::TextBuffer& buf, core::Structure& st, core::InlineCache& cache,
                     size_t top, size_t el_index, bool active) const;
  RowLayout lay(const std::string& text, size_t start, const std::vector<uint32_t>& line_off,
                const std::vector<uint32_t>& line_len, const core::Element& el,
                const std::shared_ptr<const core::InlineDoc>& inline_doc,
                const core::DocDefs& defs, uint32_t base_line, core::DocLang lang,
                const Props& base, float line_height, bool active) const;
};

// The line breaker / punctuation sets (exposed for tests).
bool is_no_line_start(char32_t c);
bool is_after_space(char32_t c);
bool is_no_line_end(char32_t c);
bool is_before_space(char32_t c);

}  // namespace macabea::app
