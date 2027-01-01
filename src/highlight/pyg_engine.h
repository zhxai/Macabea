// Pygments lexer engine: FeatherCode "FCLEX1" lexer database + PCRE2 state machine.
// Standalone module; the highlight Registry/Block integration lives elsewhere.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "highlight/highlight.h"

namespace macabea::highlight::pyg {

struct LexerInfo {
    std::string id;
    std::string name;
    std::vector<std::string> aliases;
    std::vector<std::string> filenames;
};

// Per-line lexer state carried across the lines of one code block.
struct LineState {
  std::vector<std::string> stack;  // empty means root
};

class Engine {
 public:
  using LineState = pyg::LineState;

  static Engine& instance();

  // Locate and load resources/lexers.dat (exe dir/resources, cwd, MACABEA_LEXERS_DAT,
  // ../../resources). Returns false and writes err on failure; safe to call repeatedly.
  bool ensure_loaded(std::string* err = nullptr);
  bool loaded() const;

  // Language list: index 0 is always plain text (id "text", name "Plain Text"); the rest
  // are sorted case-insensitively by display name.
  const std::vector<LexerInfo>& languages() const;

  // Resolve by name / alias / extension (case-insensitive, trims whitespace, drops leading
  // dots). Returns the index in languages(), 0 for plain text, or -1 when nothing matches.
  int resolve(std::string_view name_or_ext) const;

  // Resolve a file path (filename globs / extensions, then shebang / #lang / modelines from
  // first_line when needed). Never fails: unknown files resolve to 0 (Plain Text).
  int resolve_file(std::string_view path, std::string_view first_line = {}) const;

  // Highlight one line (without its newline; a trailing "\n" / "\r\n" is tolerated and
  // excluded from offsets). Appends sorted, non-overlapping non-Plain spans to out.
  // The state stack is carried across lines.
  void highlight_line(int lang_index, std::string_view line, LineState& state, std::vector<Span>& out);
};

}  // namespace macabea::highlight::pyg
