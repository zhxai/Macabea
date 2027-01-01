// Drawing and view bookkeeping for one editor: row layout, scrolling, hit
// testing and painting, using the FLTK primitives in gfx.h.
#include "app/editor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "app/fonts.h"
#include "app/gfx.h"
#include "app/layout.h"
#include "app/rows.h"
#include "app/style.h"
#include "app/table.h"
#include "app/theme.h"
#include "core/model.h"
#include "core/textutil.h"
#include "highlight/highlight.h"

namespace macabea::app {

namespace {

using core::CodeEl;
using core::CodeStyle;
using core::Element;
using core::FrameEdge;
using core::Marker;
using core::Structure;
using core::TextBuffer;
using core::TopBlock;

// ---------------------------------------------------------------------------
// Small text and layout helpers.

// Unicode White_Space.
bool is_ws_cp(char32_t c) {
  switch (c) {
    case ' ':
    case '\t':
    case '\n':
    case '\r':
    case 0x0B:
    case 0x0C:
    case 0x85:
    case 0xA0:
    case 0x1680:
    case 0x2028:
    case 0x2029:
    case 0x202F:
    case 0x205F:
    case 0x3000:
      return true;
    default:
      return c >= 0x2000 && c <= 0x200A;
  }
}

std::string_view trim_start_ws(std::string_view s) {
  size_t i = 0;
  while (i < s.size()) {
    char32_t cp = 0;
    size_t n = core::utf8_decode(s, i, cp);
    if (n == 0 || !is_ws_cp(cp)) break;
    i += n;
  }
  return s.substr(i);
}

std::string_view trim_end_ws(std::string_view s) {
  size_t end = 0;
  size_t i = 0;
  while (i < s.size()) {
    char32_t cp = 0;
    size_t n = core::utf8_decode(s, i, cp);
    if (n == 0) break;
    if (!is_ws_cp(cp)) end = i + n;
    i += n;
  }
  return s.substr(0, end);
}

std::string_view trim_ws(std::string_view s) { return trim_end_ws(trim_start_ws(s)); }

std::string trim_quotes(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == '"' || s[a] == '\'')) ++a;
  while (b > a && (s[b - 1] == '"' || s[b - 1] == '\'')) --b;
  return std::string(s.substr(a, b - a));
}

// The lines of text (terminator dropped; a trailing newline does not make a
// last empty line).
std::vector<std::string_view> split_lines(std::string_view text) {
  std::vector<std::string_view> out;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    size_t end = nl == std::string_view::npos ? text.size() : nl;
    std::string_view line = text.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    out.push_back(line);
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }
  return out;
}

std::string line_text(const TextBuffer& buf, uint32_t line) {
  if ((size_t)line < buf.line_count()) return std::string(buf.line_text((size_t)line));
  return {};
}

RectF frame_rect(const FrameArea& a) { return RectF::xywh(a.x, a.y, a.width, a.height); }

// Rows keeps its active widget as has_active/active_top/active_el; compare it
// with what active_widget() reports.
bool rows_active_is(const Rows& rows, const std::optional<std::pair<size_t, uint32_t>>& active) {
  if (!active) return !rows.has_active;
  return rows.has_active && rows.active_top == active->first && rows.active_el == active->second;
}

// ---------------------------------------------------------------------------
// AsciiDoc attribute scanning for the delimited-language edit. The parser's
// scan::attribute is file-local to asciidoc.cpp, so the needed part lives here.

struct AsciiAttr {
  std::vector<std::string> positional;
  std::vector<std::pair<std::string, std::string>> named;
  std::optional<std::string> anchor;

  bool is(std::string_view name) const {
    return !positional.empty() && core::iequals_ascii(positional[0], name);
  }
};

std::vector<std::string> split_attr_items(std::string_view text) {
  std::vector<std::string> out;
  size_t depth = 0;
  bool in_quote = false;
  char32_t quote = 0;
  size_t start = 0;
  size_t i = 0;
  while (i < text.size()) {
    char32_t c = 0;
    size_t n = core::utf8_decode(text, i, c);
    if (n == 0) break;
    if (in_quote) {
      if (c == quote) in_quote = false;
    } else if (c == '"' || c == '\'') {
      in_quote = true;
      quote = c;
    } else if (c == '[' || c == '{' || c == '(') {
      ++depth;
    } else if (c == ']' || c == '}' || c == ')') {
      if (depth > 0) --depth;
    } else if (c == ',' && depth == 0) {
      out.push_back(std::string(trim_ws(text.substr(start, i - start))));
      start = i + 1;
    }
    i += n;
  }
  out.push_back(std::string(trim_ws(text.substr(start))));
  return out;
}

std::optional<AsciiAttr> asciidoc_attribute(std::string_view line) {
  std::string_view t = trim_ws(line);
  if (t.size() < 2 || t.front() != '[' || t.back() != ']') return std::nullopt;
  std::string_view inner = t.substr(1, t.size() - 2);
  if (inner.empty()) return std::nullopt;
  AsciiAttr attr;
  if (t.size() >= 4 && t.substr(0, 2) == "[[" && t.substr(t.size() - 2) == "]]") {
    attr.anchor = std::string(trim_ws(inner.substr(1, inner.size() - 2)));
    return attr;
  }
  if (inner[0] == '#') {
    std::string_view id = inner.substr(1);
    if (!id.empty() && id.find(',') == std::string_view::npos) {
      size_t dot = id.find('.');
      attr.anchor = std::string(dot == std::string_view::npos ? id : id.substr(0, dot));
      return attr;
    }
  }
  int depth = 0;
  size_t i = 0;
  while (i < inner.size()) {
    char32_t c = 0;
    size_t n = core::utf8_decode(inner, i, c);
    if (n == 0) break;
    if (c == '[') ++depth;
    else if (c == ']') --depth;
    if (depth < 0) return std::nullopt;
    i += n;
  }
  if (depth != 0) return std::nullopt;
  for (const std::string& item : split_attr_items(inner)) {
    if (item.empty()) continue;
    size_t eq = item.find('=');
    if (eq != std::string::npos && eq > 0) {
      std::string_view iv(item);
      std::string_view name = iv.substr(0, eq);
      bool ok = true;
      size_t p = 0;
      while (p < name.size()) {
        char32_t c = 0;
        size_t n = core::utf8_decode(name, p, c);
        if (n == 0 || !(core::is_alphanumeric(c) || c == '_' || c == '-' || c == '.')) {
          ok = false;
          break;
        }
        p += n;
      }
      if (ok) {
        attr.named.emplace_back(core::to_ascii_lower(name), trim_quotes(iv.substr(eq + 1)));
        continue;
      }
    }
    attr.positional.push_back(trim_quotes(item));
  }
  return attr;
}

// Where a language goes in an AsciiDoc listing.
std::optional<std::pair<Range, std::string>> delimited_language(std::string_view text, std::string_view lang) {
  size_t at = 0;
  std::optional<std::pair<size_t, std::string_view>> first;
  for (std::string_view line : split_lines(text)) {
    auto attr = asciidoc_attribute(line);
    if (!attr) break;
    if (!first) first = std::make_pair(at, line);
    std::string_view t = trim_ws(line);
    std::string inside;
    if (t.size() >= 2) inside = core::to_ascii_lower(t.substr(1, t.size() - 2));
    if (inside == "source" || inside.rfind("source,", 0) == 0) {
      if (t.size() < 8) return std::nullopt;
      size_t lead = line.size() - trim_start_ws(line).size();
      size_t after = at + lead + 7;
      std::string_view tail = t.substr(7, t.size() - 8);
      size_t comma = tail.find(',');
      if (comma == std::string_view::npos) {
        if (lang.empty()) return std::nullopt;
        return std::make_pair(Range(after, after), "," + std::string(lang));
      }
      std::string_view rest = tail.substr(comma + 1);
      std::string_view rest_trim = trim_start_ws(rest);
      size_t spaces = rest.size() - rest_trim.size();
      size_t item_end = rest_trim.find(',');
      std::string_view item_raw = item_end == std::string_view::npos ? rest_trim : rest_trim.substr(0, item_end);
      std::string_view item = trim_end_ws(item_raw);
      size_t start = after + comma + 1 + spaces;
      size_t end = start + item.size();
      if (lang.empty()) {
        if (item.empty()) return std::nullopt;
        return std::make_pair(Range(after, end), std::string());
      }
      return std::make_pair(Range(start, end), std::string(lang));
    }
    at += line.size() + 1;
  }
  if (lang.empty()) return std::nullopt;
  std::string written = "[source," + std::string(lang) + "]";
  if (first) {
    auto attr = asciidoc_attribute(first->second);
    bool lone = attr && attr->positional.size() == 1 && attr->named.empty() && !attr->anchor.has_value() &&
                (attr->is("literal") || attr->is("listing"));
    if (lone) {
      std::string_view trimmed = trim_end_ws(first->second);
      return std::make_pair(Range(first->first, first->first + trimmed.size()), written);
    }
    return std::make_pair(Range(first->first, first->first), written + "\n");
  }
  return std::make_pair(Range(0, 0), written + "\n");
}

// The edit that writes lang into the opening of a code block. None for
// blocks that have no place for a language.
std::optional<std::pair<Range, std::string>> language_edit(const CodeEl& code, const std::string& text,
                                                            const std::string& lang_in) {
  std::string lang(trim_ws(lang_in));
  size_t first_end = text.find('\n');
  if (first_end == std::string::npos) first_end = text.size();
  std::string_view head(text.data(), first_end);
  switch (code.style.tag) {
    case CodeStyle::Tag::Fence: {
      char ch = (char)code.style.ch;
      size_t ws = 0;
      while (ws < head.size() && (head[ws] == ' ' || head[ws] == '\t')) ++ws;
      size_t run = 0;
      while (ws + run < head.size() && head[ws + run] == ch) ++run;
      std::string_view rest = head.substr(ws + run);
      size_t lead = 0;
      while (lead < rest.size() && rest[lead] == ' ') ++lead;
      size_t start = ws + run + lead;
      std::string_view value = rest.substr(lead);
      size_t len = 0;
      size_t i = 0;
      while (i < value.size()) {
        char32_t cp = 0;
        size_t n = core::utf8_decode(value, i, cp);
        if (n == 0 || is_ws_cp(cp)) break;
        len += 1;
        i += n;
      }
      return std::make_pair(Range(start, start + len), lang);
    }
    case CodeStyle::Tag::Directive: {
      size_t at = first_end + 1;
      std::vector<std::string_view> lines = split_lines(text);
      for (size_t li = 1; li < lines.size(); ++li) {
        std::string_view line = lines[li];
        std::string_view trimmed = trim_start_ws(line);
        constexpr std::string_view kLanguage = ":language:";
        if (trimmed.size() >= kLanguage.size() && trimmed.substr(0, kLanguage.size()) == kLanguage) {
          std::string_view rest = trimmed.substr(kLanguage.size());
          std::string_view value = trim_start_ws(rest);
          size_t start = at + (line.size() - trimmed.size()) + kLanguage.size() + (rest.size() - value.size());
          std::string_view vend = trim_end_ws(value);
          return std::make_pair(Range(start, start + vend.size()), lang);
        }
        if (trimmed.empty() || trimmed[0] != ':') break;
        at += line.size() + 1;
      }
      size_t colon = head.find("::");
      if (colon == std::string_view::npos) return std::nullopt;
      std::string_view rest = head.substr(colon + 2);
      size_t lead = 0;
      while (lead < rest.size() && rest[lead] == ' ') ++lead;
      size_t start = colon + 2 + lead;
      std::string_view value = rest.substr(lead);
      if (value.empty()) {
        return std::make_pair(Range(head.size(), head.size()), " " + lang);
      }
      size_t len = 0;
      size_t i = 0;
      while (i < value.size()) {
        char32_t cp = 0;
        size_t n = core::utf8_decode(value, i, cp);
        if (n == 0 || is_ws_cp(cp)) break;
        len += 1;
        i += n;
      }
      return std::make_pair(Range(start, start + len), lang);
    }
    case CodeStyle::Tag::Scribble: {
      size_t at = text.find("#:lang");
      if (at != std::string::npos) {
        size_t quote = text.find('"', at);
        if (quote == std::string::npos) return std::nullopt;
        size_t start = quote + 1;
        size_t close = text.find('"', start);
        size_t end = close == std::string::npos ? text.size() : close;
        return std::make_pair(Range(start, end), lang);
      }
      std::string option;
      bool has_bracket = text.find('[') != std::string::npos;
      if (!has_bracket) option.push_back('[');
      option += "#:lang \"";
      option += lang;
      option += "\" ";
      if (!has_bracket) option.push_back(']');
      size_t pos = text.find_first_of("[{");
      size_t insert_at = pos == std::string::npos ? 0 : pos;
      return std::make_pair(Range(insert_at, insert_at), option);
    }
    case CodeStyle::Tag::Delimited:
      return delimited_language(text, lang);
    case CodeStyle::Tag::Indented:
    case CodeStyle::Tag::Literal:
      return std::nullopt;
  }
  return std::nullopt;
}

// ---------------------------------------------------------------------------
// Row helpers.

struct Surround {
  size_t top = 0;
  uint8_t quote = 0;
  std::optional<FrameEdge> frame;
};

// What surrounds the row: its block, the quote level, and the admonition
// frame. A blank line takes the quote level of the quoted text before it in
// the block, and the frame of a box that continues after it.
std::optional<Surround> surrounds(const Rows& rows, const Structure& st, size_t row) {
  size_t top = rows.top_of_row(row);
  if (top >= st.tops.size()) return std::nullopt;
  auto element = [&](size_t r) -> std::optional<std::pair<uint8_t, std::optional<FrameEdge>>> {
    const Row& rw = rows.rows[r];
    if (rw.el == NO_EL) return std::nullopt;
    const auto& els = st.tops[top].elements;
    if (rw.el >= els.size()) return std::nullopt;
    return std::make_pair(els[rw.el].quote, els[rw.el].frame);
  };
  if (auto e = element(row)) return Surround{top, e->first, e->second};
  size_t before = row;
  std::optional<std::pair<uint8_t, std::optional<FrameEdge>>> previous;
  while (before > 0 && rows.top_of_row(before - 1) == top) {
    --before;
    if (auto found = element(before)) {
      previous = found;
      break;
    }
  }
  size_t after = row + 1;
  std::optional<std::pair<uint8_t, std::optional<FrameEdge>>> next;
  while (after < rows.len() && rows.top_of_row(after) == top) {
    if (auto found = element(after)) {
      next = found;
      break;
    }
    ++after;
  }
  if (!previous) return std::nullopt;
  uint8_t quote = previous->first;
  std::optional<FrameEdge> frame;
  if (previous->second && next && next->second && previous->second->kind == next->second->kind) {
    FrameEdge e = *previous->second;
    e.top = false;
    e.bottom = false;
    frame = e;
  }
  if (quote > 0 || frame.has_value()) return Surround{top, quote, frame};
  return std::nullopt;
}

// The element's lines as they are in the file, joined with newlines.
std::string raw_lines(const TopBlock& block, const Element& el, const TextBuffer& buf) {
  size_t base = (size_t)(block.lines.start + el.lines.start);
  std::string out;
  for (size_t i = 0; i < el.lines.len(); ++i) {
    if (i > 0) out.push_back('\n');
    out += line_text(buf, (uint32_t)(base + i));
  }
  return out;
}

// What remains of the element's lines when the hidden markup is taken off.
std::string visible_lines(const TopBlock& block, const Element& el, const TextBuffer& buf) {
  size_t base = (size_t)(block.lines.start + el.lines.start);
  std::string out;
  for (size_t i = 0; i < el.lines.len(); ++i) {
    size_t abs = base + i;
    if (abs >= buf.line_count()) break;
    std::string_view line = buf.line_text(abs);
    size_t hs = i < el.hidden_start.size() ? el.hidden_start[i] : 0;
    size_t he = i < el.hidden_end.size() ? el.hidden_end[i] : 0;
    size_t s = std::min(hs, line.size());
    size_t e = line.size() >= he ? line.size() - he : 0;
    std::string_view visible = s <= e ? line.substr(s, e - s) : std::string_view();
    if (!trim_ws(visible).empty()) {
      if (!out.empty()) out.push_back('\n');
      out += std::string(visible);
    }
  }
  return std::string(trim_ws(out));
}

// The object a formula or image element stands for, and the text that stands
// for it when it cannot be rendered.
std::pair<ObjKind, std::string> block_object(const TopBlock& block, const Element& el, const TextBuffer& buf) {
  ObjKind kind;
  if (const auto* images = std::get_if<core::ImagesEl>(&el.data)) {
    kind.type = ObjKind::Type::Images;
    kind.center = images->directive.has_value();
    std::string alt;
    for (size_t i = 0; i < images->items.size(); ++i) {
      const core::ImageItem& item = images->items[i];
      ImageSpec spec;
      spec.src = item.src;
      spec.alt = item.alt;
      spec.width = item.width;
      spec.scale = item.scale;
      kind.items.push_back(std::move(spec));
      if (i > 0) alt.push_back(' ');
      alt += item.alt;
    }
    return {kind, alt};
  }
  kind.type = ObjKind::Type::Math;
  kind.display = true;
  if (std::holds_alternative<core::MathEl>(el.data)) {
    return {kind, visible_lines(block, el, buf)};
  }
  return {kind, std::string()};
}

// The code block whose opening line is line: its element, the number of its
// first line in the document, and how many lines it has.
struct CodeAt {
  const CodeEl* code = nullptr;
  size_t first = 0;
  size_t lines = 0;
};

std::optional<CodeAt> code_at(const Document& doc, size_t line) {
  auto top = doc.structure.top_at_line((uint32_t)line);
  if (!top) return std::nullopt;
  if (*top >= doc.structure.tops.size()) return std::nullopt;
  const TopBlock& block = doc.structure.tops[*top];
  uint32_t rel = (uint32_t)line - block.lines.start;
  const Element* found = nullptr;
  for (const Element& e : block.elements) {
    if (e.lines.start <= rel && rel < e.lines.end) {
      found = &e;
      break;
    }
  }
  if (!found) return std::nullopt;
  const CodeEl* code = std::get_if<CodeEl>(&found->data);
  if (!code) return std::nullopt;
  CodeAt out;
  out.code = code;
  out.first = (size_t)(block.lines.start + found->lines.start);
  out.lines = (size_t)found->lines.len();
  return out;
}

// The marker an item is drawn with: its own, with the number it shows.
std::optional<Marker> shown_marker(const Structure& st, size_t top, size_t el) {
  if (top >= st.tops.size()) return std::nullopt;
  const auto& elements = st.tops[top].elements;
  if (el >= elements.size()) return std::nullopt;
  const auto& m = elements[el].marker;
  if (!m) return std::nullopt;
  if (m->kind == Marker::Kind::Number) return Marker::number_m(item_number(st, top, el));
  return *m;
}

// The marker of the list item an element continues.
std::optional<Marker> continued_marker(const Structure& st, size_t top, size_t el) {
  if (top >= st.tops.size()) return std::nullopt;
  const auto& items = st.tops[top].elements;
  if (el >= items.size()) return std::nullopt;
  if (items[el].marker.has_value() || items[el].indent_em <= 0.0f) return std::nullopt;
  float indent = items[el].indent_em;
  for (size_t i = el; i-- > 0;) {
    if (items[i].indent_em < indent) break;
    if (items[i].indent_em == indent && items[i].marker.has_value()) return shown_marker(st, top, i);
  }
  return std::nullopt;
}

// Width reserved for a list marker drawn in the gutter.
float marker_width(const Marker& marker, const Style& style) {
  float em = style.em();
  float chars = 0.0f;
  switch (marker.kind) {
    case Marker::Kind::Bullet:
      return 1.6f * em;
    case Marker::Kind::Number: {
      std::string s = std::to_string(marker.number) + ".";
      chars = float(s.size());
      break;
    }
    case Marker::Kind::Text:
      chars = float(core::utf8_count(marker.text));
      break;
  }
  return std::max(0.62f * em * chars + 0.5f * em, 1.6f * em);
}

// Where the text of an element starts, relative to the text column.
float indent_for(const Element& el, const std::optional<Marker>& marker, bool active, const Style& style) {
  float em = style.em();
  float x = el.indent_em * em;
  if (el.quote > 0) x += float(el.quote) * em;
  if (marker && !active) x += marker_width(*marker, style);
  return x;
}

}  // namespace

// ---------------------------------------------------------------------------
// Free helpers shared across editor modules (declared in editor.h).

float top_pad(const Style& style) { return style.em(); }

float scroll_limit(float total, float viewport, const Style& style) {
  return std::max(top_pad(style) + total + 2.0f * style.em() - viewport, 0.0f);
}

float note_height(const Style& style) { return std::round(style.code_size * 1.5f); }

std::optional<std::pair<size_t, uint32_t>> active_widget(const Structure& st, const TextBuffer& buf, size_t caret) {
  uint32_t line = (uint32_t)buf.line_of_offset(std::min(caret, buf.len()));
  auto top_opt = st.top_at_line(line);
  if (!top_opt) return std::nullopt;
  size_t top = *top_opt;
  if (top >= st.tops.size()) return std::nullopt;
  uint32_t rel = line - st.tops[top].lines.start;
  const auto& elements = st.tops[top].elements;
  size_t count = 0;
  while (count < elements.size() && elements[count].lines.start <= rel) ++count;
  if (count == 0) return std::nullopt;
  size_t index = count - 1;
  const Element& el = elements[index];
  bool widget = std::holds_alternative<core::MathEl>(el.data) ||
                std::holds_alternative<core::ImagesEl>(el.data) ||
                std::holds_alternative<core::RuleData>(el.data);
  if (el.lines.end > rel && widget) return std::make_pair(top, (uint32_t)index);
  return std::nullopt;
}

size_t widget_caret(const TopBlock& block, size_t el_index, const TextBuffer& buf, bool last) {
  if (el_index >= block.elements.size()) return 0;
  const Element& el = block.elements[el_index];
  size_t base = (size_t)(block.lines.start + el.lines.start);
  std::optional<size_t> found;
  for (size_t i = 0; i < el.lines.len(); ++i) {
    size_t abs = base + i;
    if (abs >= buf.line_count()) break;
    size_t s = buf.line_start(abs);
    size_t e = buf.line_end(abs);
    size_t hs = i < el.hidden_start.size() ? el.hidden_start[i] : 0;
    size_t he = i < el.hidden_end.size() ? el.hidden_end[i] : 0;
    size_t vs = s + std::min(hs, e - s);
    size_t ve = e >= he ? e - he : 0;
    if (ve > vs || el.lines.len() == 1) {
      found = std::max(ve, vs);
      if (!last) break;
    }
  }
  if (found) return *found;
  size_t last_line = buf.line_count() > 0 ? buf.line_count() - 1 : 0;
  return buf.line_end(std::min(base, last_line));
}

uint32_t item_number(const Structure& st, size_t top, size_t el) {
  if (top >= st.tops.size()) return 0;
  const auto& items = st.tops[top].elements;
  if (el >= items.size()) return 0;
  const auto& m = items[el].marker;
  if (!m || m->kind != Marker::Kind::Number) return 0;
  uint32_t first = m->number;
  uint32_t before = 0;
  float indent = items[el].indent_em;
  for (size_t i = el; i-- > 0;) {
    const Element& e = items[i];
    if (e.indent_em < indent) break;
    if (e.indent_em == indent) {
      if (!e.marker) continue;
      if (e.marker->kind == Marker::Kind::Number) {
        first = e.marker->number;
        before += 1;
      } else {
        break;
      }
    }
  }
  return first > UINT32_MAX - before ? UINT32_MAX : first + before;
}

Range word_range(const TextBuffer& buf, size_t off) {
  enum class Cls { Word, Cjk, Space, Punct, Newline };
  auto cls = [](char32_t c) {
    if (c == '\n') return Cls::Newline;
    if (is_ws_cp(c)) return Cls::Space;
    if (core::is_cjk(c)) return Cls::Cjk;
    if (core::is_word_char(c)) return Cls::Word;
    return Cls::Punct;
  };
  size_t len = buf.len();
  off = std::min(off, len);
  auto before_cp = [&](size_t p) -> char32_t { return buf.char_at(buf.prev_boundary(p)); };
  auto at_cp = [&](size_t p) -> char32_t { return buf.char_at(p); };
  std::optional<Cls> kind;
  char32_t c0 = at_cp(off);
  if (c0 != 0 && cls(c0) != Cls::Space) {
    kind = cls(c0);
  } else {
    char32_t c1 = before_cp(off);
    if (c1 != 0) kind = cls(c1);
  }
  if (!kind || *kind == Cls::Newline) return Range(off, off);
  if (*kind == Cls::Cjk) {
    char32_t c = at_cp(off);
    if (c != 0 && cls(c) == Cls::Cjk) return Range(off, buf.next_boundary(off));
    return Range(buf.prev_boundary(off), off);
  }
  size_t a = off, b = off;
  while (a > 0) {
    char32_t c = before_cp(a);
    if (c == 0 || cls(c) != *kind) break;
    a = buf.prev_boundary(a);
  }
  while (b < len) {
    char32_t c = at_cp(b);
    if (c == 0 || cls(c) != *kind) break;
    b = buf.next_boundary(b);
  }
  return Range(a, b);
}

float block_margin(core::TopKind kind, const Style& style) {
  using K = core::TopKind;
  float k = 0.6f;
  switch (kind) {
    case K::Gap:
      k = 0.0f;
      break;
    case K::Heading:
      k = 1.1f;
      break;
    case K::Code:
    case K::Math:
    case K::Table:
    case K::Images:
    case K::Rule:
      k = 0.9f;
      break;
    default:
      k = 0.6f;
      break;
  }
  return k * style.em();
}

// ---------------------------------------------------------------------------
// Editor state.

Editor::Editor() { find = std::make_shared<std::vector<Range>>(); }

Range Editor::selection() const {
  size_t a = std::min(anchor, caret);
  size_t b = std::max(anchor, caret);
  return Range(a, b);
}

bool Editor::has_selection() const { return anchor != caret; }

void Editor::set_caret(size_t c, bool extend) {
  caret = c;
  if (!extend) anchor = c;
  reveal_caret = true;
  reveal_tries = 0;
  goal_x.reset();
}

void Editor::select(Range range) {
  anchor = range.start;
  caret = range.end;
  reveal_caret = true;
  goal_x.reset();
}

void Editor::reset() {
  rows = Rows();
  caret = 0;
  anchor = 0;
  scroll = 0.0f;
  target = 0.0f;
  goal_x.reset();
  drawn.clear();
  preedit.clear();
  ime_active = false;
  seen_lines = 0;
  reveal_caret = true;
  code.clear();
  widgets.clear();
  last_click.reset();
}

// ---------------------------------------------------------------------------
// One frame.

Outcome Editor::show(Document& doc, const WidgetServices& services, const FrameArea& area, bool focused) {
  const Style& style = *services.style;
  const Theme& theme = style.theme;
  Outcome out;
  this->focused = focused;
  caret = std::min(caret, doc.len());
  anchor = std::min(anchor, doc.len());

  auto active_now = active_widget(doc.structure, doc.buffer, caret);
  if (rows.version != doc.structure.version || !rows_active_is(rows, active_now)) {
    auto before = scroll_anchor(doc, style);
    resync(doc, style, before);
  }

  // Geometry.
  const float em = style.em();
  const float scrollbar_w = 12.0f;
  const float page_width = std::max(std::min(style.page_width, area.width - scrollbar_w - 2.0f * em), 160.0f);
  const float page_left = area.left() + std::max((area.width - scrollbar_w - page_width) / 2.0f, em);
  const float viewport = area.height;
  this->page_left = page_left;
  this->page_width = page_width;
  this->viewport = viewport;
  this->origin_y = area.top();

  // Scrolling.
  float limit = scroll_limit(rows.total_height(), viewport, style);
  target = std::clamp(target, 0.0f, limit);
  if (std::fabs(target - scroll) > 0.5f) {
    scroll += (target - scroll) * 0.35f;
  } else {
    scroll = target;
  }

  // Lay out what the viewport shows.
  std::string preedit_copy = preedit;
  LayoutCtx ctx(services.style, page_width, caret, anchor, std::string_view(preedit_copy), services.objects);
  const float top_p = top_pad(style);
  std::vector<DrawnRow> new_drawn;
  new_drawn.reserve(drawn.size() + 8);
  std::vector<WidgetDraw> new_widgets;
  std::optional<size_t> changed_from;
  size_t first = rows.row_at_y(scroll - top_p).first;
  float y = top_p + (first < rows.y.size() ? rows.y[first] : 0.0f);
  size_t row = first;
  while (row < rows.len()) {
    size_t at = new_drawn.size();
    LayoutResult lr = layout_row(doc, ctx, row, services, at, new_widgets);
    float total = lr.pad + lr.height;
    if (std::fabs(total - rows.heights[row]) > 0.01f) {
      rows.heights[row] = total;
      if (!changed_from) changed_from = row;
    }
    auto rr = rows.doc_range(doc.structure, doc.buffer, row);
    DrawnRow d;
    d.row = row;
    d.range = Range(rr.first, rr.second);
    d.y = y + lr.pad;
    d.height = lr.height;
    d.x = lr.x;
    d.layout = std::move(lr.layout);
    d.note = std::move(lr.note);
    d.active = lr.active;
    new_drawn.push_back(std::move(d));
    y += total;
    if (y > scroll + viewport) break;
    ++row;
  }
  if (changed_from) rows.recompute_from(*changed_from);
  drawn = std::move(new_drawn);
  widgets = std::move(new_widgets);

  // Paint.
  gfx::set_backing(theme.page);
  gfx::push_clip(frame_rect(area));
  gfx::fill_rect(area.left(), area.top(), area.width, area.height, theme.page);
  paint_decorations(doc, style);
  paint_find(style);
  paint_selection(style);

  struct PendingObject {
    RectF rect;
    core::InlineKind kind;
    size_t cstart = 0;
    size_t cend = 0;
    float scale = 1.0f;
  };
  std::vector<PendingObject> objects;
  for (const DrawnRow& d : drawn) {
    if (d.layout.table) {
      const TableGrid& grid = *d.layout.table;
      const float ox = d.x;
      const float oy = d.y - scroll + origin_y;
      for (size_t r = 0; r < grid.header; ++r) {
        if (r + 1 < grid.rows.size()) {
          float top_row = grid.rows[r];
          float bottom_row = grid.rows[r + 1];
          gfx::fill_rect(ox, oy + top_row, grid.width, bottom_row - top_row, theme.table_header_bg);
        }
      }
      for (size_t i = 0; i < grid.rows.size(); ++i) {
        float gy = grid.rows[i];
        float thick = (grid.header > 0 && (i == 0 || i == grid.header)) ? 1.5f : grid.line;
        gfx::fill_rect(ox, oy + gy, grid.width, thick, theme.table_border);
      }
      for (float gx : grid.cols) {
        gfx::fill_rect(ox + gx, oy, grid.line, grid.height, theme.table_border);
      }
      for (const auto& row_cells : grid.cells) {
        for (const Cell& cell : row_cells) {
          for (const Segment& seg : cell.segments) {
            gfx::draw_layout(seg.layout, ox + seg.origin_x, oy + seg.origin_y);
            for (const ObjectRun& o : seg.layout.objects) {
              RectF r = seg.layout.object_rect(o);
              PendingObject po;
              po.rect = RectF::xywh(ox + seg.origin_x + r.x, oy + seg.origin_y + r.y, r.w, r.h);
              po.kind = o.kind;
              po.cstart = o.content_start;
              po.cend = o.content_end;
              po.scale = o.scale;
              objects.push_back(std::move(po));
            }
          }
        }
      }
    }
    gfx::draw_layout(d.layout, d.x, d.y - scroll + origin_y);
    if (d.note) {
      float px = style.code_size * 0.9f;
      float ny_top = d.y - scroll + origin_y + d.height - note_height(style);
      float baseline = ny_top + Fonts::inst().ascent(FontFace::Body, px);
      gfx::text(d.x, baseline, *d.note, FontFace::Body, px, theme.error);
    }
    for (const ObjectRun& o : d.layout.objects) {
      RectF r = d.layout.object_rect(o);
      PendingObject po;
      po.rect = RectF::xywh(d.x + r.x, d.y - scroll + origin_y + r.y, r.w, r.h);
      po.kind = o.kind;
      po.cstart = o.content_start;
      po.cend = o.content_end;
      po.scale = o.scale;
      objects.push_back(std::move(po));
    }
  }
  if (services.objects) {
    for (const PendingObject& po : objects) {
      auto obj = ObjKind::of_inline(po.kind);
      if (!obj) continue;
      std::string raw = doc.text(po.cstart, po.cend);
      std::string source = core::math_source_of(po.kind, raw);
      PaintCtx pctx = gfx::current_paint_ctx();
      services.objects->paint(pctx, po.rect, *obj, source, po.scale, style);
    }
    for (const WidgetDraw& w : widgets) {
      if (w.at >= drawn.size()) continue;
      const DrawnRow& d = drawn[w.at];
      RectF rect = RectF::xywh(d.x + w.dx, d.y - scroll + origin_y + w.dy, w.width, w.height);
      PaintCtx pctx = gfx::current_paint_ctx();
      services.objects->paint(pctx, rect, w.kind, w.source, 1.0f, style);
    }
  }
  paint_language_labels(doc, style, out.clicks);
  paint_badges(style);
  paint_caret(style, focused, area);

  // Bring the caret into view after edits and moves. This runs after the
  // frame has been laid out and painted, so when it moves the viewport a
  // second frame is requested through Outcome::repaint.
  const float scroll_before_reveal = scroll;
  const float target_before_reveal = target;
  if (reveal_caret) {
    auto rect = caret_screen_rect();
    if (rect) {
      reveal_caret = false;
      reveal_tries = 0;
      float margin = style.line_height;
      float middle = rect->y + rect->h / 2.0f;
      std::optional<float> by;
      if (middle < area.top()) by = rect->y - area.top() - margin;
      else if (middle > area.bottom()) by = rect->y + rect->h - area.bottom() + margin;
      if (by) scroll = std::max(scroll + *by, 0.0f);
      target = scroll;
    } else {
      size_t c = std::min(caret, doc.len());
      uint32_t line = (uint32_t)doc.buffer.line_of_offset(c);
      int row_found = rows.row_at_line(doc.structure, line);
      if (row_found >= 0 && reveal_tries < 4) {
        reveal_tries += 1;
        size_t rr = (size_t)row_found;
        float row_y = rr < rows.y.size() ? rows.y[rr] : 0.0f;
        float row_top = top_p + row_y;
        float row_h = rr < rows.heights.size() ? rows.heights[rr] : style.line_height;
        float margin = style.line_height;
        float above = scroll - (row_top + row_h);
        float below = row_top - (scroll + viewport);
        float near_edge = std::max(viewport * 0.5f, margin * 4.0f);
        // A row that has only just left the viewport (Enter at the bottom
        // edge, moving to the next line, joining lines) comes in with the
        // smallest scroll that shows it. A far-away row (an outline or find
        // jump) lands a third of the way down the page.
        if (above >= 0.0f && above <= near_edge) {
          scroll = std::max(row_top - margin, 0.0f);
        } else if (below >= 0.0f && below <= near_edge) {
          scroll = std::max(row_top + row_h - viewport + margin, 0.0f);
        } else {
          scroll = std::max(row_top - viewport / 3.0f, 0.0f);
        }
        target = scroll;
      } else {
        reveal_caret = false;
        reveal_tries = 0;
      }
    }
  }
  if (std::fabs(scroll - scroll_before_reveal) > 0.01f ||
      std::fabs(target - target_before_reveal) > 0.01f) {
    reveal_repaint = true;
  }
  // Rows laid out this frame may have changed the document's height.
  limit = scroll_limit(rows.total_height(), viewport, style);
  target = std::clamp(target, 0.0f, limit);
  scroll = std::clamp(scroll, 0.0f, limit);
  paint_scrollbar(area, style, viewport);
  gfx::pop_clip();
  return out;
}

void Editor::resync(const Document& doc, const Style& style, std::optional<std::pair<uint32_t, float>> before) {
  auto active = active_widget(doc.structure, doc.buffer, std::min(caret, doc.len()));
  uint64_t expected = rows.version + 1;
  const std::pair<uint64_t, core::parse::Splice>* change_ptr = nullptr;
  if (doc.last_splice && doc.last_splice->first == doc.structure.version &&
      doc.last_splice->first == expected) {
    change_ptr = &*doc.last_splice;
  }
  size_t active_top = active ? active->first : 0;
  uint32_t active_el = active ? active->second : 0;
  rows.sync(doc.structure, change_ptr, active.has_value(), active_top, active_el,
            [&](const Row& r) { return style.estimate(r); });
  size_t lines = doc.buffer.line_count();
  if (before) {
    int64_t delta = (int64_t)lines - (int64_t)seen_lines;
    int64_t edit_line = 0;
    if (doc.last_edit) {
      edit_line = (int64_t)doc.buffer.line_of_offset(std::min(doc.last_edit->start, doc.len()));
    }
    int64_t line = (int64_t)before->first;
    uint32_t moved = line > edit_line ? (uint32_t)std::max<int64_t>(line + delta, 0) : (uint32_t)line;
    uint32_t max_line = lines > 0 ? (uint32_t)(lines - 1) : 0;
    if (moved > max_line) moved = max_line;
    int found = rows.row_at_line(doc.structure, moved);
    if (found >= 0) {
      size_t rr = (size_t)found;
      if (rr < rows.heights.size() && rows.heights[rr] < before->second) {
        rows.set_height(rr, before->second);
      }
      float row_y = rr < rows.y.size() ? rows.y[rr] : 0.0f;
      scroll = top_pad(style) + row_y + before->second;
      target = scroll;
    }
  }
  seen_lines = lines;
}

std::optional<std::pair<uint32_t, float>> Editor::scroll_anchor(const Document& doc, const Style& style) const {
  if (rows.top_rows.size() < 2) return std::nullopt;
  float viewport_top = scroll - top_pad(style);
  size_t row = rows.row_at_y(viewport_top).first;
  if (row >= rows.rows.size()) return std::nullopt;
  size_t top = rows.top_of_row(row);
  if (top >= doc.structure.tops.size()) return std::nullopt;
  uint32_t line = doc.structure.tops[top].lines.start + rows.rows[row].line;
  float row_y = row < rows.y.size() ? rows.y[row] : 0.0f;
  return std::make_pair(line, viewport_top - row_y);
}

// ---------------------------------------------------------------------------
// Laying out one row.

Editor::LayoutResult Editor::layout_row(Document& doc, const LayoutCtx& ctx, size_t row,
                                        const WidgetServices& services, size_t at,
                                        std::vector<WidgetDraw>& out_widgets) {
  const Style& style = *services.style;
  const Theme& theme = style.theme;
  const Row r = rows.rows[row];
  const size_t top = rows.top_of_row(row);
  const auto top_range = rows.top_range(top);
  const float pad = top_range.first == row ? block_margin(doc.structure.tops[top].kind, style) : 0.0f;
  auto dr = rows.doc_range(doc.structure, doc.buffer, row);
  Range range(dr.first, dr.second);
  bool caret_here = row_has_caret(row, range);
  const TopBlock& block = doc.structure.tops[top];
  if (caret_here && r.kind == RowKind::Text) {
    const Element& el = block.elements[r.el];
    if (el.own.has_value()) {
      size_t c = std::min(caret, doc.len());
      auto begins_before = [&](const Element& e) {
        return e.own.has_value() && range.start + (size_t)e.own->start <= c;
      };
      bool later = false;
      for (size_t i = (size_t)r.el + 1; i < block.elements.size(); ++i) {
        const Element& e = block.elements[i];
        if (e.lines.start != el.lines.start) break;
        if (begins_before(e)) {
          later = true;
          break;
        }
      }
      caret_here = !later && begins_before(el);
    }
  }
  std::optional<std::string> note;
  float x = 0.0f;
  RowLayout layout;
  float height = 0.0f;

  switch (r.kind) {
    case RowKind::Blank: {
      float h = caret_here ? style.line_height : style.blank_height();
      std::string text = line_text(doc.buffer, block.lines.start + r.line);
      if (caret_here && !text.empty() && core::is_blank(text)) {
        Props props = Props::make(Face::Body, theme.text);
        layout = ctx.at_width(this->page_width).verbatim(text, range.start, props, h, {});
      } else {
        layout = ctx.blank(range.start, h);
      }
      x = 0.0f;
      height = h;
      break;
    }
    case RowKind::Text: {
      const Element& el = block.elements[r.el];
      std::optional<Marker> marker = shown_marker(doc.structure, top, r.el);
      if (!marker) marker = continued_marker(doc.structure, top, r.el);
      float x0 = indent_for(el, marker, caret_here, style);
      bool centred = false;
      if (const auto* te = std::get_if<core::TextEl>(&el.data)) {
        centred = te->kind.tag == core::TextKind::Tag::Centered;
      }
      layout = ctx.at_width(this->page_width - x0)
                   .text_row(doc.buffer, doc.structure, doc.inline_cache, top, r.el, caret_here);
      bool empty = layout.chars == 0;
      float h = empty ? layout.line_height : layout.height;
      x = centred ? x0 + (this->page_width - x0) / 2.0f : x0;
      height = h;
      break;
    }
    case RowKind::Line: {
      std::string text = line_text(doc.buffer, block.lines.start + r.line);
      Props props = Props::make(Face::Code, theme.text);
      props.background = theme.math_bg;
      layout = ctx.at_width(this->page_width).verbatim(text, range.start, props, style.code_line_height, {});
      x = 0.0f;
      height = layout.height;
      break;
    }
    case RowKind::CodeLine: {
      std::string text = line_text(doc.buffer, block.lines.start + r.line);
      std::vector<highlight::Span> spans = code_spans(doc, top, r.el, services, r.sub);
      size_t start = range.start;
      const Element& el = block.elements[r.el];
      auto inside = [&](uint32_t line) { return doc.buffer.line_start((size_t)(block.lines.start + line)); };
      bool active = caret >= inside(el.lines.start) && caret <= inside(el.lines.end);
      size_t hide = 0;
      if (!active) {
        size_t idx = (size_t)(r.line - el.lines.start);
        if (idx < el.hidden_start.size()) hide = el.hidden_start[idx];
      }
      bool strip = false;
      if (hide > 0 && hide <= text.size()) {
        strip = true;
        size_t pos = 0;
        while (pos < hide) {
          char32_t cp = 0;
          size_t n = core::utf8_decode(text, pos, cp);
          if (n == 0 || pos + n > hide) {
            strip = false;
            break;
          }
          if (!(cp == '>' || is_ws_cp(cp))) {
            strip = false;
            break;
          }
          pos += n;
        }
        if (pos != hide) strip = false;
      }
      if (strip) {
        uint32_t max_end = (uint32_t)(text.size() - hide);
        for (auto& span : spans) {
          uint32_t end = span.end > (uint32_t)hide ? span.end - (uint32_t)hide : 0u;
          if (end > max_end) end = max_end;
          span.start = span.start > (uint32_t)hide ? std::min(span.start - (uint32_t)hide, end) : 0u;
          span.end = end;
        }
        spans.erase(std::remove_if(spans.begin(), spans.end(),
                                   [](const highlight::Span& s) { return s.end <= s.start; }),
                    spans.end());
        start += hide;
        text = text.substr(hide);
      }
      Props props = Props::make(Face::Code, from_highlight(theme.code.foreground));
      float inset = style.em();
      layout = ctx.at_width(this->page_width - 2.0f * inset)
                   .verbatim(text, start, props, style.code_line_height, spans);
      x = inset;
      height = layout.height;
      break;
    }
    case RowKind::CodeHead:
    case RowKind::CodeGap:
    case RowKind::CodeTail: {
      float h = style.estimate(r);
      if (caret_here) {
        std::string text = line_text(doc.buffer, block.lines.start + r.line);
        Props props = Props::make(Face::Code, theme.faint);
        layout = ctx.at_width(this->page_width - 2.0f * style.em())
                     .verbatim(text, range.start, props, h, {});
        h = layout.height;
        x = style.em();
      } else {
        layout = ctx.blank(range.start, h);
        x = 0.0f;
      }
      height = h;
      break;
    }
    case RowKind::Rule: {
      float h = style.estimate(r);
      layout = ctx.blank(range.start, h);
      x = 0.0f;
      height = h;
      break;
    }
    case RowKind::Table: {
      auto res = table_row_layout(doc, ctx, top, r, range, style);
      x = std::get<0>(res);
      layout = std::move(std::get<1>(res));
      height = std::get<2>(res);
      break;
    }
    case RowKind::Math:
    case RowKind::Images: {
      const Element& el = block.elements[r.el];
      auto ks = block_object(block, el, doc.buffer);
      ObjKind kind = std::move(ks.first);
      std::string source = std::move(ks.second);
      bool center = kind.type == ObjKind::Type::Math ||
                    (kind.type == ObjKind::Type::Images && kind.center);
      float x0 = 0.0f;
      if (center) {
        std::optional<Marker> marker = shown_marker(doc.structure, top, r.el);
        if (!marker) marker = continued_marker(doc.structure, top, r.el);
        x0 = indent_for(el, marker, false, style);
      }
      float room = this->page_width - x0;
      float inset = std::round(0.6f * style.em());
      Fit fit = services.objects ? services.objects->measure(kind, source, room, 1.0f, style) : Fit::source();
      if (fit.sized) {
        float width = std::max(std::min(fit.size.width, room), 1.0f);
        float widget_h = std::max(fit.size.height, 1.0f);
        float dx = center ? std::max((room - width) / 2.0f, 0.0f) : 0.0f;
        WidgetDraw wd;
        wd.at = at;
        wd.dx = dx;
        wd.dy = inset;
        wd.width = width;
        wd.height = widget_h;
        wd.kind = kind;
        wd.source = source;
        out_widgets.push_back(std::move(wd));
        float h = std::round(widget_h + 2.0f * inset);
        layout = ctx.blank(range.start, h);
        x = x0;
        height = h;
      } else {
        std::string text = raw_lines(block, el, doc.buffer);
        Props props = Props::make(Face::Code, theme.text);
        props.background = theme.math_bg;
        layout = ctx.at_width(this->page_width).verbatim(text, range.start, props, style.code_line_height, {});
        float h = layout.height;
        if (fit.has_error) {
          h += note_height(style);
          note = fit.error;
        }
        x = 0.0f;
        height = h;
      }
      break;
    }
  }

  LayoutResult out;
  out.pad = pad;
  out.x = this->page_left + x;
  out.layout = std::move(layout);
  out.height = height;
  out.note = std::move(note);
  out.active = caret_here;
  return out;
}

std::tuple<float, RowLayout, float> Editor::table_row_layout(Document& doc, const LayoutCtx& ctx, size_t top,
                                                             Row r, Range range, const Style& style) {
  const TopBlock& block = doc.structure.tops[top];
  auto fallback = [&](const std::string& text) -> std::tuple<float, RowLayout, float> {
    Props props = Props::make(Face::Code, style.theme.text);
    props.background = style.theme.math_bg;
    RowLayout layout = ctx.at_width(page_width).verbatim(text, range.start, props, style.code_line_height, {});
    float h = layout.height;
    return std::make_tuple(0.0f, std::move(layout), h);
  };
  const Element& el = block.elements[r.el];
  const core::TableEl* model = std::get_if<core::TableEl>(&el.data);
  if (!model) {
    float h = style.estimate(r);
    return std::make_tuple(0.0f, ctx.blank(range.start, h), h);
  }
  size_t first = (size_t)(block.lines.start + el.lines.start);
  std::string source;
  for (size_t i = 0; i < el.lines.len(); ++i) {
    if (i > 0) source.push_back('\n');
    source += line_text(doc.buffer, (uint32_t)(first + i));
  }
  size_t start = doc.buffer.line_start(first);
  auto located = locate(*model, source);
  if (!located) return fallback(source);
  TableGrid grid = table_layout(ctx, doc.structure, doc.inline_cache, start, (uint32_t)first, source, *located,
                                *model, page_width);
  float height = grid.height;
  RowLayout layout = ctx.blank(start, height);
  layout.text = source;
  layout.start = start;
  layout.line_height = style.line_height;
  layout.table = std::make_shared<TableGrid>(std::move(grid));
  return std::make_tuple(0.0f, std::move(layout), height);
}

std::tuple<float, float, RowLayout> Editor::layout_any_row(Document& doc, const WidgetServices& services,
                                                           size_t row) {
  std::string empty_preedit;
  LayoutCtx ctx(services.style, page_width, caret, anchor, std::string_view(empty_preedit), services.objects);
  std::vector<WidgetDraw> scratch;
  LayoutResult lr = layout_row(doc, ctx, row, services, 0, scratch);
  return std::make_tuple(lr.x, lr.height, std::move(lr.layout));
}

// ---------------------------------------------------------------------------
// Code highlighting and languages.

std::vector<highlight::Span> Editor::code_spans(const Document& doc, size_t top, size_t el,
                                                const WidgetServices& services, uint32_t index) {
  if (top >= doc.structure.tops.size()) return {};
  const TopBlock& top_block = doc.structure.tops[top];
  if (el >= top_block.elements.size()) return {};
  const Element& elem = top_block.elements[el];
  const CodeEl* code = std::get_if<CodeEl>(&elem.data);
  if (!code) return {};
  size_t key = (size_t)(top_block.lines.start + elem.lines.start);
  uint64_t version = doc.structure.version;
  bool found = false;
  for (const CodeBlock& b : this->code) {
    if (b.key == key && b.version == version) {
      found = true;
      break;
    }
  }
  if (!found) {
    uint32_t base = top_block.lines.start + code->content.start;
    std::vector<std::string> lines;
    lines.reserve(code->content.len());
    for (uint32_t i = 0; i < code->content.len(); ++i) lines.push_back(line_text(doc.buffer, base + i));
    std::shared_ptr<const std::vector<std::vector<highlight::Span>>> spans;
    if (services.highlight) spans = services.highlight->block(code->lang, lines);
    else spans = std::make_shared<const std::vector<std::vector<highlight::Span>>>();
    this->code.erase(std::remove_if(this->code.begin(), this->code.end(),
                                    [&](const CodeBlock& b) { return b.key == key; }),
                     this->code.end());
    CodeBlock cb;
    cb.key = key;
    cb.version = version;
    cb.spans = spans;
    this->code.push_back(std::move(cb));
    if (this->code.size() > 8) this->code.erase(this->code.begin());
  }
  for (const CodeBlock& b : this->code) {
    if (b.key == key && b.version == version) {
      if (b.spans && index < b.spans->size()) return (*b.spans)[index];
      return {};
    }
  }
  return {};
}

std::optional<std::string> Editor::code_language(const Document& doc, size_t line) {
  auto found = code_at(doc, line);
  if (!found) return std::nullopt;
  return found->code->lang;
}

void Editor::set_code_language(Document& doc, const Style& style, size_t line, const std::string& lang) {
  auto found = code_at(doc, line);
  if (!found) return;
  std::string text;
  for (size_t i = 0; i < found->lines; ++i) {
    if (i > 0) text.push_back('\n');
    text += line_text(doc.buffer, (uint32_t)(found->first + i));
  }
  auto edit = language_edit(*found->code, text, lang);
  if (!edit) return;
  size_t base = doc.buffer.line_start(found->first);
  size_t a = base + edit->first.start;
  size_t b = base + edit->first.end;
  std::string replacement = edit->second;
  with_edit(doc, style, [a, b, replacement](Document& d) -> Range {
    auto r = d.edit(a, b, replacement);
    return Range(r.first, r.second);
  });
}

bool Editor::row_has_caret(size_t row, Range range) const {
  return (caret >= range.start && caret < range.end) || (caret == range.end && row + 1 == rows.len());
}

const DrawnRow* Editor::caret_row() const {
  for (const DrawnRow& d : drawn) {
    if (d.active) return &d;
  }
  for (const DrawnRow& d : drawn) {
    if (row_has_caret(d.row, d.range)) return &d;
  }
  return nullptr;
}

std::optional<RectF> Editor::caret_screen_rect() const {
  const DrawnRow* d = caret_row();
  if (!d) return std::nullopt;
  RowLayout::CaretPos cp = d->layout.caret_pos(caret);
  return RectF::xywh(d->x + cp.x, d->y - scroll + origin_y + cp.y_top, 0.0f, cp.height);
}

// ---------------------------------------------------------------------------
// Hit testing.

size_t Editor::hit(const Document& doc, float x, float y) const {
  float y_doc = y - origin_y + scroll;
  for (const DrawnRow& d : drawn) {
    if (y_doc < d.y + d.height) return hit_row(doc, d, x, y);
  }
  return doc.len();
}

size_t Editor::hit_row(const Document& doc, const DrawnRow& d, float x, float y) const {
  const Row& r = rows.rows[d.row];
  const TopBlock& top = doc.structure.tops[rows.top_of_row(d.row)];
  float doc_y = y - origin_y + scroll;
  if (r.kind == RowKind::Table && !d.layout.table) return d.layout.start;
  if ((r.kind == RowKind::Math || r.kind == RowKind::Images || r.kind == RowKind::Rule) &&
      d.layout.text.empty()) {
    return widget_caret(top, r.el, doc.buffer, doc_y > d.y + d.height / 2.0f);
  }
  if (d.layout.text.empty()) return d.layout.start;
  float rx = x - d.x;
  float ry = y - (d.y - scroll + origin_y);
  // RowLayout::char_at gives a character index; document offsets come from
  // char_to_doc. In a table the point belongs to a cell's segment layout.
  if (d.layout.table) {
    auto near = d.layout.table_segment_near(rx, ry);
    if (near && near->segment) {
      const Segment& seg = *near->segment;
      return seg.layout.char_to_doc(seg.layout.char_at(rx - seg.origin_x, ry - seg.origin_y));
    }
    return d.layout.char_to_doc(d.layout.char_at(rx, ry));
  }
  return d.layout.char_to_doc(d.layout.char_at(rx, ry));
}

Range Editor::row_text_range(const Document& doc, size_t off) const {
  uint32_t line = (uint32_t)doc.buffer.line_of_offset(std::min(off, doc.len()));
  int found = rows.row_at_line(doc.structure, line);
  size_t row = found >= 0 ? (size_t)found : 0;
  if (rows.rows.empty() || row >= rows.rows.size()) return Range(0, 0);
  auto range = rows.doc_range(doc.structure, doc.buffer, row);
  size_t end = range.second;
  if (end > 0 && doc.buffer.slice(end - 1, end) == "\n") end -= 1;
  return Range(range.first, end);
}

// ---------------------------------------------------------------------------
// Language labels.

std::optional<std::tuple<size_t, std::string, RectF>> Editor::language_label(const Document& doc,
                                                                             const Style& style,
                                                                             const DrawnRow& d) const {
  if (d.row >= rows.rows.size()) return std::nullopt;
  const Row& r = rows.rows[d.row];
  if (r.kind != RowKind::CodeHead) return std::nullopt;
  size_t top = rows.top_of_row(d.row);
  if (top >= doc.structure.tops.size()) return std::nullopt;
  const TopBlock& block = doc.structure.tops[top];
  if (r.el >= block.elements.size()) return std::nullopt;
  const CodeEl* code = std::get_if<CodeEl>(&block.elements[r.el].data);
  if (!code) return std::nullopt;
  if (code->style.tag == CodeStyle::Tag::Indented || code->style.tag == CodeStyle::Tag::Literal) {
    return std::nullopt;
  }
  std::string shown = code->lang.empty() ? std::string("text") : code->lang;
  std::string text = shown + " \xE2\x96\xBE";
  float px = style.code_size * 0.9f;
  float tw = gfx::text_width(text, FontFace::Code, px);
  float em = style.em();
  float h = style.code_line_height * 0.95f;
  float w = tw + 1.0f * em;
  float right = page_left + page_width + em - 0.4f * em;
  float top_y = d.y - scroll + origin_y + 0.5f * (d.height - h);
  RectF rect = RectF::xywh(right - w, top_y, w, h);
  return std::make_tuple((size_t)block.lines.start, code->lang, rect);
}

std::vector<std::pair<size_t, RectF>> Editor::language_labels(const Document& doc, const Style& style) const {
  std::vector<std::pair<size_t, RectF>> out;
  for (const DrawnRow& d : drawn) {
    auto lab = language_label(doc, style, d);
    if (!lab) continue;
    out.emplace_back(std::get<0>(*lab), std::get<2>(*lab));
  }
  return out;
}

// ---------------------------------------------------------------------------
// Painting.

void Editor::paint_badges(const Style& style) const { (void)style; }

void Editor::paint_decorations(const Document& doc, const Style& style) {
  const Theme& theme = style.theme;
  const float em = style.em();
  const float scroll_off = scroll - origin_y;
  const float page_left_v = page_left;
  const float page_width_v = page_width;
  auto is_code = [](RowKind k) {
    return k == RowKind::CodeHead || k == RowKind::CodeGap || k == RowKind::CodeLine ||
           k == RowKind::CodeTail;
  };

  // Code block backgrounds, one per block.
  size_t i = 0;
  while (i < drawn.size()) {
    const Row& r = rows.rows[drawn[i].row];
    if (!is_code(r.kind)) {
      ++i;
      continue;
    }
    size_t top = rows.top_of_row(drawn[i].row);
    size_t j = i;
    while (j + 1 < drawn.size()) {
      const Row& next = rows.rows[drawn[j + 1].row];
      if (is_code(next.kind) && rows.top_of_row(drawn[j + 1].row) == top && next.el == r.el) {
        ++j;
      } else {
        break;
      }
    }
    const DrawnRow& first = drawn[i];
    const DrawnRow& last = drawn[j];
    float x1 = page_left_v - em;
    float y1 = first.y - scroll_off - 0.3f * em;
    float x2 = page_left_v + page_width_v + em;
    float y2 = last.y + last.height - scroll_off + 0.3f * em;
    RectF rect = RectF::xywh(x1, y1, x2 - x1, y2 - y1);
    gfx::fill_rounded(rect, 6.0f, theme.code_bg);
    gfx::stroke_rounded(rect.x, rect.y, rect.w, rect.h, 6.0f, theme.code_border, 1.0f);
    i = j + 1;
  }

  std::vector<std::optional<Surround>> surroundings;
  surroundings.reserve(drawn.size());
  for (const DrawnRow& d : drawn) surroundings.push_back(surrounds(rows, doc.structure, d.row));
  for (size_t idx = 0; idx < drawn.size(); ++idx) {
    const DrawnRow& d = drawn[idx];
    if (!surroundings[idx]) continue;
    const Surround& s = *surroundings[idx];
    const size_t top = s.top;
    const uint8_t quote = s.quote;
    auto row_above = [&](auto&& same) -> std::optional<size_t> {
      if (idx == 0) return std::nullopt;
      size_t p = idx - 1;
      if (!surroundings[p]) return std::nullopt;
      const Surround& ps = *surroundings[p];
      if (ps.top != top || !same(ps)) return std::nullopt;
      return p;
    };
    auto bottom_above = [&](size_t p) { return drawn[p].y + drawn[p].height - scroll_off; };

    // Quote bars, one per nesting level, continuous over the quote's rows.
    for (uint8_t level = 0; level < quote; ++level) {
      float x = page_left_v + float(level) * em + 0.3f * em;
      auto p = row_above([level](const Surround& ps) { return ps.quote > level; });
      float from = p ? bottom_above(*p) : (d.y - scroll_off);
      float to = d.y + d.height - scroll_off;
      gfx::fill_rect(x, from, 3.0f, to - from, theme.quote_bar);
    }

    // Admonition frames: paint each contiguous run of rows as one box, so
    // multi-line and multi-paragraph boxes have no seams and a continuous bar.
    if (s.frame) {
      const FrameEdge& edge = *s.frame;
      bool first_of_run = true;
      if (idx > 0 && surroundings[idx - 1]) {
        const Surround& ps = *surroundings[idx - 1];
        if (ps.top == top && ps.frame && ps.frame->kind == edge.kind) first_of_run = false;
      }
      if (first_of_run) {
        size_t last = idx;
        while (last + 1 < drawn.size()) {
          const auto& ns = surroundings[last + 1];
          if (!ns || ns->top != top || !ns->frame || ns->frame->kind != edge.kind) break;
          ++last;
        }
        const FrameEdge& last_edge = *surroundings[last]->frame;
        uint8_t ci = core::admonition_index(edge.kind);
        const AdmonColors& colors = theme.admon[ci < theme.admon.size() ? ci : 9];
        const float rx1 = page_left_v - 0.8f * em;
        const float rx2 = page_left_v + page_width_v + 0.8f * em;
        const float from = d.y - scroll_off - (edge.top ? 0.3f * em : 0.0f);
        const float to = drawn[last].y + drawn[last].height - scroll_off +
                         (last_edge.bottom ? 0.3f * em : 0.0f);
        const float r = 6.0f;
        const float tl = edge.top ? r : 0.0f;
        const float br = last_edge.bottom ? r : 0.0f;
        gfx::fill_rounded_corners(rx1, from, rx2 - rx1, to - from, tl, tl, br, br, colors.bg);
        const float bar_top = from + tl;
        const float bar_bottom = to - br;
        if (bar_bottom > bar_top) gfx::fill_rect(rx1, bar_top, 4.0f, bar_bottom - bar_top, colors.accent);
      }
    }

    const Row& r = rows.rows[d.row];
    if (r.el == NO_EL) continue;
    // List markers whose source is hidden.
    auto marker = shown_marker(doc.structure, top, r.el);
    if (marker && !d.active) {
      // The marker sits beside the first line of the item, not at the
      // vertical centre of a multi-line item with formulas or wrapped rows.
      float first_top = d.y - scroll_off;
      float first_h = d.height;
      if (!d.layout.lines.empty()) {
        first_top += d.layout.lines.front().y;
        first_h = d.layout.lines.front().height;
      }
      if (marker->kind == Marker::Kind::Bullet) {
        float radius = 0.17f * em;
        gfx::circle_filled(d.x - 0.45f * em - radius, first_top + first_h / 2.0f, radius, theme.marker);
      } else {
        std::string text = marker->kind == Marker::Kind::Number ? (std::to_string(marker->number) + ".")
                                                                : marker->text;
        float px = style.body_size;
        float tw = gfx::text_width(text, FontFace::Body, px);
        float th = Fonts::inst().height(FontFace::Body, px);
        float y_top = first_top + std::max(first_h - th, 0.0f) / 2.0f;
        gfx::text(d.x - tw - 0.45f * em, y_top + Fonts::inst().ascent(FontFace::Body, px), text,
                  FontFace::Body, px, theme.marker);
      }
    }

    // A horizontal rule.
    if (r.kind == RowKind::Rule) {
      float mid = d.y + d.height / 2.0f - scroll_off;
      gfx::fill_rect(page_left_v, mid - 1.0f, page_width_v, 2.0f, theme.rule);
    }
  }
}

void Editor::paint_find(const Style& style) const {
  if (!find || find->empty()) return;
  const std::vector<Range>& matches = *find;
  const Rgba others = style.theme.find_highlight;
  const Rgba current = style.theme.find_current;
  for (const DrawnRow& d : drawn) {
    if (d.layout.text.empty()) continue;
    size_t lo_i = 0, hi_i = matches.size();
    while (lo_i < hi_i) {
      size_t mid = lo_i + (hi_i - lo_i) / 2;
      if (matches[mid].end <= d.layout.start) lo_i = mid + 1;
      else hi_i = mid;
    }
    for (size_t k = lo_i; k < matches.size(); ++k) {
      const Range& m = matches[k];
      if (m.start >= d.layout.end()) break;
      size_t lo = std::max(m.start, d.layout.start);
      size_t hi = std::min(m.end, d.layout.end());
      if (lo >= hi) continue;
      Rgba colour = (find_current && *find_current == m) ? current : others;
      for (const RectF& rr : d.layout.range_rects(lo, hi)) {
        if (rr.w > 0.5f) {
          RectF rect = RectF::xywh(d.x + rr.x, d.y - scroll + origin_y + rr.y, rr.w, rr.h);
          gfx::fill_rounded(rect, 2.0f, colour);
        }
      }
    }
  }
}

void Editor::paint_selection(const Style& style) const {
  Range sel = selection();
  if (sel.is_empty()) return;
  for (const DrawnRow& d : drawn) {
    if (d.layout.text.empty() || d.layout.start > sel.end || d.layout.end() < sel.start) continue;
    size_t lo = std::max(sel.start, d.layout.start);
    size_t hi = std::min(sel.end, d.layout.end());
    if (lo >= hi) continue;
    for (const RectF& rr : d.layout.range_rects(lo, hi)) {
      if (rr.w > 0.5f) {
        RectF rect = RectF::xywh(d.x + rr.x, d.y - scroll + origin_y + rr.y, rr.w, rr.h);
        gfx::fill_rect(rect, style.theme.selection);
      }
    }
  }
}

void Editor::paint_caret(const Style& style, bool focused_arg, const FrameArea& area) const {
  (void)area;
  if (!focused_arg) return;
  auto r = caret_screen_rect();
  if (!r) return;
  gfx::fill_rect(RectF::xywh(r->x, r->y, 2.0f, r->h), style.theme.cursor);
}

void Editor::paint_scrollbar(const FrameArea& area, const Style& style, float viewport) {
  const float total = top_pad(style) + rows.total_height() + 2.0f * style.em();
  if (total <= viewport) return;
  const Theme& theme = style.theme;
  const float x = area.right() - 9.0f;
  const float track_top = area.top() + 4.0f;
  const float track_h = (area.bottom() - 4.0f) - track_top;
  if (track_h <= 0.0f) return;
  const float thumb_h = std::max(track_h * viewport / total, 24.0f);
  const float span = std::max(track_h - thumb_h, 1.0f);
  const float reach = std::max(scroll_limit(rows.total_height(), viewport, style), 1.0f);
  const float top = track_top + (scroll / reach) * span;
  gfx::fill_rounded(RectF::xywh(x, track_top, 5.0f, track_h), 2.5f, theme.hover_overlay(0x12));
  gfx::fill_rounded(RectF::xywh(x, top, 5.0f, thumb_h), 2.5f, theme.scrollbar);
}

void Editor::paint_language_labels(const Document& doc, const Style& style, std::vector<ClickEvent>& clicks) {
  (void)clicks;
  const Theme& theme = style.theme;
  for (const DrawnRow& d : drawn) {
    auto lab = language_label(doc, style, d);
    if (!lab) continue;
    const std::string& lang = std::get<1>(*lab);
    RectF rect = std::get<2>(*lab);
    std::string shown = lang.empty() ? std::string("text") : lang;
    std::string text = shown + " \xE2\x96\xBE";
    float px = style.code_size * 0.9f;
    float em = style.em();
    float tw = gfx::text_width(text, FontFace::Code, px);
    float th = Fonts::inst().height(FontFace::Code, px);
    float ascent = Fonts::inst().ascent(FontFace::Code, px);
    float x = rect.right() - 0.5f * em - tw;
    float y_top = rect.top() + 0.5f * (rect.h - th);
    gfx::text(x, y_top + ascent, text, FontFace::Code, px, theme.faint);
  }
}

// ---------------------------------------------------------------------------
// Pointer and misc.

void Editor::forget_blocks() {
  code.clear();
  widgets.clear();
}

std::optional<std::pair<float, float>> Editor::context_menu_pos() const {
  auto r = caret_screen_rect();
  if (!r) return std::nullopt;
  return std::make_pair(r->x, r->y + r->h);
}

void Editor::pointer_press(const Document& doc, float x, float y, bool extend) {
  preedit.clear();
  set_caret(hit(doc, x, y), extend);
}

void Editor::pointer_drag(const Document& doc, float x, float y, float area_w, float area_h) {
  (void)area_w;
  caret = hit(doc, x, y);
  reveal_caret = true;
  float step = std::max(area_h * 0.03f, 4.0f);
  if (y < 0.0f) {
    scroll = std::max(scroll - step, 0.0f);
    target = scroll;
  } else if (y > area_h) {
    scroll += step;
    target = scroll;
  }
}

void Editor::pointer_clicks(const Document& doc, float x, float y, uint8_t count) {
  size_t off = hit(doc, x, y);
  if (count >= 3) {
    if (auto range = table_cell_range(doc, off)) {
      select(*range);
      return;
    }
    select(row_text_range(doc, off));
  } else if (auto range = table_word_range(doc, off)) {
    select(*range);
  } else {
    select(word_range(doc.buffer, off));
  }
}

}  // namespace macabea::app
