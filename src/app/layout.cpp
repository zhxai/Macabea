#include "app/layout.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#include "app/table.h"
#include "core/inline.h"
#include "core/textutil.h"

namespace macabea::app {

using core::InlineKind;
using core::InlineTag;
using core::InlineSpan;
using core::MathDelim;
using core::TextKind;

namespace {

bool is_ws(char32_t c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x0B || c == 0x0C || c == 0x85 ||
         (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x205F || c == 0x3000;
}

float measure_char(FontFace face, int px, char32_t cp, std::string_view bytes) {
  if (cp == '\n' || cp == '\r') return 0.0f;
  thread_local std::unordered_map<uint64_t, float> cache;
  uint64_t key = (uint64_t(face) << 60) ^ (uint64_t(px & 0xFFFF) << 40) ^ uint64_t(cp);
  auto it = cache.find(key);
  if (it != cache.end()) return it->second;
  float w = Fonts::inst().width(bytes, face, float(px));
  cache.emplace(key, w);
  return w;
}

struct StyleInfo {
  FontFace face = FontFace::Body;
  int px = 16;
  Rgba color{0, 0, 0, 255};
  bool has_bg = false;
  Rgba bg{0, 0, 0, 0};
  bool underline = false;
  bool strike = false;
  bool operator==(const StyleInfo&) const = default;
};

StyleInfo resolve_style(const Style& style, const Props& p) {
  StyleInfo si;
  si.face = style.resolved_face(p);
  si.px = style.px_size(p);
  si.color = style.effective_color(p);
  si.has_bg = p.background.a != 0;
  si.bg = p.background;
  si.underline = p.underline;
  si.strike = p.strikethrough;
  return si;
}

void apply_kind(Props& p, const InlineKind& k, const Style& style) {
  const Theme& t = style.theme;
  switch (k.tag) {
    case InlineTag::Bold: p.face = Face::Bold; break;
    case InlineTag::Italic: p.italics = true; break;
    case InlineTag::Strikethrough: p.strikethrough = true; break;
    case InlineTag::Underline: p.underline = true; break;
    case InlineTag::Code:
      p.face = Face::Code;
      p.background = t.inline_code_bg;
      p.italics = false;
      break;
    case InlineTag::Subscript:
      p.scale *= 0.75f;
      p.raised = 2;
      break;
    case InlineTag::Superscript:
      p.scale *= 0.75f;
      p.raised = 1;
      break;
    case InlineTag::Link:
    case InlineTag::Url:
      p.color = t.link;
      p.underline = true;
      break;
    case InlineTag::Raw:
      p.color = t.raw;
      p.face = Face::Code;
      break;
    case InlineTag::Math:
      p.face = Face::Code;
      p.background = t.math_bg;
      break;
    case InlineTag::Image: p.color = t.link; break;
    case InlineTag::Command: {
      const std::string& name = k.text;
      if (name == "bold" || name == "strong") p.face = Face::Bold;
      else if (name == "italic" || name == "emph") p.italics = true;
      else if (name == "underline") p.underline = true;
      else if (name == "strikethrough" || name == "lineout") p.strikethrough = true;
      else if (name == "code" || name == "verbatim" || name == "tt") {
        p.face = Face::Code;
        p.background = t.inline_code_bg;
      } else if (name == "smaller") p.scale *= 0.85f;
      else if (name == "larger") p.scale *= 1.2f;
      break;
    }
    case InlineTag::FootnoteRef:
    case InlineTag::Note:
      p.scale *= 0.8f;
      p.raised = 1;
      p.color = t.link;
      break;
    default: break;
  }
}

struct Atom {
  enum class Kind : uint8_t { Text, Newline, Object };
  Kind kind = Kind::Text;
  char32_t ch = 0;
  std::string utf8;
  float width = 0.0f;
  uint32_t char_index = 0;
  uint8_t char_count = 1;
  bool is_space = false;
  bool is_nbsp = false;
  bool is_tab = false;
  bool virtual_text = false;
  int8_t raised = 0;
  float line_need = 0.0f;
  StyleInfo style;
  int object_index = -1;
  float obj_w1 = 0.0f;
};

float base_ascent_in_line(const Style& style, const Props& base, float line_height) {
  int px = style.px_size(base);
  FontFace face = style.resolved_face(base);
  float fh = Fonts::inst().height(face, float(px));
  float fa = Fonts::inst().ascent(face, float(px));
  return (line_height - fh) * 0.5f + fa;
}

float row_height_for(const ObjectSize& size, float line_height, float ascent_in_line) {
  float depth = std::max(0.0f, size.height - size.ascent);
  float needed = line_height;
  needed = std::max(needed, 2.0f * (size.ascent - ascent_in_line) + line_height);
  needed = std::max(needed, 2.0f * (ascent_in_line + depth) - line_height);
  return std::round(needed + (needed > line_height ? 1.0f : 0.0f));
}

std::u32string decode_set(const char* utf8, const char32_t* extra, size_t extra_n) {
  std::u32string out;
  std::string_view sv(utf8);
  size_t i = 0;
  while (i < sv.size()) {
    char32_t cp = 0;
    size_t n = core::utf8_decode(sv, i, cp);
    if (n == 0) break;
    out.push_back(cp);
    i += n;
  }
  for (size_t k = 0; k < extra_n; ++k) out.push_back(extra[k]);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

const std::u32string& no_line_start_set() {
  static const std::u32string s = [] {
    static const char32_t extra[] = {
        0x964, 0x965, 0x970, 0x9fd, 0xa76, 0xaf0, 0xc77, 0xc84, 0xdf4, 0xe4f, 0xe5a, 0xe5b,
        0xf04, 0xf05, 0xf06, 0xf07, 0xf08, 0xf09, 0xf0a, 0xf0b, 0xf0c, 0xf0d, 0xf0e, 0xf0f,
        0xf10, 0xf11, 0xf12, 0xf14, 0xf85, 0xfd0, 0xfd1, 0xfd2, 0xfd3, 0xfd4, 0xfd9, 0xfda,
        0x104a, 0x104b, 0x104c, 0x104d, 0x104e, 0x104f, 0x1360, 0x1361, 0x1362, 0x1363, 0x1364,
        0x1365, 0x1366, 0x1367, 0x1368, 0x17d4, 0x17d5, 0x17d6, 0x17d8, 0x17d9, 0x17da};
    return decode_set(
        "\xE2\x80\x9D\xE2\x80\x99\xC2\xBB\xE2\x80\xBA\"'\xEF\xBC\x8C\xE3\x80\x82\xE3\x80\x81\xEF\xBC\x9B\xEF\xBC\x9A\xEF\xBC\x81\xEF\xBC\x9F\xEF\xBC\x89\xE3\x80\x95\xE3\x80\x8B\xE3\x80\x8D\xE3\x80\x8D\xE3\x80\x8F\xE3\x80\x8E\xE3\x80\x91\xE3\x80\x8B\xE3\x80\x8B\xE3\x80\x8A\xE3\x80\x8D\xE3\x80\x8E\xE3\x80\x8F\xE3\x80\x90\xE3\x80\x91\xE3\x80\x92\xE3\x80\x93\xE3\x80\x94\xE3\x80\x95\xEF\xBD\x9D\xEF\xBC\xBD\xEF\xBC\xA6\xEF\xBD\xA1\xEF\xBD\xA4\xE2\x80\xA6\xE2\x80\x94\xE2\x80\x93\xEF\xBD\x9E",
        extra, sizeof(extra) / sizeof(extra[0]));
  }();
  return s;
}

bool in_set(const std::u32string& s, char32_t c) {
  return std::binary_search(s.begin(), s.end(), c);
}

}  // namespace

bool is_no_line_start(char32_t c) {
  static const std::u32string s = [] {
    static const char32_t extra[] = {
        0x964, 0x965, 0x970, 0x9fd, 0xa76, 0xaf0, 0xc77, 0xc84, 0xdf4, 0xe4f, 0xe5a, 0xe5b,
        0xf04, 0xf05, 0xf06, 0xf07, 0xf08, 0xf09, 0xf0a, 0xf0b, 0xf0c, 0xf0d, 0xf0e, 0xf0f,
        0xf10, 0xf11, 0xf12, 0xf14, 0xf85, 0xfd0, 0xfd1, 0xfd2, 0xfd3, 0xfd4, 0xfd9, 0xfda,
        0x104a, 0x104b, 0x104c, 0x104d, 0x104e, 0x104f, 0x1360, 0x1361, 0x1362, 0x1363, 0x1364,
        0x1365, 0x1366, 0x1367, 0x1368, 0x17d4, 0x17d5, 0x17d6, 0x17d8, 0x17d9, 0x17da};
    return decode_set(
        "”’»›\"'，。、；：！？）〕〉》」』】〗〙〟｝］．｡､…—–～",
        extra, sizeof(extra) / sizeof(extra[0]));
  }();
  return in_set(s, c);
}
bool is_after_space(char32_t c) {
  static const std::u32string s = decode_set(")]},.;:!?%‰‱»›）〕〉》」』】〗〙〟｝］｡､", nullptr, 0);
  return in_set(s, c);
}
bool is_no_line_end(char32_t c) {
  static const std::u32string s = decode_set("“‘„‛‟‚‹«([{（〔［｛〈《「『【〖〙｢¿¡", nullptr, 0);
  return in_set(s, c);
}
bool is_before_space(char32_t c) {
  static const std::u32string s = decode_set("([{«‹（〔［｛〈《「『【〖〙｢", nullptr, 0);
  return in_set(s, c);
}
// ---------------------------------------------------------------------------
// RowLayout mapping

size_t RowLayout::doc_to_char(size_t off) const {
  size_t rel = off > start ? off - start : 0;
  if (rel > text.size()) rel = text.size();
  uint32_t r = (uint32_t)rel;
  // last piece with doc <= r
  auto it = std::upper_bound(pieces.begin(), pieces.end(), r,
                             [](uint32_t val, const Piece& p) { return val < p.doc; });
  if (it == pieces.begin()) return 0;
  --it;
  const Piece& p = *it;
  if (p.kind == PieceKind::Text) {
    uint32_t end = p.job_char + p.out_chars;
    if (r >= p.doc + p.src_len) return end;
    // characters of text[p.doc .. r)
    size_t cnt = 0;
    size_t pos = p.doc;
    size_t limit = std::min<size_t>(r, text.size());
    while (pos < limit) {
      char32_t cp = 0;
      size_t n = core::utf8_decode(text, pos, cp);
      if (n == 0 || pos + n > limit) break;
      pos += n;
      ++cnt;
    }
    return std::min<uint32_t>(p.job_char + (uint32_t)cnt, end);
  }
  if (p.kind == PieceKind::Replaced) {
    bool past = r > p.doc && r >= p.doc + p.src_len / 2;
    return p.job_char + (past ? p.out_chars : 0);
  }
  bool past = r > p.doc;
  return p.job_char + (past ? p.out_chars : 0);
}

size_t RowLayout::char_to_doc(size_t c) const {
  uint32_t cc = (uint32_t)std::min<size_t>(c, chars);
  auto it = std::upper_bound(pieces.begin(), pieces.end(), cc,
                             [](uint32_t val, const Piece& p) { return val < p.job_char; });
  if (it == pieces.begin()) return start;
  --it;
  const Piece& p = *it;
  if (p.kind == PieceKind::Text) {
    uint32_t k = cc - p.job_char;
    if (k > p.out_chars) k = p.out_chars;
    size_t pos = p.doc;
    size_t enddoc = std::min<size_t>(p.doc + p.src_len, text.size());
    for (uint32_t i = 0; i < k && pos < enddoc; ++i) {
      char32_t cp = 0;
      size_t n = core::utf8_decode(text, pos, cp);
      if (n == 0) break;
      pos += n;
    }
    if (pos > enddoc) pos = enddoc;
    return start + pos;
  }
  bool past = cc >= p.job_char + p.out_chars;
  return start + (past ? p.doc + p.src_len : p.doc);
}

RowLayout::CharPos RowLayout::char_pos(size_t c) const {
  if (lines.empty()) return {0, 0.0f};
  size_t idx = 0;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].char_start <= c) idx = i;
    else break;
  }
  const LaidLine& L = lines[idx];
  size_t cc = c;
  if (cc < L.char_start) cc = L.char_start;
  if (cc > L.char_end) cc = L.char_end;
  size_t k = cc - L.char_start;
  float x = 0.0f;
  if (!L.xs.empty()) x = L.xs[std::min(k, L.xs.size() - 1)];
  else x = L.x_offset;
  return {idx, x};
}

RowLayout::CaretPos RowLayout::caret_pos_for_char(size_t c) const {
  CaretPos out;
  if (lines.empty()) return out;
  CharPos p = char_pos(c);
  const LaidLine& L = lines[p.line];
  out.line = p.line;
  out.x = p.x;
  out.y_top = L.y;
  out.height = L.height;
  out.baseline = L.baseline;
  return out;
}

RowLayout::CaretPos RowLayout::caret_pos(size_t off) const {
  if (table) {
    auto hit = table_segment_at(off);
    if (hit && hit->segment) {
      const Segment* seg = hit->segment;
      CaretPos cp = seg->layout.caret_pos(off);
      cp.x += seg->origin_x;
      cp.y_top += seg->origin_y;
      cp.baseline += seg->origin_y;
      return cp;
    }
  }
  return caret_pos_for_char(doc_to_char(off));
}

size_t RowLayout::char_at(float x, float y) const {
  if (table) {
    auto hit = table_segment_near(x, y);
    if (hit && hit->segment) {
      const Segment* seg = hit->segment;
      return seg->layout.char_at(x - seg->origin_x, y - seg->origin_y);
    }
  }
  if (lines.empty()) return 0;
  size_t li = lines.size() - 1;
  for (size_t i = 0; i < lines.size(); ++i) {
    const LaidLine& L = lines[i];
    if (y < L.y + L.height) {
      li = i;
      break;
    }
  }
  if (y < lines.front().y) li = 0;
  const LaidLine& L = lines[li];
  if (L.xs.empty()) return L.char_start;
  if (x <= L.xs.front()) return L.char_start;
  size_t k = 0;
  for (size_t i = 1; i < L.xs.size(); ++i) {
    if (L.xs[i] <= x) k = i;
    else break;
  }
  if (k + 1 < L.xs.size()) {
    float dl = x - L.xs[k];
    float dr = L.xs[k + 1] - x;
    if (dr < dl) ++k;
  }
  if (k >= L.xs.size()) k = L.xs.size() - 1;
  return L.char_start + k;
}

std::vector<RectF> RowLayout::range_rects(size_t a, size_t b) const {
  if (table) {
    return table->range_rects(a, b);
  }
  std::vector<RectF> out;
  if (lines.empty()) return out;
  if (a > b) std::swap(a, b);
  size_t c1 = doc_to_char(a), c2 = doc_to_char(b);
  CharPos p1 = char_pos(c1), p2 = char_pos(c2);
  if (c1 == c2) {
    const LaidLine& L = lines[p1.line];
    out.push_back(RectF::xywh(p1.x, L.y, 0.0f, L.height));
    return out;
  }
  size_t l1 = p1.line, l2 = p2.line;
  float x1 = p1.x, x2 = p2.x;
  if (l2 > l1 && c2 == lines[l2].char_start) {
    --l2;
    x2 = lines[l2].xs.empty() ? 0.0f : lines[l2].xs.back();
  }
  if (l2 < l1) l2 = l1;
  for (size_t l = l1; l <= l2; ++l) {
    const LaidLine& L = lines[l];
    float xa = (l == l1) ? x1 : (L.xs.empty() ? 0.0f : L.xs[0]);
    float xb = (l == l2) ? std::max(x2, xa) : (L.xs.empty() ? 0.0f : L.xs.back());
    if (l != l1 && l != l2) xa = L.xs.empty() ? 0.0f : L.xs[0];
    if (xb < xa) xb = xa;
    out.push_back(RectF::xywh(xa, L.y, xb - xa, L.height));
  }
  return out;
}

RectF RowLayout::object_rect(const ObjectRun& o) const {
  CharPos p = char_pos(o.job_char);
  if (lines.empty()) return RectF::xywh(0, 0, o.width, o.height);
  const LaidLine& L = lines[p.line];
  float top = L.baseline - o.ascent;
  return RectF::xywh(p.x, top, o.width, o.height);
}

std::pair<size_t, size_t> RowLayout::row_column(size_t off) const {
  if (lines.empty()) return {0, 0};
  size_t c = doc_to_char(off);
  CharPos p = char_pos(c);
  size_t col = c >= lines[p.line].char_start ? c - lines[p.line].char_start : 0;
  return {p.line, col};
}

std::optional<RowLayout::TableHit> RowLayout::table_segment_at(size_t off) const {
  if (!table) return std::nullopt;
  auto hit = table->segment_at(off);  // document-absolute offsets, as segment layouts use
  if (!hit) return std::nullopt;
  TableHit th;
  th.segment = hit->segment;
  th.row = hit->row;
  th.col = hit->col;
  return th;
}

std::optional<RowLayout::TableHit> RowLayout::table_segment_near(float x, float y) const {
  if (!table) return std::nullopt;
  auto hit = table->segment_near(x, y);
  if (!hit) return std::nullopt;
  TableHit th;
  th.segment = hit->segment;
  th.row = hit->row;
  th.col = hit->col;
  return th;
}

// ---------------------------------------------------------------------------
// Final line breaking

namespace {

struct RawLine {
  size_t start = 0;
  size_t end = 0;
  long newline = -1;
};

void finalize_layout(const Style& style, const Props& base, float line_height, float max_width,
                     bool centered, bool break_anywhere, RowLayout& out, std::vector<Atom>& atoms) {
  const size_t n = atoms.size();
  const float maxw = std::max(max_width, 1.0f);
  int base_px = style.px_size(base);
  float base_ascent = base_ascent_in_line(style, base, line_height);

  std::vector<uint8_t> can_break(n, 0);
  for (size_t i = 1; i < n; ++i) {
    const Atom& A = atoms[i - 1];
    const Atom& B = atoms[i];
    if (A.kind == Atom::Kind::Newline || B.kind == Atom::Kind::Newline) {
      can_break[i] = 1;
      continue;
    }
    if (break_anywhere) {
      can_break[i] = 1;
      continue;
    }
    if (B.kind == Atom::Kind::Text && is_no_line_start(B.ch) && is_after_space(B.ch)) {
      if (A.is_space && !A.is_nbsp) {
        size_t j = i - 1;
        while (j > 0 && atoms[j - 1].is_space && !atoms[j - 1].is_nbsp) --j;
        if (j > 0) can_break[j] = 1;
      }
      continue;
    }
    if (B.is_space && !B.is_nbsp) continue;
    if (A.kind == Atom::Kind::Object || B.kind == Atom::Kind::Object) {
      if (B.kind == Atom::Kind::Text && is_no_line_start(B.ch)) continue;
      if (A.kind == Atom::Kind::Text && is_no_line_end(A.ch)) continue;
      can_break[i] = 1;
      continue;
    }
    char32_t a = A.ch, b = B.ch;
    if (A.is_nbsp || B.is_nbsp) continue;
    if (is_no_line_end(a)) continue;
    if (is_no_line_start(b)) continue;
    if (A.is_space) {
      can_break[i] = 1;
      continue;
    }
    bool cjk_a = a >= 0x2E80;
    bool cjk_b = b >= 0x2E80;
    if (cjk_a || cjk_b || is_no_line_start(a) || is_after_space(a)) {
      can_break[i] = 1;
      continue;
    }
    if (a == '-' || a == '/' || a == '\\') can_break[i] = 1;
  }

  std::vector<RawLine> raw;
  size_t i = 0;
  while (i < n) {
    size_t start = i;
    float w = 0.0f;
    size_t last_break = SIZE_MAX;
    size_t cur = i;
    bool placed = false;
    while (cur < n) {
      const Atom& a = atoms[cur];
      if (a.kind == Atom::Kind::Newline) {
        raw.push_back(RawLine{start, cur, (long)cur});
        i = cur + 1;
        placed = true;
        break;
      }
      if (cur > start && w + a.width > maxw + 0.01f) {
        size_t brk = (last_break != SIZE_MAX && last_break > start) ? last_break : cur;
        if (brk > cur) brk = cur;
        raw.push_back(RawLine{start, brk, -1});
        i = brk;
        placed = true;
        break;
      }
      w += a.width;
      if (cur + 1 < n && can_break[cur + 1]) last_break = cur + 1;
      ++cur;
    }
    if (!placed) {
      raw.push_back(RawLine{start, n, -1});
      i = n;
    }
  }
  if (n == 0 || atoms.back().kind == Atom::Kind::Newline) raw.push_back(RawLine{n, n, -1});

  out.lines.clear();
  out.centered = centered;
  out.line_height = line_height;
  float y_cursor = 0.0f;
  float max_line_end = 0.0f;
  for (const RawLine& rl : raw) {
    LaidLine L;
    L.y = y_cursor;
    L.char_start = rl.start < n ? atoms[rl.start].char_index : (uint32_t)out.chars;
    float visual_h = line_height;
    for (size_t k = rl.start; k < rl.end; ++k) {
      if (atoms[k].line_need > visual_h) visual_h = atoms[k].line_need;
    }
    L.height = visual_h;
    // Baseline is relative to the row's top (run.baseline, caret_pos and
    // object_rect all treat it that way), so it must include the line's y.
    L.baseline = y_cursor + (visual_h - line_height) * 0.5f + base_ascent;
    L.has_newline = rl.newline >= 0;
    // Visible width (trailing spaces do not count for centering).
    float vis_w = 0.0f;
    {
      size_t last_solid = rl.end;
      for (size_t k = rl.start; k < rl.end; ++k) {
        const Atom& a = atoms[k];
        if (!(a.kind == Atom::Kind::Text && a.is_space && !a.is_nbsp)) last_solid = k + 1;
      }
      for (size_t k = rl.start; k < last_solid; ++k) vis_w += atoms[k].width;
    }
    float x_off = 0.0f;
    if (centered) x_off = std::max(0.0f, (maxw - vis_w) * 0.5f);
    L.x_offset = x_off;
    L.width = vis_w;
    float cx = x_off;
    L.xs.push_back(cx);
    uint32_t total_chars = 0;
    for (size_t k = rl.start; k < rl.end; ++k) {
      const Atom& a = atoms[k];
      total_chars += a.char_count;
      if (a.kind == Atom::Kind::Object) {
        L.xs.push_back(cx + a.obj_w1);
        cx += a.width;
        L.xs.push_back(cx);
        continue;
      }
      float atom_baseline = L.baseline;
      if (a.raised == 1) atom_baseline -= 0.36f * (float)base_px;
      else if (a.raised == 2) atom_baseline += 0.16f * (float)base_px;
      float ax = cx;
      cx += a.width;
      L.xs.push_back(cx);
      bool merged = false;
      if (!L.runs.empty()) {
        LaidRun& last = L.runs.back();
        if (last.char_start + last.char_count == a.char_index && last.face == a.style.face &&
            last.px == float(a.style.px) && last.color == a.style.color && last.has_bg == a.style.has_bg &&
            (!a.style.has_bg || last.background == a.style.bg) && last.underline == a.style.underline &&
            last.strike == a.style.strike && last.is_virtual == a.virtual_text && last.baseline == atom_baseline) {
          last.text += a.utf8;
          last.width += a.width;
          last.char_count += 1;
          merged = true;
        }
      }
      if (!merged) {
        LaidRun run;
        run.x = ax;
        run.baseline = atom_baseline;
        run.width = a.width;
        run.char_start = a.char_index;
        run.char_count = 1;
        run.face = a.style.face;
        run.px = float(a.style.px);
        run.color = a.style.color;
        run.has_bg = a.style.has_bg;
        run.background = a.style.bg;
        run.underline = a.style.underline;
        run.strike = a.style.strike;
        run.is_virtual = a.virtual_text;
        run.text = a.utf8;
        L.runs.push_back(std::move(run));
      }
    }
    if (rl.newline >= 0) {
      L.char_end = atoms[rl.newline].char_index;
      if (L.char_end < L.char_start + total_chars) L.char_end = L.char_start + total_chars;
    } else {
      L.char_end = L.char_start + total_chars;
    }
    max_line_end = std::max(max_line_end, cx);
    y_cursor += visual_h;
    out.lines.push_back(std::move(L));
  }
  out.height = y_cursor;
  out.width = max_line_end;
}

struct ReplaceItem {
  enum class Type : uint8_t { Object, Text, BadgeR } type = Type::Object;
  uint32_t start = 0;
  uint32_t end = 0;
  const InlineKind* kind = nullptr;
  uint32_t cstart = 0;
  uint32_t cend = 0;
  std::string text;
  std::string label;
  std::string shown;
  bool footnote = false;
};

struct SpanFormat {
  uint32_t start = 0;
  uint32_t end = 0;
  const InlineKind* kind = nullptr;
};

}  // namespace

// ---------------------------------------------------------------------------
// LayoutCtx

LayoutCtx::LayoutCtx(const Style* st, float w, size_t c, size_t a, std::string_view pre,
                     Objects* obj)
    : style(st), width(w), caret(c), anchor(a), preedit(pre), objects(obj) {
  int body_px = std::max(1, int(std::lround(st->body_size)));
  nbsp = Fonts::inst().width("\xC2\xA0", FontFace::Body, float(body_px));
  if (!(nbsp > 0.0f)) nbsp = st->body_size * 0.28f;
  ascent = Fonts::inst().ascent(FontFace::Body, float(body_px));
  if (!(ascent > 0.0f)) ascent = st->body_size * 0.8f;
}

LayoutCtx LayoutCtx::at_width(float w) const {
  LayoutCtx c = *this;
  c.width = std::max(w, 40.0f);
  return c;
}

RowLayout LayoutCtx::blank(size_t start, float height) const {
  RowLayout out;
  out.start = start;
  out.line_height = height;
  out.height = height;
  out.width = 0.0f;
  out.chars = 0;
  LaidLine L;
  L.y = 0.0f;
  L.height = height;
  Props base = Props::make(Face::Body, style->theme.text);
  L.baseline = base_ascent_in_line(*style, base, height);
  L.xs.push_back(0.0f);
  out.lines.push_back(std::move(L));
  return out;
}

RowLayout LayoutCtx::verbatim(const std::string& text, size_t start, const Props& props,
                              float line_height, const std::vector<highlight::Span>& tokens) const {
  RowLayout out;
  out.text = text;
  out.start = start;
  out.line_height = line_height;
  std::vector<Atom> atoms;
  uint32_t chars = 0;
  auto push_segment = [&](size_t a, size_t b, const Props& pr) {
    if (a >= b) return;
    StyleInfo si = resolve_style(*style, pr);
    uint32_t start_char = chars;
    size_t i = a;
    while (i < b) {
      char32_t cp = 0;
      size_t n = core::utf8_decode(text, i, cp);
      if (n == 0 || i + n > b) break;
      Atom at;
      at.style = si;
      at.char_index = chars;
      at.ch = cp;
      if (cp == '\n' || cp == '\r') {
        at.kind = Atom::Kind::Newline;
        at.width = 0.0f;
      } else if (cp == '\t') {
        at.kind = Atom::Kind::Text;
        at.utf8 = "\t";
        at.is_tab = true;
        float sp = measure_char(si.face, si.px, ' ', " ");
        at.width = sp * float(style->tab_width);
      } else {
        at.kind = Atom::Kind::Text;
        at.utf8.assign(text, i, n);
        at.is_space = (cp == ' ');
        at.is_nbsp = (cp == 0xA0);
        at.width = measure_char(si.face, si.px, cp, at.utf8);
      }
      atoms.push_back(std::move(at));
      chars += 1;
      i += n;
    }
    out.pieces.push_back(Piece{PieceKind::Text, start_char, (uint32_t)a, chars - start_char, (uint32_t)(b - a)});
  };
  if (!text.empty()) {
    if (tokens.empty()) {
      push_segment(0, text.size(), props);
    } else {
      std::vector<uint32_t> bounds;
      bounds.push_back(0);
      bounds.push_back((uint32_t)text.size());
      for (const auto& sp : tokens) {
        bounds.push_back((uint32_t)std::min<size_t>(sp.start, text.size()));
        bounds.push_back((uint32_t)std::min<size_t>(sp.end, text.size()));
      }
      std::sort(bounds.begin(), bounds.end());
      bounds.erase(std::unique(bounds.begin(), bounds.end()), bounds.end());
      for (size_t k = 0; k + 1 < bounds.size(); ++k) {
        uint32_t a = bounds[k], b = bounds[k + 1];
        if (a == b) continue;
        highlight::Token tok = highlight::Token::Plain;
        for (const auto& sp : tokens) {
          if (sp.start <= a && a < sp.end) {
            tok = sp.token;
            break;
          }
        }
        Props p = props;
        if (tok != highlight::Token::Plain) p.color = style->token(tok);
        push_segment(a, b, p);
      }
    }
  }
  out.chars = chars;
  finalize_layout(*style, props, line_height, width, false, true, out, atoms);
  return out;
}

RowLayout LayoutCtx::standing_for(const std::string& source, const std::string& shown, size_t start,
                                  const Props& props, float line_height) const {
  RowLayout out;
  out.text = source;
  out.start = start;
  out.line_height = line_height;
  std::vector<Atom> atoms;
  uint32_t chars = 0;
  StyleInfo si = resolve_style(*style, props);
  size_t i = 0;
  while (i < shown.size()) {
    char32_t cp = 0;
    size_t n = core::utf8_decode(shown, i, cp);
    if (n == 0) break;
    Atom at;
    at.style = si;
    at.char_index = chars;
    at.ch = cp;
    at.kind = Atom::Kind::Text;
    at.utf8.assign(shown, i, n);
    at.is_space = (cp == ' ');
    at.is_nbsp = (cp == 0xA0);
    at.width = measure_char(si.face, si.px, cp, at.utf8);
    atoms.push_back(std::move(at));
    chars += 1;
    i += n;
  }
  if (chars > 0) out.pieces.push_back(Piece{PieceKind::Replaced, 0, 0, chars, (uint32_t)source.size()});
  out.chars = chars;
  finalize_layout(*style, props, line_height, width, false, false, out, atoms);
  return out;
}

RowLayout LayoutCtx::text_row(const core::TextBuffer& buf, core::Structure& st, core::InlineCache& cache,
                              size_t top, size_t el_index, bool active) const {
  const uint32_t base_line = st.tops[top].lines.start;
  std::shared_ptr<const core::InlineDoc> inline_doc =
      core::ensure_inline(st.tops[top].elements[el_index], base_line, buf, cache, st.defs, st.lang);
  const core::Element& el = st.tops[top].elements[el_index];
  const core::TextEl* te = el.text_el();
  if (!te) return blank(buf.line_start((base_line + el.lines.start)), style->line_height);
  TextKind kind = te->kind;
  std::pair<Props, float> bp = style->base_props(kind, &st);
  Props base = bp.first;
  float line_height = bp.second;
  size_t count = el.lines.len();
  std::string text;
  std::vector<uint32_t> line_off, line_len;
  line_off.reserve(count);
  line_len.reserve(count);
  for (size_t k = 0; k < count; ++k) {
    uint32_t abs = (base_line + el.lines.start) + (uint32_t)k;
    if (k > 0) text.push_back('\n');
    line_off.push_back((uint32_t)text.size());
    std::string_view piece = abs < buf.line_count() ? buf.line_text(abs) : std::string_view();
    text.append(piece);
    line_len.push_back((uint32_t)piece.size());
  }
  size_t start = buf.line_start((size_t)(base_line + el.lines.start));
  if (!active && kind.tag == TextKind::Tag::AdmonitionTitle) {
    std::string label = core::admonition_default_title(kind.adm);
    std::string shown;
    if (label.empty()) shown = kind.title;
    else if (kind.title.empty()) shown = label;
    else shown = label + ": " + kind.title;
    std::string source;
    for (size_t k = 0; k < count; ++k) {
      if (k > 0) source.push_back('\n');
      uint32_t abs = base_line + el.lines.start + (uint32_t)k;
      if (abs < buf.line_count()) source.append(buf.line_text(abs));
    }
    std::pair<Props, float> ap = style->base_props(kind, nullptr);
    Props props = ap.first;
    uint8_t ai = core::admonition_index(kind.adm);
    if (ai < 10) props.color = style->theme.admon[ai].accent;
    return standing_for(source, shown, start, props, ap.second);
  }
  return lay(text, start, line_off, line_len, el, inline_doc, st.defs, base_line, st.lang, base,
             line_height, active);
}

RowLayout LayoutCtx::lay(const std::string& text, size_t start, const std::vector<uint32_t>& line_off,
                         const std::vector<uint32_t>& line_len, const core::Element& el,
                         const std::shared_ptr<const core::InlineDoc>& inline_doc,
                         const core::DocDefs& defs, uint32_t base_line, core::DocLang lang,
                         const Props& base, float line_height, bool active) const {
  const Style& st = *style;
  const Theme& theme = st.theme;
  TextKind kind;
  if (const core::TextEl* te = el.text_el()) kind = te->kind;
  else kind = TextKind::paragraph();
  const size_t count = line_off.size();
  const uint32_t total = (uint32_t)text.size();
  const bool soft = !active && !keeps_line_breaks(kind);
  const bool markdown = (lang == core::DocLang::Markdown);
  auto rel = [&](size_t off) -> uint32_t {
    uint32_t r = (uint32_t)(off > start ? off - start : 0);
    return std::min(r, total);
  };
  bool has_own = el.own.has_value();
  uint32_t own_from = 0, own_up_to = 0;
  if (has_own) {
    own_from = rel(start + el.own->start);
    own_up_to = rel(start + el.own->end);
  }
  bool caret_here = caret >= start && caret <= start + (size_t)total;
  bool has_sel = false;
  uint32_t sel_lo = 0, sel_hi = 0;
  if (caret_here) {
    uint32_t a = rel(std::min(anchor, caret));
    uint32_t b = rel(std::max(anchor, caret));
    if (has_own) {
      if (a < own_up_to && b > own_from) {
        has_sel = true;
        sel_lo = std::max(a, own_from);
        sel_hi = std::min(b, own_up_to);
      }
    } else {
      has_sel = true;
      sel_lo = a;
      sel_hi = b;
    }
  }
  const std::vector<uint32_t>& iline_starts = inline_doc->line_starts;
  auto inline_to_rel = [&](uint32_t off) -> uint32_t {
    // row = last line_starts <= off, clamped to count-1
    size_t row = 0;
    if (!iline_starts.empty()) {
      auto it = std::upper_bound(iline_starts.begin(), iline_starts.end(), off);
      row = it == iline_starts.begin() ? 0 : size_t(it - iline_starts.begin() - 1);
    }
    if (row >= count) row = count - 1;
    uint32_t col = off > iline_starts[row] ? off - iline_starts[row] : 0;
    uint32_t len = line_len[row];
    uint32_t hs = row < el.hidden_start.size() ? el.hidden_start[row] : 0;
    if (hs > len) hs = len;
    uint32_t he = row < el.hidden_end.size() ? el.hidden_end[row] : 0;
    if (he > len - hs) he = len - hs;
    uint32_t maxcol = len - hs - he;
    return line_off[row] + hs + std::min(col, maxcol);
  };

  std::vector<std::pair<uint32_t, uint32_t>> hidden_ranges;
  std::vector<std::pair<uint32_t, uint32_t>> never_ranges;
  std::vector<std::pair<uint32_t, uint32_t>> markers;
  std::vector<ReplaceItem> replaced;
  std::vector<Badge> badges;
  std::vector<SpanFormat> formats;
  std::vector<std::pair<uint32_t, bool>> breaks;
  std::vector<uint32_t> points;
  points.push_back(0);
  points.push_back(total);

  bool has_definition = false;
  std::string def_label, def_shown;
  if (kind.tag == TextKind::Tag::FootnoteDef) {
    has_definition = true;
    def_label = kind.label;
    auto num = defs.footnote_number(kind.label);
    def_shown = num ? std::to_string(*num) : kind.label;
  }
  bool has_definition_at = false;
  uint32_t definition_at_a = 0, definition_at_b = 0;

  for (size_t i = 0; i < count; ++i) {
    uint32_t lo = line_off[i];
    uint32_t len = line_len[i];
    uint32_t hs = i < el.hidden_start.size() ? el.hidden_start[i] : 0;
    if (hs > len) hs = len;
    uint32_t he = i < el.hidden_end.size() ? el.hidden_end[i] : 0;
    if (he > len - hs) he = len - hs;
    uint32_t vlo = lo + hs;
    uint32_t vhi = lo + len - he;
    points.push_back(lo);
    points.push_back(vlo);
    points.push_back(vhi);
    points.push_back(lo + len);
    auto markup = [&](uint32_t a, uint32_t b) {
      if (a >= b) return;
      points.push_back(a);
      points.push_back(b);
      uint32_t from = a, up_to = b;
      if (has_own) {
        from = std::max(a, own_from);
        up_to = std::min(b, own_up_to);
        if (from > up_to) from = up_to;
      }
      if (!active) {
        hidden_ranges.emplace_back(a, b);
        return;
      }
      if (a < from) {
        hidden_ranges.emplace_back(a, from);
        points.push_back(a);
        points.push_back(from);
      }
      if (up_to < b) {
        hidden_ranges.emplace_back(up_to, b);
        points.push_back(up_to);
        points.push_back(b);
      }
      if (from < up_to) markers.emplace_back(from, up_to);
    };
    bool inside_label = has_sel && sel_lo < vlo && sel_hi > lo;
    bool label_as_badge = (i == 0 && hs > 0 && !inside_label && has_definition);
    if (label_as_badge) {
      has_definition_at = true;
      definition_at_a = lo;
      definition_at_b = vlo;
      ReplaceItem r;
      r.type = ReplaceItem::Type::BadgeR;
      r.start = lo;
      r.end = vlo;
      r.label = def_label;
      r.shown = def_shown;
      r.footnote = true;
      replaced.push_back(std::move(r));
    } else {
      markup(lo, vlo);
    }
    markup(vhi, lo + len);
    if (soft) {
      std::string_view visible(text.data() + vlo, vhi - vlo);
      size_t te = visible.size();
      while (te > 0 && visible[te - 1] == ' ') --te;
      std::string_view trimmed = visible.substr(0, te);
      bool backslash = markdown && trimmed.size() >= 1 && trimmed.back() == '\\' &&
                       !(trimmed.size() >= 2 && trimmed[trimmed.size() - 2] == '\\');
      bool hard = backslash || (markdown && visible.size() - trimmed.size() >= 2);
      size_t shown = trimmed.size() - (backslash ? 1 : 0);
      if (shown < visible.size()) {
        hidden_ranges.emplace_back(vlo + (uint32_t)shown, vhi);
        points.push_back(vlo + (uint32_t)shown);
      }
      if (i + 1 < count) breaks.emplace_back(lo + len, hard);
    }
  }

  uint32_t note_until = 0;
  for (const InlineSpan& span : inline_doc->spans) {
    uint32_t s = inline_to_rel(span.start);
    uint32_t cs = inline_to_rel(span.content_start);
    uint32_t ce = inline_to_rel(span.content_end);
    uint32_t e = inline_to_rel(span.end);
    if (s >= e) continue;
    cs = std::clamp(cs, s, e);
    ce = std::clamp(ce, s, e);
    bool revealed = has_sel && sel_lo <= e && sel_hi >= s;
    if (revealed) {
      points.push_back(s);
      points.push_back(cs);
      points.push_back(ce);
      points.push_back(e);
      markers.emplace_back(s, cs);
      markers.emplace_back(ce, e);
      formats.push_back(SpanFormat{std::max(cs, s), std::max(ce, s), &span.kind});
      continue;
    }
    if (s < note_until) continue;
    const InlineKind& k = span.kind;
    if (k.tag == InlineTag::Math || k.tag == InlineTag::Image) {
      ReplaceItem r;
      r.type = ReplaceItem::Type::Object;
      r.start = s;
      r.end = e;
      r.kind = &k;
      r.cstart = cs;
      r.cend = ce;
      replaced.push_back(std::move(r));
    } else if (k.tag == InlineTag::Symbol) {
      ReplaceItem r;
      r.type = ReplaceItem::Type::Text;
      r.start = s;
      r.end = e;
      r.text = k.text;
      replaced.push_back(std::move(r));
    } else if (k.tag == InlineTag::Note) {
      size_t row = 0;
      if (!iline_starts.empty()) {
        auto it = std::upper_bound(iline_starts.begin(), iline_starts.end(), span.start);
        row = it == iline_starts.begin() ? 0 : size_t(it - iline_starts.begin() - 1);
      }
      if (row >= count) row = count - 1;
      uint32_t line = base_line + el.lines.start + (uint32_t)row;
      uint32_t column = s >= line_off[row] ? s - line_off[row] : 0;
      size_t number = 1;
      for (const auto& dn : defs.notes) {
        if (dn.footnote == k.note.footnote && (dn.line < line || (dn.line == line && dn.column < column))) ++number;
      }
      ReplaceItem r;
      r.type = ReplaceItem::Type::BadgeR;
      r.start = s;
      r.end = e;
      r.shown = std::to_string(number);
      r.footnote = k.note.footnote;
      replaced.push_back(std::move(r));
      note_until = e;
    } else if (k.tag == InlineTag::FootnoteRef) {
      auto num = defs.footnote_number(k.label);
      ReplaceItem r;
      r.type = ReplaceItem::Type::BadgeR;
      r.start = s;
      r.end = e;
      r.label = k.label;
      r.shown = num ? std::to_string(*num) : k.label;
      r.footnote = true;
      replaced.push_back(std::move(r));
    } else if (k.tag == InlineTag::Escape) {
      uint32_t end = std::min(std::max(cs, s + 1), e);
      hidden_ranges.emplace_back(s, end);
      never_ranges.emplace_back(s, end);
      points.push_back(s);
      points.push_back(cs);
      points.push_back(e);
      formats.push_back(SpanFormat{std::max(cs, s), e, &k});
    } else {
      if (s < cs) hidden_ranges.emplace_back(s, cs);
      if (ce < e) hidden_ranges.emplace_back(ce, e);
      points.push_back(s);
      points.push_back(cs);
      points.push_back(ce);
      points.push_back(e);
      formats.push_back(SpanFormat{std::max(cs, s), std::max(ce, s), &k});
    }
  }
  for (const auto& r : replaced) {
    points.push_back(r.start);
    points.push_back(r.end);
  }
  // merge hidden ranges
  std::sort(hidden_ranges.begin(), hidden_ranges.end());
  std::vector<std::pair<uint32_t, uint32_t>> merged;
  for (const auto& hr : hidden_ranges) {
    if (hr.first >= hr.second) continue;
    if (!merged.empty() && hr.first <= merged.back().second) {
      if (hr.second > merged.back().second) merged.back().second = hr.second;
    } else {
      merged.push_back(hr);
    }
  }
  std::sort(markers.begin(), markers.end());
  std::sort(replaced.begin(), replaced.end(), [](const ReplaceItem& a, const ReplaceItem& b) {
    if (a.start != b.start) return a.start < b.start;
    return a.end < b.end;
  });
  std::sort(formats.begin(), formats.end(), [](const SpanFormat& a, const SpanFormat& b) {
    if (a.start != b.start) return a.start < b.start;
    return a.end < b.end;
  });
  std::sort(breaks.begin(), breaks.end());
  std::sort(points.begin(), points.end());
  points.erase(std::unique(points.begin(), points.end()), points.end());

  auto contains = [](const std::vector<std::pair<uint32_t, uint32_t>>& v, uint32_t p) {
    auto it = std::upper_bound(v.begin(), v.end(), p, [](uint32_t val, const std::pair<uint32_t, uint32_t>& pr) {
      return val < pr.first;
    });
    if (it == v.begin()) return false;
    --it;
    return it->second > p;
  };

  bool has_caret_rel = caret_here;
  uint32_t caret_rel = caret_here ? rel(caret) : 0;

  std::vector<Atom> atoms;
  std::vector<Piece> pieces;
  std::vector<ObjectRun> out_objects;
  std::vector<Badge> out_badges;
  uint32_t chars = 0;

  auto push_piece = [&](PieceKind pk, uint32_t doc, uint32_t src_len, std::string_view shown, const Props& props) {
    if (shown.empty()) return;
    Props p = props;
    if (pk == PieceKind::Virtual) p.underline = true;
    StyleInfo si = resolve_style(st, p);
    uint32_t start_char = chars;
    size_t i = 0;
    while (i < shown.size()) {
      char32_t cp = 0;
      size_t n = core::utf8_decode(shown, i, cp);
      if (n == 0) break;
      Atom a;
      a.style = si;
      a.char_index = chars;
      a.ch = cp;
      if (cp == '\n' || cp == '\r') {
        a.kind = Atom::Kind::Newline;
        a.width = 0.0f;
      } else if (cp == '\t') {
        a.kind = Atom::Kind::Text;
        a.utf8 = "\t";
        a.is_tab = true;
        float sp = measure_char(si.face, si.px, ' ', " ");
        a.width = sp * float(st.tab_width);
      } else {
        a.kind = Atom::Kind::Text;
        a.utf8.assign(shown, i, n);
        a.is_space = (cp == ' ');
        a.is_nbsp = (cp == 0xA0);
        a.virtual_text = (pk == PieceKind::Virtual);
        a.width = measure_char(si.face, si.px, cp, a.utf8);
      }
      atoms.push_back(std::move(a));
      chars += 1;
      i += n;
    }
    uint32_t out_chars = chars - start_char;
    pieces.push_back(Piece{pk, start_char, doc, out_chars, src_len});
  };

  size_t next_format = 0;
  size_t next_replaced = 0;
  std::vector<size_t> stack;
  auto props_here = [&](bool marker) -> Props {
    Props p = base;
    for (size_t idx : stack) apply_kind(p, *formats[idx].kind, st);
    if (marker) {
      p.color = theme.faint;
      p.italics = false;
      p.underline = false;
      p.strikethrough = false;
    }
    return p;
  };

  for (size_t pi = 0; pi + 1 < points.size(); ++pi) {
    uint32_t p = points[pi];
    uint32_t q = points[pi + 1];
    if (!preedit.empty() && has_caret_rel && caret_rel == p && !contains(merged, p)) {
      push_piece(PieceKind::Virtual, p, 0, preedit, props_here(false));
    }
    if (contains(merged, p)) {
      if (next_replaced < replaced.size() && replaced[next_replaced].start == p) next_replaced++;
      continue;
    }
    if (next_replaced < replaced.size() && replaced[next_replaced].start == p) {
      ReplaceItem rep = replaced[next_replaced];
      next_replaced++;
      if (rep.type == ReplaceItem::Type::Object) {
        const InlineKind& kind_in = *rep.kind;
        std::string raw = text.substr(rep.cstart, rep.cend - rep.cstart);
        std::string source = core::math_source_of(kind_in, raw);
        auto obj = ObjKind::of_inline(kind_in);
        if (!obj) continue;
        Fit fit = objects ? objects->measure(*obj, source, fit_width(), base.scale, st) : Fit::source();
        if (!fit.sized) {
          bool error = fit.has_error;
          if (p < rep.cstart) {
            std::string_view del(text.data() + p, rep.cstart - p);
            push_piece(PieceKind::Text, p, rep.cstart - p, del, props_here(true));
          }
          Props pr = props_here(false);
          pr.italics = false;
          pr.underline = false;
          pr.strikethrough = false;
          if (kind_in.tag == InlineTag::Math) {
            pr.face = Face::Code;
            pr.background = theme.math_bg;
          } else {
            pr.face = Face::Body;
          }
          if (error) {
            pr.color = theme.error;
            pr.underline = true;
          }
          std::string shown = source;
          if (shown.empty() && kind_in.tag == InlineTag::Image) shown = kind_in.src;
          push_piece(PieceKind::Replaced, rep.cstart, rep.cend - rep.cstart, shown, pr);
          if (rep.cend < rep.end) {
            std::string_view del(text.data() + rep.cend, rep.end - rep.cend);
            push_piece(PieceKind::Text, rep.cend, rep.end - rep.cend, del, props_here(true));
          }
          continue;
        }
        float base_ascent = base_ascent_in_line(st, base, line_height);
        float needed = row_height_for(fit.size, line_height, base_ascent);
        uint32_t job = chars;
        Atom a;
        a.kind = Atom::Kind::Object;
        a.char_index = job;
        a.char_count = 2;
        a.width = std::max(fit.size.width, nbsp);
        a.obj_w1 = std::min(nbsp, a.width);
        a.line_need = needed;
        a.object_index = (int)out_objects.size();
        atoms.push_back(std::move(a));
        ObjectRun orun;
        orun.kind = kind_in;
        orun.doc_start = start + p;
        orun.doc_end = start + rep.end;
        orun.content_start = start + rep.cstart;
        orun.content_end = start + rep.cend;
        orun.job_char = job;
        orun.width = fit.size.width;
        orun.height = fit.size.height;
        orun.ascent = fit.size.ascent;
        orun.scale = base.scale;
        out_objects.push_back(std::move(orun));
        pieces.push_back(Piece{PieceKind::Replaced, job, p, 2, rep.end - p});
        chars += 2;
        continue;
      }
      if (rep.type == ReplaceItem::Type::Text) {
        push_piece(PieceKind::Replaced, p, rep.end - p, rep.text, props_here(false));
        continue;
      }
      if (rep.type == ReplaceItem::Type::BadgeR) {
        Props pr = props_here(false);
        pr.scale *= 0.75f;
        pr.raised = 1;
        pr.color = theme.link;
        uint32_t before_chars = chars;
        push_piece(PieceKind::Replaced, p, rep.end - p, rep.shown, pr);
        (void)before_chars;
        if (rep.footnote) {
          Badge b;
          b.doc_start = p;
          b.doc_end = rep.end;
          b.label = rep.label;
          b.shown = rep.shown;
          b.definition = has_definition_at && definition_at_a == p && definition_at_b == rep.end;
          out_badges.push_back(std::move(b));
        }
        continue;
      }
      continue;
    }
    while (!stack.empty() && formats[stack.back()].end <= p) stack.pop_back();
    while (next_format < formats.size() && formats[next_format].start <= p) {
      stack.push_back(next_format);
      next_format++;
    }
    bool is_newline_soft = (q - p == 1 && text[p] == '\n' && soft);
    std::string_view shown(text.data() + p, q - p);
    if (is_newline_soft) {
      bool hard = false;
      auto it = std::lower_bound(breaks.begin(), breaks.end(), std::make_pair(p, false));
      if (it != breaks.end() && it->first == p) hard = it->second;
      shown = hard ? std::string_view("\n", 1) : std::string_view(" ", 1);
    }
    bool marker = contains(markers, p);
    push_piece(PieceKind::Text, p, q - p, shown, props_here(marker));
  }

  RowLayout out;
  out.text = text;
  out.start = start;
  out.pieces = std::move(pieces);
  out.objects = std::move(out_objects);
  out.badges = std::move(out_badges);
  std::sort(never_ranges.begin(), never_ranges.end());
  for (const auto& nr : never_ranges) {
    if (nr.first < nr.second) out.hidden.push_back(RowLayout::ByteRange{nr.first, nr.second});
  }
  out.chars = chars;
  out.line_height = line_height;
  finalize_layout(st, base, line_height, width, kind.tag == TextKind::Tag::Centered, false, out, atoms);
  return out;
}

std::optional<ObjKind> ObjKind::of_inline(const core::InlineKind& k) {
  if (k.tag == core::InlineTag::Math) {
    ObjKind o;
    o.type = ObjKind::Type::Math;
    o.display = k.display;
    return o;
  }
  if (k.tag == core::InlineTag::Image) {
    ObjKind o;
    o.type = ObjKind::Type::Image;
    o.src = k.src;
    o.alt = k.alt;
    return o;
  }
  return std::nullopt;
}

}  // namespace macabea::app
