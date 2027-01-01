// Formatting commands on the selection: bold, italic, code, links ... in the
// markup of the document's language, and the bracket pairs typed as pairs.
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/doc.h"
#include "app/editor.h"
#include "core/format.h"
#include "core/model.h"

namespace macabea::app {

// Whether inline markup counts in a text element.
bool prose(const core::TextKind& kind);
// The closing half of a pair typed as a pair: brackets, quotes and backticks,
// including the full-width and CJK ones an input method sends.
std::optional<char32_t> closer_of(char32_t open);
// The opening half of a pair, when close is the closing half.
std::optional<char32_t> opener_of(char32_t close);
// Whether a quote (or a bracket) is only meaningful with its twin.
bool is_symmetric(char32_t c);

// The source text of one text row and the mapping between the document's
// offsets and the inline parser's text (the row's lines without their hidden
// markup, joined with '\n').
struct RowText {
  // The row's lines joined with '\n'.
  std::string text;
  // Document offset text starts at.
  size_t start = 0;
  // Where each line starts in text, and how long it is.
  std::vector<uint32_t> line_off;
  std::vector<uint32_t> line_len;
  // Markup hidden at the start and the end of each line.
  std::vector<uint32_t> hidden_start;
  std::vector<uint32_t> hidden_end;
  std::shared_ptr<const core::InlineDoc> inline_doc;

  // Build the row's text the way the layout does (LayoutCtx::text_row).
  static std::optional<RowText> make(const Document& doc, size_t top, size_t el);

  // Offset in the inline text -> document offset.
  size_t to_doc(size_t off) const;
  // Document offset -> offset in the inline text. An offset inside a line's
  // hidden markup goes to the start (or the end) of the line's visible text.
  size_t to_inline(size_t off) const;

  // The change's replacements and selection edges, in document offsets.
  struct DocChange {
    std::vector<std::pair<Range, std::string>> ops;
    core::Edge from;
    core::Edge to;
  };
  DocChange to_change(const core::Change& change) const;

 private:
  size_t line_index(uint32_t rel) const;
  std::pair<uint32_t, uint32_t> hidden(size_t i) const;
};

// The text row the selection lies in, if it lies in one.
std::optional<std::pair<RowText, Range>> row_text(const Editor& ed, const Document& doc, Range sel);

// Switch format for the selection, in the markup of the document's language.
// Returns whether anything changed.
bool toggle_format(Editor& ed, Document& doc, const Style& style, core::Format format);

// Whether the selection (or the word at the caret) carries the format.
bool format_is_set(const Editor& ed, const Document& doc, core::Format format);

// A bracket or quote was typed: wrap the selection with the pair, step over
// the twin that is already there, or put the pair in place with the caret
// inside. Returns whether the character was handled.
bool typed_pair(Editor& ed, Document& doc, const Style& style, char32_t c);

// Backspace between an empty pair removes both halves.
std::optional<Range> empty_pair_at_caret(const Editor& ed, const Document& doc);

}  // namespace macabea::app
