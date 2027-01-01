#include "app/rows.h"

#include <algorithm>
#include <tuple>

namespace macabea::app {

using core::ElData;
using core::TopKind;

bool keeps_line_breaks(const core::TextKind& kind) {
  using Tag = core::TextKind::Tag;
  switch (kind.tag) {
    case Tag::Comment:
    case Tag::Meta:
    case Tag::LineBlock:
    case Tag::Centered:
    case Tag::Abstract:
    case Tag::Author:
    case Tag::AdmonitionTitle:
      return true;
    default:
      return false;
  }
}

namespace {
Row blank_row(uint32_t line) {
  Row r;
  r.kind = RowKind::Blank;
  r.el = NO_EL;
  r.line = line;
  return r;
}
void source_rows(std::vector<Row>& out, uint32_t el, uint32_t first, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    Row r;
    r.kind = RowKind::Line;
    r.el = el;
    r.line = first + i;
    r.sub = i;
    out.push_back(r);
  }
}
}  // namespace

void build_top(const core::Structure& st, size_t t, const int* active_el, std::vector<Row>& out) {
  const core::TopBlock& top = st.tops[t];
  uint32_t top_len = (uint32_t)top.lines.len();
  if (top.kind == TopKind::Gap || top.elements.empty()) {
    for (uint32_t line = 0; line < top_len; ++line) out.push_back(blank_row(line));
    return;
  }
  uint32_t covered = 0;
  for (size_t index = 0; index < top.elements.size(); ++index) {
    const core::Element& el = top.elements[index];
    uint32_t upto = std::min(el.lines.start, top_len);
    for (uint32_t line = covered; line < upto; ++line) out.push_back(blank_row(line));
    uint32_t first = el.lines.start;
    uint32_t count = (uint32_t)el.lines.len();
    bool active = active_el && *active_el == (int)index;
    if (std::holds_alternative<core::TextEl>(el.data)) {
      Row r;
      r.kind = RowKind::Text;
      r.el = (uint32_t)index;
      r.line = first;
      out.push_back(r);
      covered = first + count;
    } else if (std::holds_alternative<core::CodeEl>(el.data)) {
      const core::CodeEl& code = std::get<core::CodeEl>(el.data);
      uint32_t head = std::min<uint32_t>((uint32_t)(code.content.start - first), count);
      uint32_t body = std::min<uint32_t>((uint32_t)code.content.len(), count - head);
      if (head > 0) {
        Row r;
        r.kind = RowKind::CodeHead;
        r.el = (uint32_t)index;
        r.line = first;
        out.push_back(r);
        for (uint32_t i = 1; i < head; ++i) {
          Row g;
          g.kind = RowKind::CodeGap;
          g.el = (uint32_t)index;
          g.line = first + i;
          g.sub = i;
          out.push_back(g);
        }
      }
      for (uint32_t i = 0; i < body; ++i) {
        Row r;
        r.kind = RowKind::CodeLine;
        r.el = (uint32_t)index;
        r.line = first + head + i;
        r.sub = i;
        out.push_back(r);
      }
      for (uint32_t i = head + body; i < count; ++i) {
        Row r;
        r.kind = RowKind::CodeTail;
        r.el = (uint32_t)index;
        r.line = first + i;
        r.sub = i;
        out.push_back(r);
      }
      covered = first + count;
    } else if (!active && (std::holds_alternative<core::MathEl>(el.data) ||
                           std::holds_alternative<core::ImagesEl>(el.data) ||
                           std::holds_alternative<core::RuleData>(el.data))) {
      Row r;
      r.el = (uint32_t)index;
      r.line = first;
      if (std::holds_alternative<core::MathEl>(el.data)) r.kind = RowKind::Math;
      else if (std::holds_alternative<core::ImagesEl>(el.data)) r.kind = RowKind::Images;
      else r.kind = RowKind::Rule;
      out.push_back(r);
      covered = first + count;
    } else if (std::holds_alternative<core::TableEl>(el.data)) {
      Row r;
      r.kind = RowKind::Table;
      r.el = (uint32_t)index;
      r.line = first;
      out.push_back(r);
      covered = first + count;
    } else {
      // A widget whose source is being edited.
      source_rows(out, (uint32_t)index, first, count);
      covered = first + count;
    }
  }
  for (uint32_t line = covered; line < top_len; ++line) out.push_back(blank_row(line));
}

size_t Rows::top_of_row(size_t row) const {
  auto it = std::upper_bound(top_rows.begin(), top_rows.end(), (uint32_t)row);
  if (it == top_rows.begin()) return 0;
  return size_t(it - top_rows.begin() - 1);
}

int Rows::row_at_line(const core::Structure& st, uint32_t line) const {
  if (version != st.version || top_rows.size() != st.tops.size() + 1) return -1;
  auto top = st.top_at_line(line);
  if (!top) return -1;
  size_t t = *top;
  uint32_t rel = line - st.tops[t].lines.start;
  auto range = top_range(t);
  if (range.first >= rows.size()) return -1;
  size_t lo = range.first, hi = std::min(range.second, rows.size());
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (rows[mid].line <= rel) lo = mid + 1;
    else hi = mid;
  }
  if (lo == range.first) return -1;
  return int(lo - 1);
}

uint32_t Rows::line_count(const core::Structure& st, size_t row) const {
  const Row& r = rows[row];
  if (r.kind == RowKind::Text || r.kind == RowKind::Table || r.kind == RowKind::Math ||
      r.kind == RowKind::Images) {
    size_t t = top_of_row(row);
    if (t < st.tops.size() && r.el < st.tops[t].elements.size())
      return (uint32_t)st.tops[t].elements[r.el].lines.len();
  }
  return 1;
}

std::pair<size_t, size_t> Rows::doc_range(const core::Structure& st, const core::TextBuffer& buf,
                                          size_t row) const {
  const Row& r = rows[row];
  size_t t = top_of_row(row);
  const core::TopBlock& top = st.tops[t];
  size_t max_line = buf.line_count() > 0 ? buf.line_count() - 1 : 0;
  size_t first = std::min<size_t>(top.lines.start + r.line, max_line);
  uint32_t count = line_count(st, row);
  size_t start = buf.line_start(first);
  size_t end = (first + count) >= buf.line_count() ? buf.len() : buf.line_start(first + count);
  return {start, end};
}

std::pair<size_t, float> Rows::row_at_y(float yv) const {
  if (rows.empty()) return {0, 0.0f};
  auto it = std::upper_bound(y.begin(), y.end(), yv);
  size_t i = it == y.begin() ? 0 : size_t(it - y.begin() - 1);
  if (i >= rows.size()) i = rows.size() - 1;
  return {i, std::max(0.0f, yv - y[i])};
}

void Rows::sync(const core::Structure& st, const std::pair<uint64_t, core::parse::Splice>* change,
                bool active, size_t a_top, uint32_t a_el,
                const std::function<float(const Row&)>& estimate) {
  bool structure_changed = st.version != version;
  bool active_changed = (has_active != active) || (active && (active_top != a_top || active_el != a_el));
  if (!structure_changed && !active_changed) return;
  bool prev_has = has_active;
  size_t prev_top = active_top;
  has_active = active;
  if (active) {
    active_top = a_top;
    active_el = a_el;
  }
  if (top_rows.empty()) {
    full(st, estimate);
    return;
  }
  if (!structure_changed) {
    if (prev_has && prev_top < top_count) rebuild_range(st, prev_top, prev_top + 1, prev_top + 1, estimate);
    if (active && (!prev_has || prev_top != active_top) && active_top < top_count)
      rebuild_range(st, active_top, active_top + 1, active_top + 1, estimate);
    return;
  }
  version = st.version;
  size_t from = 0, to = st.tops.size();
  if (change && change->first == st.version) {
    from = change->second.start;
    to = std::min(st.tops.size(), change->second.start + change->second.len);
  }
  size_t tail = st.tops.size() - to;
  bool consistent = from <= top_count && tail <= top_count - from;
  if (!consistent) {
    full(st, estimate);
    return;
  }
  rebuild_range(st, from, to, top_count - tail, estimate);
}

void Rows::full(const core::Structure& st, const std::function<float(const Row&)>& estimate) {
  rows.clear();
  heights.clear();
  top_rows.clear();
  top_rows.push_back(0);
  y.clear();
  y.push_back(0.0f);
  top_count = 0;
  version = st.version;
  rebuild_range(st, 0, st.tops.size(), 0, estimate);
}

void Rows::rebuild_range(const core::Structure& st, size_t from, size_t to, size_t old_to,
                         const std::function<float(const Row&)>& estimate) {
  if (from > to || to > st.tops.size() || from >= top_rows.size()) {
    full(st, estimate);
    return;
  }
  size_t first_row = top_rows[from];
  size_t last_row = old_to < top_rows.size() ? top_rows[old_to] : rows.size();
  if (last_row > rows.size()) last_row = rows.size();
  if (first_row > rows.size()) first_row = rows.size();
  if (last_row < first_row) last_row = first_row;

  std::vector<Row> new_rows;
  std::vector<uint32_t> offsets;
  offsets.reserve(to - from);
  for (size_t t = from; t < to; ++t) {
    offsets.push_back((uint32_t)(first_row + new_rows.size()));
    int ael = -1;
    if (has_active && active_top == t) ael = (int)active_el;
    build_top(st, t, has_active && active_top == t ? &ael : nullptr, new_rows);
  }
  std::vector<float> new_heights;
  new_heights.reserve(new_rows.size());
  for (const Row& r : new_rows) new_heights.push_back(estimate(r));
  int64_t delta_rows = (int64_t)new_rows.size() - (int64_t)(last_row - first_row);

  rows.erase(rows.begin() + (ptrdiff_t)first_row, rows.begin() + (ptrdiff_t)last_row);
  rows.insert(rows.begin() + (ptrdiff_t)first_row, new_rows.begin(), new_rows.end());
  heights.erase(heights.begin() + (ptrdiff_t)first_row, heights.begin() + (ptrdiff_t)last_row);
  heights.insert(heights.begin() + (ptrdiff_t)first_row, new_heights.begin(), new_heights.end());
  if (old_to > top_rows.size()) old_to = top_rows.size();
  top_rows.erase(top_rows.begin() + (ptrdiff_t)from, top_rows.begin() + (ptrdiff_t)old_to);
  top_rows.insert(top_rows.begin() + (ptrdiff_t)from, offsets.begin(), offsets.end());
  for (size_t i = to; i < top_rows.size(); ++i) {
    int64_t v = (int64_t)top_rows[i] + delta_rows;
    top_rows[i] = (uint32_t)std::max<int64_t>(0, v);
  }
  int64_t new_count = (int64_t)top_count + (int64_t)to - (int64_t)old_to;
  top_count = (size_t)std::max<int64_t>(0, new_count);
  y.resize(rows.size() + 1, 0.0f);
  y[0] = 0.0f;
  for (size_t i = 0; i < rows.size(); ++i) y[i + 1] = y[i] + heights[i];
}

void Rows::set_height(size_t row, float height) {
  if (row >= heights.size()) return;
  if (heights[row] != height) {
    heights[row] = height;
    recompute_from(row);
  }
}

void Rows::recompute_from(size_t row) {
  if (y.size() < rows.size() + 1) y.resize(rows.size() + 1, 0.0f);
  for (size_t i = row; i < rows.size(); ++i) y[i + 1] = y[i] + heights[i];
}

}  // namespace macabea::app
