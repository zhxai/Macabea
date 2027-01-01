// Fonts, sizes and colours the editor lays text out with.
#pragma once
#include <array>
#include <cstdint>
#include <string>

#include "app/config.h"
#include "app/fonts.h"
#include "app/rows.h"
#include "app/theme.h"
#include "core/model.h"

namespace macabea::app {

enum class Face : uint8_t { Body, Bold, Code };

// Everything that distinguishes one run of text from its neighbours.
struct Props {
  Face face = Face::Body;
  float scale = 1.0f;
  Rgba color{39, 40, 43, 255};
  Rgba background{0, 0, 0, 0};
  bool italics = false;
  bool underline = false;
  bool strikethrough = false;
  int8_t raised = 0;  // 0 none, 1 superscript (top), 2 subscript (bottom)
  float spacing = 0.0f;

  static Props make(Face f, Rgba c) {
    Props p;
    p.face = f;
    p.color = c;
    return p;
  }
};

class Style {
 public:
  float body_size = 16.0f;
  float code_size = 14.0f;
  float line_height = 24.0f;
  float code_line_height = 20.0f;
  std::array<float, 7> heading_sizes{};
  std::array<float, 7> heading_heights{};
  float page_width = 640.0f;
  float math_size = 19.36f;
  int tab_width = 4;
  bool auto_pair = true;
  Theme theme;
  bool bold_real = true;

  static Style create(const Config::Editor& cfg, const Theme& theme);

  float em() const { return body_size; }
  bool has_bold() const { return bold_real; }
  Rgba token(highlight::Token t) const;

  // Base font size (before Props::scale) for a face.
  float base_size(Face face) const { return face == Face::Code ? code_size : body_size; }
  // Resolved pixel size of text with these properties (rounded, >= 4).
  int px_size(const Props& p) const;
  float size_of(const Props& p) const { return float(px_size(p)); }
  FontFace resolved_face(const Props& p) const;
  // The colour actually drawn (bold darkens when no real bold face exists).
  Rgba effective_color(const Props& p) const;

  std::pair<Props, float> base_props(const core::TextKind& kind, const core::Structure* st) const;
  std::pair<Props, float> heading_props(int level) const;
  float estimate(const Row& row) const;
  float blank_height() const;
};

}  // namespace macabea::app
