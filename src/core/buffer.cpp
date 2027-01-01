#include "core/buffer.h"
#include "core/textutil.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace macabea::core {

LineBreak LineBreakUtil::detect(std::string_view raw) {
    size_t crlf = 0, lf = 0, cr = 0;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') ++crlf;
            else ++cr;
        } else if (raw[i] == '\n') {
            ++lf;
        }
    }
    if (crlf == 0 && lf == 0 && cr == 0) return LineBreak::Lf;
    if (crlf >= lf && crlf >= cr) return LineBreak::CrLf;
    if (cr > lf) return LineBreak::Cr;
    return LineBreak::Lf;
}

const char* LineBreakUtil::as_str(LineBreak lb) {
    switch (lb) {
        case LineBreak::Lf: return "\n";
        case LineBreak::CrLf: return "\r\n";
        case LineBreak::Cr: return "\r";
    }
    return "\n";
}

std::string normalize_newlines(std::string_view text) {
    if (text.find('\r') == std::string_view::npos) return std::string(text);
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            out.push_back('\n');
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

static void compute_line_starts(std::string_view text, std::vector<uint32_t>& starts) {
    starts.clear();
    starts.reserve(text.size() / 40 + 1);
    starts.push_back(0);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') starts.push_back((uint32_t)(i + 1));
    }
}

TextBuffer TextBuffer::from_lf_text(std::string_view text, LineBreak lb) {
    TextBuffer b;
    b.text_.assign(text);
    compute_line_starts(b.text_, b.line_starts_);
    b.line_break_ = lb;
    return b;
}

TextBuffer TextBuffer::from_text(std::string_view raw) {
    LineBreak lb = LineBreakUtil::detect(raw);
    std::string norm = normalize_newlines(raw);
    return from_lf_text(norm, lb);
}

size_t TextBuffer::line_start(size_t line) const {
    if (line >= line_starts_.size()) line = line_starts_.size() - 1;
    return line_starts_[line];
}

size_t TextBuffer::line_end(size_t line) const {
    size_t idx = line < line_starts_.size() ? line : line_starts_.size() - 1;
    if (idx + 1 < line_starts_.size()) return (size_t)line_starts_[idx + 1] - 1;
    return text_.size();
}

std::pair<size_t, size_t> TextBuffer::line_range(size_t line) const {
    return {line_start(line), line_end(line)};
}

std::pair<size_t, size_t> TextBuffer::line_range_with_break(size_t line) const {
    size_t idx = line < line_starts_.size() ? line : line_starts_.size() - 1;
    if (idx + 1 < line_starts_.size()) return {line_starts_[idx], line_starts_[idx + 1]};
    return {line_starts_[idx], text_.size()};
}

size_t TextBuffer::line_of_offset(size_t offset) const {
    if (offset > text_.size()) offset = text_.size();
    uint32_t off = (uint32_t)offset;
    auto it = std::upper_bound(line_starts_.begin(), line_starts_.end(), off);
    return (size_t)(it - line_starts_.begin()) - 1;
}

std::string_view TextBuffer::line_text(size_t line) const {
    auto r = line_range(line);
    return slice(r.first, r.second);
}

std::string_view TextBuffer::line_text_with_break(size_t line) const {
    auto r = line_range_with_break(line);
    return slice(r.first, r.second);
}

std::string_view TextBuffer::slice(size_t start, size_t end) const {
    if (start > end) start = end;
    if (start > text_.size()) start = text_.size();
    if (end > text_.size()) end = text_.size();
    if (start >= end) return {};
    return std::string_view(text_.data() + start, end - start);
}

std::string TextBuffer::to_file_text() const {
    if (line_break_ == LineBreak::Lf) return text_;
    std::string out;
    out.reserve(text_.size() + text_.size() / 20);
    for (char c : text_) {
        if (c == '\n') {
            if (line_break_ == LineBreak::CrLf) out += "\r\n";
            else out.push_back('\r');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

size_t TextBuffer::prev_boundary(size_t offset) const {
    if (offset == 0 || text_.empty()) return 0;
    if (offset > text_.size()) offset = text_.size();
    // Inside a character this floors to its first byte; on a boundary (or at
    // the end) it steps back to the start of the character before it.
    size_t i = offset;
    if (i == text_.size() || ((unsigned char)text_[i] & 0xC0) != 0x80) --i;
    while (i > 0 && ((unsigned char)text_[i] & 0xC0) == 0x80) --i;
    return i;
}

size_t TextBuffer::next_boundary(size_t offset) const {
    if (offset >= text_.size()) return text_.size();
    ++offset;
    while (offset < text_.size() && ((unsigned char)text_[offset] & 0xC0) == 0x80) ++offset;
    return offset;
}

char32_t TextBuffer::char_at(size_t offset) const {
    if (offset >= text_.size()) return 0;
    char32_t c = 0;
    utf8_decode(text_, offset, c);
    return c;
}

bool TextBuffer::is_boundary(size_t offset) const {
    if (offset == 0 || offset >= text_.size()) return offset <= text_.size();
    return ((unsigned char)text_[offset] & 0xC0) != 0x80;
}

EditOp TextBuffer::replace(size_t start, size_t end, std::string_view text) {
    if (start > text_.size()) start = text_.size();
    if (end > text_.size()) end = text_.size();
    if (end < start) end = start;
    std::string removed(text_.substr(start, end - start));
    std::string inserted = normalize_newlines(text);
    if (!(start == end && inserted.empty())) {
        text_.replace(start, end - start, inserted);
        rebuild_line_table(start, removed, inserted);
        version_ = version_ + 1;
    }
    return EditOp{start, std::move(removed), std::move(inserted)};
}

static size_t count_newlines(std::string_view s) {
    size_t n = 0;
    for (char c : s) if (c == '\n') ++n;
    return n;
}

void TextBuffer::rebuild_line_table(size_t start, std::string_view removed, std::string_view inserted) {
    size_t first = line_of_offset(start);
    size_t removed_lines = count_newlines(removed);
    std::vector<uint32_t> new_starts;
    for (size_t i = 0; i < inserted.size(); ++i) {
        if (inserted[i] == '\n') new_starts.push_back((uint32_t)(start + i + 1));
    }
    int64_t delta = (int64_t)inserted.size() - (int64_t)removed.size();
    size_t splice_end = std::min(first + 1 + removed_lines, line_starts_.size());
    auto it = line_starts_.begin() + (ptrdiff_t)(first + 1);
    line_starts_.erase(it, line_starts_.begin() + (ptrdiff_t)splice_end);
    line_starts_.insert(line_starts_.begin() + (ptrdiff_t)(first + 1), new_starts.begin(), new_starts.end());
    size_t after = std::min(first + 1 + count_newlines(inserted), line_starts_.size());
    if (delta != 0) {
        for (size_t i = after; i < line_starts_.size(); ++i) {
            line_starts_[i] = (uint32_t)((int64_t)line_starts_[i] + delta);
        }
    }
}

}  // namespace macabea::core
