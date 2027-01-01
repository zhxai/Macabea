// Text helpers shared by parsers, editor and layout. All offsets are bytes
// into UTF-8 strings.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace macabea::core {

bool is_blank(std::string_view s);
std::string_view trim(std::string_view s);
size_t indent_columns(std::string_view s);
size_t leading_whitespace(std::string_view s);
size_t skip_spaces(std::string_view s, size_t max);

bool is_ascii_punctuation(char32_t c);
bool is_punctuation(char32_t c);
bool is_cjk_letter(char32_t c);
bool is_cjk(char32_t c);
bool is_word_char(char32_t c);
bool is_alphanumeric(char32_t c);
bool is_ascii_alphanumeric(char32_t c);

bool looks_like_math(std::string_view s);
size_t count_leading(std::string_view s, char c);
std::string_view strip_bytes(std::string_view s, size_t n);
size_t byte_len_of_chars(std::string_view s, size_t chars);
std::string unescape_markup(std::string_view s);
std::string percent_decode(std::string_view s);

struct ColumnPos {
    size_t col;
    size_t byte;
    char32_t ch;
};
std::vector<ColumnPos> column_positions(std::string_view text);
std::vector<size_t> ruler_columns(std::string_view border);

std::string to_ascii_lower(std::string_view s);
std::string to_ascii_upper(std::string_view s);
bool iequals_ascii(std::string_view a, std::string_view b);
bool starts_with(std::string_view s, std::string_view prefix);
bool ends_with(std::string_view s, std::string_view suffix);

// ---- UTF-8 ----------------------------------------------------------------
size_t utf8_decode(std::string_view s, size_t pos, char32_t& cp);  // bytes consumed
void utf8_append(std::string& out, char32_t cp);
std::vector<char32_t> utf8_chars(std::string_view s);
size_t utf8_count(std::string_view s);
size_t utf8_prev_boundary(std::string_view s, size_t pos);
size_t utf8_next_boundary(std::string_view s, size_t pos);
bool utf8_is_boundary(std::string_view s, size_t pos);
char32_t utf8_char_at(std::string_view s, size_t pos);
std::string utf8_from_cp(char32_t cp);
std::string cp_lower(char32_t cp);
std::string utf8_to_lower(std::string_view s);

}  // namespace macabea::core
