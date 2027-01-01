#include "app/table.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/layout.h"
#include "app/style.h"
#include "core/inline.h"
#include "core/model.h"

namespace macabea::app {

namespace {

// Number of the line at is on, counting from the start of source.
uint32_t line_of(std::string_view source, size_t at) {
    size_t end = std::min(at, source.size());
    uint32_t count = 0;
    for (size_t i = 0; i < end; ++i) {
        if (source[i] == '\n') ++count;
    }
    return count;
}

// text with every line break (of either kind) replaced by with.
std::string replace_lines(std::string_view text, std::string_view with) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        char c = text[i];
        if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            out.append(with);
        } else if (c == '\n') {
            out.append(with);
        } else {
            out.push_back(c);
        }
        ++i;
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// TableGrid

std::pair<size_t, size_t> TableGrid::dims() const {
    return {cells.size(), cells.empty() ? 0 : cells[0].size()};
}

std::optional<TableGrid::Hit> TableGrid::segment_at(size_t off) const {
    struct Last {
        const Segment* segment = nullptr;
        size_t row = 0;
        size_t col = 0;
        bool empty = false;
    };
    std::optional<Last> last;
    std::optional<Hit> next;
    for (size_t r = 0; r < cells.size(); ++r) {
        for (size_t c = 0; c < cells[r].size(); ++c) {
            for (const Segment& segment : cells[r][c].segments) {
                size_t s = segment.layout.start;
                size_t e = segment.layout.end();
                if (s <= off && off <= e) return Hit{&segment, r, c};
                if (s <= off) {
                    last = Last{&segment, r, c, s == e};
                } else if (!next) {
                    next = Hit{&segment, r, c};
                }
            }
        }
    }
    if (last) {
        // The padding after an empty cell's caret is the cell's.
        if (last->empty) return Hit{last->segment, last->row, last->col};
        // Past the last cell there is nothing after.
        if (next) return next;
        return Hit{last->segment, last->row, last->col};
    }
    return next;
}

std::optional<TableGrid::Hit> TableGrid::segment_near(float x, float y) const {
    auto dims = this->dims();
    size_t rows_n = dims.first;
    size_t cols_n = dims.second;
    if (rows_n == 0 || cols_n == 0) return std::nullopt;
    if (cols.size() < cols_n || rows.size() < rows_n) return std::nullopt;
    // Number of column left edges <= x; the column before it holds x.
    auto col_it = std::upper_bound(cols.begin(), cols.begin() + (std::ptrdiff_t)cols_n, x);
    size_t column = size_t(col_it - cols.begin());
    column = (column > 0 ? column - 1 : 0);
    if (column > cols_n - 1) column = cols_n - 1;
    auto row_it = std::upper_bound(rows.begin(), rows.begin() + (std::ptrdiff_t)rows_n, y);
    size_t row = size_t(row_it - rows.begin());
    row = (row > 0 ? row - 1 : 0);
    if (row > rows_n - 1) row = rows_n - 1;
    if (row >= cells.size() || column >= cells[row].size()) return std::nullopt;
    const Cell& cell = cells[row][column];
    if (cell.segments.empty()) {
        const Segment* seg = cell_anchor(row, column, y > cell.rect.y + cell.rect.h / 2.0f);
        if (!seg) return std::nullopt;
        return Hit{seg, row, column};
    }
    const Segment* best = nullptr;
    float best_dist = 0.0f;
    for (const Segment& s : cell.segments) {
        float top = s.origin_y;
        float bottom = top + s.layout.height;
        float d;
        if (top <= y && y <= bottom) {
            d = 0.0f;
        } else if (y < top) {
            d = top - y;
        } else {
            d = y - bottom;
        }
        if (!best || d < best_dist) {
            best = &s;
            best_dist = d;
        }
    }
    if (!best) return std::nullopt;
    return Hit{best, row, column};
}

std::vector<RectF> TableGrid::range_rects(size_t abs_start, size_t abs_end) const {
    std::vector<RectF> out;
    for (const auto& row : cells) {
        for (const Cell& cell : row) {
            for (const Segment& segment : cell.segments) {
                size_t s = segment.layout.start;
                size_t e = segment.layout.end();
                if (e < abs_start || s > abs_end) continue;
                size_t lo = std::max(abs_start, s);
                size_t hi = std::min(abs_end, e);
                if (lo > hi) continue;
                for (RectF r : segment.layout.range_rects(lo, hi)) {
                    r.x += segment.origin_x;
                    r.y += segment.origin_y;
                    out.push_back(r);
                }
            }
        }
    }
    return out;
}

const Segment* TableGrid::cell_anchor(size_t row, size_t column, bool last) const {
    auto pick = [last](const std::vector<Segment>& segments) -> const Segment* {
        if (segments.empty()) return nullptr;
        return last ? &segments.back() : &segments.front();
    };
    if (row >= cells.size()) return nullptr;
    const auto& row_cells = cells[row];
    if (column >= row_cells.size()) return nullptr;
    if (const Segment* s = pick(row_cells[column].segments)) return s;
    const Segment* before = nullptr;
    for (size_t r = 0; r < cells.size(); ++r) {
        for (size_t c = 0; c < cells[r].size(); ++c) {
            if (r < row || (r == row && c < column)) {
                if (const Segment* s = pick(cells[r][c].segments)) before = s;
            } else if (r > row || (r == row && c > column)) {
                if (before) return before;
                return pick(cells[r][c].segments);
            }
        }
    }
    return before;
}

// ---------------------------------------------------------------------------
// Layout

TableGrid table_layout(const LayoutCtx& ctx, const core::Structure& st, core::InlineCache& cache, size_t start,
                       uint32_t first_line, std::string_view source, const Located& located,
                       const core::TableEl& table, float width) {
    const Style& style = *ctx.style;
    const float em = style.em();
    const float line = 1.0f;
    const float pad_x = std::round(0.55f * em);
    const float pad_y = std::round(0.35f * em);
    const float gap = 2.0f;
    auto dims = located.dims();
    const size_t rows = dims.first;
    const size_t cols = dims.second;
    const size_t header = std::min(table.header_rows, rows);

    // The text of a cell, laid out at w.
    auto lay_cell = [&](size_t r, size_t c, float w, core::InlineCache& ic) -> std::vector<RowLayout> {
        Props base = (r < header) ? Props::make(Face::Bold, style.theme.text)
                                  : Props::make(Face::Body, style.theme.text);
        std::vector<RowLayout> out;
        float cell_width = std::max(w, 1.0f);
        for (const auto& range : located.cell(r, c)) {
            if (range.first >= range.second) {
                // An empty cell still has a place for its caret.
                out.push_back(ctx.at_width(cell_width).blank(start + range.first, style.line_height));
                continue;
            }
            size_t a = std::min(range.first, source.size());
            size_t b = std::min(range.second, source.size());
            if (b < a) b = a;
            std::string text(source.substr(a, b - a));
            std::shared_ptr<const core::InlineDoc> inline_doc = ic.get_or_parse(st.lang, text, st.defs);
            // The quotes around a CSV field are not its text.
            bool quoted = table.syntax == core::TableSyntax::CsvTable && text.size() >= 2 &&
                          text.front() == '"' && text.back() == '"';
            core::Element element = core::Element::text(core::LineRange{0, 1}, core::TextKind::paragraph());
            if (quoted) {
                element.hidden_start = {1};
                element.hidden_end = {1};
            }
            uint32_t line_no = first_line + line_of(source, range.first);
            out.push_back(ctx.at_width(cell_width)
                              .lay(text, start + range.first, {0}, {(uint32_t)text.size()}, element,
                                   inline_doc, st.defs, line_no, st.lang, base, style.line_height, false));
        }
        return out;
    };

    // Natural widths.
    std::vector<float> natural(cols, 0.0f);
    std::vector<std::vector<std::vector<RowLayout>>> laid(rows, std::vector<std::vector<RowLayout>>(cols));
    for (size_t r = 0; r < rows; ++r) {
        for (size_t c = 0; c < cols; ++c) {
            std::vector<RowLayout> segments = lay_cell(r, c, TABLE_NATURAL, cache);
            float widest = 0.0f;
            for (const RowLayout& s : segments) widest = std::max(widest, s.width);
            natural[c] = std::max(natural[c], widest);
            laid[r][c] = std::move(segments);
        }
    }
    for (float& n : natural) n = std::max(n + 2.0f * pad_x, 1.0f);
    // Columns that do not fit shrink towards a floor, wider ones more.
    const float floor_w = 2.0f * em + 2.0f * pad_x;
    const float frame = float(cols + 1) * line;
    float sum_natural = 0.0f;
    for (float n : natural) sum_natural += n;
    const float total = sum_natural + frame;
    std::vector<float> widths;
    if (total <= width || cols == 0) {
        widths = natural;
    } else {
        float room = std::max(width - frame - float(cols) * floor_w, 0.0f);
        std::vector<float> weights(cols, 0.0f);
        float sum = 0.0f;
        for (size_t i = 0; i < cols; ++i) {
            weights[i] = std::max(natural[i] - floor_w, 0.0f);
            sum += weights[i];
        }
        widths.resize(cols);
        if (sum > 0.0f) {
            for (size_t i = 0; i < cols; ++i) widths[i] = floor_w + room * weights[i] / sum;
        } else {
            widths.assign(cols, floor_w);
        }
    }

    std::vector<float> cols_at;
    cols_at.reserve(cols + 1);
    float x = 0.0f;
    cols_at.push_back(x);
    for (float w : widths) {
        x += w + line;
        cols_at.push_back(x);
    }

    std::vector<float> rows_at;
    rows_at.reserve(rows + 1);
    float y = 0.0f;
    rows_at.push_back(y);
    std::vector<std::vector<Cell>> cells;
    cells.reserve(rows);
    for (size_t r = 0; r < rows; ++r) {
        struct Measured {
            std::vector<RowLayout> segments;
            std::vector<std::pair<float, float>> origins;
            float text_height = 0.0f;
        };
        std::vector<Measured> measured;
        measured.reserve(cols);
        float row_height = style.line_height + 2.0f * pad_y;
        for (size_t c = 0; c < cols; ++c) {
            float inner = widths[c] - 2.0f * pad_x;
            std::vector<RowLayout> segments;
            if (widths[c] + 0.5f >= natural[c]) {
                segments = std::move(laid[r][c]);
            } else {
                segments = lay_cell(r, c, inner, cache);
            }
            core::Align align = c < table.aligns.size() ? table.aligns[c] : core::Align::None;
            // A single line is aligned; wrapped text starts flush left.
            auto shift = [&](float w, size_t nrows) -> float {
                if (nrows > 1) return 0.0f;
                switch (align) {
                    case core::Align::Right: return std::max(inner - w, 0.0f);
                    case core::Align::Center: return std::max((inner - w) / 2.0f, 0.0f);
                    default: return 0.0f;
                }
            };
            float text_height = 0.0f;
            std::vector<std::pair<float, float>> origins;
            origins.reserve(segments.size());
            for (const RowLayout& layout : segments) {
                float ox = pad_x + shift(layout.width, layout.lines.size());
                origins.emplace_back(ox, pad_y + text_height);
                text_height += layout.height + gap;
            }
            text_height = std::max(text_height - gap, 0.0f);
            row_height = std::max(row_height, text_height + 2.0f * pad_y);
            Measured m;
            m.segments = std::move(segments);
            m.origins = std::move(origins);
            m.text_height = text_height;
            measured.push_back(std::move(m));
        }
        // Place the row's cells now that its height is known.
        std::vector<Cell> row;
        row.reserve(cols);
        for (size_t c = 0; c < cols; ++c) {
            Measured& m = measured[c];
            float top_x = cols_at[c] + line;
            float top_y = y + line;
            Cell cell;
            cell.segments.reserve(m.segments.size());
            for (size_t k = 0; k < m.segments.size(); ++k) {
                Segment seg;
                float ox = k < m.origins.size() ? m.origins[k].first : 0.0f;
                float oy = k < m.origins.size() ? m.origins[k].second : 0.0f;
                seg.origin_x = top_x + ox;
                seg.origin_y = top_y + oy;
                seg.layout = std::move(m.segments[k]);
                cell.segments.push_back(std::move(seg));
            }
            cell.rect = RectF::xywh(top_x, top_y, widths[c], m.text_height + 2.0f * pad_y);
            row.push_back(std::move(cell));
        }
        y += row_height + line;
        rows_at.push_back(y);
        cells.push_back(std::move(row));
    }
    TableGrid grid;
    grid.cols = std::move(cols_at);
    grid.rows = std::move(rows_at);
    grid.cells = std::move(cells);
    grid.header = header;
    grid.width = x + line;
    grid.height = y + line;
    grid.line = line;
    return grid;
}

std::string sanitize_cells(core::TableSyntax syntax, std::string_view text) {
    switch (syntax) {
        // One source line per row: a line break is written as <br>.
        case core::TableSyntax::Pipe: return replace_lines(text, "<br>");
        case core::TableSyntax::Simple: return replace_lines(text, " ");
        default: return std::string(text);
    }
}

}  // namespace macabea::app
