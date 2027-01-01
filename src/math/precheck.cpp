#include "math/math.h"

namespace macabea::math {
namespace {

// {name} starting at or after `from` (whitespace allowed before '{');
// returns the name's byte range, or nullopt when there is no group.
std::optional<std::pair<size_t, size_t>> braced_name(std::string_view s, size_t from) {
  size_t i = from;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
  if (i >= s.size() || s[i] != '{') return std::nullopt;
  size_t start = i + 1;
  size_t close = s.find('}', start);
  if (close == std::string_view::npos) return std::nullopt;
  return std::pair<size_t, size_t>{start, close};
}

// Index just past the closing delimiter of \verb<delim>...<delim>.
size_t verb_end(std::string_view s, size_t i) {
  const unsigned char* b = reinterpret_cast<const unsigned char*>(s.data());
  if (i < s.size() && b[i] == '*') i++;
  if (i >= s.size()) return i;
  unsigned char d = b[i];
  if (d == '\n' || d == '\r') return i;
  i++;
  for (size_t j = i; j < s.size(); ++j) {
    if (b[j] == d) return j + 1;
  }
  return s.size();
}

}  // namespace

const char* error_kind_text(MathError kind) {
  switch (kind) {
    case MathError::Empty: return "empty formula";
    case MathError::TooLong: return "formula too long";
    case MathError::Unbalanced: return "unbalanced delimiters";
    case MathError::TooDeep: return "formula nested too deeply";
    case MathError::TooComplex: return "formula too complex";
    case MathError::Invalid: return "invalid characters";
    case MathError::Parse: return "parse error";
    case MathError::Limit: return "resource limit exceeded";
    case MathError::Timeout: return "typesetting timed out";
    case MathError::Internal: return "internal error";
  }
  return "error";
}

std::string error_text(const MathErrorInfo& e) {
  if (e.kind == MathError::Parse) {
    if (e.detail.empty()) return "parse error";
    return std::string("parse error: ") + e.detail;
  }
  return error_kind_text(e.kind);
}

std::optional<uint8_t> font_index(std::string_view name) {
  for (size_t i = 0; i < FONTS.size(); ++i) {
    if (FONTS[i] == name) return static_cast<uint8_t>(i);
  }
  return std::nullopt;
}

std::optional<MathError> precheck(std::string_view latex, bool display) {
  bool blank = true;
  for (char c : latex) {
    if (!(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v')) { blank = false; break; }
  }
  if (blank) return MathError::Empty;
  if (latex.size() > (display ? MAX_DISPLAY : MAX_INLINE)) return MathError::TooLong;

  const unsigned char* bytes = reinterpret_cast<const unsigned char*>(latex.data());
  size_t n = latex.size();
  size_t braces = 0;
  std::vector<std::pair<size_t, size_t>> envs;
  std::vector<size_t> lefts;
  size_t commands = 0;
  size_t i = 0;
  while (i < n) {
    unsigned char c = bytes[i];
    if (c == '\\') {
      i++;
      if (i >= n) break;
      unsigned char d = bytes[i];
      if ((d >= 'a' && d <= 'z') || (d >= 'A' && d <= 'Z')) {
        size_t start = i;
        while (i < n && ((bytes[i] >= 'a' && bytes[i] <= 'z') || (bytes[i] >= 'A' && bytes[i] <= 'Z'))) i++;
        commands++;
        if (commands > MAX_COMMANDS) return MathError::TooComplex;
        std::string_view name(latex.data() + start, i - start);
        if (name == "begin") {
          auto name_range = braced_name(latex, i);
          if (name_range) {
            if (envs.size() >= MAX_DEPTH) return MathError::TooDeep;
            envs.push_back(*name_range);
            i = name_range->second + 1;
          }
        } else if (name == "end") {
          auto name_range = braced_name(latex, i);
          if (name_range) {
            bool ok = false;
            if (!envs.empty()) {
              auto open = envs.back();
              envs.pop_back();
              std::string_view a = latex.substr(open.first, open.second - open.first);
              std::string_view b = latex.substr(name_range->first, name_range->second - name_range->first);
              ok = (a == b);
            }
            if (!ok) return MathError::Unbalanced;
            i = name_range->second + 1;
          }
        } else if (name == "left") {
          if (lefts.size() >= MAX_DEPTH) return MathError::TooDeep;
          lefts.push_back(braces);
        } else if (name == "right") {
          if (lefts.empty() || lefts.back() != braces) return MathError::Unbalanced;
          lefts.pop_back();
        } else if (name == "verb") {
          i = verb_end(latex, i);
        }
      } else {
        commands++;
        if (commands > MAX_COMMANDS) return MathError::TooComplex;
        i++;
      }
    } else if (c == '{') {
      braces++;
      if (braces > MAX_DEPTH) return MathError::TooDeep;
      i++;
    } else if (c == '}') {
      if (braces == 0 || (!lefts.empty() && lefts.back() == braces)) return MathError::Unbalanced;
      braces--;
      i++;
    } else if (c == '%') {
      while (i < n && bytes[i] != '\n') i++;
    } else if ((c < 0x20 && c != '\n' && c != '\r' && c != '\t') || c == 0x7F) {
      return MathError::Invalid;
    } else if (c == 0xC2 && i + 1 < n && bytes[i + 1] >= 0x80 && bytes[i + 1] <= 0x9F) {
      return MathError::Invalid;
    } else {
      i++;
    }
  }
  if (braces != 0 || !envs.empty() || !lefts.empty()) return MathError::Unbalanced;
  return std::nullopt;
}

}  // namespace macabea::math
