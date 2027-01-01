// Byte-addressed text storage with an explicit line table.
// All offsets are bytes into UTF-8 text; line endings are normalised to LF.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace macabea::core {

enum class LineBreak { Lf, CrLf, Cr };

struct LineBreakUtil {
    static LineBreak detect(std::string_view raw);
    static const char* as_str(LineBreak lb);
};

struct EditOp {
    size_t start = 0;
    std::string removed;
    std::string inserted;
    size_t new_start() const { return start; }
    size_t new_end() const { return start + inserted.size(); }
    size_t inserted_len() const { return inserted.size(); }
    EditOp inverse() const { return EditOp{start, inserted, removed}; }
};

std::string normalize_newlines(std::string_view text);

class TextBuffer {
public:
    TextBuffer() { line_starts_.push_back(0); }
    static TextBuffer from_lf_text(std::string_view text, LineBreak lb);
    static TextBuffer from_text(std::string_view raw);

    uint64_t version() const { return version_; }
    LineBreak line_break() const { return line_break_; }
    void set_line_break(LineBreak lb) { line_break_ = lb; }

    size_t len() const { return text_.size(); }
    bool is_empty() const { return text_.empty(); }
    size_t line_count() const { return line_starts_.size(); }
    size_t line_start(size_t line) const;
    size_t line_end(size_t line) const;
    std::pair<size_t, size_t> line_range(size_t line) const;
    std::pair<size_t, size_t> line_range_with_break(size_t line) const;
    size_t line_of_offset(size_t offset) const;
    std::string_view line_text(size_t line) const;
    std::string_view line_text_with_break(size_t line) const;
    std::string_view slice(size_t start, size_t end) const;
    std::string_view text() const { return text_; }
    const std::string& to_string() const { return text_; }
    std::string to_file_text() const;

    size_t prev_boundary(size_t offset) const;
    size_t next_boundary(size_t offset) const;
    char32_t char_at(size_t offset) const;
    bool is_boundary(size_t offset) const;

    EditOp replace(size_t start, size_t end, std::string_view text);

private:
    std::string text_;
    std::vector<uint32_t> line_starts_;
    uint64_t version_ = 0;
    LineBreak line_break_ = LineBreak::Lf;
    void rebuild_line_table(size_t start, std::string_view removed, std::string_view inserted);
};

}  // namespace macabea::core
