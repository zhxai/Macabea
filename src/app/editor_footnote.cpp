// Footnotes in Markdown and reStructuredText: the numbers that stand for
// references and for the labels of definitions, jumping between the two,
// and inserting a note.

#include "app/editor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/format.h"

// The contract header names the format helpers as core::format::Edge / Change /
// Format, while core/format.h declares them directly in macabea::core. Alias
// the types here (before including the header) so the header's spelling
// resolves to the same types without editing the header.
namespace macabea::core::format {
using Bias = ::macabea::core::Bias;
using Edge = ::macabea::core::Edge;
using Range = ::macabea::core::Range;
using Format = ::macabea::core::Format;
using Change = ::macabea::core::Change;
}  // namespace macabea::core::format

#include "app/editor_format.h"
#include "core/model.h"
#include "core/textutil.h"

namespace macabea::app {
namespace {

// Unicode White_Space.
bool is_unicode_whitespace(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

// An optional '+', then ASCII digits; values that overflow fail.
std::optional<size_t> parse_label_number(std::string_view s) {
    if (s.empty()) return std::nullopt;
    size_t i = 0;
    if (s[0] == '+') i = 1;
    if (i >= s.size()) return std::nullopt;
    size_t value = 0;
    constexpr size_t kMax = std::numeric_limits<size_t>::max();
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c < '0' || c > '9') return std::nullopt;
        size_t digit = static_cast<size_t>(c - '0');
        if (value > (kMax - digit) / 10) return std::nullopt;
        value = value * 10 + digit;
    }
    return value;
}

// Call f with the label and document offset of every footnote reference.
void for_each_reference(const Document& doc,
                        const std::function<void(const std::string&, size_t)>& f) {
    const auto& tops = doc.structure.tops;
    for (size_t top = 0; top < tops.size(); ++top) {
        const core::TopBlock& block = tops[top];
        for (size_t index = 0; index < block.elements.size(); ++index) {
            const core::Element& el = block.elements[index];
            if (!core::el_is_text(el.data)) continue;
            // A reference has a bracket; nothing else is worth parsing.
            bool bracketed = false;
            for (uint32_t i = 0; i < el.lines.len(); ++i) {
                size_t line = static_cast<size_t>(block.lines.start + el.lines.start) + i;
                if (doc.buffer.line_text(line).find('[') != std::string_view::npos) {
                    bracketed = true;
                    break;
                }
            }
            if (!bracketed) continue;
            auto row = RowText::make(doc, top, index);
            if (!row || !row->inline_doc) continue;
            for (const core::InlineSpan& span : row->inline_doc->spans) {
                if (span.kind.tag == core::InlineTag::FootnoteRef) {
                    f(span.kind.label, row->to_doc(span.start));
                }
            }
        }
    }
}

// The references to footnote label: where their markup starts, in document
// order.
std::vector<size_t> references(const Document& doc, const std::string& label) {
    std::vector<size_t> found;
    for_each_reference(doc, [&](const std::string& l, size_t at) {
        if (core::iequals_ascii(l, label)) found.push_back(at);
    });
    return found;
}

// The numbers (or names) a new footnote must not take: those of the
// definitions and of the references.
std::vector<std::string> taken_labels(const Document& doc) {
    std::vector<std::string> taken;
    for (const core::FootnoteEntry& f : doc.structure.defs.footnotes) taken.push_back(f.label);
    for_each_reference(doc, [&](const std::string& label, size_t) { taken.push_back(label); });
    return taken;
}

// Where the caret goes to edit the definition of label: the start of its
// text, after the label.
std::optional<size_t> definition_caret(const Document& doc, const std::string& label) {
    auto line = doc.structure.defs.footnote_line(label);
    if (!line) return std::nullopt;
    auto top = doc.structure.top_at_line(*line);
    if (!top) return std::nullopt;
    const core::TopBlock& block = doc.structure.tops[*top];
    uint32_t rel = *line - block.lines.start;
    const core::Element* found = nullptr;
    for (const core::Element& e : block.elements) {
        if (e.lines.start > rel) continue;
        const core::TextEl* t = e.text_el();
        if (t && t->kind.tag == core::TextKind::Tag::FootnoteDef &&
            core::iequals_ascii(t->kind.label, label)) {
            found = &e;
            break;
        }
    }
    if (!found) return std::nullopt;
    size_t base = static_cast<size_t>(block.lines.start + found->lines.start);
    size_t hidden = found->hidden_start.empty() ? 0 : found->hidden_start.front();
    std::string_view after = doc.buffer.line_text(base);
    if (hidden > after.size()) hidden = after.size();
    std::string_view rest = after.substr(hidden);
    size_t spaces = 0;
    while (spaces < rest.size() && rest[spaces] == ' ') ++spaces;
    return doc.buffer.line_start(base) + hidden + spaces;
}

}  // namespace

// The footnote number at widget-local position (x, y), and the rectangle it
// covers.
std::optional<std::pair<Badge, RectF>> Editor::badge_at(float x, float y) const {
    float doc_y = y - origin_y + scroll;
    const DrawnRow* hit = nullptr;
    for (const DrawnRow& d : drawn) {
        if (doc_y >= d.y && doc_y < d.y + d.height) {
            hit = &d;
            break;
        }
    }
    if (!hit) return std::nullopt;
    float ox = hit->x;
    float oy = hit->y - scroll + origin_y;
    for (const Badge& badge : hit->layout.badges) {
        size_t a = hit->layout.start + static_cast<size_t>(badge.doc_start);
        size_t b = hit->layout.start + static_cast<size_t>(badge.doc_end);
        std::optional<RectF> rect;
        for (const RectF& r : hit->layout.range_rects(a, b)) {
            RectF box = RectF::xywh(ox + r.x, oy + r.y, r.w, r.h);
            if (!rect) {
                rect = box;
            } else {
                float l = std::min(rect->x, box.x);
                float t = std::min(rect->y, box.y);
                float rr = std::max(rect->x + rect->w, box.x + box.w);
                float bb = std::max(rect->y + rect->h, box.y + box.h);
                *rect = RectF::xywh(l, t, rr - l, bb - t);
            }
        }
        if (!rect) continue;
        // The hit area is the badge's box grown by 3 points all round.
        if (x >= rect->x - 3.0f && x <= rect->x + rect->w + 3.0f &&
            y >= rect->y - 3.0f && y <= rect->y + rect->h + 3.0f) {
            return std::make_pair(badge, *rect);
        }
    }
    return std::nullopt;
}

// A click landed on a footnote number: go to the other end of the note.
// Returns whether it did; a reference without a definition leads nowhere.
bool Editor::click_at(const Document& doc, float x, float y) {
    auto hit = badge_at(x, y);
    if (!hit) return false;
    return jump_footnote(doc, hit->first.label, hit->first.definition);
}

// Go from a reference to its definition, or from a definition (with
// from_definition) back to its first reference. Moving the caret brings the
// other end into view, from however far away.
bool Editor::jump_footnote(const Document& doc, const std::string& label, bool from_definition) {
    std::optional<size_t> to;
    if (from_definition) {
        std::vector<size_t> refs = references(doc, label);
        if (!refs.empty()) to = refs.front();
    } else {
        to = definition_caret(doc, label);
    }
    if (!to) return false;
    set_caret(*to, false);
    return true;
}

// Insert a footnote: a reference at the caret, and the definition at the
// end of the document, where the caret ends up. Returns whether anything
// changed (the caret in code, or not in text, changes nothing).
bool Editor::insert_footnote(Document& doc, const Style& style) {
    size_t caret = std::min(this->caret, doc.len());
    if (!row_text(*this, doc, Range(caret, caret))) return false;
    if (doc.lang == DocLang::Scribble) {
        const std::string opener = "@footnote{";
        doc.break_merge();
        std::vector<Document::Op> ops;
        ops.push_back(Document::Op{{caret, caret}, opener + "}"});
        with_edit(doc, style, [&](Document& d) {
            auto r = d.edit_ops(ops, 0);
            return Range(r.first, r.second);
        });
        after_edit(caret + opener.size());
        return true;
    }
    // AsciiDoc has no footnotes of its own.
    if (doc.lang == DocLang::AsciiDoc) return false;
    std::unordered_set<size_t> taken;
    for (const std::string& l : taken_labels(doc)) {
        if (auto n = parse_label_number(l)) taken.insert(*n);
    }
    size_t number = 1;
    while (number != 0 && taken.count(number) != 0) ++number;
    if (number == 0) number = 1;
    std::string label = std::to_string(number);
    // A reStructuredText reference needs whitespace before it, and no letter
    // right after it.
    std::string lead;
    std::string trail;
    if (doc.lang == DocLang::Rest) {
        if (caret > 0 && doc.buffer.is_boundary(caret)) {
            // The previous boundary is the start of the character before
            // offset; TextBuffer::prev_boundary returns at-or-before, so use
            // utf8_prev_boundary on the text.
            size_t previous = core::utf8_prev_boundary(doc.buffer.text(), caret);
            char32_t before = doc.buffer.char_at(previous);
            if (!is_unicode_whitespace(before) && before != '(') lead.push_back(' ');
        }
        if (caret < doc.buffer.len() && core::is_word_char(doc.buffer.char_at(caret))) {
            trail.push_back(' ');
        }
    }
    std::string reference;
    if (doc.lang == DocLang::Rest) {
        reference = lead + "[" + label + "]_" + trail;
    } else {
        reference = "[^" + label + "]";
    }
    // The definition is a block of its own: a blank line goes before it.
    size_t end = doc.len();
    std::string tail = doc.text(end > 2 ? end - 2 : 0, end);
    std::string gap;
    if (core::ends_with(tail, "\n\n")) {
        gap = "";
    } else if (core::ends_with(tail, "\n")) {
        gap = "\n";
    } else {
        gap = "\n\n";
    }
    std::string definition = doc.lang == DocLang::Rest
                                 ? (gap + ".. [" + label + "] ")
                                 : (gap + "[^" + label + "]: ");
    doc.break_merge();
    std::vector<Document::Op> ops;
    ops.push_back(Document::Op{{caret, caret}, reference});
    ops.push_back(Document::Op{{end, end}, definition});
    with_edit(doc, style, [&](Document& d) {
        auto r = d.edit_ops(ops, 0);
        return Range(r.first, r.second);
    });
    after_edit(doc.len());
    return true;
}

}  // namespace macabea::app
