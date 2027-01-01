#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

#include "math/math.h"
#include "ratex.h"

namespace macabea::math::detail {

struct RatexFfi {
  bool loaded = false;
  RatexResult (*parse_and_layout)(const char*, const RatexOptions*) = nullptr;
  RatexResult (*parse_and_layout_with_fallback_metrics)(const char*, const RatexOptions*,
                                                        const RatexFallbackGlyphMetrics*, size_t) = nullptr;
  void (*free_display_list)(char*) = nullptr;
  const char* (*get_last_error)() = nullptr;
};

// Lazily loads the vendored ratex_ffi.dll.
const RatexFfi& ratex_ffi();

// Host metrics for characters missing from the KaTeX fonts (CJK, emoji...).
// Measured with the system CJK font so \text{中文} gets sensible widths.
std::vector<RatexFallbackGlyphMetrics> fallback_metrics(std::string_view latex);

// KaTeX .ttf cmap codepoint for a RaTeX glyph (math alphanumerics map back
// to ASCII letter/digit slots in the matching font).
uint32_t katex_ttf_glyph_char(uint8_t font, uint32_t code);

}  // namespace macabea::math::detail
