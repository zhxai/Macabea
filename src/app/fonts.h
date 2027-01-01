#pragma once
#include <string>
#include <string_view>
#include <vector>

#include <FL/Fl.H>
#include <FL/fl_draw.H>

#include "app/theme.h"

namespace macabea::app {

// Logical faces the editor draws with; resolved to system FLTK faces.
enum class FontFace : uint8_t {
  Body,
  BodyBold,
  BodyItalic,
  BodyBoldItalic,
  Code,
  CodeBold,
  CodeItalic,
  CodeBoldItalic,
};

class Fonts {
 public:
  static Fonts& inst();

  // Enumerate system fonts (call once after Fl::open_display / before drawing).
  void init();
  // Pick faces for the configured families (empty = defaults).
  void configure(const std::string& body_family, const std::string& code_family,
                 const std::string& fallback_family);
  // Re-resolve faces from the stored family names (after Fl::set_fonts).
  void reconfigure();

  bool has_bold() const { return has_bold_override_; }

  // Draw UTF-8 text with its baseline at y; returns the advance width.
  float draw(float x, float baseline, std::string_view utf8, FontFace face, float size, Rgba color);
  // Width of UTF-8 text in logical pixels.
  float width(std::string_view utf8, FontFace face, float size);
  float ascent(FontFace face, float size);
  float descent(FontFace face, float size);
  float height(FontFace face, float size);

  const std::vector<std::string>& families() const { return families_; }
  const std::string& body_family() const { return body_family_; }
  const std::string& code_family() const { return code_family_; }
  const std::string& fallback_family() const { return fallback_family_; }

  Fl_Font find_face(const std::string& family, int attrs) const;

 private:
  Fonts() = default;
  void ensure_init();
  Fl_Font face_for_run(FontFace face, int category) const;

  bool initialized_ = false;
  bool has_bold_override_ = true;
  int face_count_ = 0;
  bool configured_ = false;
  std::string body_family_, code_family_, fallback_family_;
  std::string body_requested_, code_requested_, fallback_requested_;
  std::vector<std::string> families_;
  Fl_Font base_[8] = {};
  Fl_Font cjk_reg_ = 0, cjk_bold_ = 0;
  Fl_Font sym_ = 0;
  Fl_Font code_cjk_ = 0;
};

}  // namespace macabea::app
