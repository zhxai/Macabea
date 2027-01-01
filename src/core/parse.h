// Parsers for the document languages and the incremental re-parse driver.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/buffer.h"
#include "core/model.h"

namespace macabea::core::parse {

// Random access to the lines a parser works on.
class Lines {
public:
    virtual ~Lines() = default;
    virtual uint32_t count() const = 0;
    virtual std::string_view get(uint32_t i) const = 0;
};

class BufLines : public Lines {
public:
    explicit BufLines(const TextBuffer& b) : buf_(b) {}
    uint32_t count() const override { return (uint32_t)buf_.line_count(); }
    std::string_view get(uint32_t i) const override {
        if (i >= buf_.line_count()) return {};
        return buf_.line_text(i);
    }
private:
    const TextBuffer& buf_;
};

class VecLines : public Lines {
public:
    std::vector<std::string> lines;
    VecLines() = default;
    explicit VecLines(std::vector<std::string> l) : lines(std::move(l)) {}
    uint32_t count() const override { return (uint32_t)lines.size(); }
    std::string_view get(uint32_t i) const override {
        return i < lines.size() ? std::string_view(lines[i]) : std::string_view();
    }
    std::string join(LineRange range) const;
};

struct Ctx {
    std::vector<Element> els;
    BlockDefs defs;
    TopKind kind = TopKind::Gap;
    Ctx() = default;
    explicit Ctx(TopKind k) : kind(k) {}
    void push(Element el) { els.push_back(std::move(el)); }
};

TopBlock finish(Ctx ctx, uint32_t start, uint32_t next);

Structure parse_document(const TextBuffer& buf, DocLang lang);
std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, DocLang lang, uint32_t start);
std::pair<TopBlock, uint32_t> gap_block(const Lines& lines, uint32_t start);
uint32_t parse_block(const Lines& lines, DocLang lang, uint32_t start, Ctx& ctx);
void parse_range(const Lines& lines, DocLang lang, uint32_t start, uint32_t limit, Ctx& ctx);

struct Splice {
    size_t start = 0;
    size_t len = 0;
    bool full = false;
};

Splice update(Structure& st, const TextBuffer& buf, size_t edit_start, size_t removed_len,
              size_t inserted_len);
void lift(std::vector<Element>& els, uint32_t base, const std::vector<uint32_t>& stripped);
void absorb_marker_line(std::vector<Element>& els, uint32_t item_line,
                        const std::vector<uint32_t>& stripped);
void lift_defs(BlockDefs& defs, uint32_t base);
void merge_defs(Ctx& ctx, BlockDefs defs);
std::string render_table(const TableEl& table);

// ---------------------------------------------------------------------------
// Language parsers. Each language implements these three entry points.
namespace plain {
InlineDoc plain_inline(std::string_view text);
}

namespace markdown {
std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, uint32_t start);
uint32_t parse_block(const Lines& lines, uint32_t start, Ctx& ctx);
InlineDoc parse_inline(std::string_view text, const std::function<bool(std::string_view)>& has_link);
std::string render_pipe_table(const std::vector<std::vector<std::string>>& rows,
                              const std::vector<Align>& aligns, size_t header_rows,
                              const std::string& indent);
}  // namespace markdown

namespace rest {
std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, uint32_t start);
uint32_t parse_block(const Lines& lines, uint32_t start, Ctx& ctx);
InlineDoc parse_inline(std::string_view text, const DocDefs& defs);
std::string render_grid_table(const std::vector<std::vector<std::string>>& rows, size_t header_rows,
                              const std::string& indent);
std::string render_simple_table(const std::vector<std::vector<std::string>>& rows, size_t header_rows,
                                const std::string& indent);
std::string render_list_table(const std::vector<std::vector<std::string>>& rows, size_t header_rows,
                              const std::string& indent, const std::string& head,
                              const std::vector<std::pair<std::string, std::string>>& options);
std::string render_csv_table(const std::vector<std::vector<std::string>>& rows, size_t header_rows,
                             const std::string& indent, const std::string& head,
                             const std::vector<std::pair<std::string, std::string>>& options);
}  // namespace rest

namespace scribble {
std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, uint32_t start);
uint32_t parse_block(const Lines& lines, uint32_t start, Ctx& ctx);
InlineDoc parse_inline(std::string_view text, const DocDefs& defs);
std::string render_tabular(const std::vector<std::vector<std::string>>& rows, TableSyntax syntax,
                           const std::string& head,
                           const std::vector<std::pair<std::string, std::string>>& options);
}  // namespace scribble

namespace asciidoc {
std::pair<TopBlock, uint32_t> parse_top(const Lines& lines, uint32_t start);
uint32_t parse_block(const Lines& lines, uint32_t start, Ctx& ctx);
InlineDoc parse_inline(std::string_view text, const DocDefs& defs);
std::string render_psv_table(const TableEl& table);
}  // namespace asciidoc

}  // namespace macabea::core::parse
