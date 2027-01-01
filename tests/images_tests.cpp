// Tests for src/app/images.{h,cpp}. Self-contained (no test_util.cpp needed):
//   $env:PATH='C:\msys2\ucrt64\bin;'+$env:PATH
//   g++ -std=c++20 -O1 -Isrc -IC:/msys2/ucrt64/include tests/images_tests.cpp src/app/images.cpp src/app/util.cpp -o build/test_images.exe -lgdiplus -lfltk -lfltk_images -lgdi32 -lole32 -luuid -lshell32
//   ./build/test_images.exe
// Temporary files live under build/images_tmp and are removed at the end.

#include "app/images.h"
#include "app/util.h"

#include <windows.h>

#include <FL/Fl_Image.H>
#include <FL/Fl_RGB_Image.H>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

using namespace macabea::app;

namespace {

int g_checks = 0;
int g_failures = 0;

void report_fail(const char* file, int line, const std::string& what) {
  ++g_failures;
  std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, what.c_str());
}

#define CHECK(cond)                                          \
  do {                                                       \
    ++g_checks;                                              \
    if (!(cond)) report_fail(__FILE__, __LINE__, #cond);     \
  } while (0)

#define CHECK_EQ(a, b)                                                \
  do {                                                                \
    ++g_checks;                                                       \
    auto&& va_ = (a);                                                 \
    auto&& vb_ = (b);                                                 \
    if (!(va_ == vb_)) report_fail(__FILE__, __LINE__, #a " == " #b); \
  } while (0)

struct Px {
  int r, g, b, a;
};

ImageData make_image(int w, int h, std::initializer_list<Px> pixels) {
  ImageData img;
  img.width = w;
  img.height = h;
  img.rgba.reserve(size_t(w) * size_t(h) * 4);
  for (const Px& p : pixels) {
    img.rgba.push_back(uint8_t(p.r));
    img.rgba.push_back(uint8_t(p.g));
    img.rgba.push_back(uint8_t(p.b));
    img.rgba.push_back(uint8_t(p.a));
  }
  return img;
}

ImageData solid_image(int w, int h, int r, int g, int b, int a) {
  ImageData img;
  img.width = w;
  img.height = h;
  img.rgba.resize(size_t(w) * size_t(h) * 4);
  for (size_t i = 0; i < size_t(w) * size_t(h); ++i) {
    img.rgba[i * 4 + 0] = uint8_t(r);
    img.rgba[i * 4 + 1] = uint8_t(g);
    img.rgba[i * 4 + 2] = uint8_t(b);
    img.rgba[i * 4 + 3] = uint8_t(a);
  }
  return img;
}

bool pixel_near(const ImageData& img, int x, int y, Px want, int tol) {
  if (x < 0 || y < 0 || x >= img.width || y >= img.height) return false;
  const size_t i = (size_t(y) * size_t(img.width) + size_t(x)) * 4;
  if (i + 3 >= img.rgba.size()) return false;
  auto close = [tol](int got, int exp) { return got >= exp - tol && got <= exp + tol; };
  return close(img.rgba[i], want.r) && close(img.rgba[i + 1], want.g) && close(img.rgba[i + 2], want.b) &&
         close(img.rgba[i + 3], want.a);
}

std::string slashify(std::string s) {
  for (char& c : s) {
    if (c == '\\') c = '/';
  }
  return s;
}

void remove_tree(const std::wstring& dir) {
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      const std::wstring name = fd.cFileName;
      if (name == L"." || name == L"..") continue;
      const std::wstring child = dir + L"\\" + name;
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        remove_tree(child);
      } else {
        DeleteFileW(child.c_str());
      }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryW(dir.c_str());
}

std::wstring current_dir() {
  DWORD need = GetCurrentDirectoryW(0, nullptr);
  std::wstring buf(need ? need : 1, L'\0');
  DWORD got = GetCurrentDirectoryW(DWORD(buf.size()), buf.data());
  buf.resize(got);
  return buf;
}

const char* kTmp = "build/images_tmp";

struct TestEnv {
  std::string tmp = kTmp;
  std::string tmp_abs;
};

// ---------------------------------------------------------------------------

void test_sanitize_and_extension() {
  CHECK_EQ(sanitize_image_stem(""), std::string("image"));
  CHECK_EQ(sanitize_image_stem("   "), std::string("image"));
  CHECK_EQ(sanitize_image_stem("..."), std::string("image"));
  CHECK_EQ(sanitize_image_stem(" . . "), std::string("image"));
  CHECK_EQ(sanitize_image_stem("photo"), std::string("photo"));
  CHECK_EQ(sanitize_image_stem("  photo  "), std::string("photo"));
  CHECK_EQ(sanitize_image_stem("my:photo?*.png"), std::string("myphoto.png"));
  CHECK_EQ(sanitize_image_stem("a<b>c:d\"e/f\\g|h?i*j"), std::string("abcdefghij"));
  CHECK_EQ(sanitize_image_stem("a\tb\nc"), std::string("abc"));
  CHECK_EQ(sanitize_image_stem(".hidden"), std::string("hidden"));
  CHECK_EQ(sanitize_image_stem("name."), std::string("name"));
  CHECK_EQ(sanitize_image_stem("trail . "), std::string("trail"));
  CHECK_EQ(sanitize_image_stem("我的 照片"), std::string("我的 照片"));
  CHECK_EQ(sanitize_image_stem("\xE3\x80\x80" "图" "\xE3\x80\x80"), std::string("图"));  // U+3000 trimmed

  std::string many;
  for (int i = 0; i < 70; ++i) many += "图";
  const std::string cleaned = sanitize_image_stem(many);
  CHECK_EQ(cleaned.size(), size_t(60 * 3));  // 60 code points, no split bytes
  CHECK_EQ(cleaned, many.substr(0, 60 * 3));

  // Truncation exposes a trailing dot, which is trimmed again.
  std::string dot_case(59, 'a');
  dot_case += ".bbbb";
  CHECK_EQ(sanitize_image_stem(dot_case), std::string(59, 'a'));

  // Mixed ASCII / CJK: 30 * 2 code points = 60, the 61st is dropped whole.
  std::string mix;
  for (int i = 0; i < 30; ++i) mix += "a图";
  const std::string mix60 = mix;
  CHECK_EQ(mix.size(), size_t(30 + 30 * 3));
  CHECK_EQ(sanitize_image_stem(mix60), mix60);
  CHECK_EQ(sanitize_image_stem(mix + "尾"), mix60);

  CHECK_EQ(image_extension("a.PNG"), std::string(".png"));
  CHECK_EQ(image_extension("a.JPG"), std::string(".jpg"));
  CHECK_EQ(image_extension("a.JPEG"), std::string(".jpeg"));
  CHECK_EQ(image_extension("photo.Gif"), std::string(".gif"));
  CHECK_EQ(image_extension("x.webp"), std::string(".webp"));
  CHECK_EQ(image_extension("x.BMP"), std::string(".bmp"));
  CHECK_EQ(image_extension("x.Svg"), std::string(".svg"));
  CHECK_EQ(image_extension("x.txt"), std::string(".png"));
  CHECK_EQ(image_extension("noext"), std::string(".png"));
  CHECK_EQ(image_extension(""), std::string(".png"));
  CHECK_EQ(image_extension("dir.v2/file"), std::string(".png"));
  CHECK_EQ(image_extension("archive.tar.gz"), std::string(".png"));
  CHECK_EQ(image_extension("C:\\pics\\a.jpeg"), std::string(".jpeg"));
}

void test_scale() {
  ImageData empty = scale_image_to_width(ImageData{}, 100);
  CHECK_EQ(empty.width, 0);
  CHECK_EQ(empty.height, 0);
  CHECK(empty.rgba.empty());

  ImageData img = make_image(4, 2, {{255, 0, 0, 255}, {255, 0, 0, 255}, {0, 0, 255, 255}, {0, 0, 255, 255},
                                     {255, 0, 0, 255}, {255, 0, 0, 255}, {0, 0, 255, 255}, {0, 0, 255, 255}});

  // Never upscales: identical copy when already narrow enough.
  ImageData same = scale_image_to_width(img, 10);
  CHECK_EQ(same.width, 4);
  CHECK_EQ(same.height, 2);
  CHECK(same.rgba == img.rgba);
  ImageData equal = scale_image_to_width(img, 4);
  CHECK_EQ(equal.width, 4);
  CHECK(equal.rgba == img.rgba);

  // 4x2 -> 2x1: left column averages to red, right column to blue.
  ImageData half = scale_image_to_width(img, 2);
  CHECK_EQ(half.width, 2);
  CHECK_EQ(half.height, 1);
  CHECK_EQ(half.rgba.size(), size_t(2 * 4));
  CHECK(pixel_near(half, 0, 0, {255, 0, 0, 255}, 0));
  CHECK(pixel_near(half, 1, 0, {0, 0, 255, 255}, 0));

  // Aspect ratio with rounding: 3x2 -> max width 2 gives 2x1.
  ImageData img32 = solid_image(3, 2, 10, 20, 30, 255);
  ImageData s32 = scale_image_to_width(img32, 2);
  CHECK_EQ(s32.width, 2);
  CHECK_EQ(s32.height, 1);
  CHECK(pixel_near(s32, 1, 0, {10, 20, 30, 255}, 0));

  // 100x30 -> 50x15, colour preserved.
  ImageData big = solid_image(100, 30, 10, 200, 30, 255);
  ImageData sb = scale_image_to_width(big, 50);
  CHECK_EQ(sb.width, 50);
  CHECK_EQ(sb.height, 15);
  CHECK_EQ(sb.rgba.size(), size_t(50 * 15 * 4));
  CHECK(pixel_near(sb, 25, 7, {10, 200, 30, 255}, 0));

  // Invalid widths return an empty image.
  CHECK_EQ(scale_image_to_width(img, 0).width, 0);
  CHECK_EQ(scale_image_to_width(img, -5).width, 0);

  // Alpha-aware averaging: opaque red + transparent blue -> half-transparent red.
  ImageData a2 = make_image(2, 1, {{255, 0, 0, 255}, {0, 0, 255, 0}});
  ImageData a1 = scale_image_to_width(a2, 1);
  CHECK_EQ(a1.width, 1);
  CHECK_EQ(a1.height, 1);
  CHECK(pixel_near(a1, 0, 0, {255, 0, 0, 128}, 0));

  // Box average of a gradient [0, 100, 200, 255] -> [50, 228].
  ImageData grad = make_image(4, 1, {{0, 0, 0, 255}, {100, 100, 100, 255}, {200, 200, 200, 255}, {255, 255, 255, 255}});
  ImageData g2 = scale_image_to_width(grad, 2);
  CHECK_EQ(g2.width, 2);
  CHECK_EQ(g2.height, 1);
  CHECK(pixel_near(g2, 0, 0, {50, 50, 50, 255}, 0));
  CHECK(pixel_near(g2, 1, 0, {228, 228, 228, 255}, 0));
}

void test_png_roundtrip(const TestEnv& env) {
  const ImageData src = make_image(3, 2, {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255},
                                           {10, 20, 30, 128}, {200, 100, 50, 0}, {255, 255, 255, 255}});
  std::string err;
  const std::string p = env.tmp + "/roundtrip.png";
  CHECK(write_png_rgba(p, src.width, src.height, src.rgba.data(), &err));
  ImageData back;
  CHECK(decode_image(p, back, &err));
  CHECK_EQ(back.width, 3);
  CHECK_EQ(back.height, 2);
  CHECK(back.rgba == src.rgba);  // straight RGBA, including semi-transparent and alpha 0

  // Overwriting an existing PNG works.
  CHECK(write_png_rgba(p, src.width, src.height, src.rgba.data(), &err));

  // UTF-8 (Chinese) directory and file names; parent folders are created.
  const std::string cn = env.tmp + "/中文目录/测试图片.png";
  CHECK(write_png_rgba(cn, src.width, src.height, src.rgba.data(), &err));
  ImageData cn_back;
  CHECK(decode_image(cn, cn_back, &err));
  CHECK_EQ(cn_back.width, 3);
  CHECK(cn_back.rgba == src.rgba);

  // Bytes decoding through a GDI+ memory stream.
  std::string bytes;
  CHECK(read_file_bytes(p, bytes, &err));
  ImageData mem;
  CHECK(decode_image_bytes(bytes, mem, &err));
  CHECK_EQ(mem.width, 3);
  CHECK_EQ(mem.height, 2);
  CHECK(mem.rgba == src.rgba);

  // Invalid bytes and arguments fail cleanly.
  ImageData bad;
  CHECK(!decode_image_bytes("not an image at all", bad, &err));
  CHECK(!err.empty());
  CHECK(bad.width == 0 && bad.rgba.empty());
  CHECK(!decode_image_bytes("", bad, &err));
  CHECK(!write_png_rgba(env.tmp + "/bad.png", 0, 2, src.rgba.data(), &err));
  CHECK(!err.empty());
  CHECK(!write_png_rgba(env.tmp + "/bad.png", 2, 2, nullptr, &err));
  CHECK(!write_png_rgba("", 2, 2, src.rgba.data(), &err));
}

void test_decode_errors(const TestEnv& env) {
  std::string err;
  ImageData img;

  CHECK(!decode_image(env.tmp + "/missing.png", img, &err));
  CHECK(err.find("missing.png") != std::string::npos);
  CHECK(img.width == 0 && img.height == 0 && img.rgba.empty());

  CHECK(!decode_image("https://example.com/a.png", img, &err));
  CHECK_EQ(err, std::string("images on the web are not loaded"));
  CHECK(!decode_image("HTTP://example.com/a.png", img, &err));
  CHECK_EQ(err, std::string("images on the web are not loaded"));
  CHECK(!decode_image("data:image/png;base64,AAAA", img, &err));
  CHECK_EQ(err, std::string("embedded images are not supported"));
  CHECK(!decode_image("", img, &err));
  CHECK_EQ(err, std::string("no image path"));
  CHECK(!decode_image("   ", img, &err));
  CHECK_EQ(err, std::string("no image path"));

  const std::string corrupt = env.tmp + "/corrupt.png";
  CHECK(write_file_atomic(corrupt, std::string_view("this is not a png"), &err));
  CHECK(!decode_image(corrupt, img, &err));
  CHECK(err.find("corrupt.png") != std::string::npos);

  // err == nullptr is accepted.
  CHECK(!decode_image(env.tmp + "/missing.png", img));
}

void test_svg(const TestEnv& env) {
  std::string err;
  const std::string svg_path = env.tmp + "/icon.svg";
  const std::string svg_text =
      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"20\" viewBox=\"0 0 40 20\">"
      "<rect x=\"10\" y=\"5\" width=\"20\" height=\"10\" fill=\"#ff0000\"/></svg>";
  CHECK(write_file_atomic(svg_path, svg_text, &err));

  ImageData img;
  CHECK(decode_image(svg_path, img, &err));
  CHECK_EQ(img.width, 40);
  CHECK_EQ(img.height, 20);
  CHECK_EQ(img.rgba.size(), size_t(40 * 20 * 4));
  CHECK(pixel_near(img, 20, 10, {255, 0, 0, 255}, 2));  // inside the red rect
  CHECK(pixel_near(img, 0, 0, {0, 0, 0, 0}, 0));        // transparent background preserved
  CHECK(pixel_near(img, 39, 19, {0, 0, 0, 0}, 0));

  // svg_scale rasterises at a different size.
  ImageData scaled;
  CHECK(decode_image(svg_path, scaled, &err, 0.5f));
  CHECK_EQ(scaled.width, 20);
  CHECK_EQ(scaled.height, 10);
  CHECK(pixel_near(scaled, 10, 5, {255, 0, 0, 255}, 2));
  CHECK(pixel_near(scaled, 1, 1, {0, 0, 0, 0}, 0));

  ImageData doubled;
  CHECK(decode_image(svg_path, doubled, &err, 2.0f));
  CHECK_EQ(doubled.width, 80);
  CHECK_EQ(doubled.height, 40);
  CHECK(pixel_near(doubled, 40, 20, {255, 0, 0, 255}, 2));

  // SVG bytes in memory are recognised after GDI+ rejects them.
  ImageData mem;
  CHECK(decode_image_bytes(svg_text, mem, &err));
  CHECK_EQ(mem.width, 40);
  CHECK_EQ(mem.height, 20);
  CHECK(pixel_near(mem, 20, 10, {255, 0, 0, 255}, 2));

  // Upper-case extension is still routed to the SVG decoder.
  const std::string svg_upper = env.tmp + "/ICON.SVG";
  CHECK(write_file_atomic(svg_upper, svg_text, &err));
  ImageData upper;
  CHECK(decode_image(svg_upper, upper, &err));
  CHECK_EQ(upper.width, 40);

  // Broken SVG and bad scales fail with an error.
  const std::string bad_svg = env.tmp + "/broken.svg";
  CHECK(write_file_atomic(bad_svg, std::string_view("not an svg at all"), &err));
  ImageData bad;
  CHECK(!decode_image(bad_svg, bad, &err));
  CHECK(!err.empty());
  ImageData bad_scale;
  CHECK(!decode_image(svg_path, bad_scale, &err, 0.0f));
  CHECK(!decode_image(svg_path, bad_scale, &err, -1.0f));
}

void test_bmp_decoding(const TestEnv& env) {
  // 2x2 24-bit BMP; rows are stored bottom-up in BGR order.
  std::string bmp("BM", 2);
  auto put32 = [&bmp](uint32_t v) {
    bmp.push_back(char(v & 0xFF));
    bmp.push_back(char((v >> 8) & 0xFF));
    bmp.push_back(char((v >> 16) & 0xFF));
    bmp.push_back(char((v >> 24) & 0xFF));
  };
  auto put16 = [&bmp](uint16_t v) {
    bmp.push_back(char(v & 0xFF));
    bmp.push_back(char((v >> 8) & 0xFF));
  };
  put32(70);  // file size = 54 + 2 rows * 8 bytes
  put32(0);
  put32(54);  // pixel data offset
  put32(40);  // BITMAPINFOHEADER
  put32(2);
  put32(2);
  put16(1);
  put16(24);
  put32(0);
  put32(16);
  put32(0);
  put32(0);
  put32(0);
  put32(0);
  // Bottom row: blue, white, 2 padding bytes. Top row: red, green, padding.
  const unsigned char bottom[8] = {255, 0, 0, 255, 255, 255, 0, 0};
  const unsigned char top[8] = {0, 0, 255, 0, 255, 0, 0, 0};
  bmp.append(reinterpret_cast<const char*>(bottom), 8);
  bmp.append(reinterpret_cast<const char*>(top), 8);
  CHECK_EQ(bmp.size(), size_t(70));

  std::string err;
  const std::string path = env.tmp + "/tiny.bmp";
  CHECK(write_file_atomic(path, bmp, &err));
  ImageData img;
  CHECK(decode_image(path, img, &err));
  CHECK_EQ(img.width, 2);
  CHECK_EQ(img.height, 2);
  CHECK(pixel_near(img, 0, 0, {255, 0, 0, 255}, 0));
  CHECK(pixel_near(img, 1, 0, {0, 255, 0, 255}, 0));
  CHECK(pixel_near(img, 0, 1, {0, 0, 255, 255}, 0));
  CHECK(pixel_near(img, 1, 1, {255, 255, 255, 255}, 0));

  ImageData mem;
  CHECK(decode_image_bytes(bmp, mem, &err));
  CHECK(mem.rgba == img.rgba);
}

void test_clipboard() {
  static const unsigned char rgba4[] = {255, 0, 0,   255, 0,   255, 0,   128,
                                        0,   0, 255, 0,   255, 255, 255, 255};
  Fl_RGB_Image img4(rgba4, 2, 2, 4, 0);
  ClipboardImage clip;
  CHECK(clipboard_image_to_rgba(&img4, clip));
  CHECK_EQ(clip.width, 2);
  CHECK_EQ(clip.height, 2);
  CHECK_EQ(clip.rgba.size(), size_t(16));
  CHECK_EQ(int(clip.rgba[0]), 255);
  CHECK_EQ(int(clip.rgba[3]), 255);
  CHECK_EQ(int(clip.rgba[4]), 0);
  CHECK_EQ(int(clip.rgba[5]), 255);
  CHECK_EQ(int(clip.rgba[7]), 128);
  CHECK_EQ(int(clip.rgba[8]), 0);
  CHECK_EQ(int(clip.rgba[10]), 255);
  CHECK_EQ(int(clip.rgba[11]), 0);
  CHECK_EQ(int(clip.rgba[12]), 255);
  CHECK_EQ(int(clip.rgba[15]), 255);

  // 3 channels get an opaque alpha.
  static const unsigned char rgb3[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  Fl_RGB_Image img3(rgb3, 2, 2, 3, 0);
  CHECK(clipboard_image_to_rgba(&img3, clip));
  CHECK_EQ(clip.rgba.size(), size_t(16));
  CHECK_EQ(int(clip.rgba[0]), 1);
  CHECK_EQ(int(clip.rgba[2]), 3);
  CHECK_EQ(int(clip.rgba[3]), 255);
  CHECK_EQ(int(clip.rgba[12]), 10);
  CHECK_EQ(int(clip.rgba[14]), 12);
  CHECK_EQ(int(clip.rgba[15]), 255);

  // Null input clears the output and fails.
  ClipboardImage empty;
  empty.width = 5;
  CHECK(!clipboard_image_to_rgba(nullptr, empty));
  CHECK_EQ(empty.width, 0);
  CHECK_EQ(empty.height, 0);
  CHECK(empty.rgba.empty());
}

void test_store_and_resolve(const TestEnv& env) {
  std::string err;
  const std::string docs = env.tmp + "/docs";
  CHECK(make_dirs(docs));
  const std::string doc = docs + "/doc.md";
  CHECK(write_file_atomic(doc, std::string_view("x"), &err));

  const ImageData pix = make_image(2, 2, {{255, 0, 0, 255}, {0, 255, 0, 128}, {0, 0, 255, 64}, {255, 255, 255, 255}});
  const std::string src_png = env.tmp + "/src/pic.png";
  CHECK(write_png_rgba(src_png, pix.width, pix.height, pix.rgba.data(), &err));
  std::string png_bytes;
  CHECK(read_file_bytes(src_png, png_bytes, &err));

  // Default folder: "assets" beside the document; names come from the source.
  std::string src, abs;
  CHECK(store_image_copy(doc, "", "pic.png", png_bytes, ".png", src, abs, &err));
  CHECK_EQ(src, std::string("assets/pic.png"));
  CHECK_EQ(abs, normalized_path(docs + "/assets/pic.png"));
  CHECK(path_exists(abs));
  std::string stored;
  CHECK(read_file_bytes(abs, stored, &err));
  CHECK(stored == png_bytes);

  CHECK(store_image_copy(doc, "", "pic.png", png_bytes, "", src, abs, &err));
  CHECK_EQ(src, std::string("assets/pic-2.png"));
  CHECK(store_image_copy(doc, "", "pic.png", png_bytes, "", src, abs, &err));
  CHECK_EQ(src, std::string("assets/pic-3.png"));
  CHECK(path_exists(docs + "/assets/pic-3.png"));

  // Illegal characters are dropped from the stem.
  CHECK(store_image_copy(doc, "", "My:Photo?1.PNG", png_bytes, ".png", src, abs, &err));
  CHECK_EQ(src, std::string("assets/MyPhoto1.png"));

  // Explicit extension, falling back to png for unsupported ones.
  CHECK(store_image_copy(doc, "", "photo.JPG", png_bytes, "JPG", src, abs, &err));
  CHECK_EQ(src, std::string("assets/photo.jpg"));
  CHECK(store_image_copy(doc, "", "data.txt", png_bytes, ".txt", src, abs, &err));
  CHECK_EQ(src, std::string("assets/data.png"));
  CHECK(store_image_copy(doc, "", "noext", png_bytes, "", src, abs, &err));
  CHECK_EQ(src, std::string("assets/noext.png"));

  // Empty source name falls back to "image".
  CHECK(store_image_copy(doc, "", "", png_bytes, "", src, abs, &err));
  CHECK_EQ(src, std::string("assets/image.png"));

  // Custom relative save_dir: trimmed, '/' separated, created under the doc folder.
  CHECK(store_image_copy(doc, " img/sub ", "a.png", png_bytes, ".png", src, abs, &err));
  CHECK_EQ(src, std::string("img/sub/a.png"));
  CHECK_EQ(abs, normalized_path(docs + "/img/sub/a.png"));
  CHECK(path_exists(abs));
  CHECK(store_image_copy(doc, "img\\sub", "a.png", png_bytes, ".png", src, abs, &err));
  CHECK_EQ(src, std::string("img/sub/a-2.png"));
  CHECK(store_image_copy(doc, "img/sub/", "a.png", png_bytes, ".png", src, abs, &err));
  CHECK_EQ(src, std::string("img/sub/a-3.png"));

  // Absolute save_dir: stored there, document gets an absolute '/' path.
  const std::string abs_dir_abs = normalized_path(env.tmp + "/abs assets");
  const std::string abs_dir_slash = slashify(abs_dir_abs);
  CHECK(store_image_copy(doc, abs_dir_abs, "b.png", png_bytes, ".png", src, abs, &err));
  CHECK_EQ(src, abs_dir_slash + "/b.png");
  CHECK_EQ(abs, abs_dir_abs + "\\b.png");
  CHECK(path_exists(abs));
  CHECK(store_image_copy(doc, abs_dir_slash, "b.png", png_bytes, ".png", src, abs, &err));
  CHECK_EQ(src, abs_dir_slash + "/b-2.png");

  // store_rgba_as_png: clipboard-style paste, PNG round trip.
  ImageData back;
  // assets/image.png already exists (empty source name above), so these get -2, -3.
  CHECK(store_rgba_as_png(doc, "", "image", 2, 2, pix.rgba.data(), src, abs, &err));
  CHECK_EQ(src, std::string("assets/image-2.png"));
  CHECK_EQ(abs, normalized_path(docs + "/assets/image-2.png"));
  CHECK(decode_image(abs, back, &err));
  CHECK(back.rgba == pix.rgba);
  CHECK(store_rgba_as_png(doc, "", "", 2, 2, pix.rgba.data(), src, abs, &err));
  CHECK_EQ(src, std::string("assets/image-3.png"));
  CHECK(store_rgba_as_png(doc, "", "剪贴板.png", 2, 2, pix.rgba.data(), src, abs, &err));
  CHECK_EQ(src, std::string("assets/剪贴板.png"));
  CHECK(path_exists(abs));
  CHECK(!store_rgba_as_png(doc, "", "image", 0, 2, pix.rgba.data(), src, abs, &err));
  CHECK(!store_rgba_as_png(doc, "", "image", 2, 2, nullptr, src, abs, &err));
  CHECK(!err.empty());

  // Document path written with backslashes still resolves its folder.
  const std::string docs2 = env.tmp + "/docs2";
  CHECK(make_dirs(docs2));
  const std::string doc2 = docs2 + "\\doc2.md";
  CHECK(store_rgba_as_png(doc2, "", "img", 2, 2, pix.rgba.data(), src, abs, &err));
  CHECK_EQ(src, std::string("assets/img.png"));
  CHECK_EQ(abs, normalized_path(docs2 + "/assets/img.png"));
  CHECK(path_exists(abs));

  // ---- resolve_image_path ----
  CHECK_EQ(resolve_image_path(doc, "assets/pic.png"), normalized_path(docs + "/assets/pic.png"));
  CHECK_EQ(resolve_image_path(doc, "  assets/pic.png  "), normalized_path(docs + "/assets/pic.png"));
  CHECK_EQ(resolve_image_path(doc, "img/sub/a.png"), normalized_path(docs + "/img/sub/a.png"));
  CHECK_EQ(resolve_image_path(doc, "../src/pic.png"), normalized_path(env.tmp + "/src/pic.png"));
  CHECK_EQ(resolve_image_path(doc, "C:/pics/a.png"), std::string("C:/pics/a.png"));
  CHECK_EQ(resolve_image_path(doc, "D:\\pics\\b.png"), std::string("D:\\pics\\b.png"));
  CHECK_EQ(resolve_image_path(doc, "https://example.com/a.png"), std::string());
  CHECK_EQ(resolve_image_path(doc, "HTTP://example.com/a.png"), std::string());
  CHECK_EQ(resolve_image_path(doc, "data:image/png;base64,xx"), std::string());
  CHECK_EQ(resolve_image_path(doc, ""), std::string());
  CHECK_EQ(resolve_image_path(doc, "   "), std::string());
  CHECK_EQ(resolve_image_path(doc, "a.png"), normalized_path(docs + "/a.png"));

  // Stored src resolves back to the stored file and decodes.
  const std::string resolved = resolve_image_path(doc, "assets/pic.png");
  CHECK_EQ(resolved, normalized_path(docs + "/assets/pic.png"));
  ImageData via_resolve;
  CHECK(decode_image(resolved, via_resolve, &err));
  CHECK_EQ(via_resolve.width, 2);
  CHECK(via_resolve.rgba == pix.rgba);

  // ImageStore integrates: resolve(src) -> Ready.
  ImageStore store;
  const ImageStore::Result r = store.get(resolved);
  CHECK(r.state == ImageStore::Result::State::Ready);
  CHECK_EQ(r.width, 2);
  CHECK_EQ(r.height, 2);
  CHECK(r.image && r.image->rgba == pix.rgba);

  // ---- no document path: relative to cwd, absolute src ----
  const std::string work = env.tmp + "/work";
  CHECK(make_dirs(work));
  const std::string work_abs = normalized_path(work);
  const std::wstring old_cwd = current_dir();
  CHECK(SetCurrentDirectoryW(to_wide(work_abs).c_str()) != 0);

  std::string nsrc, nabs;
  CHECK(store_image_copy("", "", "c.png", png_bytes, ".png", nsrc, nabs, &err));
  CHECK_EQ(nabs, work_abs + "\\assets\\c.png");
  CHECK_EQ(nsrc, slashify(work_abs) + "/assets/c.png");
  CHECK(path_exists(nabs));
  CHECK_EQ(resolve_image_path("", "assets/c.png"), work_abs + "\\assets\\c.png");
  CHECK_EQ(resolve_image_path("", "assets/c.png"), nabs);

  // A document file name without a folder: assets beside cwd, src still relative.
  CHECK(store_image_copy("doc.md", "", "e.png", png_bytes, ".png", nsrc, nabs, &err));
  CHECK_EQ(nsrc, std::string("assets/e.png"));
  CHECK_EQ(nabs, work_abs + "\\assets\\e.png");

  // No document + absolute save_dir -> absolute src.
  CHECK(store_rgba_as_png("", abs_dir_abs, "clip", 2, 2, pix.rgba.data(), nsrc, nabs, &err));
  CHECK_EQ(nsrc, abs_dir_slash + "/clip.png");
  CHECK_EQ(nabs, abs_dir_abs + "\\clip.png");
  CHECK(path_exists(nabs));

  // No document + relative save_dir -> under cwd, absolute src.
  CHECK(store_image_copy("", "pics", "d.png", png_bytes, ".png", nsrc, nabs, &err));
  CHECK_EQ(nabs, work_abs + "\\pics\\d.png");
  CHECK_EQ(nsrc, slashify(work_abs) + "/pics/d.png");
  CHECK(path_exists(nabs));

  // Stored files are discoverable through resolve + ImageStore.
  const ImageStore::Result rc = store.get(resolve_image_path("", "assets/c.png"));
  CHECK(rc.state == ImageStore::Result::State::Ready);
  CHECK(rc.width == 2 && rc.height == 2);

  CHECK(SetCurrentDirectoryW(old_cwd.c_str()) != 0);
}

void test_image_store(const TestEnv& env) {
  std::string err;
  ImageStore store;
  CHECK_EQ(store.generation(), uint64_t(0));
  CHECK_EQ(store.bytes(), size_t(0));

  const ImageData a = make_image(2, 2, {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}});
  const std::string png = env.tmp + "/store.png";
  CHECK(write_png_rgba(png, 2, 2, a.rgba.data(), &err));

  // First get decodes and caches.
  const ImageStore::Result r1 = store.get(png);
  CHECK(r1.state == ImageStore::Result::State::Ready);
  CHECK(r1.image != nullptr);
  CHECK_EQ(r1.width, 2);
  CHECK_EQ(r1.height, 2);
  CHECK(r1.error.empty());
  CHECK(r1.image && r1.image->rgba == a.rgba);
  const uint64_t g1 = store.generation();
  CHECK(g1 >= 1);
  CHECK_EQ(store.bytes(), size_t(16));
  const ImageData* first_ptr = r1.image;

  // Cache hit: same pointer, generation and bytes unchanged.
  const ImageStore::Result r2 = store.get(png);
  CHECK(r2.state == ImageStore::Result::State::Ready);
  CHECK(r2.image == first_ptr);
  CHECK(r2 == r1);
  CHECK_EQ(store.generation(), g1);
  CHECK_EQ(store.bytes(), size_t(16));
  // Equivalent spellings hit the same entry.
  CHECK(store.get("./" + png).image == first_ptr);
  CHECK_EQ(store.generation(), g1);

  // Missing file: Error cached, generation bumped once, repeated get hits cache.
  const uint64_t g_before_missing = store.generation();
  const ImageStore::Result m1 = store.get(env.tmp + "/nope.png");
  CHECK(m1.state == ImageStore::Result::State::Error);
  CHECK(m1.image == nullptr);
  CHECK_EQ(m1.width, 0);
  CHECK_EQ(m1.height, 0);
  CHECK(m1.error.find("nope.png") != std::string::npos);
  const uint64_t g_missing = store.generation();
  CHECK(g_missing > g_before_missing);
  const ImageStore::Result m2 = store.get(env.tmp + "/nope.png");
  CHECK(m2.state == ImageStore::Result::State::Error);
  CHECK(m2 == m1);
  CHECK_EQ(store.generation(), g_missing);
  CHECK_EQ(store.bytes(), size_t(16));

  // The file appearing on disk invalidates the cached error.
  const ImageData white = make_image(1, 1, {{255, 255, 255, 255}});
  CHECK(write_png_rgba(env.tmp + "/nope.png", 1, 1, white.rgba.data(), &err));
  const ImageStore::Result m3 = store.get(env.tmp + "/nope.png");
  CHECK(m3.state == ImageStore::Result::State::Ready);
  CHECK_EQ(m3.width, 1);
  CHECK_EQ(m3.height, 1);
  CHECK(m3.image && m3.image->rgba == white.rgba);
  const uint64_t g_recovered = store.generation();
  CHECK(g_recovered > g_missing);
  CHECK_EQ(store.bytes(), size_t(16 + 4));

  // Changing the file on disk re-decodes it on next get.
  const ImageData big = solid_image(3, 2, 9, 8, 7, 255);
  CHECK(write_png_rgba(png, 3, 2, big.rgba.data(), &err));
  const ImageStore::Result r3 = store.get(png);
  CHECK(r3.state == ImageStore::Result::State::Ready);
  CHECK_EQ(r3.width, 3);
  CHECK_EQ(r3.height, 2);
  CHECK(r3.image && r3.image->rgba == big.rgba);
  CHECK(store.generation() > g_recovered);
  CHECK_EQ(store.bytes(), size_t(24 + 4));

  // Refused sources: Error, not cached, generation untouched.
  const uint64_t g_now = store.generation();
  const ImageStore::Result web = store.get("https://example.com/x.png");
  CHECK(web.state == ImageStore::Result::State::Error);
  CHECK_EQ(web.error, std::string("images on the web are not loaded"));
  const ImageStore::Result data = store.get("data:image/png;base64,AAAA");
  CHECK(data.state == ImageStore::Result::State::Error);
  CHECK_EQ(data.error, std::string("embedded images are not supported"));
  const ImageStore::Result none = store.get("   ");
  CHECK(none.state == ImageStore::Result::State::Error);
  CHECK_EQ(none.error, std::string("no image path"));
  CHECK_EQ(store.generation(), g_now);
  CHECK_EQ(store.bytes(), size_t(28));

  // ---- put / identifiers / replace / invalid ----
  ImageStore mem(1000, 10);
  const ImageData i60 = solid_image(5, 3, 1, 2, 3, 255);  // 60 bytes
  const ImageData j60 = solid_image(5, 3, 4, 5, 6, 255);
  const ImageData k60 = solid_image(5, 3, 7, 8, 9, 255);
  const uint64_t g0 = mem.generation();
  mem.put("clipboard:1", i60);
  CHECK_EQ(mem.bytes(), size_t(60));
  CHECK(mem.generation() > g0);
  const ImageStore::Result c1 = mem.get("clipboard:1");
  CHECK(c1.state == ImageStore::Result::State::Ready);
  CHECK(c1.image && c1.image->rgba == i60.rgba);
  const uint64_t g1m = mem.generation();
  CHECK(mem.get("clipboard:1").state == ImageStore::Result::State::Ready);
  CHECK_EQ(mem.generation(), g1m);  // identifier hits never expire or bump

  mem.put("clipboard:1", j60);  // replace
  CHECK_EQ(mem.bytes(), size_t(60));
  CHECK_EQ(mem.generation(), g1m + 1);
  CHECK(mem.get("clipboard:1").image->rgba == j60.rgba);

  mem.put("clipboard:bad", ImageData{});
  const ImageStore::Result badr = mem.get("clipboard:bad");
  CHECK(badr.state == ImageStore::Result::State::Error);
  CHECK_EQ(badr.error, std::string("invalid image"));
  CHECK(badr.image == nullptr);

  // put with a path key is hit by get() through an equivalent spelling.
  const std::string put_path = env.tmp + "/put.png";
  const std::string put_abs = normalized_path(put_path);
  mem.put(put_abs, k60);
  CHECK(mem.get(put_abs).state == ImageStore::Result::State::Ready);
  const ImageStore::Result pk = mem.get(put_path);
  CHECK(pk.state == ImageStore::Result::State::Ready);
  CHECK(pk.image && pk.image->rgba == k60.rgba);
  CHECK_EQ(mem.get("clipboard:bad").state, ImageStore::Result::State::Error);

  // ---- LRU by bytes ----
  ImageStore lru(120, 10);
  lru.put("clip:a", i60);
  lru.put("clip:b", i60);
  CHECK_EQ(lru.bytes(), size_t(120));
  lru.put("clip:c", i60);  // 180 > 120: evicts the least recently used (a)
  CHECK_EQ(lru.bytes(), size_t(120));
  CHECK(lru.get("clip:c").state == ImageStore::Result::State::Ready);
  CHECK(lru.get("clip:b").state == ImageStore::Result::State::Ready);
  CHECK(lru.get("clip:a").state == ImageStore::Result::State::Error);  // a was evicted
  CHECK_EQ(lru.bytes(), size_t(120));

  // get() refreshes recency: touching a keeps it when c arrives.
  ImageStore lru2(120, 10);
  lru2.put("clip:a", i60);
  lru2.put("clip:b", i60);
  CHECK(lru2.get("clip:a").state == ImageStore::Result::State::Ready);  // order: a, b
  lru2.put("clip:c", i60);                                             // evicts b
  CHECK_EQ(lru2.bytes(), size_t(120));
  CHECK(lru2.get("clip:a").state == ImageStore::Result::State::Ready);
  CHECK(lru2.get("clip:c").state == ImageStore::Result::State::Ready);
  CHECK(lru2.get("clip:b").state == ImageStore::Result::State::Error);

  // ---- LRU by entry count (errors count as entries too) ----
  ImageStore limited(100000, 2);
  limited.put("clip:a", i60);
  limited.put("clip:b", i60);
  limited.put("clip:c", i60);  // 3 entries > 2: evicts a
  CHECK_EQ(limited.bytes(), size_t(120));
  CHECK(limited.get("clip:c").state == ImageStore::Result::State::Ready);
  CHECK(limited.get("clip:b").state == ImageStore::Result::State::Ready);

  // A single image larger than the whole budget is still returned once.
  ImageStore tiny(10, 10);
  tiny.put("clip:big", i60);
  CHECK_EQ(tiny.bytes(), size_t(60));
  CHECK(tiny.get("clip:big").state == ImageStore::Result::State::Ready);

  // ---- clear ----
  const uint64_t before_clear = lru2.generation();
  lru2.clear();
  CHECK_EQ(lru2.bytes(), size_t(0));
  CHECK(lru2.generation() > before_clear);
  const uint64_t after_clear = lru2.generation();
  lru2.clear();  // already empty: nothing changed
  CHECK_EQ(lru2.generation(), after_clear);
  CHECK(lru2.get("clip:a").state == ImageStore::Result::State::Error);
}

}  // namespace

int main() {
  remove_tree(to_wide(kTmp));
  TestEnv env;
  env.tmp = kTmp;
  env.tmp_abs = normalized_path(env.tmp);

  test_sanitize_and_extension();
  test_scale();
  test_png_roundtrip(env);
  test_bmp_decoding(env);
  test_decode_errors(env);
  test_svg(env);
  test_clipboard();
  test_store_and_resolve(env);
  test_image_store(env);

  remove_tree(to_wide(kTmp));
  std::printf("images tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
