// Internal declarations shared by the Scribble block and inline parsers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/buffer.h"
#include "core/model.h"

namespace macabea::core::parse::scribble {

/// Margin-note / footnote commands (annotation sidebar).
inline constexpr std::string_view NOTE_COMMANDS[] = {"margin-note", "margin-note*", "footnote"};

bool is_note_command(std::string_view name);

struct ByteSpan {
    size_t start = 0;
    size_t end = 0;
};

/// A margin note / footnote anchor with its source ranges (absolute byte
/// offsets into the document), for the annotation sidebar.
struct NoteSpan {
    std::string command;
    std::optional<ByteSpan> opts;
    ByteSpan body;
    bool footnote = false;
    bool has_footnote_option = false;
    std::string text;
};

/// Visible plain text of Scribble source (commands unwrapped, comments and
/// Racket forms dropped).
std::string plain_text(std::string_view text);

/// All margin notes / footnotes of the paragraph starting at `start_line`,
/// with absolute byte ranges.
std::vector<NoteSpan> notes_in_block(const TextBuffer& buf, uint32_t start_line);

/// A cell as Racket source: `@` forms stay as written, other text becomes a
/// string literal.
std::string racket_cell(std::string_view cell);

namespace scan {

/// Nesting limit for the recursive scanner.
inline constexpr uint32_t MAX_DEPTH = 48;

struct Range {
    size_t start = 0;
    size_t end = 0;
};

bool is_ident_byte(uint8_t c);

enum class CmdKind { LineComment, BlockComment, Racket, Command };

/// One `@` form. Offsets are byte positions into the scanned text.
struct Cmd {
    CmdKind kind = CmdKind::Command;
    size_t start = 0;
    size_t name_end = 0;
    std::optional<Range> opts;
    std::optional<Range> body;
    size_t end = 0;
    size_t closer = 0;
    bool prefab = false;

    std::string_view name(std::string_view text) const;
    std::string_view opts_text(std::string_view text) const;
    std::string_view body_text(std::string_view text) const;
    size_t opener_len() const;
    Range visible(std::string_view text) const;
    bool is_multiline(std::string_view text) const;
    bool at_line_start(std::string_view text) const;
};

/// Tracks the open brackets of a Scribble block while its lines are read.
struct Tracker {
    std::vector<uint8_t> stack;
    bool in_string = false;
    size_t depth() const { return stack.size() + (in_string ? 1u : 0u); }
    void clear() {
        stack.clear();
        in_string = false;
    }
    void push_line(std::string_view line);
};

std::optional<Cmd> command_at(std::string_view text, size_t i, uint32_t depth);
std::optional<size_t> racket_form_end(std::string_view text, size_t open);

enum class TokKind { Str, Atom, Open, Close, Cmd };

struct Tok {
    TokKind kind = TokKind::Atom;
    Range range;
    uint8_t ch = 0;
    std::string text;
    Cmd cmd;

    std::optional<std::string_view> as_str() const;
    std::optional<std::string_view> source(std::string_view text) const;
    bool is_atom(std::string_view name) const;
};

std::vector<Tok> racket_tokens(std::string_view text, Range range);
std::vector<std::string_view> strings(const std::vector<Tok>& toks);
std::optional<std::string> keyword_arg(const std::vector<Tok>& toks, std::string_view text,
                                       std::string_view name);
std::vector<const Cmd*> commands(const std::vector<Tok>& toks);

enum class ValueKind { List, Str, Atom, Cmd };

struct Value {
    ValueKind kind = ValueKind::Atom;
    std::vector<Value> items;
    std::string text;
    Cmd cmd;
    std::string cell_text(std::string_view src) const;
};

std::vector<Value> parse_datums(const std::vector<Tok>& toks);
std::optional<std::vector<std::vector<std::string>>> rows_from(const std::vector<Value>& values,
                                                               std::string_view text);
std::vector<std::pair<std::string, std::string>> option_pairs(const std::vector<Tok>& toks,
                                                              std::string_view text);

}  // namespace scan

}  // namespace macabea::core::parse::scribble
