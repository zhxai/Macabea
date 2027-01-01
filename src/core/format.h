// Inline formatting commands: switching bold, italic, code, a link, … on
// and off for a selection, written in the markup of the document's language.
//
// A command works on the text of one text element (paragraph, heading, list
// item) as the inline parser sees it, so it only needs the parsed InlineDoc:
// the view maps its selection into that text, applies the change and maps the
// selection back with map().
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/model.h"

namespace macabea::core {

/// A character style the editor can switch on and off.
enum class Format { Bold, Italic, Strikethrough, Code, Link, Underline, Subscript, Superscript };

/// Every format a command can switch.
inline constexpr std::array<Format, 8> FORMAT_ALL = {
    Format::Bold, Format::Italic, Format::Strikethrough, Format::Code,
    Format::Link, Format::Underline, Format::Subscript, Format::Superscript,
};

/// Whether the language has inline markup for the format (Pandoc
/// underline spans are not parsed; Scribble has no strike-through).
/// Whether the language supports this format.
constexpr bool supported(Format format, DocLang lang) {
    switch (format) {
        case Format::Underline: return lang != DocLang::Markdown;
        case Format::Strikethrough: return lang != DocLang::Scribble;
        default: return true;
    }
}

/// A half-open byte range into a text.
struct Range {
    size_t start = 0;
    size_t end = 0;
    size_t len() const { return end > start ? end - start : 0; }
    bool is_empty() const { return !(start < end); }
    bool operator==(const Range&) const = default;
};

/// Whether a selection edge comes before or after text inserted at its own
/// position.
enum class Bias { Before, After };

/// One end of the selection a change leaves, relative to the original text.
struct Edge {
    /// A position in the original text.
    size_t at = 0;
    /// Where it lies relative to text inserted at `at`.
    Bias bias = Bias::Before;
    /// Bytes to move on from there: into an inserted delimiter, to the
    /// address of a new link (often negative).
    std::ptrdiff_t extra = 0;
    bool operator==(const Edge&) const = default;
};

/// What a command does to the text of one element.
struct Change {
    /// Replacements in the coordinates of the original text, left to right
    /// and not overlapping. None of them contains a line break.
    std::vector<std::pair<Range, std::string>> ops;
    /// The selection afterwards, both ends relative to the original text.
    std::pair<Edge, Edge> selection;
    bool operator==(const Change&) const = default;
};

/// The word around `at`: one CJK character, or a run of letters and digits.
std::optional<Range> word_at(std::string_view text, size_t at);

/// Switch `format` for the selection `sel` of `inline_doc`, in the markup of
/// `lang`. Text that is already all formatted loses the format; anything
/// else gains it, merging with the markup already there. With no selection
/// the command applies to the word at the caret, or inserts an empty pair.
/// `std::nullopt` when the language has no such markup or the selection is in
/// text where markup would not count (code, the source of a formula).
std::optional<Change> toggle(const InlineDoc& inline_doc, Range sel, DocLang lang, Format format);

/// Whether the selection (or the text at the caret) carries the format.
bool is_set(const InlineDoc& inline_doc, Range sel, Format format);

/// The text and selection a change produces when applied to `text`.
std::pair<std::string, Range> apply(std::string_view text, const Change& change);

/// The position an edge of the selection has once `ops` are applied to a
/// text of `len` bytes. An edge moves with the text it is in: changes before
/// it shift it, and text inserted right at it comes before it or after it as
/// the edge says.
size_t map(size_t len, const std::vector<std::pair<Range, std::string>>& ops, const Edge& edge);

}  // namespace macabea::core
