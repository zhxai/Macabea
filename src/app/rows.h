// The row list: which physical lines of the document form one visual row.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "core/model.h"
#include "core/parse.h"

namespace macabea::app {

constexpr uint32_t NO_EL = 0xFFFFFFFFu;

enum class RowKind : uint8_t {
  Blank,
  Text,
  Line,
  CodeHead,
  CodeGap,
  CodeLine,
  CodeTail,
  Math,
  Images,
  Rule,
  Table,
};

struct Row {
  RowKind kind = RowKind::Blank;
  uint32_t el = NO_EL;
  uint32_t line = 0;
  uint32_t sub = 0;
  bool operator==(const Row&) const = default;
};

bool keeps_line_breaks(const core::TextKind& kind);

void build_top(const core::Structure& st, size_t t, const int* active_el, std::vector<Row>& out);

class Rows {
 public:
  std::vector<Row> rows;
  std::vector<uint32_t> top_rows;  // size == tops.size() + 1
  std::vector<float> heights;
  std::vector<float> y;            // y[i] is the top of row i; size == rows.size() + 1
  uint64_t version = 0;
  bool has_active = false;
  size_t active_top = 0;
  uint32_t active_el = 0;
  size_t top_count = 0;

  std::pair<size_t, size_t> top_range(size_t t) const {
    return {top_rows[t], top_rows[t + 1]};
  }
  size_t top_of_row(size_t row) const;
  // Row showing absolute line line, or -1.
  int row_at_line(const core::Structure& st, uint32_t line) const;
  uint32_t line_count(const core::Structure& st, size_t row) const;
  std::pair<size_t, size_t> doc_range(const core::Structure& st, const core::TextBuffer& buf, size_t row) const;
  std::pair<size_t, float> row_at_y(float yv) const;
  float total_height() const { return y.empty() ? 0.0f : y.back(); }

  void sync(const core::Structure& st, const std::pair<uint64_t, core::parse::Splice>* change,
            bool active, size_t active_top, uint32_t active_el,
            const std::function<float(const Row&)>& estimate);
  void full(const core::Structure& st, const std::function<float(const Row&)>& estimate);
  void rebuild_range(const core::Structure& st, size_t from, size_t to, size_t old_to,
                     const std::function<float(const Row&)>& estimate);
  void set_height(size_t row, float height);
  void recompute_from(size_t row);
  size_t len() const { return rows.size(); }
};

}  // namespace macabea::app
