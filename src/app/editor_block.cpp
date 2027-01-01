// Block commands: turn the block at the caret into a heading, a list item,
// a quote, a code block, or back into a paragraph, written the way the
// document's language writes it.
//
// A command rewrites the top-level block the caret is in, replacing the one
// element the caret is in and keeping every other line as it is. The blank
// lines around the changed element are adjusted so that it keeps its place
// as a block of its own: an item joins the list next to it, anything else
// stays a blank line away from a list.
#include "app/editor.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/buffer.h"
#include "core/model.h"
#include "core/textutil.h"

namespace macabea::app {
namespace {

using core::DocLang;
using core::Element;
using core::LineRange;
using core::Marker;
using core::Structure;
using core::TextBuffer;
using core::TextEl;
using core::TextKind;
using core::TopBlock;
using core::TopKind;

// Unicode White_Space.
bool is_unicode_whitespace(char32_t c) {
  return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
         (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
         c == 0x205F || c == 0x3000;
}

// Trim Unicode whitespace on both ends.
std::string_view trim_ws(std::string_view s) {
  size_t a = 0;
  while (a < s.size()) {
    char32_t c = 0;
    size_t n = core::utf8_decode(s, a, c);
    if (n == 0 || !is_unicode_whitespace(c)) break;
    a += n;
  }
  size_t b = s.size();
  while (b > a) {
    size_t p = core::utf8_prev_boundary(s, b);
    char32_t c = 0;
    core::utf8_decode(s, p, c);
    if (!is_unicode_whitespace(c)) break;
    b = p;
  }
  return s.substr(a, b - a);
}

// Trim Unicode whitespace at the end.
std::string_view trim_end_ws(std::string_view s) {
  size_t b = s.size();
  while (b > 0) {
    size_t p = core::utf8_prev_boundary(s, b);
    char32_t c = 0;
    core::utf8_decode(s, p, c);
    if (!is_unicode_whitespace(c)) break;
    b = p;
  }
  return s.substr(0, b);
}

std::string join_lines(const std::vector<std::string>& lines) {
  std::string out;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i > 0) out.push_back('\n');
    out += lines[i];
  }
  return out;
}

// What the element the caret is in is now.
struct Current {
  enum class Kind : uint8_t { Paragraph, Heading, Quote, Bullet, Numbered, Code, Other };
  Kind kind = Kind::Paragraph;
  uint8_t level = 1;
  static Current paragraph() { return {Kind::Paragraph, 1}; }
  static Current heading(uint8_t n) { return {Kind::Heading, n}; }
  static Current quote() { return {Kind::Quote, 1}; }
  static Current bullet() { return {Kind::Bullet, 1}; }
  static Current numbered() { return {Kind::Numbered, 1}; }
  static Current code() { return {Kind::Code, 1}; }
  static Current other() { return {Kind::Other, 1}; }
  bool list() const { return kind == Kind::Bullet || kind == Kind::Numbered; }
  bool operator==(const Current&) const = default;
};

Current current_of(const Element& el, const Structure& st) {
  if (el.code_el()) return Current::code();
  if (const TextEl* t = el.text_el()) {
    switch (t->kind.tag) {
      case TextKind::Tag::Heading:
        return Current::heading(t->kind.level);
      case TextKind::Tag::HeadingRest:
        return Current::heading(st.heading_level(t->kind.style));
      case TextKind::Tag::Title:
        return Current::heading(0);
      case TextKind::Tag::ListItem:
        if (el.marker && (el.marker->kind == Marker::Kind::Number || el.marker->kind == Marker::Kind::Text))
          return Current::numbered();
        return Current::bullet();
      default:
        if (el.quote > 0) return Current::quote();
        return Current::paragraph();
    }
  }
  return Current::other();
}

// A line of an element as the view shows it: its line, its text without the
// markup the view hides, and where in the source line that text begins.
struct Shown {
  uint32_t line = 0;
  std::string text;
  size_t from = 0;
};

// The lines of a text element as shown: lines hidden entirely (fences,
// adornments) drop out.
std::vector<Shown> shown(const TextBuffer& buf, uint32_t top, const Element& el) {
  std::vector<Shown> out;
  uint32_t count = el.lines.len();
  for (uint32_t i = 0; i < count; ++i) {
    std::string_view line = buf.line_text(size_t(top + el.lines.start + i));
    size_t hs = i < el.hidden_start.size() ? size_t(el.hidden_start[i]) : 0;
    size_t he = i < el.hidden_end.size() ? size_t(el.hidden_end[i]) : 0;
    if (hs >= line.size()) continue;
    size_t trimmed_end = line.size() > he ? line.size() - he : 0;
    size_t end = std::max(trimmed_end, hs);
    std::string_view visible = line.substr(hs, end - hs);
    size_t lead = 0;
    while (lead < visible.size() && (visible[lead] == ' ' || visible[lead] == '\t' || visible[lead] == '\r'))
      ++lead;
    Shown s;
    s.line = top + el.lines.start + i;
    s.text = std::string(core::trim(visible));
    s.from = hs + lead;
    out.push_back(std::move(s));
  }
  return out;
}

// The lines of a code element, without the indentation of the block.
// content counts from the top block, like Element::lines.
std::vector<Shown> code_lines(const TextBuffer& buf, uint32_t top, LineRange content) {
  size_t count = content.len();
  std::vector<std::string> raw;
  raw.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    raw.emplace_back(buf.line_text(size_t(top + content.start + i)));
  }
  size_t indent = 0;
  bool any = false;
  for (const std::string& l : raw) {
    if (trim_ws(l).empty()) continue;
    size_t lead = 0;
    while (lead < l.size() && (l[lead] == ' ' || l[lead] == '\t')) ++lead;
    if (!any || lead < indent) indent = lead;
    any = true;
  }
  if (!any) indent = 0;
  std::vector<Shown> out;
  out.reserve(count);
  for (size_t i = 0; i < raw.size(); ++i) {
    const std::string& l = raw[i];
    size_t from = std::min(indent, l.size());
    std::string_view rest(l);
    rest = rest.substr(from);
    Shown s;
    s.line = top + content.start + static_cast<uint32_t>(i);
    s.text = std::string(trim_end_ws(rest));
    s.from = from;
    out.push_back(std::move(s));
  }
  return out;
}

// Where off is among the shown lines: the line, and the bytes before it in
// that line. An offset on a line that is not shown (a title's underline) is
// at the end of the line above.
std::pair<size_t, size_t> place(const TextBuffer& buf, const std::vector<Shown>& shown_lines, size_t off) {
  off = std::min(off, buf.len());
  uint32_t line = static_cast<uint32_t>(buf.line_of_offset(off));
  size_t i = 0;
  for (size_t k = shown_lines.size(); k > 0; --k) {
    if (shown_lines[k - 1].line <= line) {
      i = k - 1;
      break;
    }
  }
  if (i >= shown_lines.size()) return {0, 0};
  const Shown& s = shown_lines[i];
  size_t col = s.text.size();
  if (s.line == line) {
    size_t in_line = off - buf.line_start(size_t(line));
    size_t sub = in_line > s.from ? in_line - s.from : 0;
    col = std::min(sub, s.text.size());
  }
  return {i, col};
}

// A block written around its text.
struct Written {
  // The lines of the block, quote prefixes included.
  std::vector<std::string> lines;
  // For each line of the text as shown: the line of lines its text begins
  // on, and the bytes before it there. A heading is one line: its text is the
  // shown lines joined with single spaces, and the place of each is given in
  // that.
  std::vector<std::pair<size_t, size_t>> at;

  // The offset of column col of shown line i in lines joined with newlines.
  size_t offset(std::pair<size_t, size_t> pos) const {
    size_t i = at.empty() ? 0 : std::min(pos.first, at.size() - 1);
    if (i >= at.size()) return 0;
    size_t line = at[i].first;
    size_t markup = at[i].second;
    size_t before = 0;
    for (size_t k = 0; k < line && k < lines.size(); ++k) before += lines[k].size() + 1;
    size_t max_pos = before + (line < lines.size() ? lines[line].size() : 0);
    return std::min(before + markup + pos.second, max_pos);
  }
};

// The reST adornment characters for levels the document has not used yet.
constexpr char32_t REST_ADORNMENT[6] = {U'=', U'-', U'~', U'^', U'"', U'\''};

// The Scribble section command of a level.
std::optional<std::string> scribble_command(uint8_t level) {
  switch (level) {
    case 0: return std::string("@title");
    case 1: return std::string("@section");
    case 2: return std::string("@subsection");
    case 3: return std::string("@subsubsection");
    case 4: return std::string("@paragraph");
    case 5: return std::string("@subparagraph");
    default: return std::nullopt;
  }
}

// Write target around the shown lines. current is what the block was, quote
// the depth of the quote it sits in, number the marker of the numbered item
// (2. , 2) ), frame the indentation of the admonition box it is in.
std::optional<Written> write(DocLang lang, Current current, Current target,
                             const std::vector<std::string>& lines_in, const Structure& st,
                             const std::string& number, uint8_t quote, size_t frame) {
  std::vector<std::string> lines = lines_in.empty() ? std::vector<std::string>{std::string()} : lines_in;
  // A title is one line.
  auto one = [&lines]() {
    std::string joined_text;
    bool first_item = true;
    for (const std::string& l : lines) {
      std::string_view t = trim_ws(l);
      if (t.empty()) continue;
      if (!first_item) joined_text.push_back(' ');
      joined_text.append(t.data(), t.size());
      first_item = false;
    }
    return joined_text;
  };
  // The lines of the block; the one the text starts on; whether the text
  // was joined into one title; and the bytes of markup before the text on
  // each line.
  std::vector<std::string> out;
  size_t first = 0;
  bool joined = false;
  std::vector<size_t> marks;
  using K = Current::Kind;
  if (target.kind == K::Paragraph) {
    size_t n = lines.size();
    out = lines;
    first = 0;
    joined = false;
    marks.assign(n, 0);
  } else if (target.kind == K::Heading && lang == DocLang::Markdown) {
    size_t level = std::clamp<size_t>(size_t(target.level), 1, 6);
    std::string hashes(level, '#');
    out = {hashes + " " + one()};
    first = 0;
    joined = true;
    marks = {hashes.size() + 1};
  } else if (target.kind == K::Heading && lang == DocLang::Rest) {
    std::string title = one();
    size_t level = target.level > 1 ? size_t(target.level) - 1 : 0;
    char32_t c = U'=';
    bool over = false;
    if (level < st.heading_styles.size()) {
      uint16_t s = st.heading_styles[level];
      c = char32_t(s & 0xff);
      over = (s & 0x100) != 0;
    } else {
      c = REST_ADORNMENT[std::min<size_t>(level, 5)];
    }
    size_t width = 0;
    for (size_t p = 0; p < title.size();) {
      char32_t ch = 0;
      size_t n = core::utf8_decode(title, p, ch);
      if (n == 0) break;
      p += n;
      width += core::is_cjk(ch) ? 2 : 1;
    }
    std::string unit = core::utf8_from_cp(c);
    std::string bar;
    size_t count = std::max<size_t>(width, 1);
    for (size_t k = 0; k < count; ++k) bar += unit;
    if (over) {
      out = {bar, title, bar};
      first = 1;
      joined = true;
      marks.assign(3, 0);
    } else {
      out = {title, bar};
      first = 0;
      joined = true;
      marks.assign(2, 0);
    }
  } else if (target.kind == K::Heading && lang == DocLang::Scribble) {
    std::optional<std::string> command = scribble_command(target.level);
    if (!command) return std::nullopt;
    size_t at = command->size() + 1;
    out = {*command + "{" + one() + "}"};
    first = 0;
    joined = true;
    marks = {at};
  } else if (target.kind == K::Heading && lang == DocLang::AsciiDoc) {
    size_t n = std::min<size_t>(size_t(target.level), 5) + 1;
    std::string eq(n, '=');
    out = {eq + " " + one()};
    first = 0;
    joined = true;
    marks = {eq.size() + 1};
  } else if (lang == DocLang::AsciiDoc && target.kind == K::Quote) {
    // [quote] above the block, a line of its own.
    out = {"[quote]"};
    out.insert(out.end(), lines.begin(), lines.end());
    first = 1;
    joined = false;
    marks.assign(lines.size() + 1, 0);
  } else if (target.kind == K::Quote) {
    size_t n = lines.size();
    out = lines;
    first = 0;
    joined = false;
    marks.assign(n, 0);
  } else if ((lang == DocLang::Markdown || lang == DocLang::Rest) && target.kind == K::Bullet) {
    out = {"- " + lines[0]};
    for (size_t i = 1; i < lines.size(); ++i) out.push_back(lines[i].empty() ? std::string() : "  " + lines[i]);
    first = 0;
    joined = false;
    marks.assign(lines.size(), 2);
  } else if (lang == DocLang::AsciiDoc && target.kind == K::Bullet) {
    out = {"* " + lines[0]};
    for (size_t i = 1; i < lines.size(); ++i) out.push_back(lines[i].empty() ? std::string() : "  " + lines[i]);
    first = 0;
    joined = false;
    marks.assign(lines.size(), 2);
  } else if (lang == DocLang::AsciiDoc && target.kind == K::Numbered) {
    out = {". " + lines[0]};
    for (size_t i = 1; i < lines.size(); ++i) out.push_back(lines[i].empty() ? std::string() : "  " + lines[i]);
    first = 0;
    joined = false;
    marks.assign(lines.size(), 2);
  } else if (lang == DocLang::Markdown && target.kind == K::Numbered) {
    std::string indent(number.size(), ' ');
    out = {number + lines[0]};
    for (size_t i = 1; i < lines.size(); ++i)
      out.push_back(lines[i].empty() ? std::string() : indent + lines[i]);
    first = 0;
    joined = false;
    marks.assign(lines.size(), number.size());
  } else if (lang == DocLang::Rest && target.kind == K::Numbered) {
    out = {"#. " + lines[0]};
    for (size_t i = 1; i < lines.size(); ++i) out.push_back(lines[i].empty() ? std::string() : "  " + lines[i]);
    first = 0;
    joined = false;
    marks.assign(lines.size(), 2);
    marks[0] = 3;
  } else if (lang == DocLang::Markdown && target.kind == K::Code) {
    out = {"```"};
    out.insert(out.end(), lines.begin(), lines.end());
    out.push_back("```");
    first = 1;
    joined = false;
    marks.assign(lines.size() + 2, 0);
  } else if (lang == DocLang::Rest && target.kind == K::Code) {
    out = {".. code-block:: text", ""};
    for (const std::string& l : lines) out.push_back("    " + l);
    first = 2;
    joined = false;
    marks.assign(lines.size() + 2, 0);
    for (size_t i = 2; i < marks.size(); ++i) marks[i] = 4;
  } else if (lang == DocLang::AsciiDoc && target.kind == K::Code) {
    out = {"----"};
    out.insert(out.end(), lines.begin(), lines.end());
    out.push_back("----");
    first = 1;
    joined = false;
    marks.assign(lines.size() + 2, 0);
  } else {
    return std::nullopt;
  }
  // The quote the block sits in stays around it; a quote is one level
  // deeper than its surroundings, and turning a quote into a paragraph
  // takes the level off.
  size_t depth = 0;
  if (target == Current::quote()) {
    depth = std::max<size_t>(size_t(quote), 1);
  } else if (current == Current::quote() && target == Current::paragraph()) {
    depth = quote > 0 ? size_t(quote) - 1 : 0;
  } else {
    depth = size_t(quote);
  }
  std::string prefix;
  if (lang == DocLang::Markdown) {
    for (size_t k = 0; k < depth; ++k) prefix += "> ";
  } else if (lang == DocLang::AsciiDoc) {
    // AsciiDoc quotes with [quote] (above) or ____ lines, never by indenting.
  } else {
    for (size_t k = 0; k < depth; ++k) prefix += "  ";
  }
  // Inside an admonition box every line takes the indentation of its body
  // (an empty line needs none; a Markdown quote writes its empty lines as >).
  std::string base(frame, ' ');
  for (std::string& line : out) {
    if (line.empty()) {
      if (lang == DocLang::Markdown && depth > 0) line.assign(depth, '>');
      continue;
    }
    line = base + prefix + line;
  }
  // Where the text of each shown line begins.
  std::vector<std::pair<size_t, size_t>> at;
  at.reserve(lines.size());
  size_t in_title = 0;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (joined) {
      at.emplace_back(first, base.size() + prefix.size() + marks[first] + in_title);
    } else {
      at.emplace_back(first + i, base.size() + prefix.size() + marks[first + i]);
    }
    if (joined && !lines[i].empty()) in_title += lines[i].size() + 1;
  }
  return Written{std::move(out), std::move(at)};
}

// Where an element of the structure is: its top-level block and its index in it.
std::pair<size_t, size_t> locate(const Structure& st, const Element& el) {
  for (size_t t = 0; t < st.tops.size(); ++t) {
    const std::vector<Element>& els = st.tops[t].elements;
    for (size_t i = 0; i < els.size(); ++i) {
      if (&els[i] == &el) return {t, i};
    }
  }
  return {0, 0};
}

// The number of blank lines there should be between the changed element and
// a neighbour once the element is target.
size_t adjust(size_t blank, Current target, std::optional<Current> neighbour) {
  if (neighbour) {
    Current n = *neighbour;
    // An item joins the list of its kind next to it; a list of the other
    // kind stays apart.
    if (target.list() && n.list()) {
      return n == target ? 0 : std::max<size_t>(blank, 1);
    }
    // Anything that is not an item stays out of a list.
    if (n.list() && !target.list()) return std::max<size_t>(blank, 1);
    // A code block is set apart from anything next to it.
    if (target == Current::code()) return std::max<size_t>(blank, 1);
  }
  return blank;
}

// The block next to the changed element on one side: the element, the blank
// lines between, and whether the blank lines lie inside the changed
// element's own top-level block (inner). after looks forward.
std::tuple<const Element*, size_t, bool> neighbour(const Structure& st, size_t t, size_t el, bool after) {
  const TopBlock& top = st.tops[t];
  const Element* inner = nullptr;
  if (after) {
    if (el + 1 < top.elements.size()) inner = &top.elements[el + 1];
  } else if (el > 0 && el - 1 < top.elements.size()) {
    inner = &top.elements[el - 1];
  }
  if (inner) {
    uint8_t blank = after ? inner->gap_before : top.elements[el].gap_before;
    return {inner, size_t(blank), true};
  }
  // Outside the block: blank lines are top-level blocks of their own.
  size_t blank = 0;
  size_t j = t;
  while (after ? (j + 1 < st.tops.size()) : (j > 0)) {
    j = after ? j + 1 : j - 1;
    const TopBlock& other = st.tops[j];
    if (other.kind == TopKind::Gap || other.elements.empty()) {
      blank += other.lines.len();
      continue;
    }
    const Element* found = after ? &other.elements.front() : &other.elements.back();
    return {found, blank, false};
  }
  return {nullptr, blank, false};
}

}  // namespace

// ---------------------------------------------------------------------------
// Block

const std::vector<Block>& Block::all() {
  static const std::vector<Block> all_blocks = {paragraph(), heading(1), quote(), bullet(), numbered()};
  return all_blocks;
}

bool Block::supported(DocLang lang) const {
  switch (kind) {
    case Kind::Paragraph:
    case Kind::Heading:
      return true;
    case Kind::Quote:
    case Kind::Bullet:
    case Kind::Numbered:
    case Kind::Code:
      return lang != DocLang::Scribble;
  }
  return false;
}

namespace {

// Rewrite the document around its element el of top-level block t (or the
// empty line rel) so that the block is block instead: the document range to
// replace, the new text, and the selection afterwards.
std::optional<std::tuple<Range, std::string, Range>> convert(const Document& doc, size_t caret_at, size_t t,
                                                             uint32_t el, uint32_t rel, Block block) {
  if (!block.supported(doc.lang)) return std::nullopt;
  const Structure& st = doc.structure;
  if (t >= st.tops.size()) return std::nullopt;
  const TopBlock& top = st.tops[t];
  const TextBuffer& buf = doc.buffer;
  auto line_start = [&](size_t l) { return buf.line_start(l); };
  auto line_end = [&](size_t l) { return l >= buf.line_count() ? buf.len() : buf.line_start(l); };
  Range top_range{line_start(top.lines.start), line_end(size_t(top.lines.start) + top.lines.len())};

  auto target_of = [](Block b) {
    switch (b.kind) {
      case Block::Kind::Paragraph: return Current::paragraph();
      case Block::Kind::Heading: return Current::heading(b.level);
      case Block::Kind::Quote: return Current::quote();
      case Block::Kind::Bullet: return Current::bullet();
      case Block::Kind::Numbered: return Current::numbered();
      case Block::Kind::Code: return Current::code();
    }
    return Current::paragraph();
  };

  if (el == NO_EL) {
    // An empty line: the markup goes in and the caret sits after it.
    size_t line = size_t(top.lines.start) + rel;
    size_t start = line_start(line);
    Current target = target_of(block);
    if (target == Current::paragraph()) return std::nullopt;
    // A reST heading needs its title for the adornment: a placeholder goes
    // in, selected.
    const std::string placeholder_title = "Section";
    bool placeholder = doc.lang == DocLang::Rest && target.kind == Current::Kind::Heading;
    std::vector<std::string> lines;
    if (placeholder) lines.push_back(placeholder_title);
    // Inside a box (on a blank line between two of its paragraphs) the block
    // takes the indentation of the box's body.
    const Element* frame_el = nullptr;
    for (const Element& e : top.elements) {
      if (e.lines.start > rel) {
        frame_el = &e;
        break;
      }
    }
    if (!frame_el && !top.elements.empty()) frame_el = &top.elements.back();
    size_t frame = frame_el && frame_el->frame ? size_t(frame_el->frame->indent) : 0;
    std::optional<Written> written = write(doc.lang, Current::paragraph(), target, lines, st, "1. ", 0, frame);
    if (!written) return std::nullopt;
    size_t caret_in = written->offset({0, 0});
    // A list or a quote begun on the blank line between two paragraphs gets a
    // blank line after it: the next paragraph would else be swallowed by the
    // item (by the quote).
    std::string_view next = buf.line_text(line + 1);
    const char* trail = ((target.list() || target == Current::quote()) && !trim_ws(next).empty()) ? "\n" : "";
    std::pair<size_t, size_t> sel = placeholder ? std::make_pair(caret_in, caret_in + placeholder_title.size())
                                                : std::make_pair(caret_in, caret_in);
    std::string text = join_lines(written->lines) + trail;
    return std::make_tuple(Range{start, start}, text, Range{start + sel.first, start + sel.second});
  }
  size_t el_index = size_t(el);
  if (el_index >= top.elements.size()) return std::nullopt;
  const Element& element = top.elements[el_index];
  Current current = current_of(element, st);
  if (current.kind == Current::Kind::Other) return std::nullopt;
  Current target = target_of(block);
  if (current == target) {
    if (target == Current::paragraph()) return std::nullopt;
    target = Current::paragraph();
  }
  // The block's lines as shown, and where the caret is among them: the caret
  // stays with its text.
  std::vector<Shown> shown_lines;
  if (element.is_text()) {
    shown_lines = shown(buf, top.lines.start, element);
  } else if (const core::CodeEl* code = element.code_el()) {
    shown_lines = code_lines(buf, top.lines.start, code->content);
  } else {
    return std::nullopt;
  }
  std::vector<std::string> lines;
  lines.reserve(shown_lines.size());
  for (const Shown& s : shown_lines) lines.push_back(s.text);
  // What lies around the block, and the blank lines to leave there.
  auto [prev_el, blank_before, inner_before] = neighbour(st, t, el_index, false);
  auto [next_el, blank_after, inner_after] = neighbour(st, t, el_index, true);
  std::optional<Current> prev = prev_el ? std::optional<Current>(current_of(*prev_el, st)) : std::nullopt;
  std::optional<Current> next = next_el ? std::optional<Current>(current_of(*next_el, st)) : std::nullopt;
  // A numbered item continues the list before it: one more than the number
  // that item shows, written the way its marker is (2)  after 1) ).
  std::string number = "1. ";
  if (prev && prev->kind == Current::Kind::Numbered && prev_el && prev_el->marker &&
      prev_el->marker->kind == Marker::Kind::Number) {
    auto [pt, pi] = locate(st, *prev_el);
    std::string_view line = buf.line_text(size_t(st.tops[pt].lines.start + prev_el->lines.start));
    size_t h = prev_el->hidden_start.empty() ? 0 : size_t(prev_el->hidden_start.front());
    std::string_view head = h <= line.size() ? line.substr(0, h) : std::string_view{};
    number = renumber_marker(std::string(head), item_number(st, pt, pi) + 1);
  }
  size_t frame = element.frame ? size_t(element.frame->indent) : 0;
  std::optional<Written> written = write(doc.lang, current, target, lines, st, number, element.quote, frame);
  if (!written) return std::nullopt;
  std::string text = join_lines(written->lines);
  // An AsciiDoc quote block (____) loses its delimiters with its quote.
  std::vector<size_t> gone;
  if (doc.lang == DocLang::AsciiDoc && current == Current::quote() && target == Current::paragraph()) {
    auto delimiter = [&](const Element& e) {
      if (e.lines.len() != 1) return false;
      if (e.hidden_start.empty()) return false;
      std::string_view line = buf.line_text(size_t(top.lines.start + e.lines.start));
      if (size_t(e.hidden_start.front()) < line.size()) return false;
      return trim_ws(line) == "____";
    };
    if (el_index > 0 && delimiter(top.elements[el_index - 1])) gone.push_back(el_index - 1);
    if (el_index + 1 < top.elements.size() && delimiter(top.elements[el_index + 1])) gone.push_back(el_index + 1);
  }
  size_t caret_in = written->offset(place(buf, shown_lines, caret_at));
  // In Scribble a heading wraps its title in `@section{...}`. With the caret
  // inside the braces Enter would break the heading, so put it after the
  // closing brace, at the end of the heading line; from there Enter starts
  // the paragraph below. Other languages keep the caret with its text.
  if (target.kind == Current::Kind::Heading && doc.lang == DocLang::Scribble) caret_in = text.size();
  size_t before = adjust(blank_before, target, prev);
  size_t after = adjust(blank_after, target, next);
  // The line of a box takes the blank lines before its body in: the box's
  // first block needs none more.
  if (prev_el && prev_el->frame && prev_el->frame->top) before = blank_before;
  // Blank lines at the very start or end of the document stay as they are.
  if (!prev) before = blank_before;
  if (!next) after = blank_after;

  // The block itself, element by element, with the gaps next to the changed
  // element set as decided above.
  std::string out;
  size_t pos = top_range.start;
  std::optional<size_t> offset;
  for (size_t i = 0; i < top.elements.size(); ++i) {
    const Element& other = top.elements[i];
    size_t first = line_start(size_t(top.lines.start) + other.lines.start);
    size_t end = line_end(size_t(top.lines.start) + other.lines.start + other.lines.len());
    std::string gap(buf.slice(pos, first));
    if (i == el_index && inner_before) {
      gap.assign(before, '\n');
    } else if (i == el_index + 1 && inner_after) {
      gap.assign(after, '\n');
    }
    if (i == el_index) offset = out.size() + gap.size();
    out += gap;
    if (std::find(gone.begin(), gone.end(), i) != gone.end()) {
      pos = end;
      continue;
    }
    if (i == el_index) {
      out += text;
      std::string_view chunk = buf.slice(first, end);
      if (!chunk.empty() && chunk.back() == '\n') out.push_back('\n');
    } else {
      std::string_view chunk = buf.slice(first, end);
      if (!chunk.empty()) out.append(chunk.data(), chunk.size());
    }
    pos = end;
  }
  {
    std::string_view chunk = buf.slice(pos, top_range.end);
    if (!chunk.empty()) out.append(chunk.data(), chunk.size());
  }

  // Outside the block: the blank lines between it and the neighbouring block
  // are replaced when their number changes.
  Range range = top_range;
  std::string prefix;
  std::string suffix;
  bool last = el_index + 1 == top.elements.size();
  if (el_index == 0 && !inner_before && before != blank_before) {
    if (blank_before > 0) range.start = line_start(size_t(top.lines.start) > blank_before ? size_t(top.lines.start) - blank_before : 0);
    prefix.assign(before, '\n');
  }
  if (last && !inner_after && after != blank_after) {
    if (blank_after > 0) range.end = line_start(size_t(top.lines.start) + top.lines.len() + blank_after);
    suffix.assign(after, '\n');
  }
  if (!offset) return std::nullopt;
  size_t caret_result = range.start + prefix.size() + *offset + caret_in;
  std::string final_text = prefix + out + suffix;
  return std::make_tuple(range, final_text, Range{caret_result, caret_result});
}

}  // namespace

// ---------------------------------------------------------------------------
// Editor block commands

bool Editor::toggle_block(Document& doc, const Style& style, Block block) {
  std::optional<Where> w = where_caret(doc);
  if (!w) return false;
  if (w->row >= rows.rows.size()) return false;
  Row row = rows.rows[w->row];
  switch (w->kind) {
    case RowKind::Text:
    case RowKind::Blank:
    case RowKind::CodeLine:
    case RowKind::CodeHead:
    case RowKind::CodeTail:
    case RowKind::CodeGap:
      break;
    default:
      return false;
  }
  size_t t = rows.top_of_row(w->row);
  std::optional<std::tuple<Range, std::string, Range>> conv = convert(doc, caret, t, row.el, row.line, block);
  if (!conv) return false;
  Range range = std::get<0>(*conv);
  const std::string& text = std::get<1>(*conv);
  Range selection = std::get<2>(*conv);
  doc.break_merge();
  with_edit(doc, style, [&](Document& d) {
    auto p = d.edit(range.start, range.end, text);
    return Range{p.first, p.second};
  });
  after_edit(selection.end);
  anchor = selection.start;
  return true;
}

std::optional<Block> Editor::block_at_caret(const Document& doc) const {
  std::optional<Where> w = where_caret(doc);
  if (!w) return std::nullopt;
  if (w->row >= rows.rows.size()) return std::nullopt;
  Row row = rows.rows[w->row];
  if (row.el == NO_EL) return Block::paragraph();
  size_t ti = rows.top_of_row(w->row);
  if (ti >= doc.structure.tops.size()) return std::nullopt;
  const TopBlock& top = doc.structure.tops[ti];
  if (row.el >= top.elements.size()) return std::nullopt;
  Current c = current_of(top.elements[row.el], doc.structure);
  using K = Current::Kind;
  switch (c.kind) {
    case K::Paragraph:
    case K::Other:
      return Block::paragraph();
    case K::Heading:
      return Block::heading(c.level);
    case K::Quote:
      return Block::quote();
    case K::Bullet:
      return Block::bullet();
    case K::Numbered:
      return Block::numbered();
    case K::Code:
      return Block::code();
  }
  return std::nullopt;
}

}  // namespace macabea::app
