// The editor for one document: rows, caret, selection, scrolling, input
// and painting.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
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

namespace macabea::app {

using core::DocLang;
using core::DocDefs;
using core::Structure;
using core::TextBuffer;
using core::TopBlock;
using core::Element;
using core::ElData;

// A half-open byte range in a document or in a row's text.
struct Range {
  size_t start = 0;
  size_t end = 0;
  Range() = default;
  Range(size_t a, size_t b) : start(a), end(b) {}
  size_t len() const { return end >= start ? end - start : 0; }
  bool is_empty() const { return start >= end; }
  bool contains(size_t x) const { return x >= start && x <= end; }
  bool operator==(const Range&) const = default;
};

// The rectangle of the editor widget in widget-local coordinates.
struct FrameArea {
  float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
  float left() const { return x; }
  float top() const { return y; }
  float right() const { return x + width; }
  float bottom() const { return y + height; }
};

// ---------------------------------------------------------------------------
// Input events handed in by the shell's widget.

enum class KeyCode : uint8_t {
  Char,
  Enter,
  Tab,
  Backspace,
  Delete,
  Escape,
  Left,
  Right,
  Up,
  Down,
  Home,
  End,
  PageUp,
  PageDown,
  F3,
  F10,
};

struct KeyPress {
  KeyCode code = KeyCode::Char;
  // Uppercase letter ('A'..'Z'), digit ('0'..'9') or punctuation for KeyCode::Char.
  char ch = 0;
  bool shift = false;
  bool ctrl = false;
  bool alt = false;
  bool meta = false;
  bool command() const { return ctrl || meta; }
};

enum class ImeKind : uint8_t { Enabled, Preedit, Commit, Disabled };

struct ImeEvent {
  ImeKind kind = ImeKind::Disabled;
  std::string text;
};

// What the shell should do after a frame.
enum class Request : uint8_t { Save, Find, FindNext, FindPrev };

// A thing in the page the user clicked that is not text.
struct ClickEvent {
  enum class Kind : uint8_t { CodeLanguage, ContextMenu };
  Kind kind = Kind::ContextMenu;
  // CodeLanguage: the code block whose opening line is line; anchor is the
  // label rectangle in widget-local coordinates; lang as the document names it.
  size_t line = 0;
  RectF anchor;
  std::string lang;
  // ContextMenu: where in the page (widget-local) the menu opens.
  float x = 0.0f;
  float y = 0.0f;
};

struct Outcome {
  bool changed = false;
  bool caret_moved = false;
  bool release_focus = false;
  std::optional<Request> request;
  std::vector<ClickEvent> clicks;
};

// One row as it was laid out and placed in the last frame.
struct DrawnRow {
  size_t row = 0;
  // The row's text in the document, trailing newline included.
  Range range;
  // Top of the row's text, in document coordinates.
  float y = 0.0f;
  float height = 0.0f;
  // Left edge of the row's text, in widget-local coordinates.
  float x = 0.0f;
  RowLayout layout;
  // A message shown under the row (why an object could not be rendered).
  std::optional<std::string> note;
  // The row shows its markup: the caret is in it - for elements that share
  // their lines, in its own source.
  bool active = false;
};

// An object (formula, images) the text left room for this frame.
struct WidgetDraw {
  // Index into Editor::drawn.
  size_t at = 0;
  // Offset of the box from the row's text origin.
  float dx = 0.0f, dy = 0.0f;
  float width = 0.0f, height = 0.0f;
  ObjKind kind;
  std::string source;
};

// A highlighted code block.
struct CodeBlock {
  // Absolute line of the element's first line.
  size_t key = 0;
  // Structure version it was highlighted for.
  uint64_t version = 0;
  std::shared_ptr<const std::vector<std::vector<highlight::Span>>> spans;
};

// What the editor needs from the rest of the application for one frame.
struct WidgetServices {
  const Style* style = nullptr;
  Objects* objects = nullptr;
  CodeHighlight* highlight = nullptr;
};

// What a block can be turned into.
struct Block {
  enum class Kind : uint8_t { Paragraph, Heading, Quote, Bullet, Numbered, Code } kind = Kind::Paragraph;
  // Level 1-6 for Heading.
  uint8_t level = 1;

  static Block paragraph() { return Block{Kind::Paragraph, 1}; }
  static Block heading(uint8_t l) { return Block{Kind::Heading, l}; }
  static Block quote() { return Block{Kind::Quote, 1}; }
  static Block bullet() { return Block{Kind::Bullet, 1}; }
  static Block numbered() { return Block{Kind::Numbered, 1}; }
  static Block code() { return Block{Kind::Code, 1}; }
  // The commands, in toolbar order: Paragraph, Heading(1), Quote, Bullet, Numbered.
  static const std::vector<Block>& all();
  // Whether the language writes blocks of this kind.
  bool supported(DocLang lang) const;
  bool is_list() const { return kind == Kind::Bullet || kind == Kind::Numbered; }
  bool operator==(const Block&) const = default;
};

// The row the caret is in.
struct Where {
  size_t row = 0;
  RowKind kind = RowKind::Blank;
  // Line of the row, relative to its top block.
  uint32_t line = 0;
};

class Editor {
 public:
  // ----- state -----------------------------------------------------------
  Rows rows;
  size_t caret = 0;
  size_t anchor = 0;
  // Top of the viewport, in document points.
  float scroll = 0.0f;
  // Where the viewport is scrolling to.
  float target = 0.0f;
  // Horizontal position (screen) vertical movement aims at.
  std::optional<float> goal_x;
  // Rows laid out in the last frame, top to bottom.
  std::vector<DrawnRow> drawn;
  // Text an input method is composing at the caret.
  std::string preedit;
  bool ime_active = false;
  // Document lines when the rows were last synchronised.
  size_t seen_lines = 0;
  // Scroll the caret into view before the frame ends.
  bool reveal_caret = true;
  // Frames spent looking for the row of a caret that jumped off the page.
  uint8_t reveal_tries = 0;
  // Set when revealing the caret moved the viewport after this frame's
  // paint; App::tick turns it into another canvas redraw.
  bool reveal_repaint = false;
  // Highlighted code blocks, newest last.
  std::vector<CodeBlock> code;
  // Left edge and width of the text column in the last frame.
  float page_left = 0.0f;
  float page_width = 0.0f;
  // Height of the viewport in the last frame.
  float viewport = 0.0f;
  // Screen y of the viewport's top in the last frame.
  float origin_y = 0.0f;
  // The last click on the page: where and when, to tell a double click from
  // two quick clicks in different places. (x, y, time in seconds)
  std::optional<std::tuple<float, float, double>> last_click;
  // Objects placed by the last layout, for the paint step of the frame.
  std::vector<WidgetDraw> widgets;
  // The find bar's matches, in document offsets, and the current one.
  std::shared_ptr<const std::vector<Range>> find;
  std::optional<Range> find_current;
  // Whether the widget currently has keyboard focus (set by the shell).
  bool focused = true;

  Editor();

  // ----- view ------------------------------------------------------------
  Range selection() const;
  bool has_selection() const;
  // Move the caret; with extend the other end of the selection stays.
  void set_caret(size_t caret, bool extend);
  // Select a range; the caret ends at its high end.
  void select(Range range);
  // Forget everything tied to the previous text (another document, a reload).
  void reset();
  // Lay the document out and paint one frame. Called inside a draw context.
  // area is the widget's rectangle in widget-local coordinates.
  Outcome show(Document& doc, const WidgetServices& services, const FrameArea& area, bool focused);
  void resync(const Document& doc, const Style& style, std::optional<std::pair<uint32_t, float>> before);
  // The text at the top of the viewport: its line, and how far the viewport
  // top is inside the row showing it.
  std::optional<std::pair<uint32_t, float>> scroll_anchor(const Document& doc, const Style& style) const;
  // Lay out a row that is not on screen (for movement and hit tests).
  // Returns (x, height, layout).
  std::tuple<float, float, RowLayout> layout_any_row(Document& doc, const WidgetServices& services, size_t row);
  // Token spans of code line index of an element.
  std::vector<highlight::Span> code_spans(const Document& doc, size_t top, size_t el,
                                          const WidgetServices& services, uint32_t index);
  // The language of the code block whose opening line is line (empty: none).
  static std::optional<std::string> code_language(const Document& doc, size_t line);
  // Set the language of the code block whose opening line is line.
  void set_code_language(Document& doc, const Style& style, size_t line, const std::string& lang);
  bool row_has_caret(size_t row, Range range) const;
  const DrawnRow* caret_row() const;
  std::optional<RectF> caret_screen_rect() const;
  // A footnote number under the pointer: its badge and its box (widget-local).
  std::optional<std::pair<Badge, RectF>> badge_at(float x, float y) const;
  // Document offset at a widget-local position.
  size_t hit(const Document& doc, float x, float y) const;
  size_t hit_row(const Document& doc, const DrawnRow& d, float x, float y) const;
  Range row_text_range(const Document& doc, size_t off) const;
  // Language labels of visible code blocks: (opening line, box in widget-local).
  std::vector<std::pair<size_t, RectF>> language_labels(const Document& doc, const Style& style) const;
  void forget_blocks();
  void focus() {}
  std::optional<std::pair<float, float>> context_menu_pos() const;

  // ----- pointer ---------------------------------------------------------
  void pointer_press(const Document& doc, float x, float y, bool extend);
  void pointer_drag(const Document& doc, float x, float y, float area_w, float area_h);
  void pointer_clicks(const Document& doc, float x, float y, uint8_t count);
  // Scroll wheel: positive delta scrolls down.
  void scroll_wheel(float delta) {
    target = target + delta > 0.0f ? target + delta : 0.0f;
  }

  // ----- keyboard / IME --------------------------------------------------
  Outcome key_press(Document& doc, const WidgetServices& services, const KeyPress& key);
  // Printable text (not Enter/Tab). Ignores empty or control text, and text
  // typed with command held (unless alt is held too).
  Outcome text_event(Document& doc, const Style& style, std::string_view text, bool command_down, bool alt_down);
  // Returns true when the document changed.
  bool ime_event(Document& doc, const Style& style, const ImeEvent& event);
  // ----- editing ---------------------------------------------------------
  // Replace several ranges as one undo step; the caret ends up where the
  // first replacement starts. Returns the number of ranges.
  size_t replace_ranges(Document& doc, const Style& style, const std::vector<std::pair<Range, std::string>>& ops);
  // Replace range from outside the editor (a side panel): the caret stays on
  // its text, moved along by the change.
  void edit_outside(Document& doc, const Style& style, Range range, std::string_view text);
  // Run edit on the document and bring rows and viewport along.
  Range with_edit(Document& doc, const Style& style, const std::function<Range(Document&)>& edit);
  void after_edit(size_t caret);
  // Replace the selection (or insert at the caret), as part of the current
  // run of typing.
  void type_text(Document& doc, const Style& style, std::string_view text);
  std::optional<std::string> selected_text(const Document& doc) const;
  // The selected text for the clipboard (edges of lines normalized).
  std::optional<std::string> copy(const Document& doc) const;
  // Cut: returns the text to put on the clipboard.
  std::optional<std::string> cut(Document& doc, const Style& style);
  void paste(Document& doc, const Style& style, std::string_view text);
  void select_all(const Document& doc);
  void undo(Document& doc, const Style& style, bool redo);
  std::optional<Where> where_caret(const Document& doc) const;

  // ----- format / block (editor_format.h / editor_ops.cpp) ---------------
  bool toggle_block(Document& doc, const Style& style, Block block);
  std::optional<Block> block_at_caret(const Document& doc) const;

  // ----- insert / footnote -----------------------------------------------
  bool insert_math(Document& doc, const Style& style, bool display);
  bool insert_rule(Document& doc, const Style& style);
  bool insert_admonition(Document& doc, const Style& style, const std::string& name);
  bool insert_margin_note(Document& doc, const Style& style);
  bool insert_link(Document& doc, const Style& style, const std::string& url);
  bool insert_link_typed(Document& doc, const Style& style, const std::string& text, const std::string& url);
  bool insert_image(Document& doc, const Style& style, const std::string& src, const std::string& alt);
  bool insert_footnote(Document& doc, const Style& style);
  // Clicking a footnote number: returns true when it jumped.
  bool click_at(const Document& doc, float x, float y);
  bool jump_footnote(const Document& doc, const std::string& label, bool from_definition);

  // ----- table (table_edit.cpp / table_ops.cpp) --------------------------
  std::optional<TableContext> at_caret(const Document& doc) const;
  std::optional<TableContext> table_around(const Document& doc, size_t caret) const;
  std::optional<std::tuple<size_t, size_t, size_t>> table_position(const TableContext& at, size_t caret) const;
  std::optional<size_t> cell_start(const TableContext& at, size_t row, size_t column, bool last) const;
  using TableChangeFn = std::function<std::optional<std::tuple<size_t, size_t, size_t>>(TableChange&)>;
  bool change_table(Document& doc, const Style& style, const TableChangeFn& change);
  bool in_table(const Document& doc) const;
  bool table_type(Document& doc, const Style& style, std::string_view text);
  bool table_delete(Document& doc, const Style& style, bool forward, bool word);
  std::optional<size_t> table_horizontal(const Document& doc, bool forward, bool word) const;
  std::optional<size_t> table_vertical(bool forward) const;
  std::optional<size_t> table_line_edge(bool end) const;
  bool table_cell_move(Document& doc, const Style& style, CellMove kind);
  std::optional<Range> table_cell_range(const Document& doc, size_t off) const;
  std::optional<Range> table_word_range(const Document& doc, size_t off) const;
  std::optional<TableAt> table_at(const Document& doc) const;
  bool table_op(Document& doc, const Style& style, TableOp op);
  bool insert_table(Document& doc, const Style& style, size_t rows_n, size_t columns);

 private:
  // view helpers (editor_view.cpp)
  struct LayoutResult {
    float pad = 0.0f;
    float x = 0.0f;
    RowLayout layout;
    float height = 0.0f;
    std::optional<std::string> note;
    bool active = false;
  };
  LayoutResult layout_row(Document& doc, const LayoutCtx& ctx, size_t row, const WidgetServices& services,
                          size_t at, std::vector<WidgetDraw>& widgets);
  std::tuple<float, RowLayout, float> table_row_layout(Document& doc, const LayoutCtx& ctx, size_t top, Row r,
                                                       Range range, const Style& style);
  std::optional<std::tuple<size_t, std::string, RectF>> language_label(const Document& doc, const Style& style,
                                                                       const DrawnRow& d) const;
  void paint_badges(const Style& style) const;
  void paint_decorations(const Document& doc, const Style& style);
  void paint_find(const Style& style) const;
  void paint_selection(const Style& style) const;
  void paint_caret(const Style& style, bool focused, const FrameArea& area) const;
  void paint_scrollbar(const FrameArea& area, const Style& style, float viewport_w);
  void paint_language_labels(const Document& doc, const Style& style, std::vector<ClickEvent>& clicks);

  // input helpers (editor_input.cpp)
  bool key(Document& doc, const WidgetServices& services, const KeyPress& k, Outcome& out);
};

// ----- helpers shared across editor modules (editor_view.cpp) -------------
// Space above the first row.
float top_pad(const Style& style);
// The largest useful scroll offset for a document total points tall.
float scroll_limit(float total, float viewport, const Style& style);
// Height of the line an error note is written on.
float note_height(const Style& style);
// The widget (top index, element index) the caret makes show its source.
std::optional<std::pair<size_t, uint32_t>> active_widget(const Structure& st, const TextBuffer& buf, size_t caret);
// Where the caret goes when entering a widget row (table/image) from above or below.
size_t widget_caret(const TopBlock& block, size_t el, const TextBuffer& buf, bool last);
// Number of the ordered item at element el of top block top.
uint32_t item_number(const Structure& st, size_t top, size_t el);
// The word around buf offset off (for double click selection).
Range word_range(const TextBuffer& buf, size_t off);
// Left margin of a top block kind.
float block_margin(core::TopKind kind, const Style& style);
// The marker of the ordered item that follows one written marker (`  3. `):
// the same, with its number replaced by n.
std::string renumber_marker(const std::string& marker, uint32_t n);

}  // namespace macabea::app
