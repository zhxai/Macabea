#include "core/inline.h"

#include "core/parse.h"
#include "core/textutil.h"

namespace macabea::core {

InlineCache::InlineCache(size_t cap) : cap_(cap < 16 ? 16 : cap) {}

void InlineCache::clear() {
    map_.clear();
    order_.clear();
}

std::shared_ptr<const InlineDoc> InlineCache::get_or_parse(DocLang lang, std::string_view text,
                                                           const DocDefs& defs) {
    if (text.size() > (1u << 20)) return parse_inline_doc(lang, text, defs);
    char prefix = lang == DocLang::Markdown ? 'm' : lang == DocLang::Rest ? 'r'
                : lang == DocLang::Scribble ? 's' : 'a';
    std::string key;
    key.reserve(text.size() + 1);
    key.push_back(prefix);
    key.append(text);
    auto it = map_.find(key);
    if (it != map_.end()) return it->second;
    auto doc = parse_inline_doc(lang, text, defs);
    if (map_.size() >= cap_ && !order_.empty()) {
        map_.erase(order_.front());
        order_.pop_front();
    }
    order_.push_back(key);
    map_.emplace(std::move(key), doc);
    return doc;
}

std::shared_ptr<const InlineDoc> parse_inline_doc(DocLang lang, std::string_view text,
                                                  const DocDefs& defs) {
    InlineDoc doc;
    switch (lang) {
        case DocLang::Markdown:
            doc = parse::markdown::parse_inline(
                text, [&defs](std::string_view label) { return defs.link(label) != nullptr; });
            break;
        case DocLang::Rest: doc = parse::rest::parse_inline(text, defs); break;
        case DocLang::Scribble: doc = parse::scribble::parse_inline(text, defs); break;
        case DocLang::AsciiDoc: doc = parse::asciidoc::parse_inline(text, defs); break;
    }
    return std::make_shared<InlineDoc>(std::move(doc));
}

std::string visible_text(const Element& el, uint32_t base_line, const TextBuffer& buf) {
    std::string out;
    size_t n = std::min(el.hidden_start.size(), el.hidden_end.size());
    for (size_t i = 0; i < n; ++i) {
        uint32_t line = base_line + el.lines.start + (uint32_t)i;
        if (line >= buf.line_count()) break;
        if (i > 0) out.push_back('\n');
        std::string_view text = buf.line_text(line);
        size_t start = std::min<size_t>(el.hidden_start[i], text.size());
        size_t end = text.size() - std::min<size_t>(el.hidden_end[i], text.size());
        if (end < start) end = start;
        out.append(text.substr(start, end - start));
    }
    return out;
}

std::shared_ptr<const InlineDoc> ensure_inline(Element& el, uint32_t base_line, const TextBuffer& buf,
                                               InlineCache& cache, const DocDefs& defs,
                                               DocLang lang) {
    if (auto* t = el.text_el()) {
        if (t->inline_doc) return t->inline_doc;
        std::string text = visible_text(el, base_line, buf);
        auto doc = cache.get_or_parse(lang, text, defs);
        t->inline_doc = doc;
        return doc;
    }
    static const auto empty = std::make_shared<InlineDoc>();
    return empty;
}

}  // namespace macabea::core
