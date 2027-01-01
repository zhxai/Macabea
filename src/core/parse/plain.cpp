#include "core/parse.h"

namespace macabea::core::parse::plain {

InlineDoc plain_inline(std::string_view text) {
    InlineDoc d;
    d.text.assign(text);
    d.line_starts.push_back(0);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') d.line_starts.push_back((uint32_t)(i + 1));
    }
    return d;
}

}  // namespace macabea::core::parse::plain
