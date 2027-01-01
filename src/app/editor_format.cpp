// Formatting commands on the selection: bold, italic, code, links ... in the
// markup of the document's language, and the bracket pairs typed as pairs.
#include "core/format.h"

// The contract header names the format helpers as core::format::Edge / Change /
// Format, while core/format.h declares them directly in macabea::core. Alias
// the types here (before including the header) so the header's spelling
// resolves to the same types without editing the header.
namespace macabea::core::format {
using Bias = ::macabea::core::Bias;
using Edge = ::macabea::core::Edge;
using Range = ::macabea::core::Range;
using Format = ::macabea::core::Format;
using Change = ::macabea::core::Change;
}  // namespace macabea::core::format

#include "app/editor_format.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/buffer.h"
#include "core/inline.h"
#include "core/model.h"
#include "core/textutil.h"

namespace macabea::app {
namespace {

// The typing group pairs typed as pairs belong to.
constexpr uint64_t TYPING = 1;

// Unicode White_Space.
bool is_unicode_whitespace(char32_t c) {
  return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
         (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
         c == 0x205F || c == 0x3000;
}

// UTF-8 length of one character.
size_t utf8_len(char32_t c) {
  if (c <= 0x7F) return 1;
  if (c <= 0x7FF) return 2;
  if (c <= 0xFFFF) return 3;
  return 4;
}

// The character at a document offset; none at the end of the buffer.
std::optional<char32_t> char_at(const core::TextBuffer& buf, size_t off) {
  if (off >= buf.len()) return std::nullopt;
  if (!buf.is_boundary(off)) off = core::utf8_prev_boundary(buf.text(), off);
  return buf.char_at(off);
}

// Start of the character before off. TextBuffer::prev_boundary returns off
// itself on a boundary, so go through textutil's UTF-8 helper instead.
size_t prev_boundary(const core::TextBuffer& buf, size_t off) {
  if (off == 0) return 0;
  return core::utf8_prev_boundary(buf.text(), off);
}

}  // namespace

bool prose(const core::TextKind& kind) {
  using Tag = core::TextKind::Tag;
  switch (kind.tag) {
    case Tag::Comment:
    case Tag::Meta:
    case Tag::AdmonitionTitle:
      return false;
    default:
      return true;
  }
}

// The closing half of a pair typed as a pair: brackets, quotes and backticks,
// including the full-width and CJK ones an input method sends.
std::optional<char32_t> closer_of(char32_t open) {
  switch (open) {
    case U'(': return U')';
    case U'[': return U']';
    case U'{': return U'}';
    case U'"':
    case U'\'':
    case U'`':
      return open;
    case U'\u201C': return U'\u201D';
    case U'\u2018': return U'\u2019';
    case U'\u300C': return U'\u300D';
    case U'\u300E': return U'\u300F';
    case U'\u300A': return U'\u300B';
    case U'\u3010': return U'\u3011';
    case U'\uFF08': return U'\uFF09';
    default: return std::nullopt;
  }
}

std::optional<char32_t> opener_of(char32_t close) {
  switch (close) {
    case U')': return U'(';
    case U']': return U'[';
    case U'}': return U'{';
    case U'"':
    case U'\'':
    case U'`':
      return close;
    case U'\u201D': return U'\u201C';
    case U'\u2019': return U'\u2018';
    case U'\u300D': return U'\u300C';
    case U'\u300F': return U'\u300E';
    case U'\u300B': return U'\u300A';
    case U'\u3011': return U'\u3010';
    case U'\uFF09': return U'\uFF08';
    default: return std::nullopt;
  }
}

bool is_symmetric(char32_t c) {
  auto close = closer_of(c);
  return close && *close == c;
}

// ---------------------------------------------------------------------------
// RowText

std::optional<RowText> RowText::make(const Document& doc, size_t top, size_t el_index) {
  const core::Structure& st = doc.structure;
  if (top >= st.tops.size()) return std::nullopt;
  const core::TopBlock& block = st.tops[top];
  if (el_index >= block.elements.size()) return std::nullopt;
  const core::Element& element = block.elements[el_index];
  if (!element.is_text()) return std::nullopt;
  const core::TextEl* t = element.text_el();
  if (!t || !prose(t->kind)) return std::nullopt;
  const core::TextBuffer& buf = doc.buffer;
  uint32_t base_line = block.lines.start;
  uint32_t first_abs = base_line + element.lines.start;
  uint32_t count = element.lines.len();
  RowText out;
  out.line_off.reserve(count);
  out.line_len.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    size_t abs = size_t(first_abs) + size_t(i);
    if (i > 0) out.text.push_back('\n');
    out.line_off.push_back(static_cast<uint32_t>(out.text.size()));
    std::string_view piece = abs < buf.line_count() ? buf.line_text(abs) : std::string_view{};
    if (!piece.empty()) out.text += piece;
    out.line_len.push_back(static_cast<uint32_t>(piece.size()));
  }
  out.start = buf.line_start(size_t(first_abs));
  out.hidden_start = element.hidden_start;
  out.hidden_end = element.hidden_end;
  // The layout filled the element's parse for the row the caret is in; a row
  // that was never laid out is parsed here.
  if (t->inline_doc) {
    out.inline_doc = t->inline_doc;
  } else {
    std::string visible = core::visible_text(element, base_line, buf);
    out.inline_doc = core::parse_inline_doc(doc.lang, visible, st.defs);
  }
  return out;
}

size_t RowText::line_index(uint32_t rel) const {
  size_t n = line_off.size();
  if (n == 0) return 0;
  auto it = std::upper_bound(line_off.begin(), line_off.end(), rel);
  size_t idx = size_t(it - line_off.begin());
  if (idx > 0) --idx;
  if (idx >= n) idx = n - 1;
  return idx;
}

std::pair<uint32_t, uint32_t> RowText::hidden(size_t i) const {
  uint32_t len = i < line_len.size() ? line_len[i] : 0;
  uint32_t hs = i < hidden_start.size() ? hidden_start[i] : 0;
  if (hs > len) hs = len;
  uint32_t he = i < hidden_end.size() ? hidden_end[i] : 0;
  if (he > len - hs) he = len - hs;
  return {hs, he};
}

size_t RowText::to_inline(size_t off) const {
  size_t rel = off > start ? off - start : 0;
  if (rel > text.size()) rel = text.size();
  uint32_t rel32 = static_cast<uint32_t>(rel);
  size_t i = line_index(rel32);
  if (i >= line_off.size()) return 0;
  uint32_t col = rel32 - line_off[i];
  auto [hs, he] = hidden(i);
  uint32_t base = 0;
  if (inline_doc && i < inline_doc->line_starts.size()) base = inline_doc->line_starts[i];
  uint32_t len = line_len[i];
  if (col <= hs) return base;
  if (col >= len - he) return size_t(base) + (len - hs - he);
  return size_t(base) + (col - hs);
}

size_t RowText::to_doc(size_t off) const {
  if (line_off.empty()) return start;
  uint32_t off32 = static_cast<uint32_t>(off);
  size_t row = 0;
  uint32_t base = 0;
  if (inline_doc) {
    const std::vector<uint32_t>& starts = inline_doc->line_starts;
    auto it = std::upper_bound(starts.begin(), starts.end(), off32);
    row = size_t(it - starts.begin());
    if (row > 0) --row;
  }
  if (row >= line_off.size()) row = line_off.size() - 1;
  if (inline_doc && row < inline_doc->line_starts.size()) base = inline_doc->line_starts[row];
  uint32_t col = off32 > base ? off32 - base : 0;
  auto [hs, he] = hidden(row);
  uint32_t max_col = line_len[row] - hs - he;
  if (col > max_col) col = max_col;
  return start + size_t(line_off[row]) + hs + col;
}

RowText::DocChange RowText::to_change(const core::format::Change& change) const {
  DocChange out;
  out.ops.reserve(change.ops.size());
  for (const auto& [range, replacement] : change.ops) {
    out.ops.emplace_back(Range{to_doc(range.start), to_doc(range.end)}, replacement);
  }
  auto edge = [&](const core::format::Edge& e) {
    core::format::Edge mapped = e;
    mapped.at = to_doc(e.at);
    return mapped;
  };
  out.from = edge(change.selection.first);
  out.to = edge(change.selection.second);
  return out;
}

// ---------------------------------------------------------------------------
// Editor commands

std::optional<std::pair<RowText, Range>> row_text(const Editor& ed, const Document& doc, Range sel) {
  size_t caret_line = doc.buffer.line_of_offset(std::min(ed.caret, doc.len()));
  int row_i = ed.rows.row_at_line(doc.structure, static_cast<uint32_t>(caret_line));
  if (row_i < 0) return std::nullopt;
  size_t row = size_t(row_i);
  if (row >= ed.rows.rows.size()) return std::nullopt;
  const Row& r = ed.rows.rows[row];
  if (r.kind != RowKind::Text) return std::nullopt;
  auto doc_range_ = ed.rows.doc_range(doc.structure, doc.buffer, row);
  if (sel.start < doc_range_.first || sel.end > doc_range_.second) return std::nullopt;
  std::optional<RowText> text = RowText::make(doc, ed.rows.top_of_row(row), size_t(r.el));
  if (!text) return std::nullopt;
  return std::make_pair(std::move(*text), Range{doc_range_.first, doc_range_.second});
}

bool toggle_format(Editor& ed, Document& doc, const Style& style, core::format::Format format) {
  Range sel = ed.selection();
  auto found = row_text(ed, doc, sel);
  if (!found) return false;
  const RowText& row = found->first;
  if (!row.inline_doc) return false;
  core::Range range{row.to_inline(sel.start), row.to_inline(sel.end)};
  std::optional<core::format::Change> change = core::toggle(*row.inline_doc, range, doc.lang, format);
  if (!change) return false;
  RowText::DocChange mapped = row.to_change(*change);
  std::vector<std::pair<core::Range, std::string>> core_ops;
  std::vector<Document::Op> ops;
  core_ops.reserve(mapped.ops.size());
  ops.reserve(mapped.ops.size());
  for (const auto& [r, text] : mapped.ops) {
    core_ops.emplace_back(core::Range{r.start, r.end}, text);
    ops.push_back({{r.start, r.end}, text});
  }
  // Where the selection ends up once the replacements are applied.
  size_t anchor_after = core::map(doc.len(), core_ops, mapped.from);
  size_t caret_after = core::map(doc.len(), core_ops, mapped.to);
  doc.break_merge();
  ed.with_edit(doc, style, [&](Document& d) {
    auto p = d.edit_ops(ops, 0);
    return Range{p.first, p.second};
  });
  ed.anchor = anchor_after;
  ed.caret = caret_after;
  ed.reveal_caret = true;
  ed.goal_x.reset();
  return true;
}

bool format_is_set(const Editor& ed, const Document& doc, core::format::Format format) {
  Range sel = ed.selection();
  auto found = row_text(ed, doc, sel);
  if (!found) return false;
  const RowText& row = found->first;
  if (!row.inline_doc) return false;
  return core::is_set(*row.inline_doc, core::Range{row.to_inline(sel.start), row.to_inline(sel.end)}, format);
}

bool typed_pair(Editor& ed, Document& doc, const Style& style, char32_t c) {
  if (!style.auto_pair) return false;
  const core::TextBuffer& buf = doc.buffer;
  size_t caret = std::min(ed.caret, doc.len());
  std::optional<char32_t> after = char_at(buf, caret);
  std::optional<char32_t> before;
  if (caret > 0 && buf.is_boundary(caret)) before = char_at(buf, prev_boundary(buf, caret));

  // The closing half of a pair that is already there is stepped over.
  if (opener_of(c).has_value() && after.has_value() && *after == c && !ed.has_selection()) {
    ed.caret = buf.next_boundary(caret);
    ed.anchor = ed.caret;
    ed.reveal_caret = true;
    ed.goal_x.reset();
    return true;
  }

  std::optional<char32_t> close = closer_of(c);
  if (!close) return false;
  Range selection = ed.selection();
  std::string open_s = core::utf8_from_cp(c);
  std::string close_s = core::utf8_from_cp(*close);
  if (ed.has_selection()) {
    // Wrap the selection; it stays selected.
    size_t a = selection.start;
    size_t b = selection.end;
    bool caret_first = ed.caret <= ed.anchor;
    std::vector<Document::Op> ops = {{{a, a}, open_s}, {{b, b}, close_s}};
    doc.break_merge();
    ed.with_edit(doc, style, [&](Document& d) {
      auto p = d.edit_ops(ops, 0);
      return Range{p.first, p.second};
    });
    size_t inside_a = a + utf8_len(c);
    size_t inside_b = b + utf8_len(c);
    ed.anchor = caret_first ? inside_b : inside_a;
    ed.caret = caret_first ? inside_a : inside_b;
    ed.reveal_caret = true;
    ed.goal_x.reset();
    return true;
  }

  // A pair goes in only where an opening one makes sense: not right before a
  // word, and (for quotes and backticks) not right after one either, so an
  // apostrophe or the second half of a fence stays single.
  bool next_ok = true;
  if (after) {
    char32_t n = *after;
    next_ok = is_unicode_whitespace(n) || opener_of(n).has_value() || is_symmetric(n) || n == U'>' ||
              n == U',' || n == U'.' || n == U';' || n == U':' || n == U'?' || n == U'!';
  }
  bool symmetric = is_symmetric(c);
  bool prev_ok = !symmetric || !before || !core::is_word_char(*before);
  bool fence = c == U'`' && before.has_value() && *before == U'`';
  if (!next_ok || !prev_ok || fence) return false;
  std::string pair = open_s + close_s;
  ed.with_edit(doc, style, [&](Document& d) {
    auto p = d.type_text(caret, caret, pair, TYPING);
    return Range{p.first, p.second};
  });
  ed.anchor = caret + utf8_len(c);
  ed.caret = ed.anchor;
  ed.reveal_caret = true;
  ed.goal_x.reset();
  return true;
}

std::optional<Range> empty_pair_at_caret(const Editor& ed, const Document& doc) {
  const core::TextBuffer& buf = doc.buffer;
  size_t caret = std::min(ed.caret, doc.len());
  if (caret == 0 || !buf.is_boundary(caret)) return std::nullopt;
  size_t open_at = prev_boundary(buf, caret);
  std::optional<char32_t> open = char_at(buf, open_at);
  if (!open) return std::nullopt;
  std::optional<char32_t> close = char_at(buf, caret);
  if (!close) return std::nullopt;
  std::optional<char32_t> expect = closer_of(*open);
  if (!expect || *expect != *close) return std::nullopt;
  return Range{open_at, buf.next_boundary(caret)};
}

}  // namespace macabea::app
