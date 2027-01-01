// Inserting what the toolbar offers, written the way the document's
// language writes it: formulas, a rule, links, images, admonitions and
// margin notes.

#include "app/editor.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/textutil.h"

namespace macabea::app {
namespace {

// Unicode White_Space.
bool is_unicode_whitespace(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

// Whether the line has no character but whitespace (str::trim().is_empty()).
bool trimmed_empty(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        char32_t cp = 0;
        size_t n = core::utf8_decode(s, i, cp);
        if (n == 0 || !is_unicode_whitespace(cp)) return false;
        i += n;
    }
    return true;
}

// Where a new block goes: the line the caret is on when that line is blank
// (the block takes its place), otherwise the line after the block the caret
// is in - the end of the document for the last one.
std::optional<size_t> insertion_line(const Editor& self, const Document& doc) {
    size_t caret = std::min(self.caret, doc.len());
    size_t line = doc.buffer.line_of_offset(caret);
    if (trimmed_empty(doc.buffer.line_text(line))) return line;
    auto top = doc.structure.top_at_line(static_cast<uint32_t>(line));
    if (!top) return std::nullopt;
    return static_cast<size_t>(doc.structure.tops[*top].lines.end);
}

// Put block at the insertion point, with a blank line before it and after
// it; the caret ends caret bytes into it. Returns whether anything changed.
bool insert_block_after(Editor& self, Document& doc, const Style& style, const std::string& block,
                        size_t caret) {
    auto line = insertion_line(self, doc);
    if (!line) return false;
    size_t at = *line < doc.buffer.line_count() ? doc.buffer.line_start(*line) : doc.len();
    std::string before = doc.text(at > 2 ? at - 2 : 0, at);
    // Before: nothing more when two line ends precede (a blank line is
    // there), one when the block before has its line end, else two.
    std::string lead;
    if (before.empty() || core::ends_with(before, "\n\n")) {
        lead = "";
    } else if (core::ends_with(before, "\n")) {
        lead = "\n";
    } else {
        lead = "\n\n";
    }
    // After: the block's line end, and a blank line unless the line at
    // `at` is blank already.
    char32_t next = doc.buffer.char_at(at);
    bool blank_next = next == 0 || next == '\n';
    std::string trail = blank_next ? "\n" : "\n\n";
    std::string text = lead + block + trail;
    doc.break_merge();
    self.with_edit(doc, style, [&](Document& d) {
        auto r = d.edit(at, at, text);
        return Range(r.first, r.second);
    });
    self.after_edit(std::min(at + lead.size() + caret, doc.len()));
    return true;
}

// Put open before the selection and tail + close after it; the caret ends
// after tail, inside what was added.
bool wrap_selection(Editor& self, Document& doc, const Style& style, const std::string& open,
                    const std::string& tail, const std::string& close) {
    Range sel = self.selection();
    size_t start = std::min(sel.start, doc.len());
    size_t end = std::min(sel.end, doc.len());
    std::vector<Document::Op> ops;
    ops.push_back(Document::Op{{start, start}, open});
    ops.push_back(Document::Op{{end, end}, tail + close});
    doc.break_merge();
    self.with_edit(doc, style, [&](Document& d) {
        auto r = d.edit_ops(ops, 0);
        return Range(r.first, r.second);
    });
    self.after_edit(end + open.size() + tail.size());
    return true;
}

}  // namespace

// A formula: a block of its own with display, otherwise at the caret. The
// caret ends inside, where the formulas go.
bool Editor::insert_math(Document& doc, const Style& style, bool display) {
    switch (doc.lang) {
        case DocLang::Markdown:
            return display ? insert_block_after(*this, doc, style, "$$\n\n$$", 3)
                           : wrap_selection(*this, doc, style, "$", "", "$");
        case DocLang::Rest:
            return display ? insert_block_after(*this, doc, style, ".. math::\n\n   ", 14)
                           : wrap_selection(*this, doc, style, ":math:`", "", "`");
        case DocLang::Scribble:
            return display ? wrap_selection(*this, doc, style, "@equation{", "", "}")
                           : wrap_selection(*this, doc, style, "@math{", "", "}");
        case DocLang::AsciiDoc: {
            // LaTeX in AsciiDoc's own macros: [latexmath] over a passthrough block.
            const std::string prefix = "[latexmath]\n++++\n";
            const std::string block = prefix + "\n++++";
            return display ? insert_block_after(*this, doc, style, block, prefix.size())
                           : wrap_selection(*this, doc, style, "latexmath:[", "", "]");
        }
    }
    return false;
}

// A horizontal rule after the block the caret is in.
bool Editor::insert_rule(Document& doc, const Style& style) {
    switch (doc.lang) {
        case DocLang::Markdown:
            return insert_block_after(*this, doc, style, "---", 0);
        case DocLang::Rest:
            return insert_block_after(*this, doc, style, "----", 0);
        case DocLang::AsciiDoc:
            return insert_block_after(*this, doc, style, "''''", 0);
        case DocLang::Scribble:
            return false;
    }
    return false;
}

// An admonition (reStructuredText, AsciiDoc) after the block the caret is
// in; the caret goes to its first line of text.
bool Editor::insert_admonition(Document& doc, const Style& style, const std::string& name) {
    if (name.empty()) return false;
    for (unsigned char c : name) {
        if (c < 'a' || c > 'z') return false;
    }
    switch (doc.lang) {
        case DocLang::Rest: {
            std::string block = ".. " + name + "::\n\n   ";
            return insert_block_after(*this, doc, style, block, block.size());
        }
        case DocLang::AsciiDoc: {
            // [NOTE] - AsciiDoc's five - and an empty line under it for the
            // paragraph; the blank line that follows stays between the box and
            // what comes after.
            if (name != "note" && name != "tip" && name != "important" && name != "warning" &&
                name != "caution") {
                return false;
            }
            std::string block = "[" + core::to_ascii_upper(name) + "]\n";
            return insert_block_after(*this, doc, style, block, block.size());
        }
        default:
            return false;
    }
}

// A margin note (Scribble) around the selection, or empty at the caret.
bool Editor::insert_margin_note(Document& doc, const Style& style) {
    if (doc.lang != DocLang::Scribble) return false;
    return wrap_selection(*this, doc, style, "@margin-note{", "", "}");
}

// A link around the selection; url is what it points at. The caret ends
// where the address is written.
bool Editor::insert_link(Document& doc, const Style& style, const std::string& url) {
    switch (doc.lang) {
        case DocLang::Markdown:
            return wrap_selection(*this, doc, style, "[", "](" + url, ")");
        case DocLang::Rest:
            return wrap_selection(*this, doc, style, "`", " <" + url + ">`_", "");
        case DocLang::Scribble:
            return wrap_selection(*this, doc, style, "@hyperlink[\"" + url + "\"]{", "", "}");
        case DocLang::AsciiDoc: {
            // link:url[text]: the caret after the address, inside the link.
            Range sel = selection();
            size_t start = std::min(sel.start, doc.len());
            size_t end = std::min(sel.end, doc.len());
            std::vector<Document::Op> ops;
            ops.push_back(Document::Op{{start, start}, "link:" + url + "["});
            ops.push_back(Document::Op{{end, end}, "]"});
            doc.break_merge();
            with_edit(doc, style, [&](Document& d) {
                auto r = d.edit_ops(ops, 0);
                return Range(r.first, r.second);
            });
            after_edit(start + 5 + url.size());
            return true;
        }
    }
    return false;
}

// A link whose text is text (replacing the selection) and points at url;
// the caret ends where the address is written.
bool Editor::insert_link_typed(Document& doc, const Style& style, const std::string& text,
                               const std::string& url) {
    Range sel = selection();
    size_t start = std::min(sel.start, doc.len());
    size_t end = std::min(sel.end, doc.len());
    std::string open;
    std::string tail;
    std::string close;
    switch (doc.lang) {
        case DocLang::Markdown:
            open = "[";
            tail = "](" + url;
            close = ")";
            break;
        case DocLang::Rest:
            open = "`";
            tail = " <" + url + ">`_";
            close = "";
            break;
        case DocLang::Scribble:
            open = "@hyperlink[\"" + url + "\"]{";
            tail = "";
            close = "}";
            break;
        case DocLang::AsciiDoc:
            open = "link:" + url + "[";
            tail = "";
            close = "]";
            break;
    }
    std::string whole = open + text + tail + close;
    // The caret where the address is: after it in AsciiDoc's link:url[,
    // after the text elsewhere.
    size_t caret = doc.lang == DocLang::AsciiDoc
                       ? start + 5 + url.size()
                       : start + open.size() + text.size() + tail.size();
    doc.break_merge();
    with_edit(doc, style, [&](Document& d) {
        auto r = d.edit(start, end, whole);
        return Range(r.first, r.second);
    });
    after_edit(caret);
    return true;
}

// An image after the block the caret is in.
bool Editor::insert_image(Document& doc, const Style& style, const std::string& src,
                          const std::string& alt) {
    switch (doc.lang) {
        case DocLang::Markdown:
            return insert_block_after(*this, doc, style, "![" + alt + "](" + src + ")", 0);
        case DocLang::Rest:
            return insert_block_after(*this, doc, style, ".. image:: " + src + "\n   :alt: " + alt,
                                      0);
        case DocLang::Scribble:
            return insert_block_after(*this, doc, style, "@image[\"" + src + "\"]{" + alt + "}", 0);
        case DocLang::AsciiDoc:
            return insert_block_after(*this, doc, style, "image::" + src + "[" + alt + "]", 0);
    }
    return false;
}

}  // namespace macabea::app
