#include "math/render.h"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "math/math_internal.h"

namespace macabea::math {
namespace detail {

uint32_t katex_ttf_glyph_char(uint8_t font, uint32_t cp) {
  if (cp <= 0x7F) return cp;
  struct LetterBase { uint32_t base; uint8_t font; };
  static constexpr LetterBase bases[] = {
      {0x1D400, 4}, {0x1D434, 9}, {0x1D468, 8}, {0x1D504, 2}, {0x1D56C, 3},
      {0x1D5A0, 12}, {0x1D5D4, 10}, {0x1D608, 11}, {0x1D670, 18},
  };
  for (const auto& b : bases) {
    if (cp >= b.base && cp < b.base + 52) {
      uint32_t i = cp - b.base;
      uint32_t metric = i < 26 ? (0x41 + i) : (0x61 + (i - 26));
      return b.font == font ? metric : cp;
    }
  }
  if (cp >= 0x1D538 && cp < 0x1D538 + 26) return font == 0 ? 0x41 + (cp - 0x1D538) : cp;
  if (cp >= 0x1D49C && cp < 0x1D49C + 26) return font == 13 ? 0x41 + (cp - 0x1D49C) : cp;
  if (cp == 0x1D55C) return font == 0 ? uint32_t('k') : cp;
  struct DigitBase { uint32_t base; uint8_t font; };
  static constexpr DigitBase digits[] = {{0x1D7CE, 4}, {0x1D7E2, 12}, {0x1D7EC, 10}, {0x1D7F6, 18}};
  for (const auto& b : digits) {
    if (cp >= b.base && cp < b.base + 10) return b.font == font ? 0x30 + (cp - b.base) : cp;
  }
  return cp;
}

std::vector<RatexFallbackGlyphMetrics> fallback_metrics(std::string_view) { return {}; }

}  // namespace detail

namespace {

// ---------------------------------------------------------------------------
// Process-wide initialisation.

void ensure_gdiplus() {
  static std::once_flag once;
  std::call_once(once, [] {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
    // Never shut down: GDI+ objects outlive main in static caches.
  });
}

std::wstring exe_dir_w() {
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) return {};
  std::wstring s(buf, n);
  size_t slash = s.find_last_of(L"\\/");
  return slash == std::wstring::npos ? std::wstring() : s.substr(0, slash);
}

std::wstring cwd_w() {
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetCurrentDirectoryW(DWORD(std::size(buf)), buf);
  if (n == 0 || n >= std::size(buf)) return {};
  return std::wstring(buf, n);
}

std::wstring ascii_w(std::string_view s) {
  std::wstring w;
  w.reserve(s.size());
  for (char c : s) w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
  return w;
}

bool file_exists_w(const std::wstring& path) {
  DWORD attr = GetFileAttributesW(path.c_str());
  return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool read_file_w(const std::wstring& path, std::vector<uint8_t>& out) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > (64 << 20)) {
    CloseHandle(h);
    return false;
  }
  out.resize(static_cast<size_t>(size.QuadPart));
  DWORD got = 0;
  BOOL ok = ReadFile(h, out.data(), DWORD(out.size()), &got, nullptr);
  CloseHandle(h);
  if (!ok || got != out.size()) return false;
  return true;
}

std::wstring find_fonts_dir() {
  std::vector<std::wstring> bases;
  std::wstring exe = exe_dir_w();
  if (!exe.empty()) {
    bases.push_back(exe + L"\\resources\\fonts");
    bases.push_back(exe + L"\\..\\resources\\fonts");
    bases.push_back(exe + L"\\..\\..\\resources\\fonts");
    bases.push_back(exe + L"\\..\\..\\..\\resources\\fonts");
  }
  std::wstring cwd = cwd_w();
  if (!cwd.empty()) {
    bases.push_back(cwd + L"\\resources\\fonts");
    bases.push_back(cwd + L"\\..\\resources\\fonts");
  }
  if (const wchar_t* env = _wgetenv(L"MACABEA_FONTS_DIR")) {
    if (*env) bases.emplace_back(env);
  }
  for (const auto& dir : bases) {
    if (file_exists_w(dir + L"\\" + ascii_w(FONT_FILES[0]))) return dir;
  }
  return {};
}

struct FontStore {
  FT_Library lib = nullptr;
  std::array<FT_Face, 19> faces{};
  bool ok = false;
  std::vector<std::vector<uint8_t>> buffers;
};

FontStore init_font_store() {
  FontStore s;
  if (FT_Init_FreeType(&s.lib) != 0) {
    s.lib = nullptr;
    return s;
  }
  std::wstring dir = find_fonts_dir();
  if (dir.empty()) return s;
  s.buffers.resize(19);
  for (size_t i = 0; i < FONTS.size(); ++i) {
    std::wstring path = dir + L"\\" + ascii_w(FONT_FILES[i]);
    if (!read_file_w(path, s.buffers[i])) continue;
    if (FT_New_Memory_Face(s.lib, s.buffers[i].data(), static_cast<FT_Long>(s.buffers[i].size()), 0,
                           &s.faces[i]) != 0) {
      s.faces[i] = nullptr;
    }
  }
  s.ok = true;
  return s;
}

FontStore& font_store() {
  static FontStore s = init_font_store();
  return s;
}

std::mutex g_raster_mutex;

const std::array<uint8_t, 256>& gamma_table() {
  static const std::array<uint8_t, 256> table = [] {
    std::array<uint8_t, 256> t{};
    for (int i = 0; i < 256; ++i) {
      double v = std::pow(static_cast<double>(i) / 255.0, 0.55) * 255.0;
      t[static_cast<size_t>(i)] = static_cast<uint8_t>(std::clamp(v + 0.5, 0.0, 255.0));
    }
    return t;
  }();
  return table;
}

struct GlyphBitmap {
  int w = 0, h = 0, left = 0, top = 0;
  std::vector<uint8_t> cov;  // gamma-adjusted coverage
};

std::unordered_map<uint64_t, GlyphBitmap>& glyph_cache() {
  static std::unordered_map<uint64_t, GlyphBitmap> cache;
  return cache;
}
size_t& glyph_cache_bytes() {
  static size_t bytes = 0;
  return bytes;
}

const GlyphBitmap* get_glyph(uint8_t font, uint32_t code, float em_px) {
  if (em_px < 0.5f || em_px > 1024.0f) return nullptr;
  uint32_t ch = detail::katex_ttf_glyph_char(font, code);
  int px_q = static_cast<int>(std::lround(em_px * 4.0f));
  if (px_q < 2) px_q = 2;
  if (px_q > 4095) px_q = 4095;
  uint64_t key = (uint64_t(font) << 52) | (uint64_t(uint32_t(px_q)) << 40) | uint64_t(ch & 0x1FFFFF);
  auto& cache = glyph_cache();
  auto it = cache.find(key);
  if (it != cache.end()) return &it->second;

  GlyphBitmap bmp;
  FontStore& fs = font_store();
  if (fs.ok && font < fs.faces.size() && fs.faces[font]) {
    FT_Face face = fs.faces[font];
    if (FT_Set_Char_Size(face, 0, FT_F26Dot6(px_q * 16), 72, 72) == 0) {
      FT_UInt gid = FT_Get_Char_Index(face, ch);
      if (gid != 0 &&
          FT_Load_Glyph(face, gid, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_NORMAL) == 0 &&
          FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) == 0) {
        FT_GlyphSlot slot = face->glyph;
        const FT_Bitmap& bm = slot->bitmap;
        if (bm.width > 0 && bm.rows > 0 && bm.width <= 512 && bm.rows <= 512) {
          bmp.w = static_cast<int>(bm.width);
          bmp.h = static_cast<int>(bm.rows);
          bmp.left = slot->bitmap_left;
          bmp.top = slot->bitmap_top;
          bmp.cov.resize(size_t(bmp.w) * size_t(bmp.h));
          const auto& gamma = gamma_table();
          const int pitch = bm.pitch;
          const uint8_t* base = bm.buffer;
          for (int y = 0; y < bmp.h; ++y) {
            const uint8_t* row = base + y * pitch;
            uint8_t* dst = bmp.cov.data() + size_t(y) * size_t(bmp.w);
            if (bm.pixel_mode == FT_PIXEL_MODE_GRAY) {
              for (int x = 0; x < bmp.w; ++x) dst[x] = gamma[row[x]];
            } else if (bm.pixel_mode == FT_PIXEL_MODE_MONO) {
              for (int x = 0; x < bmp.w; ++x) {
                bool on = (row[x >> 3] & (0x80 >> (x & 7))) != 0;
                dst[x] = on ? 255 : 0;
              }
            }
          }
        }
      }
    }
  }
  size_t bytes = bmp.cov.size();
  if (glyph_cache_bytes() + bytes > (32u << 20) || cache.size() > 8192) {
    cache.clear();
    glyph_cache_bytes() = 0;
  }
  auto [ins, _] = cache.emplace(key, std::move(bmp));
  glyph_cache_bytes() += ins->second.cov.size();
  return &ins->second;
}

// ---------------------------------------------------------------------------
// Pixel helpers. Canvas layout is premultiplied BGRA.

inline void blend_premul(uint8_t* p, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, uint8_t cov) {
  if (cov == 0 || ca == 0) return;
  uint32_t sr = uint32_t(cr) * cov / 255;
  uint32_t sg = uint32_t(cg) * cov / 255;
  uint32_t sb = uint32_t(cb) * cov / 255;
  uint32_t sa = uint32_t(ca) * cov / 255;
  uint32_t inv = 255 - sa;
  p[0] = static_cast<uint8_t>(sb + (uint32_t(p[0]) * inv + 127) / 255);
  p[1] = static_cast<uint8_t>(sg + (uint32_t(p[1]) * inv + 127) / 255);
  p[2] = static_cast<uint8_t>(sr + (uint32_t(p[2]) * inv + 127) / 255);
  p[3] = static_cast<uint8_t>(sa + (uint32_t(p[3]) * inv + 127) / 255);
}

struct Canvas {
  RasterImage* img = nullptr;
  uint8_t* base() { return img->bgra.data(); }
  int W() const { return img->width; }
  int H() const { return img->height; }

  void fill_rect(int x0, int y0, int x1, int y1, Color32 c) {
    if (c.a == 0) return;
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, img->width);
    y1 = std::min(y1, img->height);
    if (x0 >= x1 || y0 >= y1) return;
    for (int y = y0; y < y1; ++y) {
      uint8_t* row = img->bgra.data() + (size_t(y) * size_t(img->width) + size_t(x0)) * 4;
      if (c.a == 255) {
        for (int x = x0; x < x1; ++x) {
          row[0] = c.b;
          row[1] = c.g;
          row[2] = c.r;
          row[3] = 255;
          row += 4;
        }
      } else {
        for (int x = x0; x < x1; ++x) {
          uint32_t inv = 255 - c.a;
          row[0] = static_cast<uint8_t>(c.b + (uint32_t(row[0]) * inv + 127) / 255);
          row[1] = static_cast<uint8_t>(c.g + (uint32_t(row[1]) * inv + 127) / 255);
          row[2] = static_cast<uint8_t>(c.r + (uint32_t(row[2]) * inv + 127) / 255);
          row[3] = static_cast<uint8_t>(c.a + (uint32_t(row[3]) * inv + 127) / 255);
          row += 4;
        }
      }
    }
  }
};

Color32 resolve_color(const Item& it, Color32 theme) {
  if (it.has_color) return it.color;
  return Color32{theme.r, theme.g, theme.b, theme.a ? theme.a : uint8_t(255)};
}

Gdiplus::Color gdip_color(Color32 c) {
  if (c.a == 0) return Gdiplus::Color(0, 0, 0, 0);
  auto straight = [&](uint8_t v) -> BYTE {
    unsigned s = (unsigned(v) * 255u + c.a / 2) / c.a;
    return static_cast<BYTE>(std::min(255u, s));
  };
  return Gdiplus::Color(c.a, straight(c.r), straight(c.g), straight(c.b));
}

void draw_path_item(Gdiplus::Graphics& g, const Item& it, float em, int ox, int oy, Color32 color, float ppp) {
  if (it.cmds.empty() || color.a == 0) return;
  Gdiplus::GraphicsPath path(Gdiplus::FillModeAlternate);
  const float base_x = float(ox) + std::round(it.x * em);
  const float base_y = float(oy) + std::round(it.y * em);
  float cx = 0, cy = 0;
  bool open = false;
  auto px = [&](float v) { return base_x + v * em; };
  auto py = [&](float v) { return base_y + v * em; };
  for (const PathCmd& cmd : it.cmds) {
    switch (cmd.kind) {
      case PathCmdKind::Move: {
        path.StartFigure();
        cx = px(cmd.v[0]);
        cy = py(cmd.v[1]);
        open = true;
        break;
      }
      case PathCmdKind::Line: {
        if (!open) {
          path.StartFigure();
          open = true;
        }
        float x = px(cmd.v[0]), y = py(cmd.v[1]);
        if (x != cx || y != cy) path.AddLine(cx, cy, x, y);
        cx = x;
        cy = y;
        break;
      }
      case PathCmdKind::Quad: {
        if (!open) {
          path.StartFigure();
          open = true;
        }
        float qx = px(cmd.v[0]), qy = py(cmd.v[1]);
        float ex = px(cmd.v[2]), ey = py(cmd.v[3]);
        float c1x = cx + 2.0f / 3.0f * (qx - cx), c1y = cy + 2.0f / 3.0f * (qy - cy);
        float c2x = ex + 2.0f / 3.0f * (qx - ex), c2y = ey + 2.0f / 3.0f * (qy - ey);
        path.AddBezier(cx, cy, c1x, c1y, c2x, c2y, ex, ey);
        cx = ex;
        cy = ey;
        break;
      }
      case PathCmdKind::Cubic: {
        if (!open) {
          path.StartFigure();
          open = true;
        }
        float x1 = px(cmd.v[0]), y1 = py(cmd.v[1]);
        float x2 = px(cmd.v[2]), y2 = py(cmd.v[3]);
        float ex = px(cmd.v[4]), ey = py(cmd.v[5]);
        path.AddBezier(cx, cy, x1, y1, x2, y2, ex, ey);
        cx = ex;
        cy = ey;
        break;
      }
      case PathCmdKind::Close: {
        if (open) {
          path.CloseFigure();
          open = false;
        }
        break;
      }
    }
  }
  if (path.GetPointCount() == 0) return;
  Gdiplus::Color gc = gdip_color(color);
  if (it.fill) {
    Gdiplus::SolidBrush brush(gc);
    g.FillPath(&brush, &path);
  } else {
    float width = 1.5f * ppp;
    if (width < 0.5f) width = 0.5f;
    Gdiplus::Pen pen(gc, width);
    pen.SetLineJoin(Gdiplus::LineJoinMiter);
    pen.SetStartCap(Gdiplus::LineCapFlat);
    pen.SetEndCap(Gdiplus::LineCapFlat);
    g.DrawPath(&pen, &path);
  }
}

void draw_text_item(Gdiplus::Graphics& g, const Item& it, float em, int ox, int oy, Color32 color) {
  if (color.a == 0) return;
  float gx = float(ox) + it.x * em;
  float gy = float(oy) + it.y * em;
  float size = std::max(1.0f, em * it.scale);
  uint32_t cp = it.code;
  Gdiplus::UINT16 text[2];
  int len = 0;
  if (cp <= 0xFFFF) {
    text[0] = static_cast<Gdiplus::UINT16>(cp);
    len = 1;
  } else if (cp <= 0x10FFFF) {
    uint32_t v = cp - 0x10000;
    text[0] = static_cast<Gdiplus::UINT16>(0xD800 + (v >> 10));
    text[1] = static_cast<Gdiplus::UINT16>(0xDC00 + (v & 0x3FF));
    len = 2;
  } else {
    return;
  }
  const wchar_t* fam_name = L"Microsoft YaHei";
  if ((cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x2600 && cp <= 0x27BF) || (cp >= 0x2B00 && cp <= 0x2BFF)) {
    fam_name = L"Segoe UI Symbol";
  }
  Gdiplus::FontFamily family(fam_name);
  if (family.GetLastStatus() != Gdiplus::Ok) {
    Gdiplus::FontFamily fallback(L"Segoe UI");
    if (fallback.GetLastStatus() != Gdiplus::Ok) return;
    Gdiplus::Font font(&fallback, size, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush brush(gdip_color(color));
    Gdiplus::PointF pos{float(gx), float(gy)};
    g.DrawDriverString(text, len, &font, &brush, &pos, Gdiplus::DriverStringOptionsCmapLookup, nullptr);
    return;
  }
  Gdiplus::Font font(&family, size, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
  if (font.GetLastStatus() != Gdiplus::Ok) return;
  Gdiplus::SolidBrush brush(gdip_color(color));
  Gdiplus::PointF pos{float(gx), float(gy)};
  g.DrawDriverString(text, len, &font, &brush, &pos, Gdiplus::DriverStringOptionsCmapLookup, nullptr);
}

std::shared_ptr<RasterImage> rasterize_impl(const Formula& formula, float em_px, Color32 theme, float ppp) {
  if (!(em_px > 0.0f) || !std::isfinite(em_px)) return nullptr;
  double margin_d = std::ceil(0.35 * double(em_px)) + 2.0;
  double bw_d = std::ceil(double(formula.width) * em_px);
  double bh_d = std::ceil(double(formula.height + formula.depth) * em_px);
  if (!std::isfinite(bw_d) || !std::isfinite(bh_d)) return nullptr;
  double W_d = std::max(1.0, bw_d) + 2.0 * margin_d;
  double H_d = std::max(1.0, bh_d) + 2.0 * margin_d;
  if (W_d > 16384.0 || H_d > 16384.0 || W_d * H_d * 4.0 > double(64u << 20)) return nullptr;
  const int margin = static_cast<int>(margin_d);
  const int W = static_cast<int>(W_d);
  const int H = static_cast<int>(H_d);

  auto img = std::make_shared<RasterImage>();
  img->width = W;
  img->height = H;
  img->origin_x = margin;
  img->origin_y = margin;
  img->bgra.assign(size_t(W) * size_t(H) * 4, 0);

  Canvas canvas{img.get()};
  if (theme.a == 0) theme.a = 255;
  const int ox = img->origin_x;
  const int oy = img->origin_y;

  ensure_gdiplus();

  // GDI+ graphics over the canvas, created lazily.
  std::unique_ptr<Gdiplus::Bitmap> bmp;
  std::unique_ptr<Gdiplus::Graphics> g;
  auto graphics = [&]() -> Gdiplus::Graphics* {
    if (!g) {
      bmp = std::make_unique<Gdiplus::Bitmap>(W, H, W * 4, PixelFormat32bppPARGB, img->bgra.data());
      if (bmp->GetLastStatus() != Gdiplus::Ok) {
        bmp.reset();
        return nullptr;
      }
      g = std::make_unique<Gdiplus::Graphics>(bmp.get());
      if (g->GetLastStatus() != Gdiplus::Ok) {
        g.reset();
        return nullptr;
      }
      g->SetCompositingMode(Gdiplus::CompositingModeSourceOver);
      g->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      g->SetPixelOffsetMode(Gdiplus::PixelOffsetModeNone);
      g->SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
    }
    return g.get();
  };

  for (const Item& it : formula.items) {
    switch (it.kind) {
      case ItemKind::Glyph: {
        const GlyphBitmap* gb = get_glyph(it.font, it.code, em_px * it.scale);
        if (!gb || gb->w == 0 || gb->h == 0) break;
        Color32 c = resolve_color(it, theme);
        if (c.a == 0) break;
        int gx = ox + static_cast<int>(std::lround(it.x * em_px)) + gb->left;
        int gy = oy + static_cast<int>(std::lround(it.y * em_px)) - gb->top;
        int x0 = std::max(0, -gx);
        int x1 = std::min(gb->w, W - gx);
        int y0 = std::max(0, -gy);
        int y1 = std::min(gb->h, H - gy);
        for (int row = y0; row < y1; ++row) {
          const uint8_t* src = gb->cov.data() + size_t(row) * size_t(gb->w);
          uint8_t* dst_row = img->bgra.data() + size_t(gy + row) * size_t(W) * 4;
          for (int col = x0; col < x1; ++col) {
            blend_premul(dst_row + size_t(gx + col) * 4, c.r, c.g, c.b, c.a, src[col]);
          }
        }
        break;
      }
      case ItemKind::Path: {
        Gdiplus::Graphics* gp = graphics();
        if (!gp) break;
        draw_path_item(*gp, it, em_px, ox, oy, resolve_color(it, theme), ppp);
        break;
      }
      case ItemKind::Text: {
        Gdiplus::Graphics* gp = graphics();
        if (!gp) break;
        draw_text_item(*gp, it, em_px, ox, oy, resolve_color(it, theme));
        break;
      }
      case ItemKind::Line: {
        Color32 c = resolve_color(it, theme);
        float t = std::max(it.h * em_px, 1.0f);
        float cy = float(oy) + it.y * em_px;
        float topf = std::round(cy - t / 2.0f);
        float botf = std::max(std::round(cy + t / 2.0f), topf + 1.0f);
        int y0 = static_cast<int>(topf);
        int y1 = static_cast<int>(botf);
        float x0 = float(ox) + it.x * em_px;
        float x1 = x0 + it.w * em_px;
        if (it.dashed) {
          float dash = 4.0f * t;
          float period = 8.0f * t;
          float start = x0;
          while (start < x1) {
            float seg_end = std::min(start + dash, x1);
            int xs = static_cast<int>(std::lround(start));
            int xe = xs + std::max(1, static_cast<int>(std::lround(seg_end - start)));
            canvas.fill_rect(xs, y0, xe, y1, c);
            start += period;
          }
        } else {
          int xs = static_cast<int>(std::lround(x0));
          int xe = xs + std::max(1, static_cast<int>(std::lround(x1 - x0)));
          canvas.fill_rect(xs, y0, xe, y1, c);
        }
        break;
      }
      case ItemKind::Rect: {
        Color32 c = resolve_color(it, theme);
        float fx0 = float(ox) + it.x * em_px;
        float fy0 = float(oy) + it.y * em_px;
        int x0 = static_cast<int>(std::floor(fx0));
        int y0 = static_cast<int>(std::floor(fy0));
        int x1 = std::max(static_cast<int>(std::ceil(float(ox) + (it.x + it.w) * em_px)), x0 + 1);
        int y1 = std::max(static_cast<int>(std::ceil(float(oy) + (it.y + it.h) * em_px)), y0 + 1);
        canvas.fill_rect(x0, y0, x1, y1, c);
        break;
      }
    }
  }
  // Destroy GDI+ objects while memory is still alive.
  g.reset();
  bmp.reset();
  return img;
}

}  // namespace

void clear_glyph_cache() {
  glyph_cache().clear();
  glyph_cache_bytes() = 0;
}

std::shared_ptr<RasterImage> rasterize_formula(const Formula& formula, float em_px, Color32 theme, float ppp) {
  std::lock_guard<std::mutex> lk(g_raster_mutex);
  return rasterize_impl(formula, em_px, theme, ppp);
}

// ---------------------------------------------------------------------------
// Formula image cache.

struct RenderKey {
  const Formula* formula = nullptr;
  uint32_t em_q = 0;
  uint32_t ppp_q = 0;
  uint32_t color = 0;
  bool operator==(const RenderKey& o) const {
    return formula == o.formula && em_q == o.em_q && ppp_q == o.ppp_q && color == o.color;
  }
};
struct RenderKeyHash {
  size_t operator()(const RenderKey& k) const {
    uint64_t h = uint64_t(reinterpret_cast<uintptr_t>(k.formula));
    h ^= uint64_t(k.em_q) * 0x9E3779B97F4A7C15ull;
    h = (h ^ (h >> 29)) * 0xBF58476D1CE4E5B9ull;
    h ^= uint64_t(k.ppp_q) * 0x94D049BB133111EBull + uint64_t(k.color);
    return size_t(h ^ (h >> 31));
  }
};

struct FormulaRenderer::Impl {
  struct Entry {
    RenderKey key;
    FormulaPtr formula;  // keeps the Formula (and its pointer) alive
    std::shared_ptr<RasterImage> image;
    size_t cost = 0;
  };
  std::list<Entry> list;  // front = most recent
  std::unordered_map<RenderKey, std::list<Entry>::iterator, RenderKeyHash> index;
  size_t bytes = 0;
  static constexpr size_t MAX_BYTES = 64u << 20;
  static constexpr size_t MAX_ENTRIES = 1024;

  void erase(std::list<Entry>::iterator it) {
    bytes -= it->cost;
    index.erase(it->key);
    list.erase(it);
  }
  void evict() {
    while ((bytes > MAX_BYTES || index.size() > MAX_ENTRIES) && !list.empty()) {
      erase(std::prev(list.end()));
    }
  }
};

FormulaRenderer::FormulaRenderer() : impl_(std::make_unique<Impl>()) {}
FormulaRenderer::~FormulaRenderer() = default;

const RasterImage* FormulaRenderer::image(const FormulaPtr& formula, float em_px, Color32 theme, float ppp) {
  if (!formula) return nullptr;
  RenderKey key;
  key.formula = formula.get();
  key.em_q = uint32_t(std::max(2, static_cast<int>(std::lround(em_px * 4.0f))));
  key.ppp_q = uint32_t(std::max(1, static_cast<int>(std::lround(ppp * 64.0f))));
  key.color = (uint32_t(theme.r) << 16) | (uint32_t(theme.g) << 8) | uint32_t(theme.b);
  auto it = impl_->index.find(key);
  if (it != impl_->index.end()) {
    impl_->list.splice(impl_->list.begin(), impl_->list, it->second);
    return it->second->image.get();
  }
  float em_used = float(key.em_q) / 4.0f;
  std::shared_ptr<RasterImage> img = rasterize_formula(*formula, em_used, theme, ppp);
  size_t cost = img ? img->bytes() : 256;
  FormulaPtr hold = formula;
  impl_->list.push_front(Impl::Entry{key, std::move(hold), img, cost});
  impl_->index.emplace(key, impl_->list.begin());
  impl_->bytes += cost;
  impl_->evict();
  return img.get();
}

size_t FormulaRenderer::cache_bytes() const { return impl_->bytes; }
size_t FormulaRenderer::cache_entries() const { return impl_->index.size(); }
void FormulaRenderer::clear_cache() {
  impl_->list.clear();
  impl_->index.clear();
  impl_->bytes = 0;
}

}  // namespace macabea::math
