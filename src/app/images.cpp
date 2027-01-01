#include "app/images.h"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

// GDI+ headers rely on the windows min/max macros; drop them before FLTK and
// the standard library are parsed.
#undef min
#undef max

#include <FL/Fl_Image.H>
#include <FL/Fl_SVG_Image.H>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <mutex>
#include <new>
#include <string>
#include <utility>

namespace macabea::app {
namespace {

constexpr int kMaxSide = 16384;
constexpr size_t kStemChars = 60;

void set_error(std::string* err, std::string msg) {
  if (err) *err = std::move(msg);
}

bool is_ascii_space(unsigned char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

std::string trim_ws(std::string_view s) {
  size_t begin = 0, end = s.size();
  while (begin < end && is_ascii_space(static_cast<unsigned char>(s[begin]))) ++begin;
  while (end > begin && is_ascii_space(static_cast<unsigned char>(s[end - 1]))) --end;
  return std::string(s.substr(begin, end - begin));
}

std::string ascii_lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool has_prefix(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

// Sources refused outright.
std::string rejected_src_reason(std::string_view trimmed) {
  const std::string lower = ascii_lower(trimmed);
  if (has_prefix(lower, "http:") || has_prefix(lower, "https:")) return "images on the web are not loaded";
  if (has_prefix(lower, "data:")) return "embedded images are not supported";
  if (trimmed.empty()) return "no image path";
  return {};
}

std::string label_prefix(std::string_view name) {
  if (name.empty()) return {};
  return std::string(name) + ": ";
}

// ---- UTF-8 helpers ---------------------------------------------------------

bool utf8_decode(std::string_view s, size_t& pos, char32_t& cp) {
  const unsigned char c = static_cast<unsigned char>(s[pos]);
  if (c < 0x80) {
    cp = c;
    ++pos;
    return true;
  }
  int extra = 0;
  char32_t value = 0, min = 0;
  if ((c & 0xE0) == 0xC0) {
    extra = 1;
    value = c & 0x1F;
    min = 0x80;
  } else if ((c & 0xF0) == 0xE0) {
    extra = 2;
    value = c & 0x0F;
    min = 0x800;
  } else if ((c & 0xF8) == 0xF0) {
    extra = 3;
    value = c & 0x07;
    min = 0x10000;
  } else {
    return false;
  }
  if (pos + size_t(extra) >= s.size()) return false;
  for (int i = 1; i <= extra; ++i) {
    const unsigned char b = static_cast<unsigned char>(s[pos + size_t(i)]);
    if ((b & 0xC0) != 0x80) return false;
    value = (value << 6) | (b & 0x3F);
  }
  if (value < min || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return false;
  pos += size_t(extra) + 1;
  cp = value;
  return true;
}

void utf8_append(std::string& out, char32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

bool allowed_image_extension(std::string_view lower_no_dot) {
  return lower_no_dot == "png" || lower_no_dot == "jpg" || lower_no_dot == "jpeg" || lower_no_dot == "gif" ||
         lower_no_dot == "webp" || lower_no_dot == "bmp" || lower_no_dot == "svg";
}

// ---- GDI+ ------------------------------------------------------------------

void ensure_gdiplus() {
  static std::once_flag once;
  std::call_once(once, [] {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
    // Never shut down: GDI+ objects may outlive any single module (same
    // choice as math/raster.cpp); GDI+ counts startups internally.
  });
}

// Copies a GDI+ bitmap (any source format, first frame) into straight RGBA.
bool bitmap_to_rgba(Gdiplus::Bitmap* bitmap, ImageData& out, std::string* err, std::string_view name) {
  const std::string label = label_prefix(name);
  if (!bitmap || bitmap->GetLastStatus() != Gdiplus::Ok) {
    set_error(err, label + "cannot decode image");
    return false;
  }
  const UINT w = bitmap->GetWidth();
  const UINT h = bitmap->GetHeight();
  if (w == 0 || h == 0) {
    set_error(err, label + "cannot decode image");
    return false;
  }
  if (w > UINT(kMaxSide) || h > UINT(kMaxSide)) {
    set_error(err, label + "image too large");
    return false;
  }
  Gdiplus::Rect rect(0, 0, INT(w), INT(h));
  Gdiplus::BitmapData data{};
  if (bitmap->LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) != Gdiplus::Ok) {
    set_error(err, label + "cannot read image pixels");
    return false;
  }
  std::vector<uint8_t> rgba;
  try {
    rgba.resize(size_t(w) * size_t(h) * 4);
  } catch (const std::bad_alloc&) {
    bitmap->UnlockBits(&data);
    set_error(err, label + "out of memory");
    return false;
  }
  const auto* base = static_cast<const uint8_t*>(data.Scan0);
  for (UINT y = 0; y < h; ++y) {
    const uint8_t* src = base + ptrdiff_t(y) * ptrdiff_t(data.Stride);
    uint8_t* dst = rgba.data() + size_t(y) * size_t(w) * 4;
    for (UINT x = 0; x < w; ++x) {
      dst[x * 4 + 0] = src[x * 4 + 2];  // R (GDI+ 32bppARGB is B,G,R,A)
      dst[x * 4 + 1] = src[x * 4 + 1];  // G
      dst[x * 4 + 2] = src[x * 4 + 0];  // B
      dst[x * 4 + 3] = src[x * 4 + 3];  // A
    }
  }
  bitmap->UnlockBits(&data);
  out.width = INT(w);
  out.height = INT(h);
  out.rgba = std::move(rgba);
  return true;
}

bool decode_raster_file(const std::string& path, ImageData& out, std::string* err, std::string_view name) {
  const std::string label = label_prefix(name);
  if (!path_exists(path)) {
    set_error(err, label + "cannot open file");
    return false;
  }
  ensure_gdiplus();
  const std::wstring wide = to_wide(path);
  if (wide.empty()) {
    set_error(err, label + "cannot open file");
    return false;
  }
  Gdiplus::Bitmap* bitmap = Gdiplus::Bitmap::FromFile(wide.c_str(), FALSE);
  const bool ok = bitmap_to_rgba(bitmap, out, err, name);
  delete bitmap;
  return ok;
}

bool decode_raster_bytes(std::string_view bytes, ImageData& out, std::string* err, std::string_view name) {
  const std::string label = label_prefix(name);
  if (bytes.empty()) {
    set_error(err, label + "cannot decode image");
    return false;
  }
  if (bytes.size() > size_t(0xFFFFFFFFu)) {
    set_error(err, label + "image too large");
    return false;
  }
  ensure_gdiplus();
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
  if (!mem) {
    set_error(err, label + "out of memory");
    return false;
  }
  void* locked = GlobalLock(mem);
  if (!locked) {
    GlobalFree(mem);
    set_error(err, label + "out of memory");
    return false;
  }
  std::memcpy(locked, bytes.data(), bytes.size());
  GlobalUnlock(mem);
  IStream* stream = nullptr;
  if (FAILED(CreateStreamOnHGlobal(mem, TRUE, &stream)) || !stream) {
    GlobalFree(mem);
    set_error(err, label + "cannot read image data");
    return false;
  }
  Gdiplus::Bitmap* bitmap = Gdiplus::Bitmap::FromStream(stream, FALSE);
  const bool ok = bitmap_to_rgba(bitmap, out, err, name);
  delete bitmap;
  stream->Release();
  return ok;
}

// ---- SVG (FLTK / nanosvg) --------------------------------------------------

bool looks_like_svg(std::string_view bytes) {
  std::string_view head = bytes.substr(0, std::min<size_t>(bytes.size(), 1024));
  if (head.size() >= 3 && static_cast<unsigned char>(head[0]) == 0xEF &&
      static_cast<unsigned char>(head[1]) == 0xBB && static_cast<unsigned char>(head[2]) == 0xBF) {
    head.remove_prefix(3);
  }
  size_t i = 0;
  while (i < head.size() && is_ascii_space(static_cast<unsigned char>(head[i]))) ++i;
  head.remove_prefix(i);
  return has_prefix(head, "<svg") || has_prefix(head, "<?xml") || has_prefix(head, "<!--") || has_prefix(head, "<!DOCTYPE");
}

bool decode_svg_bytes(std::string_view bytes, ImageData& out, std::string* err, float svg_scale, std::string_view name) {
  const std::string label = label_prefix(name);
  if (bytes.empty()) {
    set_error(err, label + "cannot decode SVG");
    return false;
  }
  if (!(svg_scale > 0.0f) || !std::isfinite(svg_scale)) {
    set_error(err, label + "invalid SVG scale");
    return false;
  }
  // Fl_SVG_Image rasterises in memory through nanosvg; no open window needed.
  Fl_SVG_Image svg("macabea-svg", reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
  if (svg.fail() || svg.w() <= 0 || svg.h() <= 0) {
    set_error(err, label + "cannot decode SVG");
    return false;
  }
  const int w0 = svg.w();
  const int h0 = svg.h();
  if (w0 > kMaxSide || h0 > kMaxSide) {
    set_error(err, label + "image too large");
    return false;
  }
  const int w = std::max(1, INT(std::lround(double(w0) * double(svg_scale))));
  const int h = std::max(1, INT(std::lround(double(h0) * double(svg_scale))));
  if (w > kMaxSide || h > kMaxSide) {
    set_error(err, label + "image too large");
    return false;
  }
  // resize() forces rasterisation even when the size is unchanged.
  svg.resize(w, h);
  const int W = svg.w(), H = svg.h(), D = svg.d();
  if (!svg.array || W <= 0 || H <= 0 || D < 1 || D > 4) {
    set_error(err, label + "cannot rasterize SVG");
    return false;
  }
  if (W > kMaxSide || H > kMaxSide) {
    set_error(err, label + "image too large");
    return false;
  }
  int ld = svg.ld();
  if (ld <= 0) ld = W * D;
  if (ld < W * D) {
    set_error(err, label + "cannot rasterize SVG");
    return false;
  }
  ImageData image;
  try {
    image.rgba.resize(size_t(W) * size_t(H) * 4);
  } catch (const std::bad_alloc&) {
    set_error(err, label + "out of memory");
    return false;
  }
  const unsigned char* pixels = svg.array;
  for (int y = 0; y < H; ++y) {
    const unsigned char* src = pixels + size_t(y) * size_t(ld);
    uint8_t* dst = image.rgba.data() + size_t(y) * size_t(W) * 4;
    for (int x = 0; x < W; ++x, src += D) {
      if (D == 4) {
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
        dst[3] = src[3];
      } else if (D == 3) {
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
        dst[3] = 255;
      } else if (D == 2) {
        dst[0] = src[0];
        dst[1] = src[0];
        dst[2] = src[0];
        dst[3] = src[1];
      } else {
        dst[0] = src[0];
        dst[1] = src[0];
        dst[2] = src[0];
        dst[3] = 255;
      }
      dst += 4;
    }
  }
  image.width = W;
  image.height = H;
  out = std::move(image);
  return true;
}

bool decode_svg_file(const std::string& path, ImageData& out, std::string* err, float svg_scale, std::string_view name) {
  std::string bytes;
  std::string read_err;
  if (!read_file_bytes(path, bytes, &read_err)) {
    set_error(err, label_prefix(name) + read_err);
    return false;
  }
  return decode_svg_bytes(bytes, out, err, svg_scale, name);
}

// ---- PNG encoder -----------------------------------------------------------

bool png_encoder_clsid(CLSID& clsid) {
  UINT count = 0, size = 0;
  Gdiplus::GetImageEncodersSize(&count, &size);
  if (count == 0 || size == 0) return false;
  std::vector<uint8_t> buffer(size);
  auto* info = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
  if (Gdiplus::GetImageEncoders(count, size, info) != Gdiplus::Ok) return false;
  for (UINT i = 0; i < count; ++i) {
    if (info[i].MimeType && std::wcscmp(info[i].MimeType, L"image/png") == 0) {
      clsid = info[i].Clsid;
      return true;
    }
  }
  return false;
}

// ---- Path helpers for stored images ---------------------------------------

bool is_ascii_alpha(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

// Drive-letter ("C:\", "C:/") or UNC ("\\server", "//server") paths.
bool is_absolute_image_path(std::string_view p) {
  if (p.size() >= 3 && is_ascii_alpha(static_cast<unsigned char>(p[0])) && p[1] == ':' &&
      (p[2] == '\\' || p[2] == '/')) {
    return true;
  }
  if (p.size() >= 2 && ((p[0] == '\\' && p[1] == '\\') || (p[0] == '/' && p[1] == '/'))) return true;
  return false;
}

std::string slash_path(std::string s) {
  for (char& c : s) {
    if (c == '\\') c = '/';
  }
  return s;
}

std::string strip_trailing_seps(std::string s) {
  while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) {
    if (s.size() == 3 && s[1] == ':') break;  // keep "C:\"
    s.pop_back();
  }
  return s;
}

struct ImageLocation {
  std::string dir;           // destination folder on disk
  std::string relative;      // folder as written in the document ('/' separated)
  bool doc_relative = true;  // src is relative to the document folder
  bool has_doc = false;
};

// Mirrors shell::images::image_dir: custom save_dir when set (relative to the
// document folder unless absolute), otherwise "assets" beside the document.
ImageLocation locate_image_dir(const std::string& doc_path, const std::string& save_dir) {
  ImageLocation loc;
  const std::string doc = trim_ws(doc_path);
  loc.has_doc = !doc.empty();
  std::string doc_dir;
  if (loc.has_doc) {
    const std::string d = dir_name(doc);
    doc_dir = d.empty() ? absolute_path(".") : d;
  } else {
    doc_dir = absolute_path(".");
  }
  const std::string custom = trim_ws(save_dir);
  if (custom.empty()) {
    loc.dir = join_path(doc_dir, "assets");
    loc.relative = "assets";
    loc.doc_relative = true;
    return loc;
  }
  const std::string clean = strip_trailing_seps(custom);
  if (is_absolute_image_path(clean)) {
    loc.dir = clean;
    loc.relative = slash_path(clean);
    loc.doc_relative = false;
  } else {
    loc.dir = join_path(doc_dir, clean);
    loc.relative = slash_path(clean);
    loc.doc_relative = true;
  }
  return loc;
}

std::string src_for_stored(const ImageLocation& loc, const std::string& file_name, const std::string& abs_target) {
  if (loc.has_doc && loc.doc_relative) return loc.relative + "/" + file_name;
  return slash_path(abs_target);
}

// Stem of a source file name, sanitised: "C:\pics\My Photo.PNG" -> "My Photo".
std::string sanitized_stem_from_source(std::string_view source_name) {
  const std::string base = base_name(trim_ws(source_name));
  const size_t dot = base.find_last_of('.');
  const std::string stem = dot == std::string::npos ? base : base.substr(0, dot);
  return sanitize_image_stem(stem);
}

// Normalises the caller's extension argument ("JPG", ".jpg"); an empty value
// falls back to the source name's extension.
std::string normalized_extension(std::string_view given, std::string_view source_name) {
  std::string e = trim_ws(given);
  while (!e.empty() && e.front() == '.') e.erase(e.begin());
  e = ascii_lower(e);
  if (e.empty()) return image_extension(source_name);
  if (!allowed_image_extension(e)) return ".png";
  return "." + e;
}

// stem.ext, then stem-2.ext, stem-3.ext, ... like shell::images::free_name.
std::string free_file_name(const std::string& dir, const std::string& stem, const std::string& ext) {
  std::string candidate = stem + ext;
  for (int n = 2; path_exists(join_path(dir, candidate)); ++n) {
    if (n > 1000000) break;
    candidate = stem + "-" + std::to_string(n) + ext;
  }
  return candidate;
}

// Cache key for a path or identifier: paths become absolute normalised forms;
// identifiers with an inner colon ("clipboard:1", "mem:a") stay as written.
std::pair<std::string, bool> cache_key(std::string_view raw) {
  std::string t = trim_ws(raw);
  if (t.empty()) return {t, false};
  const size_t colon = t.find(':');
  if (colon != std::string::npos && colon != 1) return {t, false};
  return {normalized_path(t), true};
}

}  // namespace

// ---------------------------------------------------------------------------
// Decoding / encoding

bool decode_image(const std::string& path, ImageData& out, std::string* err, float svg_scale) {
  out = ImageData{};
  const std::string trimmed = trim_ws(path);
  const std::string reason = rejected_src_reason(trimmed);
  if (!reason.empty()) {
    set_error(err, reason);
    return false;
  }
  const std::string name = base_name(trimmed);
  if (extension_of(trimmed) == "svg") return decode_svg_file(trimmed, out, err, svg_scale, name);
  return decode_raster_file(trimmed, out, err, name);
}

bool decode_image_bytes(std::string_view bytes, ImageData& out, std::string* err) {
  out = ImageData{};
  if (bytes.empty()) {
    set_error(err, "cannot decode image");
    return false;
  }
  std::string raster_err;
  if (decode_raster_bytes(bytes, out, &raster_err, "")) return true;
  if (looks_like_svg(bytes)) {
    std::string svg_err;
    if (decode_svg_bytes(bytes, out, &svg_err, 1.0f, "")) return true;
    set_error(err, svg_err);
    return false;
  }
  set_error(err, raster_err);
  return false;
}

bool write_png_rgba(const std::string& path, int width, int height, const uint8_t* rgba, std::string* err) {
  if (width <= 0 || height <= 0 || width > kMaxSide || height > kMaxSide || !rgba) {
    set_error(err, "invalid image");
    return false;
  }
  const std::string target = trim_ws(path);
  if (target.empty()) {
    set_error(err, "no output path");
    return false;
  }
  const std::string dir = dir_name(target);
  if (!dir.empty() && !make_dirs(dir)) {
    set_error(err, dir + ": cannot create directory");
    return false;
  }
  ensure_gdiplus();
  Gdiplus::Bitmap bitmap(width, height, PixelFormat32bppARGB);
  if (bitmap.GetLastStatus() != Gdiplus::Ok) {
    set_error(err, "cannot create image");
    return false;
  }
  Gdiplus::Rect rect(0, 0, width, height);
  Gdiplus::BitmapData data{};
  if (bitmap.LockBits(&rect, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &data) != Gdiplus::Ok) {
    set_error(err, "cannot write pixels");
    return false;
  }
  for (int y = 0; y < height; ++y) {
    const uint8_t* src = rgba + size_t(y) * size_t(width) * 4;
    uint8_t* dst = static_cast<uint8_t*>(data.Scan0) + ptrdiff_t(y) * ptrdiff_t(data.Stride);
    for (int x = 0; x < width; ++x) {
      dst[x * 4 + 0] = src[x * 4 + 2];  // B
      dst[x * 4 + 1] = src[x * 4 + 1];  // G
      dst[x * 4 + 2] = src[x * 4 + 0];  // R
      dst[x * 4 + 3] = src[x * 4 + 3];  // A
    }
  }
  bitmap.UnlockBits(&data);
  CLSID clsid{};
  if (!png_encoder_clsid(clsid)) {
    set_error(err, "PNG encoder not available");
    return false;
  }
  const std::wstring wide = to_wide(target);
  const std::wstring temp = wide + L".macabea-tmp";
  if (bitmap.Save(temp.c_str(), &clsid, nullptr) != Gdiplus::Ok) {
    DeleteFileW(temp.c_str());
    set_error(err, target + ": cannot write PNG");
    return false;
  }
  if (!MoveFileExW(temp.c_str(), wide.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
    set_error(err, target + ": cannot replace file");
    return false;
  }
  return true;
}

ImageData scale_image_to_width(const ImageData& in, int max_width) {
  ImageData out;
  if (in.width <= 0 || in.height <= 0 || max_width <= 0) return out;
  if (in.rgba.size() != size_t(in.width) * size_t(in.height) * 4) return out;
  if (in.width <= max_width) return in;  // never upscale
  const int new_w = max_width;
  int new_h = INT(std::lround(double(in.height) * double(new_w) / double(in.width)));
  if (new_h < 1) new_h = 1;
  if (new_h > in.height) new_h = in.height;
  out.width = new_w;
  out.height = new_h;
  try {
    out.rgba.assign(size_t(new_w) * size_t(new_h) * 4, 0);
  } catch (const std::bad_alloc&) {
    return ImageData{};
  }
  const uint8_t* src = in.rgba.data();
  for (int dy = 0; dy < new_h; ++dy) {
    int sy0 = int(int64_t(dy) * in.height / new_h);
    int sy1 = int(int64_t(dy + 1) * in.height / new_h);
    if (sy1 <= sy0) sy1 = sy0 + 1;
    if (sy1 > in.height) sy1 = in.height;
    for (int dx = 0; dx < new_w; ++dx) {
      int sx0 = int(int64_t(dx) * in.width / new_w);
      int sx1 = int(int64_t(dx + 1) * in.width / new_w);
      if (sx1 <= sx0) sx1 = sx0 + 1;
      if (sx1 > in.width) sx1 = in.width;
      uint64_t sum_a = 0, sum_r = 0, sum_g = 0, sum_b = 0;
      for (int sy = sy0; sy < sy1; ++sy) {
        const uint8_t* row = src + (size_t(sy) * size_t(in.width) + size_t(sx0)) * 4;
        for (int sx = sx0; sx < sx1; ++sx, row += 4) {
          const uint64_t a = row[3];
          sum_a += a;
          sum_r += uint64_t(row[0]) * a;
          sum_g += uint64_t(row[1]) * a;
          sum_b += uint64_t(row[2]) * a;
        }
      }
      const uint64_t count = uint64_t(sx1 - sx0) * uint64_t(sy1 - sy0);
      uint8_t* dst = out.rgba.data() + (size_t(dy) * size_t(new_w) + size_t(dx)) * 4;
      dst[3] = uint8_t((sum_a + count / 2) / count);
      if (sum_a > 0) {
        dst[0] = uint8_t((sum_r + sum_a / 2) / sum_a);
        dst[1] = uint8_t((sum_g + sum_a / 2) / sum_a);
        dst[2] = uint8_t((sum_b + sum_a / 2) / sum_a);
      }
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// ImageStore

ImageStore::ImageStore(size_t max_bytes, size_t max_entries)
    : max_bytes_(max_bytes), max_entries_(std::max<size_t>(1, max_entries)) {}

ImageStore::Result ImageStore::result_of(const Entry& entry) const {
  Result r;
  if (entry.error) {
    r.state = Result::State::Error;
    r.error = entry.error_text;
  } else {
    r.state = Result::State::Ready;
    r.image = &entry.image;
    r.width = entry.image.width;
    r.height = entry.image.height;
  }
  return r;
}

void ImageStore::touch(EntryList::iterator it) {
  if (it != entries_.begin()) entries_.splice(entries_.begin(), entries_, it);
}

void ImageStore::erase_entry(EntryList::iterator it) {
  bytes_ -= it->image.rgba.size();
  index_.erase(it->key);
  entries_.erase(it);
}

// Evicts least recently used entries (from the back) until both budgets hold;
// the entry just inserted/accessed (keep) is never evicted.
void ImageStore::enforce_budget(const Entry* keep) {
  while ((bytes_ > max_bytes_ || entries_.size() > max_entries_) && entries_.size() > 1) {
    auto last = std::prev(entries_.end());
    if (&*last == keep) break;
    erase_entry(last);
  }
}

ImageStore::Result ImageStore::get(const std::string& path) {
  const std::string trimmed = trim_ws(path);
  const std::string reason = rejected_src_reason(trimmed);
  if (!reason.empty()) {
    Result r;
    r.state = Result::State::Error;
    r.error = reason;
    return r;
  }
  const auto [key, is_path] = cache_key(trimmed);
  const DiskStamp stamp = is_path ? disk_stamp(trimmed) : DiskStamp{};
  auto found = index_.find(key);
  if (found != index_.end()) {
    Entry& entry = *found->second;
    if (!entry.track_disk || entry.stamp == stamp) {
      touch(found->second);
      return result_of(*found->second);
    }
    // The file changed (or appeared/disappeared): decode again in place.
    ImageData image;
    std::string derr;
    const bool ok = decode_image(trimmed, image, &derr);
    bytes_ -= entry.image.rgba.size();
    entry.image = ok ? std::move(image) : ImageData{};
    entry.error = !ok;
    entry.error_text = ok ? std::string() : std::move(derr);
    entry.stamp = disk_stamp(trimmed);
    bytes_ += entry.image.rgba.size();
    ++generation_;
    touch(found->second);
    enforce_budget(&entry);
    return result_of(entry);
  }
  ImageData image;
  std::string derr;
  const bool ok = decode_image(trimmed, image, &derr);
  Entry entry;
  entry.key = key;
  entry.image = ok ? std::move(image) : ImageData{};
  entry.error = !ok;
  entry.error_text = ok ? std::string() : std::move(derr);
  entry.track_disk = is_path;
  entry.stamp = is_path ? disk_stamp(trimmed) : DiskStamp{};
  entries_.push_front(std::move(entry));
  index_[key] = entries_.begin();
  bytes_ += entries_.front().image.rgba.size();
  ++generation_;
  enforce_budget(&entries_.front());
  return result_of(*index_[key]);
}

void ImageStore::put(const std::string& key_in, ImageData image) {
  const auto [key, is_path] = cache_key(key_in);
  if (key.empty()) return;
  const bool ok = image.width > 0 && image.height > 0 &&
                  image.rgba.size() == size_t(image.width) * size_t(image.height) * 4;
  std::string derr = ok ? std::string() : std::string("invalid image");
  const DiskStamp stamp = is_path ? disk_stamp(trim_ws(key_in)) : DiskStamp{};
  auto found = index_.find(key);
  if (found != index_.end()) {
    Entry& entry = *found->second;
    bytes_ -= entry.image.rgba.size();
    entry.image = ok ? std::move(image) : ImageData{};
    entry.error = !ok;
    entry.error_text = std::move(derr);
    entry.track_disk = is_path;
    entry.stamp = stamp;
    bytes_ += entry.image.rgba.size();
    ++generation_;
    touch(found->second);
    enforce_budget(&entry);
    return;
  }
  Entry entry;
  entry.key = key;
  entry.image = ok ? std::move(image) : ImageData{};
  entry.error = !ok;
  entry.error_text = std::move(derr);
  entry.track_disk = is_path;
  entry.stamp = stamp;
  entries_.push_front(std::move(entry));
  index_[key] = entries_.begin();
  bytes_ += entries_.front().image.rgba.size();
  ++generation_;
  enforce_budget(&entries_.front());
}

void ImageStore::clear() {
  if (entries_.empty() && bytes_ == 0) return;
  entries_.clear();
  index_.clear();
  bytes_ = 0;
  ++generation_;
}

// ---------------------------------------------------------------------------
// Clipboard

bool clipboard_image_to_rgba(const void* fl_rgb_image, ClipboardImage& out) {
  out = ClipboardImage{};
  if (!fl_rgb_image) return false;
  // FLTK documents Fl::event_clipboard() as an Fl_RGB_Image* for image pastes.
  const Fl_RGB_Image* img = static_cast<const Fl_RGB_Image*>(fl_rgb_image);
  const int w = img->w(), h = img->h(), d = img->d();
  if (w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide) return false;
  if (d < 1 || d > 4) return false;
  const unsigned char* src = img->array;
  if (!src) return false;
  int ld = img->ld();
  if (ld <= 0) ld = w * d;
  if (ld < w * d) return false;
  ClipboardImage result;
  result.width = w;
  result.height = h;
  try {
    result.rgba.resize(size_t(w) * size_t(h) * 4);
  } catch (const std::bad_alloc&) {
    return false;
  }
  for (int y = 0; y < h; ++y) {
    const unsigned char* row = src + size_t(y) * size_t(ld);
    uint8_t* dst = result.rgba.data() + size_t(y) * size_t(w) * 4;
    for (int x = 0; x < w; ++x, row += d, dst += 4) {
      switch (d) {
        case 4:
          dst[0] = row[0];
          dst[1] = row[1];
          dst[2] = row[2];
          dst[3] = row[3];
          break;
        case 3:
          dst[0] = row[0];
          dst[1] = row[1];
          dst[2] = row[2];
          dst[3] = 255;
          break;
        case 2:
          dst[0] = row[0];
          dst[1] = row[0];
          dst[2] = row[0];
          dst[3] = row[1];
          break;
        default:
          dst[0] = row[0];
          dst[1] = row[0];
          dst[2] = row[0];
          dst[3] = 255;
          break;
      }
    }
  }
  out = std::move(result);
  return true;
}

// ---------------------------------------------------------------------------
// Storing pasted / chosen images beside the document

std::string sanitize_image_stem(std::string_view name) {
  std::u32string kept;
  kept.reserve(name.size());
  size_t pos = 0;
  while (pos < name.size()) {
    size_t next = pos;
    char32_t cp = 0;
    if (!utf8_decode(name, next, cp)) {
      ++pos;  // drop an invalid byte
      continue;
    }
    pos = next;
    if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F)) continue;  // control characters
    switch (cp) {
      case '<':
      case '>':
      case ':':
      case '"':
      case '/':
      case '\\':
      case '|':
      case '?':
      case '*':
        continue;
      default:
        break;
    }
    kept.push_back(cp);
  }
  auto trimmable = [](char32_t cp) {
    return cp == '.' || cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f' || cp == '\v' ||
           cp == 0x00A0 || cp == 0x3000;
  };
  size_t begin = 0, end = kept.size();
  while (begin < end && trimmable(kept[begin])) ++begin;
  while (end > begin && trimmable(kept[end - 1])) --end;
  if (end - begin > kStemChars) end = begin + kStemChars;
  // Truncation may have exposed a trailing space or dot.
  while (end > begin && trimmable(kept[end - 1])) --end;
  if (begin >= end) return "image";
  std::string out;
  out.reserve((end - begin) * 3);
  for (size_t i = begin; i < end; ++i) utf8_append(out, kept[i]);
  return out;
}

std::string image_extension(std::string_view path_or_name) {
  const std::string ext = extension_of(path_or_name);  // lower-case, no dot
  if (allowed_image_extension(ext)) return "." + ext;
  return ".png";
}

bool store_image_copy(const std::string& doc_path, const std::string& save_dir, const std::string& source_name,
                      std::string_view original_bytes, const std::string& extension,
                      std::string& out_src, std::string& out_abs_path, std::string* err) {
  out_src.clear();
  out_abs_path.clear();
  const ImageLocation loc = locate_image_dir(doc_path, save_dir);
  if (!make_dirs(loc.dir)) {
    set_error(err, loc.dir + ": cannot create directory");
    return false;
  }
  const std::string stem = sanitized_stem_from_source(source_name);
  const std::string ext = normalized_extension(extension, source_name);
  const std::string name = free_file_name(loc.dir, stem, ext);
  const std::string target = join_path(loc.dir, name);
  std::string write_err;
  if (!write_file_atomic(target, original_bytes, &write_err)) {
    set_error(err, target + ": " + write_err);
    return false;
  }
  out_abs_path = normalized_path(target);
  out_src = src_for_stored(loc, name, out_abs_path);
  return true;
}

bool store_rgba_as_png(const std::string& doc_path, const std::string& save_dir, const std::string& source_name,
                       int width, int height, const uint8_t* rgba,
                       std::string& out_src, std::string& out_abs_path, std::string* err) {
  out_src.clear();
  out_abs_path.clear();
  if (width <= 0 || height <= 0 || width > kMaxSide || height > kMaxSide || !rgba) {
    set_error(err, "invalid image");
    return false;
  }
  const ImageLocation loc = locate_image_dir(doc_path, save_dir);
  if (!make_dirs(loc.dir)) {
    set_error(err, loc.dir + ": cannot create directory");
    return false;
  }
  const std::string stem = sanitized_stem_from_source(source_name);
  const std::string name = free_file_name(loc.dir, stem, ".png");
  const std::string target = join_path(loc.dir, name);
  std::string write_err;
  if (!write_png_rgba(target, width, height, rgba, &write_err)) {
    set_error(err, target + ": " + write_err);
    return false;
  }
  out_abs_path = normalized_path(target);
  out_src = src_for_stored(loc, name, out_abs_path);
  return true;
}

std::string resolve_image_path(const std::string& doc_path, std::string_view src) {
  const std::string s = trim_ws(src);
  if (!rejected_src_reason(s).empty()) return {};
  if (is_absolute_image_path(s)) return s;
  const std::string doc = trim_ws(doc_path);
  std::string base;
  if (!doc.empty()) {
    const std::string d = dir_name(doc);
    base = d.empty() ? absolute_path(".") : d;
  } else {
    base = absolute_path(".");
  }
  return normalized_path(join_path(base, s));
}

}  // namespace macabea::app
