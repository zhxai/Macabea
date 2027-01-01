#include "math/math.h"

#include <algorithm>
#include <array>

namespace macabea::math {
namespace {

constexpr std::array<std::string_view, 8> TEXTISH = {
    "text", "textrm", "textit", "textbf", "texttt", "mathrm", "mbox", "operatorname"};

bool is_alpha(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

size_t utf8_len(unsigned char lead) {
  if (lead < 0x80) return 1;
  if ((lead >> 5) == 0x6) return 2;
  if ((lead >> 4) == 0xE) return 3;
  if ((lead >> 3) == 0x1E) return 4;
  return 1;
}

size_t compat_verb_end(std::string_view s, size_t i) {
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

// The inside of the balanced {..} that starts at or after from, spaces allowed.
std::optional<std::pair<size_t, size_t>> braced(std::string_view s, size_t from) {
  const unsigned char* b = reinterpret_cast<const unsigned char*>(s.data());
  size_t i = from;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
  if (i >= s.size() || s[i] != '{') return std::nullopt;
  size_t start = i + 1;
  size_t depth = 1;
  i = start;
  while (i < s.size()) {
    if (b[i] == '\\') {
      i += 2;
    } else if (b[i] == '{') {
      depth++;
      i++;
    } else if (b[i] == '}') {
      depth--;
      i++;
      if (depth == 0) return std::pair<size_t, size_t>{start, i - 1};
    } else {
      i++;
    }
  }
  return std::nullopt;
}

// One token at at: a control sequence or a single character.
std::optional<std::pair<size_t, size_t>> token(std::string_view s, size_t at) {
  const unsigned char* b = reinterpret_cast<const unsigned char*>(s.data());
  if (at >= s.size()) return std::nullopt;
  unsigned char c = b[at];
  if (c == '{' || c == ' ' || c == '\t' || c == '\n' || c == '\r') return std::nullopt;
  if (c == '\\') {
    size_t i = at + 1;
    if (i < s.size() && is_alpha(b[i])) {
      while (i < s.size() && is_alpha(b[i])) i++;
    } else {
      i++;
    }
    if (i > s.size()) i = s.size();
    return std::pair<size_t, size_t>{at, i};
  }
  size_t len = utf8_len(c);
  size_t end = std::min(s.size(), at + len);
  return std::pair<size_t, size_t>{at, end};
}

std::optional<std::string> brace_labels_impl(std::string_view latex, bool display);

// \brace{X} at from followed by a label on the wrong side.
std::optional<std::pair<std::string, size_t>> restack(std::string_view latex, std::string_view name, size_t from, bool display) {
  const unsigned char* b = reinterpret_cast<const unsigned char*>(latex.data());
  auto body = braced(latex, from);
  if (!body) return std::nullopt;
  size_t j = body->second + 1;
  while (j < latex.size() && (b[j] == ' ' || b[j] == '\t' || b[j] == '\n')) j++;
  unsigned char far = (name == "overbrace") ? '_' : '^';
  if (j >= latex.size() || b[j] != far) return std::nullopt;
  std::pair<size_t, size_t> label;
  size_t end = 0;
  auto lb = braced(latex, j + 1);
  if (lb) {
    if (lb->first == lb->second) return std::nullopt;
    label = *lb;
    end = lb->second + 1;
  } else {
    auto tk = token(latex, j + 1);
    if (!tk) return std::nullopt;
    label = *tk;
    end = tk->second;
  }
  std::string_view inner = latex.substr(body->first, body->second - body->first);
  auto nested = brace_labels_impl(inner, display);
  const std::string& x = nested ? *nested : std::string(inner);
  std::string_view y = latex.substr(label.first, label.second - label.first);
  std::string_view style = display ? "\\displaystyle " : "\\textstyle ";
  std::string_view stack = (name == "overbrace") ? "overset" : "underset";
  std::string_view brace = (name == "overbrace") ? "overbrace" : "underbrace";
  std::string fixed;
  fixed.reserve(2 * x.size() + y.size() + 64);
  fixed += '\\';
  fixed += stack;
  fixed += '{';
  fixed += style;
  fixed += '\\';
  fixed += brace;
  fixed += "{\\phantom{\\smash{";
  fixed += x;
  fixed += "}}}}";
  fixed += "{\\";
  fixed += stack;
  fixed += '{';
  fixed += y;
  fixed += "}{";
  fixed += x;
  fixed += "}}";
  return std::make_pair(std::move(fixed), end);
}

std::optional<std::string> brace_labels_impl(std::string_view latex, bool display) {
  if (latex.find("brace") == std::string_view::npos) return std::nullopt;
  const unsigned char* b = reinterpret_cast<const unsigned char*>(latex.data());
  std::string out;
  out.reserve(latex.size() + 32);
  size_t copied = 0;
  size_t i = 0;
  bool changed = false;
  size_t n = latex.size();
  while (i < n) {
    if (b[i] == '\\') {
      size_t start = i;
      i++;
      if (i >= n || !is_alpha(b[i])) {
        i++;
        continue;
      }
      size_t name_at = i;
      while (i < n && is_alpha(b[i])) i++;
      std::string_view name(latex.data() + name_at, i - name_at);
      if (name == "verb") {
        i = compat_verb_end(latex, i);
      } else if (std::find(TEXTISH.begin(), TEXTISH.end(), name) != TEXTISH.end()) {
        auto br = braced(latex, i);
        if (br) i = br->second + 1;
      } else if (name == "overbrace" || name == "underbrace") {
        auto fixed = restack(latex, name, i, display);
        if (fixed) {
          out.append(latex.data() + copied, start - copied);
          out.append(fixed->first);
          copied = fixed->second;
          i = fixed->second;
          changed = true;
        }
      }
    } else if (b[i] == '%') {
      while (i < n && b[i] != '\n') i++;
    } else {
      i++;
    }
  }
  if (!changed) return std::nullopt;
  out.append(latex.data() + copied, n - copied);
  return out;
}

}  // namespace

std::optional<std::string> brace_labels(std::string_view latex, bool display) {
  return brace_labels_impl(latex, display);
}

}  // namespace macabea::math
