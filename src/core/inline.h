// Inline parsing entry points and the content-addressed inline cache.
#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

#include "core/buffer.h"
#include "core/model.h"

namespace macabea::core {

class InlineCache {
public:
    explicit InlineCache(size_t cap = 4096);
    size_t len() const { return map_.size(); }
    bool is_empty() const { return map_.empty(); }
    void clear();
    std::shared_ptr<const InlineDoc> get_or_parse(DocLang lang, std::string_view text,
                                                  const DocDefs& defs);
private:
    std::unordered_map<std::string, std::shared_ptr<const InlineDoc>> map_;
    std::deque<std::string> order_;
    size_t cap_;
};

std::shared_ptr<const InlineDoc> parse_inline_doc(DocLang lang, std::string_view text,
                                                  const DocDefs& defs);

std::string visible_text(const Element& el, uint32_t base_line, const TextBuffer& buf);

std::shared_ptr<const InlineDoc> ensure_inline(Element& el, uint32_t base_line, const TextBuffer& buf,
                                               InlineCache& cache, const DocDefs& defs,
                                               DocLang lang);

}  // namespace macabea::core
