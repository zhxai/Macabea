// Syntax highlighting for Macabea: token kinds, palettes, language registry
// and per-line block lexers. Pure C++20, no external dependencies.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace macabea::highlight {

/// Kinds of token a highlighter can produce. Themes map these to colors.
enum class Token {
    Plain,
    Comment,
    Preproc,
    String,
    Char,
    Number,
    Keyword,
    Type,
    Function,
    Constant,
    Variable,
    Operator,
    Punctuation,
};
inline constexpr int TOKEN_COUNT = 13;

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;
    bool operator==(const Color&) const = default;
};

/// A highlighted byte range inside one line.
struct Span {
    uint32_t start = 0, end = 0;
    Token token = Token::Plain;
    bool operator==(const Span&) const = default;
};

/// A rounded rectangle of editor and syntax colours.
struct Palette {
    Color tokens[TOKEN_COUNT];
    Color foreground, background, faint, selection, cursor;

    static Palette dark();
    static Palette light();
    static Palette sepia();
    static Palette solarized_light();
    static Palette solarized_dark();

    Color get(Token token) const;
    void set(Token token, Color color);
    /// Set a colour from (key, "#rrggbb"). Returns false on an unknown key or
    /// malformed colour, leaving the palette unchanged.
    bool apply(std::string_view key, std::string_view value, std::string* error = nullptr);
};

/// "#rgb", "#rrggbb" or "#rrggbbaa" (the '#' is optional).
std::optional<Color> parse_hex(std::string_view text);
/// Relative luminance of an opaque colour (WCAG 2.x).
float luminance(Color color);
/// Contrast ratio between two opaque colours, 1 (same) to 21 (black on white).
float contrast(Color a, Color b);
/// Token for its theme-file key ("keyword", "type", ...).
std::optional<Token> token_from_key(std::string_view key);

/// One language, for language pickers.
struct LanguageInfo {
    std::string name;
};

namespace pyg {
struct LineState;
}  // namespace pyg

/// Registry of code languages, loaded once.
class Registry {
public:
    static const Registry& global();

    /// Every language, Plain Text first (index 0), the rest sorted by name.
    const std::vector<LanguageInfo>& languages() const;

    /// Resolve what the user typed or a file extension ("ocaml", "ML", "f#",
    /// "c++", "rs"). Returns the index in languages(), 0 for plain text, or
    /// -1 when nothing matches.
    int resolve(std::string_view name_or_ext) const;

    /// Resolve a file path's language, disambiguating shared extensions
    /// (.pl, .m, .v, .l) and well-known file names from the file's head
    /// (first lines: shebang, #lang, mode line). Never fails: 0 = Plain Text.
    int resolve_file(std::string_view path, std::string_view first_line) const;

    /// Identifier used in theme files ("plain", "comment", ...).
    static const char* token_key(Token t);

    /// Alias targets that matched no language (should be empty).
    const std::vector<std::string>& missing_targets() const;

    /// Display name of the language at index ("" when out of range).
    const std::string& name(int index) const;
    int count() const;

    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;
    ~Registry();

private:
    Registry();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<LanguageInfo> impl_languages_;
    friend class Block;
};

/// Highlighting state of one code block. Copy it to checkpoint a line
/// boundary; feed lines in order with Block::line.
class Block {
public:
    Block(const Registry& reg, int lang_index);
    Block(const Block& other);
    Block& operator=(const Block& other);
    Block(Block&&) noexcept;
    Block& operator=(Block&&) noexcept;
    ~Block();

    /// Highlight one line (without its trailing newline) and advance.
    /// spans receives the non-plain ranges, sorted, disjoint, no two
    /// neighbours of one kind, whitespace trimmed at the edges. Gaps are Plain.
    void line(const Registry& reg, std::string_view line, std::vector<Span>& spans);

private:
    int lang_index_ = 0;
    std::shared_ptr<pyg::LineState> state_;
};

}  // namespace macabea::highlight
