// Finding text: byte ranges of every occurrence of a query.
#pragma once

#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace macabea::core {

constexpr size_t FIND_LIMIT = 20000;

struct ByteRange {
    size_t start = 0;
    size_t end = 0;
};

std::vector<ByteRange> find_text(std::string_view text, std::string_view query, bool match_case,
                                 size_t limit);

}  // namespace macabea::core
