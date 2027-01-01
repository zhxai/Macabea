#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "math/math.h"

namespace macabea::math {

// Premultiplied BGRA bitmap of a rasterised formula (colours baked in).
struct RasterImage {
  int width = 0;
  int height = 0;
  // Formula box top-left inside the image, in device pixels.
  int origin_x = 0;
  int origin_y = 0;
  std::vector<uint8_t> bgra;  // stride = width * 4, byte order B,G,R,A premultiplied
  size_t bytes() const { return sizeof(RasterImage) + width * 4 * height; }
};

// Rasterise a formula at em_px device pixels per em with theme colour for
// inherited items. ppp = device pixels per logical point (stroke width).
std::shared_ptr<RasterImage> rasterize_formula(const Formula& formula, float em_px, Color32 theme, float ppp);

// Drop cached glyph coverage bitmaps (used by the formula rasteriser).
void clear_glyph_cache();

// Formula-level LRU cache of rasterised images (64 MiB budget).
class FormulaRenderer {
 public:
  FormulaRenderer();
  ~FormulaRenderer();
  FormulaRenderer(const FormulaRenderer&) = delete;
  FormulaRenderer& operator=(const FormulaRenderer&) = delete;

  // Returns the cached image for formula at em_px device pixels per em.
  // Quantises em to quarter pixels (shared with the glyph cache).
  const RasterImage* image(const FormulaPtr& formula, float em_px, Color32 theme, float ppp);
  size_t cache_bytes() const;
  size_t cache_entries() const;
  void clear_cache();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace macabea::math
