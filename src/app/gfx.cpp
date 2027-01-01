#include "app/gfx.h"

#include <algorithm>
#include <cmath>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <climits>
#include <cstring>

#include <FL/FL.H>
#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>
#include <FL/platform.H>

namespace macabea::app::gfx {

namespace {
Rgba g_backing{255, 255, 255, 255};
// Offset of the widget being painted inside its window, in logical pixels.
thread_local float g_ox = 0.0f, g_oy = 0.0f;

int iround(float v) { return int(std::lround(v)); }
int color_floor(float v) { return v < 0.0f ? 0 : v > 255.0f ? 255 : int(std::lround(v)); }
Rgba flat(Rgba c) { return c.a >= 255 ? c : blend_over(c, g_backing); }
void set_fl_color(Rgba c) {
  Rgba f = flat(c);
  fl_color(f.r, f.g, f.b);
}
}  // namespace

PaintCtx current_paint_ctx() {
  PaintCtx ctx;
  ctx.hdc = (void*)fl_gc;
  ctx.ppp = device_scale();
  ctx.origin_x = int(std::lround(g_ox));
  ctx.origin_y = int(std::lround(g_oy));
  return ctx;
}

void set_origin(float x, float y) {
  g_ox = x;
  g_oy = y;
}

float origin_x() { return g_ox; }
float origin_y() { return g_oy; }

Rgba blend_over(Rgba top, Rgba base) {
  if (top.a >= 255) return Rgba{top.r, top.g, top.b, 255};
  if (top.a == 0) return base;
  float a = float(top.a) / 255.0f;
  const float b = 1.0f - a;
  return Rgba{uint8_t(color_floor(top.r * a + base.r * b)), uint8_t(color_floor(top.g * a + base.g * b)),
              uint8_t(color_floor(top.b * a + base.b * b)), 255};
}

void set_backing(Rgba c) { g_backing = c; }
Rgba backing() { return g_backing; }

void fill_rect(float x, float y, float w, float h, Rgba c) {
  if (w <= 0.0f || h <= 0.0f || c.a == 0) return;
  set_fl_color(c);
  fl_rectf(iround(x + g_ox), iround(y + g_oy), std::max(1, iround(w)), std::max(1, iround(h)));
}

void fill_rect(const RectF& r, Rgba c) { fill_rect(r.x, r.y, r.w, r.h, c); }

void stroke_rect(float x, float y, float w, float h, Rgba c, float width) {
  if (w <= 0.0f || h <= 0.0f || c.a == 0) return;
  set_fl_color(c);
  fl_line_style(FL_SOLID, std::max(1, iround(width)));
  fl_rect(iround(x + g_ox), iround(y + g_oy), std::max(1, iround(w)), std::max(1, iround(h)));
  fl_line_style(FL_SOLID, 0);
}

void stroke_rect(const RectF& r, Rgba c, float width) { stroke_rect(r.x, r.y, r.w, r.h, c, width); }

void fill_rounded(float x, float y, float w, float h, float radius, Rgba c) {
  if (w <= 0.0f || h <= 0.0f || c.a == 0) return;
  set_fl_color(c);
  int r = std::max(0, iround(radius));
  r = std::min(r, std::min(iround(w), iround(h)) / 2);
  if (r <= 0) {
    fl_rectf(iround(x + g_ox), iround(y + g_oy), std::max(1, iround(w)), std::max(1, iround(h)));
    return;
  }
  fl_rounded_rectf(iround(x + g_ox), iround(y + g_oy), std::max(1, iround(w)), std::max(1, iround(h)), r);
}

void fill_rounded(const RectF& r, float radius, Rgba c) { fill_rounded(r.x, r.y, r.w, r.h, radius, c); }

void fill_rounded_corners(float x, float y, float w, float h, float tl, float tr, float br, float bl, Rgba c) {
  if (w <= 0.0f || h <= 0.0f || c.a == 0) return;
  const float lim = std::min(w, h) / 2.0f;
  tl = std::clamp(tl, 0.0f, lim);
  tr = std::clamp(tr, 0.0f, lim);
  br = std::clamp(br, 0.0f, lim);
  bl = std::clamp(bl, 0.0f, lim);
  if (tl <= 0.0f && tr <= 0.0f && br <= 0.0f && bl <= 0.0f) {
    fill_rect(x, y, w, h, c);
    return;
  }
  constexpr int kSeg = 8;
  constexpr float kPi = 3.14159265358979323846f;
  std::vector<std::pair<float, float>> pts;
  pts.reserve(size_t(4 * (kSeg + 1)));
  auto arc = [&](float cx, float cy, float r, float a0, float a1) {
    if (r <= 0.0f) {
      pts.emplace_back(cx, cy);
      return;
    }
    for (int i = 0; i <= kSeg; ++i) {
      const float a = a0 + (a1 - a0) * float(i) / float(kSeg);
      pts.emplace_back(cx + r * std::cos(a), cy + r * std::sin(a));
    }
  };
  // Counter-clockwise on screen (y grows downward): TL -> TR -> BR -> BL.
  arc(x + tl, y + tl, tl, kPi, 1.5f * kPi);
  arc(x + w - tr, y + tr, tr, 1.5f * kPi, 2.0f * kPi);
  arc(x + w - br, y + h - br, br, 0.0f, 0.5f * kPi);
  arc(x + bl, y + h - bl, bl, 0.5f * kPi, kPi);
  polygon_filled(pts, c);
}

void stroke_rounded(float x, float y, float w, float h, float radius, Rgba c, float width) {
  if (w <= 0.0f || h <= 0.0f || c.a == 0) return;
  set_fl_color(c);
  int r = std::max(0, iround(radius));
  r = std::min(r, std::min(iround(w), iround(h)) / 2);
  fl_line_style(FL_SOLID, std::max(1, iround(width)));
  if (r <= 0) fl_rect(iround(x + g_ox), iround(y + g_oy), std::max(1, iround(w)), std::max(1, iround(h)));
  else fl_rounded_rect(iround(x + g_ox), iround(y + g_oy), std::max(1, iround(w)), std::max(1, iround(h)), r);
  fl_line_style(FL_SOLID, 0);
}

void line(float x1, float y1, float x2, float y2, Rgba c, float width) {
  if (c.a == 0) return;
  set_fl_color(c);
  if (width > 1.5f) fl_line_style(FL_SOLID, std::max(1, iround(width)));
  fl_line(iround(x1 + g_ox), iround(y1 + g_oy), iround(x2 + g_ox), iround(y2 + g_oy));
  if (width > 1.5f) fl_line_style(FL_SOLID, 0);
}

void circle_filled(float cx, float cy, float r, Rgba c) {
  if (r <= 0.0f || c.a == 0) return;
  set_fl_color(c);
  fl_pie(iround(cx - r + g_ox), iround(cy - r + g_oy), std::max(1, iround(2.0f * r)), std::max(1, iround(2.0f * r)), 0.0, 360.0);
}

void circle_stroke(float cx, float cy, float r, Rgba c, float width) {
  if (r <= 0.0f || c.a == 0) return;
  set_fl_color(c);
  fl_line_style(FL_SOLID, std::max(1, iround(width)));
  fl_arc(cx - r + g_ox, cy - r + g_oy, 2.0 * r, 2.0 * r, 0.0, 360.0);
  fl_line_style(FL_SOLID, 0);
}

void polygon_filled(const std::vector<std::pair<float, float>>& pts, Rgba c) {
  if (pts.size() < 3 || c.a == 0) return;
  set_fl_color(c);
  fl_begin_complex_polygon();
  for (const auto& p : pts) fl_vertex(p.first + g_ox, p.second + g_oy);
  fl_end_complex_polygon();
}

void polyline(const std::vector<std::pair<float, float>>& pts, Rgba c, float width) {
  if (pts.size() < 2 || c.a == 0) return;
  set_fl_color(c);
  if (width > 1.5f) fl_line_style(FL_SOLID, std::max(1, iround(width)));
  fl_begin_loop();
  for (const auto& p : pts) fl_vertex(p.first + g_ox, p.second + g_oy);
  fl_end_loop();
  if (width > 1.5f) fl_line_style(FL_SOLID, 0);
}

void push_clip(const RectF& r) { push_clip(r.x, r.y, r.w, r.h); }
void push_clip(float x, float y, float w, float h) {
  fl_push_clip(iround(x + g_ox), iround(y + g_oy), std::max(0, iround(w)), std::max(0, iround(h)));
}
void pop_clip() { fl_pop_clip(); }

float device_scale() { return fl_graphics_driver ? fl_graphics_driver->scale() : 1.0f; }

namespace {
struct Scratch {
  HDC dc = nullptr;
  HBITMAP bmp = nullptr;
  int w = 0, h = 0;
};
Scratch g_scratch;

void ensure_scratch(HDC ref, int w, int h) {
  if (g_scratch.dc && g_scratch.w >= w && g_scratch.h >= h) return;
  if (g_scratch.bmp) DeleteObject(g_scratch.bmp);
  if (g_scratch.dc) DeleteDC(g_scratch.dc);
  g_scratch.w = std::max(w, 64);
  g_scratch.h = std::max(h, 64);
  g_scratch.dc = CreateCompatibleDC(ref);
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = g_scratch.w;
  bi.bmiHeader.biHeight = -g_scratch.h;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  g_scratch.bmp = CreateDIBSection(g_scratch.dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (g_scratch.bmp) SelectObject(g_scratch.dc, g_scratch.bmp);
}

void blend_bitmap(float dst_x_logical, float dst_y_logical, float dst_w_logical, float dst_h_logical,
                  const uint8_t* bgra, int sw, int sh, int at_x, int at_y, int dw, int dh) {
  if (!bgra || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
  HDC hdc = fl_gc;
  if (!hdc) return;
  ensure_scratch(hdc, sw, sh);
  if (!g_scratch.dc || !g_scratch.bmp) return;
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = sw;
  bi.bmiHeader.biHeight = -sh;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP holder = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!holder || !bits) {
    if (holder) DeleteObject(holder);
    return;
  }
  HDC src = CreateCompatibleDC(hdc);
  HGDIOBJ old = SelectObject(src, holder);
  memcpy(bits, bgra, size_t(sw) * size_t(sh) * 4);
  double tx = 0.0, ty = 0.0;
  if (at_x == INT_MIN) {
    tx = fl_graphics_driver ? fl_graphics_driver->transform_x(dst_x_logical, dst_y_logical) : dst_x_logical;
    ty = fl_graphics_driver ? fl_graphics_driver->transform_y(dst_x_logical, dst_y_logical) : dst_y_logical;
  }
  (void)tx;
  (void)ty;
  BLENDFUNCTION bf{};
  bf.BlendOp = AC_SRC_OVER;
  bf.BlendFlags = 0;
  bf.SourceConstantAlpha = 255;
  bf.AlphaFormat = AC_SRC_ALPHA;
  AlphaBlend(hdc, at_x, at_y, dw, dh, src, 0, 0, sw, sh, bf);
  SelectObject(src, old);
  DeleteDC(src);
  DeleteObject(holder);
}
}  // namespace

void blend_bgra_box(float box_left, float box_top, const uint8_t* bgra, int w, int h, int origin_x,
                    int origin_y) {
  if (!bgra || w <= 0 || h <= 0) return;
  // Raw GDI drawing bypasses FLTK's scaling: convert logical window
  // coordinates to device pixels ourselves (the image is already at ppp).
  float sc = device_scale();
  int x = int(std::lround((box_left + g_ox) * sc)) - origin_x;
  int y = int(std::lround((box_top + g_oy) * sc)) - origin_y;
  blend_bitmap(0, 0, 0, 0, bgra, w, h, x, y, w, h);
}

void blend_bgra_rect(float x, float y, float w, float h, const uint8_t* bgra_premul, int src_w, int src_h) {
  if (!bgra_premul || src_w <= 0 || src_h <= 0 || w <= 0.0f || h <= 0.0f) return;
  float sc = device_scale();
  int dw = std::max(1, int(std::lround(w * sc)));
  int dh = std::max(1, int(std::lround(h * sc)));
  int dx = int(std::lround((x + g_ox) * sc));
  int dy = int(std::lround((y + g_oy) * sc));
  blend_bitmap(x, y, w, h, bgra_premul, src_w, src_h, dx, dy, dw, dh);
}

float text(float x, float baseline, std::string_view utf8, FontFace face, float px, Rgba color) {
  return Fonts::inst().draw(x + g_ox, baseline + g_oy, utf8, face, px, flat(color));
}

float text_width(std::string_view utf8, FontFace face, float px) {
  return Fonts::inst().width(utf8, face, px);
}

void draw_layout(const RowLayout& layout, float ox, float oy) {
  for (const LaidLine& L : layout.lines) {
    float line_top = oy + L.y;
    for (const LaidRun& run : L.runs) {
      float rx = ox + run.x;
      float base = oy + run.baseline;
      if (run.has_bg) {
        fill_rect(rx - 1.0f, line_top + 1.0f, run.width + 2.0f, L.height - 2.0f, run.background);
      }
      if (!run.text.empty()) text(rx, base, run.text, run.face, run.px, run.color);
      if (run.underline && !run.is_virtual) {
        Rgba uc{run.color.r, run.color.g, run.color.b, run.color.a};
        line(rx, std::round(base + std::max(1.0f, run.px * 0.12f)), rx + run.width,
             std::round(base + std::max(1.0f, run.px * 0.12f)), uc, 1.0f);
      }
      if (run.strike && !run.is_virtual) {
        float y = std::round(base - run.px * 0.3f);
        line(rx, y, rx + run.width, y, run.color, std::max(1.0f, run.px * 0.06f));
      }
    }
  }
}

}  // namespace macabea::app::gfx
