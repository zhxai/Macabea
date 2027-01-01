#include "core/find.h"

#include <algorithm>
#include <string>
#include <vector>

#include "core/textutil.h"

namespace macabea::core {

std::vector<ByteRange> find_text(std::string_view text, std::string_view query, bool match_case,
                                 size_t limit) {
    std::vector<ByteRange> out;
    if (query.empty() || limit == 0) return out;
    limit = std::min(limit, FIND_LIMIT);
    if (match_case) {
        size_t pos = 0;
        while (out.size() < limit) {
            size_t at = text.find(query, pos);
            if (at == std::string_view::npos) break;
            out.push_back({at, at + query.size()});
            pos = at + 1;
            if (query.empty()) break;
        }
        return out;
    }
    if (query.size() < 128 && std::all_of(query.begin(), query.end(), [](char c) { return (unsigned char)c < 0x80; })) {
        std::string hay(text);
        for (char& c : hay) {
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        }
        std::string needle = to_ascii_lower(query);
        size_t pos = 0;
        while (out.size() < limit) {
            size_t at = hay.find(needle, pos);
            if (at == std::string::npos) break;
            out.push_back({at, at + needle.size()});
            pos = at + 1;
        }
        return out;
    }
    // Unicode-aware case folding by codepoint.
    std::vector<size_t> offsets;
    std::vector<std::string> folded;
    size_t i = 0;
    while (i < text.size()) {
        offsets.push_back(i);
        char32_t cp = 0;
        size_t n = utf8_decode(text, i, cp);
        i += n;
        folded.push_back(cp_lower(cp));
    }
    offsets.push_back(text.size());
    std::string wanted = utf8_to_lower(query);
    for (size_t k = 0; k < folded.size() && out.size() < limit; ++k) {
        std::string acc;
        size_t at = k;
        while (at < folded.size() && acc.size() < wanted.size()) {
            acc += folded[at];
            ++at;
        }
        if (acc == wanted && at > k) {
            out.push_back({offsets[k], offsets[at]});
        }
    }
    return out;
}

}  // namespace macabea::core
