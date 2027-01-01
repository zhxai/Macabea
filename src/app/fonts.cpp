#include "app/fonts.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace macabea::app {
namespace {

std::string lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  }
  return s;
}

bool contains_ci(const std::string& hay, const char* needle) {
  return lower(hay).find(lower(needle)) != std::string::npos;
}

int utf8_next(std::string_view s, size_t& i) {
  if (i >= s.size()) return -1;
  unsigned char c = static_cast<unsigned char>(s[i]);
  uint32_t cp = c;
  size_t len = 1;
  if (c >= 0xF0) { cp = c & 0x07; len = 4; }
  else if (c >= 0xE0) { cp = c & 0x0F; len = 3; }
  else if (c >= 0xC0) { cp = c & 0x1F; len = 2; }
  if (i + len > s.size()) len = 1;
  for (size_t k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
  i += len;
  return int(cp);
}

// 0 = narrow (base face), 1 = CJK wide, 2 = symbols / emoji
int char_category(int cp) {
  if (cp < 0x80) return 0;
  if ((cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
      (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFFEF) ||
      (cp >= 0x20000 && cp <= 0x3FFFF)) {
    return 1;
  }
  if ((cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x2600 && cp <= 0x27BF) || (cp >= 0x2B00 && cp <= 0x2BFF)) {
    return 2;
  }
  return 0;
}

Fl_Color fl_color_of(Rgba c) { return fl_rgb_color(c.r, c.g, c.b); }

}  // namespace

Fonts& Fonts::inst() {
  static Fonts f;
  return f;
}

void Fonts::ensure_init() {
  if (!initialized_) init();
}

void Fonts::init() {
  if (initialized_) return;
  initialized_ = true;
  int n = int(Fl::set_fonts("*"));
  if (n <= 0) n = int(Fl::set_fonts(nullptr));
  face_count_ = n > 0 ? n : 0;
  families_.clear();
  for (int i = 0; i < face_count_; ++i) {
    int a = 0;
    const char* nm = Fl::get_font_name((Fl_Font)i, &a);
    if (!nm || !*nm) continue;
    std::string s = nm;
    if (s[0] == '@') continue;
    if ((a & (FL_BOLD | FL_ITALIC)) != 0) continue;
    if (std::find(families_.begin(), families_.end(), s) == families_.end()) families_.push_back(s);
  }
  std::sort(families_.begin(), families_.end(), [](const std::string& a, const std::string& b) {
    return lower(a) < lower(b);
  });
}

Fl_Font Fonts::find_face(const std::string& family, int attrs) const {
  if (family.empty()) return -1;
  std::string want = lower(family);
  for (int i = 0; i < face_count_; ++i) {
    int a = 0;
    const char* nm = Fl::get_font_name((Fl_Font)i, &a);
    if (!nm) continue;
    std::string s = nm;
    if (!s.empty() && s[0] == '@') continue;
    std::string base = s;
    if (a & FL_BOLD) {
      const std::string suf = " bold";
      if (base.size() > suf.size() && lower(base.substr(base.size() - suf.size())) == suf) base.resize(base.size() - suf.size());
    }
    if (a & FL_ITALIC) {
      const std::string suf = " italic";
      if (base.size() > suf.size() && lower(base.substr(base.size() - suf.size())) == suf) base.resize(base.size() - suf.size());
    }
    if (lower(base) == want && (a & (FL_BOLD | FL_ITALIC)) == attrs) return (Fl_Font)i;
  }
  for (int i = 0; i < face_count_; ++i) {
    int a = 0;
    const char* nm = Fl::get_font_name((Fl_Font)i, &a);
    if (!nm) continue;
    std::string s = nm;
    if (!s.empty() && s[0] == '@') continue;
    if (lower(s).rfind(want, 0) == 0 && (a & (FL_BOLD | FL_ITALIC)) == attrs) return (Fl_Font)i;
  }
  return -1;
}

namespace {

std::string pick_family(const Fonts& fonts, const std::string& requested,
                        std::initializer_list<const char*> defaults, int attrs, Fl_Font* out_regular) {
  if (!requested.empty()) {
    Fl_Font f = fonts.find_face(requested, 0);
    if (f >= 0) {
      if (out_regular) *out_regular = f;
      return requested;
    }
    Fl_Font fb = fonts.find_face(requested, attrs);
    if (fb >= 0) {
      if (out_regular) *out_regular = fb;
      return requested;
    }
  }
  for (const char* cand : defaults) {
    Fl_Font f = fonts.find_face(cand, 0);
    if (f >= 0) {
      if (out_regular) *out_regular = f;
      return cand;
    }
    Fl_Font fb = fonts.find_face(cand, attrs);
    if (fb >= 0) {
      if (out_regular) *out_regular = fb;
      return cand;
    }
  }
  if (out_regular) *out_regular = FL_HELVETICA;
  return "Helvetica";
}

Fl_Font pick_attr(const Fonts& fonts, const std::string& family, int attrs, Fl_Font fallback) {
  Fl_Font f = fonts.find_face(family, attrs);
  return f >= 0 ? f : fallback;
}

}  // namespace

void Fonts::configure(const std::string& body_family, const std::string& code_family,
                      const std::string& fallback_family) {
  ensure_init();
  body_requested_ = body_family;
  code_requested_ = code_family;
  fallback_requested_ = fallback_family;
  configured_ = true;
  reconfigure();
}

void Fonts::reconfigure() {
  ensure_init();
  Fl_Font body_r = FL_HELVETICA;
  body_family_ = pick_family(*this, body_requested_,
                             {"Segoe UI", "Microsoft YaHei UI", "Microsoft YaHei", "微软雅黑", "Tahoma", "Arial"},
                             0, &body_r);
  Fl_Font body_b = pick_attr(*this, body_family_, FL_BOLD, -1);
  bool real_bold = body_b >= 0;
  base_[int(FontFace::Body)] = body_r;
  base_[int(FontFace::BodyBold)] = real_bold ? body_b : body_r;
  base_[int(FontFace::BodyItalic)] = pick_attr(*this, body_family_, FL_ITALIC, body_r);
  base_[int(FontFace::BodyBoldItalic)] =
      pick_attr(*this, body_family_, FL_BOLD | FL_ITALIC, base_[int(FontFace::BodyBold)]);
  has_bold_override_ = real_bold;

  Fl_Font code_r = FL_COURIER;
  code_family_ = pick_family(*this, code_requested_, {"Cascadia Mono", "Consolas", "Courier New"}, 0, &code_r);
  base_[int(FontFace::Code)] = code_r;
  Fl_Font code_b = pick_attr(*this, code_family_, FL_BOLD, code_r);
  base_[int(FontFace::CodeBold)] = code_b;
  base_[int(FontFace::CodeItalic)] = pick_attr(*this, code_family_, FL_ITALIC, code_r);
  base_[int(FontFace::CodeBoldItalic)] = pick_attr(*this, code_family_, FL_BOLD | FL_ITALIC, code_b);

  // CJK and symbol fallbacks.
  Fl_Font cjk_r = -1;
  std::string cjk = pick_family(*this, "", {"Microsoft YaHei UI", "Microsoft YaHei", "微软雅黑", "SimSun", "宋体", "SimHei", "黑体"}, 0, &cjk_r);
  (void)cjk;
  cjk_reg_ = cjk_r >= 0 ? cjk_r : body_r;
  cjk_bold_ = pick_attr(*this, "Microsoft YaHei", FL_BOLD, -1);
  if (cjk_bold_ < 0) cjk_bold_ = pick_attr(*this, "微软雅黑", FL_BOLD, cjk_reg_);
  code_cjk_ = cjk_reg_;

  Fl_Font sym = -1;
  if (!fallback_requested_.empty()) sym = find_face(fallback_requested_, 0);
  if (sym < 0) sym = find_face("Segoe UI Emoji", 0);
  if (sym < 0) sym = find_face("Segoe UI Symbol", 0);
  if (sym < 0) sym = find_face("Segoe UI", 0);
  if (sym < 0) sym = cjk_reg_;
  sym_ = sym;
}

Fl_Font Fonts::face_for_run(FontFace face, int category) const {
  int idx = int(face);
  if (idx < 0 || idx >= 8) idx = 0;
  bool bold = idx == 1 || idx == 3 || idx == 5 || idx == 7;
  bool is_code = idx >= 4;
  if (category == 1) {
    if (is_code) return bold ? cjk_bold_ : code_cjk_;
    return bold ? cjk_bold_ : cjk_reg_;
  }
  if (category == 2) return sym_;
  return base_[idx];
}

float Fonts::draw(float x, float baseline, std::string_view utf8, FontFace face, float size, Rgba color) {
  if (utf8.empty()) return 0.0f;
  int px = std::max(1, int(std::lround(size)));
  fl_color(fl_color_of(color));
  float cx = x;
  int iy = int(std::lround(baseline));
  size_t i = 0;
  while (i < utf8.size()) {
    size_t start = i;
    size_t probe = i;
    int cp = utf8_next(utf8, probe);
    int cat = char_category(cp);
    size_t end = probe;
    while (end < utf8.size()) {
      size_t p2 = end;
      int cp2 = utf8_next(utf8, p2);
      if (cp2 == '\n' || cp2 == '\r') break;
      if (char_category(cp2) != cat) break;
      end = p2;
    }
    // Tabs and control chars are not drawn here.
    Fl_Font f = face_for_run(face, cat);
    fl_font(f, px);
    fl_draw(utf8.data() + start, int(end - start), int(std::lround(cx)), iy);
    cx += float(fl_width(utf8.data() + start, int(end - start)));
    i = end;
    if (i < utf8.size()) {
      size_t p3 = i;
      int cp3 = utf8_next(utf8, p3);
      if (cp3 == '\n' || cp3 == '\r') break;
    }
  }
  return cx - x;
}

float Fonts::width(std::string_view utf8, FontFace face, float size) {
  if (utf8.empty()) return 0.0f;
  int px = std::max(1, int(std::lround(size)));
  float cx = 0.0f;
  size_t i = 0;
  while (i < utf8.size()) {
    size_t probe = i;
    int cp = utf8_next(utf8, probe);
    int cat = char_category(cp);
    size_t end = probe;
    while (end < utf8.size()) {
      size_t p2 = end;
      int cp2 = utf8_next(utf8, p2);
      if (cp2 == '\n' || cp2 == '\r') break;
      if (char_category(cp2) != cat) break;
      end = p2;
    }
    Fl_Font f = face_for_run(face, cat);
    fl_font(f, px);
    cx += float(fl_width(utf8.data() + i, int(end - i)));
    i = end;
  }
  return cx;
}

float Fonts::ascent(FontFace face, float size) {
  int px = std::max(1, int(std::lround(size)));
  fl_font(base_[int(face)], px);
  return float(fl_height() - fl_descent());
}

float Fonts::descent(FontFace face, float size) {
  int px = std::max(1, int(std::lround(size)));
  fl_font(base_[int(face)], px);
  return float(fl_descent());
}

float Fonts::height(FontFace face, float size) {
  int px = std::max(1, int(std::lround(size)));
  fl_font(base_[int(face)], px);
  return float(fl_height());
}

}  // namespace macabea::app
