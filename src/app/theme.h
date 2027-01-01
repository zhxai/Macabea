#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "highlight/highlight.h"

namespace macabea::app {

struct Rgba {
  uint8_t r = 0, g = 0, b = 0, a = 255;
  bool operator==(const Rgba&) const = default;
};

constexpr Rgba rgb(uint8_t r, uint8_t g, uint8_t b) { return Rgba{r, g, b, 255}; }
constexpr Rgba rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) { return Rgba{r, g, b, a}; }
Rgba blend(Rgba top, Rgba base, float tint);
Rgba darken(Rgba color, float factor);
Rgba from_highlight(highlight::Color c);
highlight::Color to_highlight(Rgba c);

enum class ThemeKind { System, Light, Dark, Sepia, SolarizedLight, SolarizedDark };

ThemeKind theme_kind_from_name(const std::string& name, bool* ok = nullptr);
const char* theme_kind_name(ThemeKind kind);
const std::array<ThemeKind, 5>& theme_fixed_kinds();
ThemeKind resolve_theme(ThemeKind kind, bool system_dark);
bool theme_kind_is_dark(ThemeKind kind);
bool system_prefers_dark();

struct AdmonColors {
  Rgba accent;
  Rgba bg;
  bool operator==(const AdmonColors&) const = default;
};

// Every colour the editor and the shell draw with.
struct Theme {
  ThemeKind kind = ThemeKind::Light;
  Rgba page, panel, chrome, border, text, faint;
  std::array<Rgba, 7> heading{};
  Rgba link, inline_code_bg, quote_bar, rule, marker, raw, comment, math_bg;
  Rgba code_bg, code_border, table_border, table_header_bg;
  std::array<AdmonColors, 10> admon{};
  Rgba selection, cursor, caret_line, scrollbar, hover, active_tab, find_highlight, find_current, error, success;
  highlight::Palette code;

  bool is_dark() const { return theme_kind_is_dark(kind); }

  // Builds the preset and applies [colors] overrides; returns rejected keys.
  static Theme build(ThemeKind kind, const std::map<std::string, std::string>& overrides,
                     std::vector<std::string>* rejected = nullptr);
  static Theme preset(ThemeKind kind);
  // Returns an error message on unknown colour or bad hex, leaving the theme unchanged.
  std::string apply(const std::string& key, const std::string& value);

  Rgba token(highlight::Token t) const;
  Rgba hover_overlay(uint8_t alpha) const;
};

}  // namespace macabea::app
