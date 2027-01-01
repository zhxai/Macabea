// FLTK drawing primitives and the paint context passed to Objects.
#pragma once
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

#include "app/fonts.h"
#include "app/layout.h"
#include "app/style.h"
#include "app/theme.h"

namespace macabea::app {

// The drawing context handed to Objects::paint. hdc is the HDC of the current
// FLTK drawable (fl_gc) for GDI calls (AlphaBlend); ppp is device pixels per
// logical point; origin_x/origin_y are the widget's position in logical pixels.
struct PaintCtx {
  void* hdc = nullptr;
  float ppp = 1.0f;
  int origin_x = 0;
  int origin_y = 0;
};

namespace gfx {

// The drawing context of the current FLTK drawable (valid inside draw()).
PaintCtx current_paint_ctx();

// Offset added to every coordinate drawn (the position of the widget being painted
// inside its window); set at the start of a widget's draw() and reset to 0 after.
void set_origin(float x, float y);
float origin_x();
float origin_y();

// Colour compositing: top over an opaque base.
Rgba blend_over(Rgba top, Rgba base);

// Colour currently set as the page/backing colour; translucent fills are
// flattened against it because FLTK's flat primitives have no alpha.
void set_backing(Rgba c);
Rgba backing();

void fill_rect(float x, float y, float w, float h, Rgba c);
void fill_rect(const RectF& r, Rgba c);
void stroke_rect(float x, float y, float w, float h, Rgba c, float width = 1.0f);
void stroke_rect(const RectF& r, Rgba c, float width = 1.0f);
void fill_rounded(float x, float y, float w, float h, float radius, Rgba c);
void fill_rounded(const RectF& r, float radius, Rgba c);
// Filled rectangle with an independent radius per corner (clockwise from top-left).
void fill_rounded_corners(float x, float y, float w, float h, float tl, float tr, float br, float bl, Rgba c);
void stroke_rounded(float x, float y, float w, float h, float radius, Rgba c, float width = 1.0f);
void line(float x1, float y1, float x2, float y2, Rgba c, float width = 1.0f);
void circle_filled(float cx, float cy, float r, Rgba c);
void circle_stroke(float cx, float cy, float r, Rgba c, float width = 1.0f);
void polygon_filled(const std::vector<std::pair<float, float>>& pts, Rgba c);
void polyline(const std::vector<std::pair<float, float>>& pts, Rgba c, float width = 1.0f);

void push_clip(const RectF& r);
void push_clip(float x, float y, float w, float h);
void pop_clip();

// Current device scale (drawing = FLTK * device_scale()).
float device_scale();
// Alpha-blend a premultiplied BGRA bitmap whose formula box top-left is at
// the logical point (box_left, box_top); the bitmap extends origin_x/origin_y
// device pixels above and left of the box and has w x h device pixels.
void blend_bgra_box(float box_left, float box_top, const uint8_t* bgra, int w, int h, int origin_x,
                    int origin_y);
// Alpha-blend a premultiplied BGRA bitmap stretched over a logical rectangle.
void blend_bgra_rect(float x, float y, float w, float h, const uint8_t* bgra_premul, int src_w, int src_h);

// Draw UTF-8 text with its baseline at baseline; returns the advance width.
float text(float x, float baseline, std::string_view utf8, FontFace face, float px, Rgba color);
float text_width(std::string_view utf8, FontFace face, float px);

// Paint the runs of a laid-out row at (ox, oy) = the row's text origin.
// Inline code backgrounds, underlines and strikethroughs are included; the
// row's inline objects are not (the caller paints them through Objects).
void draw_layout(const RowLayout& layout, float ox, float oy);

}  // namespace gfx
}  // namespace macabea::app
