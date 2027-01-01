// Keyboard and input-method input: moving around, typing, deleting, and
// the keys that work on structure (Enter, Backspace at a block start, Tab
// in a list or code block).
#include "app/editor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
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
#include "core/buffer.h"
#include "core/format.h"
#include "core/history.h"
#include "core/model.h"
#include "core/textutil.h"

// The contract header editor_format.h names the format helpers as
// core::format::Edge / Change / Format, while core/format.h declares them
// directly in macabea::core. Alias the types before including the header so
// its spelling resolves to the same types without editing the header.
namespace macabea::core::format {
using Bias = ::macabea::core::Bias;
using Edge = ::macabea::core::Edge;
using Range = ::macabea::core::Range;
using Format = ::macabea::core::Format;
using Change = ::macabea::core::Change;
}  // namespace macabea::core::format

#include "app/editor_format.h"

namespace macabea::app {

// The marker of the ordered item that follows one written `marker` (`  3. `):
// the same, with its number replaced by `n`.
std::string renumber_marker(const std::string& marker, uint32_t n) {
  std::string_view m(marker);
  size_t ind = 0;
  while (ind < m.size() && (m[ind] == ' ' || m[ind] == '\t')) ++ind;
  std::string_view rest = m.substr(ind);
  size_t digits = 0;
  while (digits < rest.size() && rest[digits] >= '0' && rest[digits] <= '9') ++digits;
  std::string out(m.substr(0, ind));
  out += std::to_string(n);
  out += std::string(rest.substr(digits));
  return out;
}

namespace {

using core::TextEl;

// Undo group of ordinary typing.
constexpr uint64_t TYPING = 1;

// Unicode White_Space.
bool is_space_cp(char32_t c) {
  return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
         (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
         c == 0x205F || c == 0x3000;
}

// Unicode general category Cc.
bool is_control_cp(char32_t c) {
  return c <= 0x1F || (c >= 0x7F && c <= 0x9F);
}

std::string_view trim_start_ws(std::string_view s) {
  size_t i = 0;
  while (i < s.size()) {
    char32_t c = 0;
    size_t n = core::utf8_decode(s, i, c);
    if (n == 0 || !is_space_cp(c)) break;
    i += n;
  }
  return s.substr(i);
}

std::string_view trim_end_ws(std::string_view s) {
  size_t end = s.size();
  while (end > 0) {
    size_t i = end - 1;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    char32_t c = 0;
    size_t n = core::utf8_decode(s, i, c);
    if (n == 0 || i + n != end || !is_space_cp(c)) break;
    end = i;
  }
  return s.substr(0, end);
}

std::string_view trim_ws(std::string_view s) { return trim_end_ws(trim_start_ws(s)); }

// How the four kinds of characters group into words.
enum class CharClass { Word, Cjk, Space, Punct, Newline };

CharClass class_of(char32_t c) {
  if (c == '\n') return CharClass::Newline;
  if (is_space_cp(c)) return CharClass::Space;
  if (core::is_cjk(c)) return CharClass::Cjk;
  if (core::is_word_char(c)) return CharClass::Word;
  return CharClass::Punct;
}

// Start of the next word (`forward`) or of the word before `pos`. The end
// of a line is a stop of its own.
size_t next_word(const core::TextBuffer& buf, size_t pos, bool forward) {
  size_t len = buf.len();
  auto at = [&](size_t p) -> std::optional<CharClass> {
    if (p >= len) return std::nullopt;
    return class_of(buf.char_at(p));
  };
  auto before = [&](size_t p) -> std::optional<CharClass> {
    if (p == 0) return std::nullopt;
    return at(buf.prev_boundary(p));
  };
  auto same = [](const std::optional<CharClass>& a, CharClass k) {
    return a.has_value() && *a == k;
  };
  size_t p = pos;
  if (forward) {
    if (same(at(p), CharClass::Newline)) return buf.next_boundary(p);
    while (p < len && same(at(p), CharClass::Space)) p = buf.next_boundary(p);
    std::optional<CharClass> kind = at(p);
    if (!kind) return p;
    if (*kind == CharClass::Cjk) return buf.next_boundary(p);
    while (same(at(p), *kind)) p = buf.next_boundary(p);
    return p;
  }
  if (same(before(p), CharClass::Newline)) return buf.prev_boundary(p);
  while (p > 0 && same(before(p), CharClass::Space)) p = buf.prev_boundary(p);
  std::optional<CharClass> kind = before(p);
  if (!kind) return p;
  if (*kind == CharClass::Cjk) return buf.prev_boundary(p);
  while (same(before(p), *kind)) p = buf.prev_boundary(p);
  return p;
}

// Leading spaces and tabs of a line.
size_t indent_len(std::string_view line) {
  size_t i = 0;
  while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
  return i;
}

std::string_view indent_of(std::string_view line) { return line.substr(0, indent_len(line)); }

// How many bytes of indentation an outdent removes: a tab, or up to four
// spaces.
size_t outdent_len(std::string_view indent) {
  if (!indent.empty() && indent[0] == '\t') return 1;
  return std::min<size_t>(indent.size(), 4);
}

// Whether a line starts with a list marker after its indentation (the
// reStructuredText auto-numbered `#. ` too).
bool is_list_item(std::string_view line) {
  std::string_view rest = line.substr(indent_len(line));
  size_t digits = 0;
  while (digits < rest.size() && rest[digits] >= '0' && rest[digits] <= '9') ++digits;
  if (core::starts_with(rest, "- ") || core::starts_with(rest, "* ") || core::starts_with(rest, "+ ") ||
      core::starts_with(rest, "#. ")) {
    return true;
  }
  if (digits == 0) return false;
  std::string_view tail = rest.substr(digits);
  return core::starts_with(tail, ". ") || core::starts_with(tail, ") ");
}

// An item of a Scribble list: an `@item{...}` command in an `@itemlist[...]`.
// (Nothing of it is written on its line the way a `- ` is: Enter edits
// around the braces.)
struct ScribbleItem {
  // Where the command begins.
  size_t at = 0;
  // The item's text, between the braces; both the same when it has none.
  size_t from = 0;
  size_t to = 0;
};

std::optional<ScribbleItem> scribble_item_of(const Document& doc, const TopBlock& block, const Element& el) {
  const core::TextBuffer& buf = doc.buffer;
  size_t base = static_cast<size_t>(block.lines.start) + el.lines.start;
  size_t last = static_cast<size_t>(block.lines.start) + el.lines.end - 1;
  if (last < base) return std::nullopt;
  // What a line of the element shows: from where up to where.
  auto shown = [&](size_t l) -> std::pair<size_t, size_t> {
    size_t i = l - base;
    size_t start = buf.line_start(l);
    size_t end = buf.line_end(l);
    size_t hs = i < el.hidden_start.size() ? static_cast<size_t>(el.hidden_start[i]) : 0;
    size_t he = i < el.hidden_end.size() ? static_cast<size_t>(el.hidden_end[i]) : 0;
    size_t a = std::min(start + hs, end);
    size_t b = end > he ? end - he : 0;
    if (b < a) b = a;
    return {a, b};
  };
  // The text begins right after the command's `@item{`, on whichever
  // line that is; it ends where the last line that shows something
  // stops showing.
  std::optional<size_t> from;
  std::optional<size_t> to;
  for (size_t l = base; l <= last; ++l) {
    auto [a, b] = shown(l);
    if (!from && a >= 6 && buf.slice(a - 6, a) == "@item{") from = a;
    if (!trim_ws(buf.slice(a, b)).empty()) to = b;
  }
  if (!from) return std::nullopt;
  ScribbleItem item;
  item.at = *from - 6;
  item.from = *from;
  item.to = to ? *to : *from;
  return item;
}

// The items of the Scribble list in block `top`, and the index of the
// one the caret is in — or, the caret being in the syntax between two,
// of the nearer one.
std::optional<std::pair<std::vector<ScribbleItem>, size_t>> scribble_items(const Editor& ed, const Document& doc,
                                                                           size_t top, size_t row_el) {
  const TopBlock& block = doc.structure.tops[top];
  size_t caret = std::min(ed.caret, doc.len());
  auto is_item = [](const Element& e) {
    const TextEl* t = std::get_if<TextEl>(&e.data);
    return t && t->kind.tag == core::TextKind::Tag::ListItem;
  };
  std::vector<ScribbleItem> items;
  for (const Element& e : block.elements) {
    if (!is_item(e)) continue;
    if (auto it = scribble_item_of(doc, block, e)) items.push_back(*it);
  }
  auto distance = [&](const ScribbleItem& item) -> size_t {
    size_t d1 = std::max(item.from, caret) - std::min(item.from, caret);
    size_t d2 = std::max(item.to, caret) - std::min(item.to, caret);
    return std::min(d1, d2);
  };
  bool between = false;
  if (row_el < block.elements.size() && is_item(block.elements[row_el])) {
    between = scribble_item_of(doc, block, block.elements[row_el]).has_value();
  }
  std::optional<size_t> at;
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].from <= caret && caret <= items[i].to) {
      at = i;
      break;
    }
  }
  if (!at && between) {
    size_t best = items.size();
    for (size_t i = 0; i < items.size(); ++i) {
      if (best == items.size() || distance(items[i]) < distance(items[best])) best = i;
    }
    if (best < items.size()) at = best;
  }
  if (!at) return std::nullopt;
  return std::make_pair(std::move(items), *at);
}

// Whether `later` follows `earlier` in one list: the first one's `}`,
// whitespace, the second one's `@item{`.
bool between_items(const Document& doc, const ScribbleItem& earlier, const ScribbleItem& later) {
  if (later.at < earlier.to) return false;
  std::string_view between = doc.buffer.slice(earlier.to, later.from);
  if (between.empty() || between[0] != '}') return false;
  return trim_start_ws(between.substr(1)) == "@item{";
}

// What removing the item `at` of `items` (one without text) deletes,
// and where the caret is then: the item with the whitespace before it.
std::pair<Range, size_t> remove_scribble_item(const Document& doc, const TopBlock& block,
                                              const std::vector<ScribbleItem>& items, size_t at) {
  const core::TextBuffer& buf = doc.buffer;
  const ScribbleItem& item = items[at];
  size_t from = trim_end_ws(buf.slice(0, item.at)).size();
  size_t to = item.to + 1;
  if (at == 0) {
    from = item.at;
    if (items.size() == 1) {
      size_t block_end = buf.line_end(static_cast<size_t>(block.lines.end) - 1);
      std::string_view tail = buf.slice(to, block_end);
      size_t close = tail.find(']');
      if (close != std::string_view::npos) {
        if (from >= 10 && buf.slice(from - 10, from) == "@itemlist[") from -= 10;
        return {Range(from, to + close + 1), from};
      }
    }
  }
  return {Range(from, to), from};
}

// Backspace (`back`) at the start of an item's text in a Scribble list,
// or Delete at the end of one. Says whether the key was the list's.
bool scribble_item_key(Editor& ed, Document& doc, const Style& style, size_t top, size_t el, bool back) {
  auto found = scribble_items(ed, doc, top, el);
  if (!found) return false;
  std::vector<ScribbleItem> items = std::move(found->first);
  size_t at = found->second;
  const ScribbleItem& item = items[at];
  size_t caret = std::min(ed.caret, doc.len());
  if (caret != (back ? item.from : item.to)) return false;
  std::optional<std::pair<Range, size_t>> edit;
  if (item.from == item.to) {
    edit = remove_scribble_item(doc, doc.structure.tops[top], items, at);
  } else if (back && at > 0 && between_items(doc, items[at - 1], item)) {
    edit = std::make_pair(Range(items[at - 1].to, item.from), items[at - 1].to);
  } else if (!back && at + 1 < items.size() && between_items(doc, item, items[at + 1])) {
    edit = std::make_pair(Range(item.to, items[at + 1].from), item.to);
  } else {
    return true;
  }
  if (!edit) return true;
  ed.with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(edit->first.start, edit->first.end, "");
    return Range(p.first, p.second);
  });
  ed.after_edit(edit->second);
  return true;
}

// Enter in an item of a Scribble list. Gives the edit, the text and where
// the caret goes (`None`: after what is inserted).
std::optional<std::tuple<Range, std::string, std::optional<size_t>>> enter_scribble_item(
    const Editor& ed, const Document& doc, size_t top, size_t row_el) {
  const TopBlock& block = doc.structure.tops[top];
  auto found = scribble_items(ed, doc, top, row_el);
  if (!found) return std::nullopt;
  const std::vector<ScribbleItem>& items = found->first;
  size_t at = found->second;
  const ScribbleItem& item = items[at];
  const core::TextBuffer& buf = doc.buffer;
  // The item and the whitespace that separates it from the one before.
  size_t from = trim_end_ws(buf.slice(0, item.at)).size();
  if (item.from == item.to && !ed.has_selection()) {
    // The list's `]`: on the item's line or a later one.
    size_t block_end = buf.line_end(static_cast<size_t>(block.lines.end) - 1);
    std::string_view tail = buf.slice(item.to, block_end);
    size_t close_pos = tail.find(']');
    if (close_pos == std::string_view::npos) return std::nullopt;
    size_t close = item.to + close_pos;
    // The first item: the command's `[` goes with it.
    bool first = from == item.at;
    if (first && from >= 10 && buf.char_at(from - 1) == '[' && buf.slice(from - 10, from - 1) == "@itemlist") {
      from -= 10;
    }
    // The items after it, if any, open a list of their own below the
    // paragraph the caret is in — with this list's options.
    auto options_of = [&]() -> std::optional<std::string> {
      std::optional<size_t> first_at;
      for (const Element& e : block.elements) {
        if (e.own) {
          first_at = buf.line_start(static_cast<size_t>(block.lines.start) + e.lines.start) +
                     static_cast<size_t>(e.own->start);
          break;
        }
      }
      if (!first_at) return std::nullopt;
      size_t list_start = *first_at;
      if (!(list_start + 10 <= doc.len() && buf.slice(list_start, list_start + 10) == "@itemlist[")) {
        return std::nullopt;
      }
      std::string_view rest = buf.slice(list_start + 10, item.at);
      size_t p = rest.find("@item");
      if (p == std::string_view::npos) return std::nullopt;
      return std::string(trim_end_ws(rest.substr(0, p)));
    };
    std::string options;
    if (auto o = options_of()) {
      if (!o->empty()) options = *o + " ";
    }
    bool split = !trim_ws(buf.slice(item.to + 1, close)).empty();
    // Up to here is the paragraph the caret is in; the new list follows below it.
    std::string head = std::string(first ? "" : "]") + "\n\n";
    std::string text = split ? (head + "\n\n@itemlist[" + options) : head;
    size_t end = split ? item.to + 1 : close + 1;
    size_t caret = from + (first ? 0 : 1) + 2;
    return std::make_tuple(Range(from, end), std::move(text), std::optional<size_t>(caret));
  }
  std::string_view before = buf.slice(from, item.at);
  std::string separator = (!before.empty() && before[0] == '\n') ? std::string(before) : std::string(" ");
  Range selection = ed.selection();
  size_t a = std::min(std::max(selection.start, item.from), item.to);
  size_t b = std::min(std::max(selection.end, item.from), item.to);
  std::string text = "}" + separator + "@item{";
  return std::make_tuple(Range(a, b), std::move(text), std::optional<size_t>());
}

// The caret at the end of the text of a title that has an underline
// (`Title` over `=====`): Enter starts the paragraph after the title,
// at the end of the underline. Gives that offset.
std::optional<size_t> past_title(const Editor& ed, const Document& doc, size_t t, const Element& el,
                                 const core::TextKind& kind, uint32_t line) {
  using Tag = core::TextKind::Tag;
  if (!(kind.tag == Tag::Heading || kind.tag == Tag::HeadingRest || kind.tag == Tag::Title)) return std::nullopt;
  if (el.lines.len() < 2) return std::nullopt;
  const core::TextBuffer& buf = doc.buffer;
  size_t under = static_cast<size_t>(doc.structure.tops[t].lines.start) + el.lines.end - 1;
  std::string_view text = buf.line_text(under);
  if (el.hidden_start.empty()) return std::nullopt;
  size_t hidden = static_cast<size_t>(el.hidden_start.back());
  if (text.empty() || hidden < text.size() || line + 2 != el.lines.end ||
      ed.caret != buf.line_end(under - 1)) {
    return std::nullopt;
  }
  return buf.line_end(under);
}

// The caret at the end of a Scribble heading's title (`@section{Title}`):
// Enter starts the paragraph after the heading, past its closing brace.
std::optional<size_t> past_scribble_heading(const Editor& ed, const Document& doc, size_t t, const Element& el,
                                            const core::TextKind& kind) {
  using Tag = core::TextKind::Tag;
  if (!(kind.tag == Tag::Heading || kind.tag == Tag::HeadingRest || kind.tag == Tag::Title)) return std::nullopt;
  if (el.lines.len() != 1) return std::nullopt;
  const core::TextBuffer& buf = doc.buffer;
  size_t line = static_cast<size_t>(doc.structure.tops[t].lines.start) + el.lines.start;
  size_t end = buf.line_end(line);
  size_t closing = el.hidden_end.empty() ? 0 : static_cast<size_t>(el.hidden_end.back());
  if (closing == 0 || closing > end) return std::nullopt;
  if (std::min(ed.caret, doc.len()) != end - closing) return std::nullopt;
  return end;
}

// The caret at the end of a directive's line (`.. note::`): Enter
// starts the body, on a new line indented as the directive is and three
// columns further.
std::optional<std::pair<Range, std::string>> into_box(const Document& doc, size_t t, const Element& el,
                                                      size_t caret) {
  const core::TextBuffer& buf = doc.buffer;
  size_t base = doc.structure.tops[t].lines.start;
  if (caret != buf.line_end(base + el.lines.end - 1)) return std::nullopt;
  std::string_view head = buf.line_text(base + el.lines.start);
  // An AsciiDoc box's body follows its title directly, unindented.
  if (doc.lang == DocLang::AsciiDoc) {
    return std::make_pair(Range(caret, caret), std::string("\n"));
  }
  std::string text = "\n\n";
  std::string_view indent = indent_of(head);
  text.append(indent.data(), indent.size());
  text += "   ";
  return std::make_pair(Range(caret, caret), std::move(text));
}

// The indentation of the first line of an element inside an admonition
// box: a new paragraph there stays in the box.
std::optional<std::string> box_indent(const Document& doc, const TopBlock& block, const Element& el) {
  if (!el.frame) return std::nullopt;
  std::string_view line = doc.buffer.line_text(static_cast<size_t>(block.lines.start) + el.lines.start);
  std::string_view indent = indent_of(line);
  return std::string(indent);
}

// AsciiDoc: Enter at the end of a box's title row when the box has a
// body goes to the start of the body's first line. Where the caret goes.
std::optional<size_t> into_admonition_body(const Editor& ed, const Document& doc, size_t t, const Row& r) {
  const TopBlock& block = doc.structure.tops[t];
  if (static_cast<size_t>(r.el) >= block.elements.size()) return std::nullopt;
  const Element& el = block.elements[r.el];
  const TextEl* te = std::get_if<TextEl>(&el.data);
  if (!te || te->kind.tag != core::TextKind::Tag::AdmonitionTitle) return std::nullopt;
  size_t last = static_cast<size_t>(block.lines.start) + el.lines.end - 1;
  if (std::min(ed.caret, doc.len()) != doc.buffer.line_end(last)) return std::nullopt;
  size_t next_index = static_cast<size_t>(r.el) + 1;
  if (next_index >= block.elements.size()) return std::nullopt;
  const Element& body = block.elements[next_index];
  size_t line = static_cast<size_t>(block.lines.start) + body.lines.start;
  size_t hs = body.hidden_start.empty() ? 0 : static_cast<size_t>(body.hidden_start.front());
  return doc.buffer.line_start(line) + hs;
}

// AsciiDoc: Enter on a blank line inside a box that has no closing line
// (so everything below belongs to it) closes the box there with the
// title's own delimiter; the caret stays on the blank line below.
std::optional<std::pair<Range, std::string>> close_box(const Document& doc, size_t t, uint32_t line) {
  const TopBlock& block = doc.structure.tops[t];
  if (block.elements.empty()) return std::nullopt;
  const Element& head = block.elements.front();
  const TextEl* te = std::get_if<TextEl>(&head.data);
  if (!te || te->kind.tag != core::TextKind::Tag::AdmonitionTitle) return std::nullopt;
  std::string_view open = trim_ws(doc.buffer.line_text(static_cast<size_t>(block.lines.start) + head.lines.end - 1));
  bool only_marks = true;
  for (char b : open) {
    if (b != '=' && b != '*') {
      only_marks = false;
      break;
    }
  }
  if (!only_marks || open.size() < 4) return std::nullopt;
  // A closed box ends at its closing line: blank lines after it are not inside.
  const Element& last_el = block.elements.back();
  bool all_hidden = true;
  for (uint32_t h : last_el.hidden_start) {
    if (h == 0) {
      all_hidden = false;
      break;
    }
  }
  if (all_hidden) return std::nullopt;
  size_t at = doc.buffer.line_start(line);
  std::string text(open);
  text += "\n";
  return std::make_pair(Range(at, at), std::move(text));
}

// The caret on a blank line that is empty but for the indentation of a
// directive's body (one the parser did not make a paragraph), with
// nothing of the body after it: Enter leaves the directive, and the line
// loses its indentation. Gives the line.
std::optional<Range> out_of_box(const Document& doc, uint32_t line) {
  const core::TextBuffer& buf = doc.buffer;
  const core::Structure& st = doc.structure;
  std::string_view text = buf.line_text(line);
  if (text.empty() || !core::is_blank(text)) return std::nullopt;
  // The box the nearest text above belongs to.
  auto box_of = [&](uint32_t l) -> std::optional<size_t> {
    auto t = st.top_at_line(l);
    if (!t) return std::nullopt;
    const TopBlock& top = st.tops[*t];
    uint32_t rel = l - top.lines.start;
    size_t count = 0;
    while (count < top.elements.size() && top.elements[count].lines.start <= rel) ++count;
    if (count == 0) return std::nullopt;
    if (!top.elements[count - 1].frame) return std::nullopt;
    return t;
  };
  std::optional<uint32_t> above;
  for (uint32_t l = line; l > 0; --l) {
    if (!core::is_blank(buf.line_text(l - 1))) {
      above = l - 1;
      break;
    }
  }
  if (!above) return std::nullopt;
  auto from = box_of(*above);
  if (!from) return std::nullopt;
  bool follows = false;
  for (size_t l = static_cast<size_t>(line) + 1; l < buf.line_count(); ++l) {
    if (!core::is_blank(buf.line_text(l))) {
      follows = st.top_at_line(static_cast<uint32_t>(l)) == from;
      break;
    }
  }
  if (follows) return std::nullopt;
  return Range(buf.line_start(line), buf.line_end(line));
}

// Replace the selection as a step of its own.
void replace_text(Editor& ed, Document& doc, const Style& style, std::string_view text) {
  Range selection = ed.selection();
  Range range = ed.with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(selection.start, selection.end, text);
    return Range(p.first, p.second);
  });
  ed.after_edit(range.end);
}

void delete_selection(Editor& ed, Document& doc, const Style& style) {
  if (ed.table_type(doc, style, "")) return;
  Range selection = ed.selection();
  Range range = ed.with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(selection.start, selection.end, "");
    return Range(p.first, p.second);
  });
  ed.after_edit(range.start);
}

// What Enter does instead of breaking the text at the caret, at four
// places of a document: the edit, in the text as it is now.
std::optional<std::pair<Range, std::string>> enter_structure(const Editor& ed, const Document& doc, size_t t,
                                                             const Row& r, uint32_t line) {
  if (r.kind == RowKind::Text) {
    const TopBlock& block = doc.structure.tops[t];
    if (static_cast<size_t>(r.el) < block.elements.size()) {
      const Element& el = block.elements[r.el];
      if (const TextEl* te = std::get_if<TextEl>(&el.data)) {
        if (auto at = past_title(ed, doc, t, el, te->kind, line)) {
          return std::make_pair(Range(*at, *at), std::string("\n\n"));
        }
        if (doc.lang == DocLang::Scribble) {
          if (auto at = past_scribble_heading(ed, doc, t, el, te->kind)) {
            return std::make_pair(Range(*at, *at), std::string("\n\n"));
          }
        }
        if (te->kind.tag == core::TextKind::Tag::AdmonitionTitle) {
          return into_box(doc, t, el, std::min(ed.caret, doc.len()));
        }
        // The last paragraph of a box, empty (Enter left it there):
        // it loses its indentation, and the caret with it leaves the box.
        size_t caret = std::min(ed.caret, doc.len());
        size_t first = static_cast<size_t>(block.lines.start) + el.lines.start;
        size_t last = static_cast<size_t>(block.lines.start) + el.lines.end - 1;
        if (el.frame && static_cast<size_t>(r.el) + 1 == block.elements.size() &&
            caret == doc.buffer.line_end(last)) {
          bool all_blank = true;
          for (size_t l = first; l <= last; ++l) {
            if (!core::is_blank(doc.buffer.line_text(l))) {
              all_blank = false;
              break;
            }
          }
          if (all_blank) {
            return std::make_pair(Range(doc.buffer.line_start(first), caret), std::string());
          }
        }
      }
    }
  }
  if (r.el == NO_EL) {
    uint32_t abs_line = doc.structure.tops[t].lines.start + line;
    if (auto closed = close_box(doc, t, abs_line)) return closed;
    if (auto rng = out_of_box(doc, abs_line)) return std::make_pair(*rng, std::string());
    return std::nullopt;
  }
  return std::nullopt;
}

void enter(Editor& ed, Document& doc, const Style& style, bool shift) {
  auto w_opt = ed.where_caret(doc);
  if (!w_opt) {
    replace_text(ed, doc, style, "\n");
    return;
  }
  Where w = *w_opt;
  if (w.kind == RowKind::Table) {
    // As elsewhere: Enter starts something new (the row below, a new
    // one at the end), Shift+Enter breaks the line inside the cell.
    if (shift) {
      if (ed.table_type(doc, style, "\n")) return;
    } else if (ed.table_cell_move(doc, style, CellMove::Below)) {
      return;
    }
  }
  size_t top = ed.rows.top_of_row(w.row);
  Row r = ed.rows.rows[w.row];
  // At the end of a title's text, at the end of a directive's line and
  // on the empty last line of a directive's body, Enter edits somewhere
  // else than at the caret.
  if (!shift && !ed.has_selection()) {
    if (doc.lang == DocLang::AsciiDoc && r.kind == RowKind::Text) {
      if (auto at = into_admonition_body(ed, doc, top, r)) {
        ed.after_edit(*at);
        return;
      }
    }
    if (auto st = enter_structure(ed, doc, top, r, w.line)) {
      Range range = ed.with_edit(doc, style, [&](Document& d) {
        auto p = d.edit(st->first.start, st->first.end, st->second);
        return Range(p.first, p.second);
      });
      ed.after_edit(range.end);
      return;
    }
  }
  // An item of a Scribble list (several may share the caret's line).
  if (!shift && doc.lang == DocLang::Scribble && w.kind == RowKind::Text) {
    if (auto si = enter_scribble_item(ed, doc, top, static_cast<size_t>(r.el))) {
      const Range& sr = std::get<0>(*si);
      const std::string& stext = std::get<1>(*si);
      const std::optional<size_t>& scare = std::get<2>(*si);
      Range range = ed.with_edit(doc, style, [&](Document& d) {
        auto p = d.edit(sr.start, sr.end, stext);
        return Range(p.first, p.second);
      });
      ed.after_edit(scare ? *scare : range.end);
      return;
    }
  }
  const TopBlock& block = doc.structure.tops[top];
  std::string text;
  switch (w.kind) {
    case RowKind::Text: {
      if (static_cast<size_t>(r.el) >= block.elements.size()) {
        replace_text(ed, doc, style, "\n");
        return;
      }
      const Element& el = block.elements[r.el];
      const TextEl* te = std::get_if<TextEl>(&el.data);
      if (!te) {
        replace_text(ed, doc, style, "\n");
        return;
      }
      const core::TextKind& tk = te->kind;
      if (shift || keeps_line_breaks(tk)) {
        text = "\n";
      } else if (tk.tag == core::TextKind::Tag::ListItem) {
        uint32_t abs = block.lines.start + w.line;
        std::string_view line = doc.buffer.line_text(abs);
        size_t prefix_len = el.hidden_start.empty() ? 0 : static_cast<size_t>(el.hidden_start.front());
        size_t pl = std::min(prefix_len, line.size());
        std::string prefix(line.substr(0, pl));
        std::string_view body = trim_ws(line.substr(pl));
        if (body.empty() && !ed.has_selection()) {
          // An empty item ends the list. Its marker gives way to a line end.
          size_t start = doc.buffer.line_start(abs);
          size_t end = doc.buffer.line_end(abs);
          Range range = ed.with_edit(doc, style, [&](Document& d) {
            auto p = d.edit(start, end, "\n");
            return Range(p.first, p.second);
          });
          ed.after_edit(range.end);
          return;
        }
        std::string next;
        if (el.marker && el.marker->kind == core::Marker::Kind::Number) {
          // AsciiDoc's `.` numbers its items by itself: the next one
          // takes the same marker.
          bool dots_only = doc.lang == DocLang::AsciiDoc;
          if (dots_only) {
            std::string_view trimmed_prefix = trim_ws(prefix);
            for (char32_t c : core::utf8_chars(trimmed_prefix)) {
              if (c != '.') {
                dots_only = false;
                break;
              }
            }
          }
          if (dots_only) {
            next = prefix;
          } else {
            next = renumber_marker(prefix, item_number(doc.structure, top, static_cast<size_t>(r.el)) + 1);
          }
        } else {
          next = prefix;
        }
        text = "\n" + next;
      } else if (auto indent = box_indent(doc, block, el)) {
        // A new paragraph inside an admonition box stays in it.
        text = "\n\n" + *indent;
      } else {
        text = "\n\n";
      }
      break;
    }
    case RowKind::CodeLine:
    case RowKind::CodeHead:
    case RowKind::CodeTail:
    case RowKind::CodeGap: {
      std::string_view line = doc.buffer.line_text(static_cast<size_t>(block.lines.start) + w.line);
      std::string indent(indent_of(line));
      if (ed.caret > 0) {
        size_t prev = doc.buffer.prev_boundary(ed.caret);
        char32_t c = doc.buffer.char_at(prev);
        if (c == '{' || c == '(' || c == '[') {
          indent.append(static_cast<size_t>(std::max(0, style.tab_width)), ' ');
        }
      }
      text = "\n" + indent;
      break;
    }
    default:
      text = "\n";
      break;
  }
  replace_text(ed, doc, style, text);
}

// Tab: indent / outdent the list items in the selection; in code,
// insert spaces; anywhere else a tab character.
void tab(Editor& ed, Document& doc, const Style& style, bool shift) {
  auto w_opt = ed.where_caret(doc);
  if (!w_opt) return;
  Where w = *w_opt;
  if (w.kind == RowKind::Table &&
      ed.table_cell_move(doc, style, shift ? CellMove::Previous : CellMove::Next)) {
    return;
  }
  if (w.kind == RowKind::CodeLine || w.kind == RowKind::CodeHead || w.kind == RowKind::CodeTail ||
      w.kind == RowKind::CodeGap) {
    replace_text(ed, doc, style, std::string(static_cast<size_t>(std::max(0, style.tab_width)), ' '));
    return;
  }
  Range selection = ed.selection();
  size_t a = std::min(selection.start, doc.len());
  size_t b = std::min(selection.end, doc.len());
  size_t prev_b = doc.buffer.prev_boundary(b);
  size_t last = (b > a && doc.buffer.char_at(prev_b) == '\n') ? prev_b : b;
  size_t first_line = doc.buffer.line_of_offset(a);
  size_t last_line = doc.buffer.line_of_offset(last);
  std::vector<std::pair<Range, std::string>> ops;
  for (size_t line = first_line; line <= last_line; ++line) {
    size_t start = doc.buffer.line_start(line);
    std::string_view text = doc.buffer.slice(start, doc.buffer.line_end(line));
    if (!is_list_item(text)) continue;
    if (shift) {
      size_t remove = outdent_len(indent_of(text));
      if (remove > 0) ops.push_back({Range(start, start + remove), std::string()});
    } else {
      ops.push_back({Range(start, start), std::string("    ")});
    }
  }
  if (ops.empty()) {
    replace_text(ed, doc, style, "\t");
    return;
  }
  // Where the selection ends up once the edits are applied.
  auto adjust = [&](size_t at) -> size_t {
    for (const auto& [range, text] : ops) {
      if (at >= range.end) {
        long long v = static_cast<long long>(at) + static_cast<long long>(text.size()) -
                      static_cast<long long>(range.len());
        at = v > 0 ? static_cast<size_t>(v) : 0;
      } else if (at > range.start) {
        at = range.start;
      }
    }
    return at;
  };
  size_t anchor = adjust(ed.anchor);
  size_t caret = adjust(ed.caret);
  std::vector<Document::Op> doc_ops;
  doc_ops.reserve(ops.size());
  for (const auto& [range, text] : ops) {
    doc_ops.push_back(Document::Op{{range.start, range.end}, text});
  }
  ed.with_edit(doc, style, [&](Document& d) {
    auto p = d.edit_ops(std::move(doc_ops), 0);
    return Range(p.first, p.second);
  });
  ed.anchor = anchor;
  ed.caret = caret;
  ed.reveal_caret = true;
  ed.goal_x.reset();
}

// A position no caret can take (inside an escape's backslash), if `pos` is one.
std::optional<std::pair<size_t, size_t>> hidden_at(const Editor& ed, size_t pos) {
  for (const DrawnRow& d : ed.drawn) {
    if (pos >= d.layout.start && pos < d.layout.end()) {
      uint32_t rel = static_cast<uint32_t>(pos - d.layout.start);
      for (const RowLayout::ByteRange& h : d.layout.hidden) {
        if (h.start <= rel && rel < h.end) {
          return std::make_pair(d.layout.start + static_cast<size_t>(h.start),
                                d.layout.start + static_cast<size_t>(h.end));
        }
      }
      return std::nullopt;
    }
  }
  return std::nullopt;
}

size_t next_visible(const Editor& ed, const Document& doc, size_t pos) {
  for (;;) {
    pos = doc.buffer.next_boundary(pos);
    auto h = hidden_at(ed, pos);
    if (h && h->second > pos) {
      pos = h->second;
    } else {
      return pos;
    }
  }
}

size_t prev_visible(const Editor& ed, const Document& doc, size_t pos) {
  for (;;) {
    pos = doc.buffer.prev_boundary(pos);
    auto h = hidden_at(ed, pos);
    if (h && h->first < pos) {
      pos = h->first;
    } else {
      return pos;
    }
  }
}

void backspace(Editor& ed, Document& doc, const Style& style, bool word) {
  if (ed.has_selection()) {
    delete_selection(ed, doc, style);
    return;
  }
  size_t caret = ed.caret;
  if (caret == 0) {
    return;
  }
  if (ed.table_delete(doc, style, false, word)) {
    return;
  }
  auto w = ed.where_caret(doc);
  // At the start of an item's text in a Scribble list the key joins it
  // with the item before (an empty item goes) — not a brace of its own.
  if (w) {
    if (doc.lang == DocLang::Scribble && w->kind == RowKind::Text) {
      size_t top = ed.rows.top_of_row(w->row);
      if (scribble_item_key(ed, doc, style, top, static_cast<size_t>(ed.rows.rows[w->row].el), true)) return;
    }
  }
  // Between an empty pair the key removes both halves.
  if (!word && style.auto_pair) {
    if (auto pair = empty_pair_at_caret(ed, doc)) {
      Range range = ed.with_edit(doc, style, [&](Document& d) {
        auto p = d.edit(pair->start, pair->end, "");
        return Range(p.first, p.second);
      });
      ed.after_edit(range.start);
      return;
    }
  }
  // At the start of a line that begins with hidden markup the key
  // removes the markup: a heading becomes a paragraph, a list item
  // loses its bullet, a quote line its `>`.
  if (w) {
    size_t top = ed.rows.top_of_row(w->row);
    const TopBlock& block = doc.structure.tops[top];
    uint32_t abs = block.lines.start + w->line;
    size_t line_start = doc.buffer.line_start(abs);
    if (caret == line_start && w->kind == RowKind::Text && static_cast<size_t>(ed.rows.rows[w->row].el) < block.elements.size()) {
      const Element& el = block.elements[ed.rows.rows[w->row].el];
      size_t within = static_cast<size_t>(w->line - el.lines.start);
      size_t hidden = within < el.hidden_start.size() ? static_cast<size_t>(el.hidden_start[within]) : 0;
      if (hidden > 0) {
        Range range = ed.with_edit(doc, style, [&](Document& d) {
          auto p = d.edit(line_start, line_start + hidden, "");
          return Range(p.first, p.second);
        });
        ed.after_edit(range.start);
        return;
      }
    }
  }
  size_t from = word ? next_word(doc.buffer, caret, false) : prev_visible(ed, doc, caret);
  Range range = ed.with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(from, caret, "");
    return Range(p.first, p.second);
  });
  ed.after_edit(range.start);
}

void delete_forward(Editor& ed, Document& doc, const Style& style, bool word) {
  if (ed.has_selection()) {
    delete_selection(ed, doc, style);
    return;
  }
  size_t caret = ed.caret;
  if (caret >= doc.len()) return;
  if (ed.table_delete(doc, style, true, word)) return;
  // At the end of an item's text in a Scribble list the key joins the
  // next item with it (an empty item goes).
  if (auto w = ed.where_caret(doc)) {
    if (doc.lang == DocLang::Scribble && w->kind == RowKind::Text) {
      size_t top = ed.rows.top_of_row(w->row);
      if (scribble_item_key(ed, doc, style, top, static_cast<size_t>(ed.rows.rows[w->row].el), false)) return;
    }
  }
  size_t to = word ? next_word(doc.buffer, caret, true) : next_visible(ed, doc, caret);
  ed.with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(caret, to, "");
    return Range(p.first, p.second);
  });
  ed.after_edit(caret);
}

// The end of the selection that moves when travelling `forward`.
size_t moving_end(const Editor& ed, bool forward) {
  if (!ed.has_selection()) return ed.caret;
  if (forward) return std::max(ed.caret, ed.anchor);
  return std::min(ed.caret, ed.anchor);
}

// Move the `forward` end of the selection to `pos`.
void place(Editor& ed, size_t pos, bool forward, bool extend, bool keep_goal) {
  if (!extend) {
    ed.anchor = pos;
    ed.caret = pos;
    ed.reveal_caret = true;
    if (!keep_goal) ed.goal_x.reset();
    return;
  }
  size_t other = forward ? std::min(ed.caret, ed.anchor) : std::max(ed.caret, ed.anchor);
  ed.anchor = other;
  ed.caret = pos;
  ed.reveal_caret = true;
  if (!keep_goal) ed.goal_x.reset();
}

void move_horizontal(Editor& ed, const Document& doc, bool forward, bool extend, bool word) {
  if (!extend && ed.has_selection()) {
    Range sel = ed.selection();
    ed.set_caret(forward ? sel.end : sel.start, false);
    return;
  }
  if (auto to = ed.table_horizontal(doc, forward, word)) {
    place(ed, *to, forward, extend, false);
    return;
  }
  size_t from = moving_end(ed, forward);
  size_t to;
  if (word) {
    to = next_word(doc.buffer, from, forward);
  } else if (forward) {
    to = next_visible(ed, doc, from);
  } else {
    to = prev_visible(ed, doc, from);
  }
  place(ed, to, forward, extend, false);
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

// Start or end of the display row (of the document row with the command key).
void line_edge(Editor& ed, const Document& doc, bool end, bool extend, bool whole) {
  if (whole) {
    place(ed, end ? doc.len() : 0, end, extend, false);
    return;
  }
  if (auto pos = ed.table_line_edge(end)) {
    place(ed, *pos, end, extend, false);
    return;
  }
  const DrawnRow* d = ed.caret_row();
  if (!d) return;
  const RowLayout& layout = d->layout;
  if (layout.lines.empty()) return;
  size_t c = layout.doc_to_char(ed.caret);
  size_t line_i = layout.char_pos(c).line;
  if (line_i >= layout.lines.size()) line_i = layout.lines.size() - 1;
  const LaidLine& ln = layout.lines[line_i];
  size_t target = end ? ln.char_end : ln.char_start;
  place(ed, layout.char_to_doc(target), end, extend, false);
}

// The offset at horizontal position `x` in `row`: on its last text
// line when coming from below (`dir < 0`), else on its first.
size_t offset_in_row(Editor& ed, Document& doc, const WidgetServices& services, size_t row, float x, int dir) {
  const Row& r = ed.rows.rows[row];
  size_t top = ed.rows.top_of_row(row);
  auto layout_res = ed.layout_any_row(doc, services, row);
  float x_row = std::get<0>(layout_res);
  const RowLayout& layout = std::get<2>(layout_res);
  if (layout.table) {
    const TableGrid* grid = layout.table.get();
    float xx = x - x_row;
    float yy = dir < 0 ? grid->height - grid->line : grid->line;
    auto hit = grid->segment_near(xx, yy);
    if (hit && hit->segment) {
      const Segment* seg = hit->segment;
      float local_x = xx - seg->origin_x;
      float local_y = dir < 0 ? seg->layout.height : 0.0f;
      return seg->layout.char_to_doc(seg->layout.char_at(local_x, local_y));
    }
    return layout.start;
  }
  if ((r.kind == RowKind::Math || r.kind == RowKind::Images || r.kind == RowKind::Rule) && layout.text.empty()) {
    return widget_caret(doc.structure.tops[top], static_cast<size_t>(r.el), doc.buffer, dir < 0);
  }
  if (layout.text.empty() || layout.lines.empty()) return layout.start;
  size_t index = dir < 0 ? layout.lines.size() - 1 : 0;
  size_t start = line_char_start(layout, index);
  size_t ch = line_char_at(layout, index, x - x_row);
  return layout.char_to_doc(start + ch);
}

void move_vertical(Editor& ed, Document& doc, const WidgetServices& services, int dir, bool extend) {
  const DrawnRow* d = ed.caret_row();
  if (!d) return;
  float x = ed.goal_x ? *ed.goal_x : d->x + d->layout.caret_pos(ed.caret).x;
  if (d->layout.table) {
    ed.goal_x = x;
    if (auto pos = ed.table_vertical(dir > 0)) {
      place(ed, *pos, dir > 0, extend, true);
    }
    return;
  }
  size_t c = d->layout.doc_to_char(ed.caret);
  size_t cur_line = d->layout.char_pos(c).line;
  long long target = static_cast<long long>(cur_line) + static_cast<long long>(dir);
  std::optional<size_t> within;
  if (target >= 0 && static_cast<size_t>(target) < d->layout.lines.size()) {
    size_t idx = static_cast<size_t>(target);
    size_t start = line_char_start(d->layout, idx);
    size_t ch = line_char_at(d->layout, idx, x - d->x);
    within = d->layout.char_to_doc(start + ch);
  }
  size_t row = d->row;
  ed.goal_x = x;
  size_t pos;
  if (within) {
    pos = *within;
  } else {
    // The neighbouring document row.
    long long index = static_cast<long long>(row) + static_cast<long long>(dir);
    pos = dir < 0 ? 0 : doc.len();
    if (index >= 0 && static_cast<size_t>(index) < ed.rows.len()) {
      pos = offset_in_row(ed, doc, services, static_cast<size_t>(index), x, dir);
    }
  }
  place(ed, pos, dir > 0, extend, true);
}

void page(Editor& ed, Document& doc, const WidgetServices& services, int dir, bool extend) {
  const DrawnRow* d = ed.caret_row();
  if (!d) return;
  const Style& style = *services.style;
  float x = ed.goal_x ? *ed.goal_x : d->x + d->layout.caret_pos(ed.caret).x;
  float step = std::max(0.0f, ed.viewport - 2.0f * style.line_height);
  float caret_y = d->y + d->layout.caret_pos(ed.caret).y_top;
  float y = std::max(0.0f, caret_y - static_cast<float>(dir) * step);
  ed.goal_x = x;
  size_t row = ed.rows.row_at_y(y - top_pad(style)).first;
  size_t pos = offset_in_row(ed, doc, services, row, x, dir);
  place(ed, pos, dir > 0, extend, true);
  ed.scroll = std::max(0.0f, ed.scroll - static_cast<float>(dir) * step);
  ed.target = ed.scroll;
}

}  // namespace

// ----- keyboard / IME ------------------------------------------------------

Outcome Editor::key_press(Document& doc, const WidgetServices& services, const KeyPress& keypress) {
  Outcome out;
  bool released = this->key(doc, services, keypress, out);
  if (released) out.release_focus = true;
  return out;
}

Outcome Editor::text_event(Document& doc, const Style& style, std::string_view text, bool command_down,
                           bool alt_down) {
  Outcome out;
  bool control = false;
  size_t i = 0;
  while (i < text.size()) {
    char32_t c = 0;
    size_t n = core::utf8_decode(text, i, c);
    if (n == 0) break;
    if (is_control_cp(c)) {
      control = true;
      break;
    }
    i += n;
  }
  if (text.empty() || control || (command_down && !alt_down)) return out;
  if (text == "\n" || text == "\r" || text == "\t") return out;
  type_text(doc, style, text);
  out.changed = true;
  return out;
}

bool Editor::ime_event(Document& doc, const Style& style, const ImeEvent& event) {
  switch (event.kind) {
    case ImeKind::Enabled:
      ime_active = true;
      return false;
    case ImeKind::Preedit:
      preedit = event.text;
      return false;
    case ImeKind::Commit: {
      ime_active = false;
      preedit.clear();
      bool ok = !event.text.empty() && event.text != "\n" && event.text != "\r";
      if (ok) type_text(doc, style, event.text);
      return ok;
    }
    case ImeKind::Disabled:
      ime_active = false;
      preedit.clear();
      return false;
  }
  return false;
}

// ----- editing ------------------------------------------------------------

size_t Editor::replace_ranges(Document& doc, const Style& style,
                              const std::vector<std::pair<Range, std::string>>& ops) {
  size_t count = ops.size();
  std::vector<Document::Op> doc_ops;
  doc_ops.reserve(ops.size());
  for (const auto& op : ops) {
    doc_ops.push_back(Document::Op{{op.first.start, op.first.end}, op.second});
  }
  Range range = with_edit(doc, style, [&](Document& d) {
    auto p = d.edit_ops(std::move(doc_ops), 0);
    return Range(p.first, p.second);
  });
  after_edit(range.start);
  return count;
}

void Editor::edit_outside(Document& doc, const Style& style, Range range, std::string_view text) {
  size_t len = doc.len();
  size_t anchor = std::min(this->anchor, len);
  size_t caret = std::min(this->caret, len);
  doc.break_merge();
  Range new_range = with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(range.start, range.end, text);
    return Range(p.first, p.second);
  });
  long long shift = static_cast<long long>(new_range.len()) -
                    static_cast<long long>(range.end >= range.start ? range.end - range.start : 0);
  auto along = [&](size_t at) -> size_t {
    if (at >= range.end) {
      long long v = static_cast<long long>(at) + shift;
      return v > 0 ? static_cast<size_t>(v) : 0;
    }
    if (at > range.start) return new_range.start;
    return at;
  };
  this->anchor = along(anchor);
  this->caret = along(caret);
}

Range Editor::with_edit(Document& doc, const Style& style, const std::function<Range(Document&)>& edit) {
  auto before = scroll_anchor(doc, style);
  Range range = edit(doc);
  resync(doc, style, before);
  return range;
}

void Editor::after_edit(size_t caret) {
  this->caret = caret;
  this->anchor = caret;
  this->reveal_caret = true;
  this->goal_x.reset();
}

void Editor::type_text(Document& doc, const Style& style, std::string_view text) {
  if (table_type(doc, style, text)) return;
  // Brackets and quotes come in pairs.
  std::vector<char32_t> chars = core::utf8_chars(text);
  if (chars.size() == 1) {
    char32_t c = chars[0];
    if ((closer_of(c).has_value() || opener_of(c).has_value()) && typed_pair(*this, doc, style, c)) {
      return;
    }
  }
  Range selection = this->selection();
  Range range = with_edit(doc, style, [&](Document& d) {
    auto p = d.type_text(selection.start, selection.end, text, TYPING);
    return Range(p.first, p.second);
  });
  after_edit(range.end);
}

std::optional<std::string> Editor::selected_text(const Document& doc) const {
  if (!has_selection()) return std::nullopt;
  Range sel = selection();
  return doc.text(sel.start, sel.end);
}

std::optional<std::string> Editor::copy(const Document& doc) const {
  auto text = selected_text(doc);
  if (!text || text->empty()) return std::nullopt;
  return text;
}

std::optional<std::string> Editor::cut(Document& doc, const Style& style) {
  auto text = copy(doc);
  if (!text) return std::nullopt;
  delete_selection(*this, doc, style);
  return text;
}

void Editor::paste(Document& doc, const Style& style, std::string_view text) {
  if (text.empty()) return;
  type_text(doc, style, text);
  doc.break_merge();
}

void Editor::select_all(const Document& doc) { select(Range(0, doc.len())); }

void Editor::undo(Document& doc, const Style& style, bool redo) {
  auto before = scroll_anchor(doc, style);
  std::optional<core::Jump> jump = redo ? doc.redo() : doc.undo();
  resync(doc, style, before);
  if (jump) set_caret(jump->caret, false);
}

std::optional<Where> Editor::where_caret(const Document& doc) const {
  uint32_t line = static_cast<uint32_t>(doc.buffer.line_of_offset(std::min(caret, doc.len())));
  int row_i = rows.row_at_line(doc.structure, line);
  if (row_i < 0) return std::nullopt;
  size_t row = static_cast<size_t>(row_i);
  if (row >= rows.rows.size()) return std::nullopt;
  const Row& r = rows.rows[row];
  Where w;
  w.row = row;
  w.kind = r.kind;
  w.line = line - doc.structure.tops[rows.top_of_row(row)].lines.start;
  return w;
}

// ----- the key itself -----------------------------------------------------

bool Editor::key(Document& doc, const WidgetServices& services, const KeyPress& k, Outcome& out) {
  const Style& style = *services.style;
  bool shift = k.shift;
  bool alt = k.alt;
  bool command = k.command();
  switch (k.code) {
    case KeyCode::Escape:
      out.release_focus = true;
      return true;
    case KeyCode::F10:
      // Shift+F10 opens the context menu under the caret.
      if (shift) {
        if (auto at = context_menu_pos()) {
          ClickEvent ev;
          ev.kind = ClickEvent::Kind::ContextMenu;
          ev.x = at->first;
          ev.y = at->second;
          out.clicks.push_back(std::move(ev));
        }
      }
      break;
    case KeyCode::Enter:
      enter(*this, doc, style, shift);
      out.changed = true;
      break;
    case KeyCode::Tab:
      tab(*this, doc, style, shift);
      out.changed = true;
      break;
    case KeyCode::Backspace:
      backspace(*this, doc, style, command);
      out.changed = true;
      break;
    case KeyCode::Delete:
      delete_forward(*this, doc, style, command);
      out.changed = true;
      break;
    case KeyCode::Left:
      move_horizontal(*this, doc, false, shift, command);
      out.caret_moved = true;
      break;
    case KeyCode::Right:
      move_horizontal(*this, doc, true, shift, command);
      out.caret_moved = true;
      break;
    case KeyCode::Up:
      move_vertical(*this, doc, services, -1, shift);
      out.caret_moved = true;
      break;
    case KeyCode::Down:
      move_vertical(*this, doc, services, 1, shift);
      out.caret_moved = true;
      break;
    case KeyCode::Home:
      line_edge(*this, doc, false, shift, command);
      out.caret_moved = true;
      break;
    case KeyCode::End:
      line_edge(*this, doc, true, shift, command);
      out.caret_moved = true;
      break;
    case KeyCode::PageUp:
      page(*this, doc, services, -1, shift);
      out.caret_moved = true;
      break;
    case KeyCode::PageDown:
      page(*this, doc, services, 1, shift);
      out.caret_moved = true;
      break;
    case KeyCode::F3:
      out.request = shift ? Request::FindPrev : Request::FindNext;
      break;
    case KeyCode::Char:
      if (k.ch == 'A' && command) {
        select_all(doc);
      } else if (k.ch == 'Z' && command) {
        undo(doc, style, shift);
        out.changed = true;
      } else if (k.ch == 'Y' && command) {
        undo(doc, style, true);
        out.changed = true;
      } else if (k.ch == 'S' && command) {
        out.request = Request::Save;
      } else if (k.ch == 'F' && command && alt) {
        out.changed = insert_footnote(doc, style);
      } else if (k.ch == 'F' && command) {
        out.request = Request::Find;
      } else if (k.ch == 'B' && command) {
        out.changed = toggle_format(*this, doc, style, core::format::Format::Bold);
      } else if (k.ch == 'I' && command) {
        out.changed = toggle_format(*this, doc, style, core::format::Format::Italic);
      } else if (k.ch == 'K' && command && !shift) {
        out.changed = toggle_format(*this, doc, style, core::format::Format::Link);
      } else if (k.ch == '0' && command) {
        out.changed = toggle_block(doc, style, Block::paragraph());
      } else if (k.ch == '1' && command) {
        out.changed = toggle_block(doc, style, Block::heading(1));
      } else if (k.ch == '2' && command) {
        out.changed = toggle_block(doc, style, Block::heading(2));
      } else if (k.ch == '3' && command) {
        out.changed = toggle_block(doc, style, Block::heading(3));
      } else if (k.ch == '4' && command) {
        out.changed = toggle_block(doc, style, Block::heading(4));
      } else if (k.ch == '5' && command) {
        out.changed = toggle_block(doc, style, Block::heading(5));
      } else if (k.ch == '6' && command) {
        out.changed = toggle_block(doc, style, Block::heading(6));
      } else if (k.ch == 'Q' && command && shift) {
        out.changed = toggle_block(doc, style, Block::quote());
      } else if (k.ch == '7' && command && shift) {
        out.changed = toggle_block(doc, style, Block::numbered());
      } else if (k.ch == '8' && command && shift) {
        out.changed = toggle_block(doc, style, Block::bullet());
      } else if (k.ch == 'K' && command && shift) {
        out.changed = toggle_block(doc, style, Block::code());
      } else if (k.ch == 'U' && command) {
        out.changed = toggle_format(*this, doc, style, core::format::Format::Underline);
      } else if (k.ch == 'X' && command && shift) {
        out.changed = toggle_format(*this, doc, style, core::format::Format::Strikethrough);
      } else if (k.ch == '`' && command && shift) {
        out.changed = toggle_format(*this, doc, style, core::format::Format::Code);
      }
      break;
  }
  return false;
}

}  // namespace macabea::app
