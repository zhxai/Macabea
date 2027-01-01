#include "app/style.h"

#include <algorithm>
#include <cmath>

namespace macabea::app {

namespace {
constexpr float HEADING_SCALE[7] = {2.0f, 1.7f, 1.45f, 1.25f, 1.12f, 1.0f, 0.94f};
constexpr float PAGE_WIDTH_EM = 40.0f;
constexpr float MATH_EM = 1.21f;
}  // namespace

Style Style::create(const Config::Editor& cfg, const Theme& th) {
  Style s;
  s.theme = th;
  s.body_size = std::clamp(cfg.font_size, 8.0f, 72.0f);
  s.code_size = std::clamp(cfg.code_font_size, 6.0f, 48.0f);
  float spacing = std::clamp(cfg.line_spacing, 1.0f, 3.0f);
  for (int i = 0; i < 7; ++i) {
    s.heading_sizes[i] = std::round(s.body_size * HEADING_SCALE[i]);
    s.heading_heights[i] = std::round(s.heading_sizes[i] * 1.3f);
  }
  s.line_height = std::round(s.body_size * spacing);
  s.code_line_height = std::max(std::round(s.code_size * std::min(spacing, 1.5f)), s.code_size + 4.0f);
  s.page_width = std::round(s.body_size * PAGE_WIDTH_EM);
  s.math_size = s.body_size * MATH_EM * std::clamp(cfg.math_scale, 0.5f, 2.0f);
  s.tab_width = std::clamp(cfg.tab_width, 1, 16);
  s.auto_pair = cfg.auto_pair;
  s.bold_real = Fonts::inst().has_bold();
  return s;
}

Rgba Style::token(highlight::Token t) const { return from_highlight(theme.code.get(t)); }

int Style::px_size(const Props& p) const {
  float base = p.face == Face::Code ? code_size : body_size;
  float size = std::max(4.0f, base * p.scale);
  return std::max(1, int(std::lround(size)));
}

FontFace Style::resolved_face(const Props& p) const {
  switch (p.face) {
    case Face::Body:
      return p.italics ? FontFace::BodyItalic : FontFace::Body;
    case Face::Bold:
      return p.italics ? FontFace::BodyBoldItalic : FontFace::BodyBold;
    case Face::Code:
      return p.italics ? FontFace::CodeItalic : FontFace::Code;
  }
  return FontFace::Body;
}

Rgba Style::effective_color(const Props& p) const {
  if (p.face == Face::Bold && !bold_real) return darken(p.color, 0.55f);
  return p.color;
}

std::pair<Props, float> Style::heading_props(int level) const {
  level = std::clamp(level, 0, 6);
  Props p = Props::make(Face::Bold, theme.heading[(size_t)level]);
  p.scale = heading_sizes[(size_t)level] / body_size;
  return {p, heading_heights[(size_t)level]};
}

std::pair<Props, float> Style::base_props(const core::TextKind& kind, const core::Structure* st) const {
  using Tag = core::TextKind::Tag;
  switch (kind.tag) {
    case Tag::Heading:
      return heading_props(std::clamp<int>(kind.level, 1, 6));
    case Tag::HeadingRest: {
      int lv = 1;
      if (st) lv = std::clamp<int>(st->heading_level(kind.style), 1, 6);
      return heading_props(lv);
    }
    case Tag::Title:
      return heading_props(0);
    case Tag::Comment:
    case Tag::Meta:
      return {Props::make(Face::Code, theme.comment), std::round(code_size * 1.5f)};
    case Tag::AdmonitionTitle:
    case Tag::Term: {
      Props p = Props::make(Face::Bold, theme.text);
      p.scale = 0.95f;
      return {p, line_height};
    }
    case Tag::FootnoteDef:
    case Tag::Caption: {
      Props p = Props::make(Face::Body, theme.faint);
      p.scale = 0.9f;
      return {p, std::round(line_height * 0.9f)};
    }
    case Tag::Abstract: {
      Props p = Props::make(Face::Body, theme.text);
      p.italics = true;
      return {p, line_height};
    }
    default:
      return {Props::make(Face::Body, theme.text), line_height};
  }
}

float Style::estimate(const Row& row) const {
  switch (row.kind) {
    case RowKind::Text:
    case RowKind::Line:
      return line_height;
    case RowKind::Blank:
      return blank_height();
    case RowKind::CodeLine:
      return code_line_height;
    case RowKind::CodeHead:
      return std::round(code_line_height * 0.9f);
    case RowKind::CodeGap:
    case RowKind::CodeTail:
      return std::round(code_line_height * 0.6f);
    case RowKind::Math:
      return line_height * 2.5f;
    case RowKind::Images:
      return line_height * 6.0f;
    case RowKind::Rule:
      return line_height;
    case RowKind::Table:
      return line_height * 3.0f;
  }
  return line_height;
}

float Style::blank_height() const { return std::max(std::round(line_height * 0.4f), 4.0f); }

}  // namespace macabea::app
