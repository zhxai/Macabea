#include "app/theme.h"

#include <windows.h>

#include <cmath>
#include <cstdlib>

namespace macabea::app {

Rgba blend(Rgba top, Rgba base, float tint) {
  float t = tint < 0 ? 0 : (tint > 1 ? 1 : tint);
  auto mix = [t](uint8_t a, uint8_t b) -> uint8_t {
    return uint8_t(std::lround(double(a) * t + double(b) * (1.0 - t)));
  };
  return rgb(mix(top.r, base.r), mix(top.g, base.g), mix(top.b, base.b));
}

Rgba darken(Rgba c, float factor) {
  return rgb(uint8_t(double(c.r) * factor), uint8_t(double(c.g) * factor), uint8_t(double(c.b) * factor));
}

Rgba from_highlight(highlight::Color c) { return rgba(c.r, c.g, c.b, c.a); }
highlight::Color to_highlight(Rgba c) { return highlight::Color{c.r, c.g, c.b, c.a}; }

ThemeKind theme_kind_from_name(const std::string& name, bool* ok) {
  std::string l;
  for (char c : name) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
    l += (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
  }
  if (ok) *ok = true;
  if (l == "system") return ThemeKind::System;
  if (l == "light") return ThemeKind::Light;
  if (l == "dark") return ThemeKind::Dark;
  if (l == "sepia") return ThemeKind::Sepia;
  if (l == "solarized-light" || l == "solarized_light") return ThemeKind::SolarizedLight;
  if (l == "solarized-dark" || l == "solarized_dark") return ThemeKind::SolarizedDark;
  if (ok) *ok = false;
  return ThemeKind::System;
}

const char* theme_kind_name(ThemeKind kind) {
  switch (kind) {
    case ThemeKind::System: return "system";
    case ThemeKind::Light: return "light";
    case ThemeKind::Dark: return "dark";
    case ThemeKind::Sepia: return "sepia";
    case ThemeKind::SolarizedLight: return "solarized-light";
    case ThemeKind::SolarizedDark: return "solarized-dark";
  }
  return "light";
}

const std::array<ThemeKind, 5>& theme_fixed_kinds() {
  static const std::array<ThemeKind, 5> kinds = {ThemeKind::Light, ThemeKind::Dark, ThemeKind::Sepia,
                                                 ThemeKind::SolarizedLight, ThemeKind::SolarizedDark};
  return kinds;
}

ThemeKind resolve_theme(ThemeKind kind, bool system_dark) {
  if (kind == ThemeKind::System) return system_dark ? ThemeKind::Dark : ThemeKind::Light;
  return kind;
}

bool theme_kind_is_dark(ThemeKind kind) { return kind == ThemeKind::Dark || kind == ThemeKind::SolarizedDark; }

bool system_prefers_dark() {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                    KEY_READ, &key) != ERROR_SUCCESS) {
    return false;
  }
  DWORD value = 1, size = sizeof(value), type = 0;
  bool dark = false;
  if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) ==
      ERROR_SUCCESS && type == REG_DWORD) {
    dark = (value == 0);
  }
  RegCloseKey(key);
  return dark;
}

namespace {

struct Accents {
  Rgba a[10];
};

Theme with_accents(Theme t, const Accents& acc, float tint) {
  for (size_t i = 0; i < 10; ++i) {
    t.admon[i].accent = acc.a[i];
    t.admon[i].bg = blend(acc.a[i], t.page, tint);
  }
  return t;
}

void apply_palette(Theme& t, const highlight::Palette& p) { t.code = p; }

Theme make_light() {
  Theme t{};
  t.kind = ThemeKind::Light;
  t.page = rgb(0xff, 0xff, 0xff);
  t.panel = rgb(0xf3, 0xf4, 0xf6);
  t.chrome = rgb(0xf9, 0xfa, 0xfb);
  t.border = rgb(0xd9, 0xdc, 0xe1);
  t.text = rgb(0x27, 0x28, 0x2b);
  t.faint = rgb(0x80, 0x85, 0x8e);
  t.heading = {rgb(0x11, 0x18, 0x27), rgb(0x1e, 0x3a, 0x5f), rgb(0x1e, 0x3a, 0x5f), rgb(0x27, 0x47, 0x6b),
               rgb(0x33, 0x4e, 0x68), rgb(0x44, 0x5d, 0x75), rgb(0x5a, 0x6b, 0x7c)};
  t.link = rgb(0x1a, 0x5f, 0xb4);
  t.inline_code_bg = rgb(0xee, 0xf0, 0xf3);
  t.quote_bar = rgb(0xb8, 0xbe, 0xc7);
  t.rule = rgb(0xd0, 0xd4, 0xda);
  t.marker = rgb(0x6b, 0x72, 0x80);
  t.raw = rgb(0x7b, 0x80, 0x89);
  t.comment = rgb(0x7a, 0x7e, 0x87);
  t.math_bg = rgb(0xf6, 0xf7, 0xf9);
  t.code = highlight::Palette::light();
  t.code_bg = from_highlight(t.code.background);
  t.code_border = rgb(0xdf, 0xe2, 0xe7);
  t.table_border = rgb(0xc4, 0xc9, 0xd0);
  t.table_header_bg = rgb(0xee, 0xf0, 0xf3);
  t.selection = from_highlight(t.code.selection);
  t.cursor = from_highlight(t.code.cursor);
  t.caret_line = rgb(0xf2, 0xf6, 0xfc);
  t.scrollbar = rgb(0x8a, 0x8f, 0x98);
  t.hover = rgb(0x00, 0x00, 0x00);
  t.active_tab = rgb(0xff, 0xff, 0xff);
  t.find_highlight = rgb(0xf6, 0xd3, 0x65);
  t.find_current = rgb(0xff, 0x96, 0x33);
  t.error = rgb(0xb4, 0x26, 0x1a);
  t.success = rgb(0x10, 0x7c, 0x10);
  Accents acc{{rgb(0xbf, 0x87, 0x00), rgb(0xbc, 0x4c, 0x00), rgb(0xcf, 0x22, 0x2e), rgb(0x82, 0x07, 0x1e),
               rgb(0x1b, 0x7c, 0x83), rgb(0x82, 0x50, 0xdf), rgb(0x09, 0x69, 0xda), rgb(0x1a, 0x7f, 0x37),
               rgb(0x9a, 0x67, 0x00), rgb(0x57, 0x60, 0x6a)}};
  return with_accents(t, acc, 0.10f);
}

Theme make_dark() {
  Theme t{};
  t.kind = ThemeKind::Dark;
  t.page = rgb(0x1b, 0x1d, 0x23);
  t.panel = rgb(0x20, 0x23, 0x2a);
  t.chrome = rgb(0x24, 0x27, 0x2f);
  t.border = rgb(0x34, 0x38, 0x45);
  t.text = rgb(0xd6, 0xd7, 0xd9);
  t.faint = rgb(0x8a, 0x91, 0x9e);
  t.heading = {rgb(0xf2, 0xf3, 0xf5), rgb(0x8f, 0xbc, 0xe8), rgb(0x8f, 0xbc, 0xe8), rgb(0xa5, 0xc6, 0xe6),
               rgb(0xb4, 0xcf, 0xe6), rgb(0xc2, 0xd6, 0xe8), rgb(0xcf, 0xde, 0xea)};
  t.link = rgb(0x6f, 0xb3, 0xe0);
  t.inline_code_bg = rgb(0x2b, 0x2f, 0x38);
  t.quote_bar = rgb(0x4a, 0x50, 0x60);
  t.rule = rgb(0x3a, 0x3f, 0x4b);
  t.marker = rgb(0x8a, 0x91, 0x9e);
  t.raw = rgb(0x7f, 0x86, 0x93);
  t.comment = rgb(0x8a, 0x97, 0xa3);
  t.math_bg = rgb(0x1f, 0x22, 0x29);
  t.code = highlight::Palette::dark();
  t.code_bg = from_highlight(t.code.background);
  t.code_border = rgb(0x34, 0x38, 0x45);
  t.table_border = rgb(0x45, 0x4b, 0x58);
  t.table_header_bg = rgb(0x26, 0x2a, 0x33);
  t.selection = from_highlight(t.code.selection);
  t.cursor = from_highlight(t.code.cursor);
  t.caret_line = rgb(0x1f, 0x22, 0x29);
  t.scrollbar = rgb(0x55, 0x5c, 0x68);
  t.hover = rgb(0xff, 0xff, 0xff);
  t.active_tab = rgb(0x1b, 0x1d, 0x23);
  t.find_highlight = rgb(0x6b, 0x5a, 0x12);
  t.find_current = rgb(0xb8, 0x6a, 0x1e);
  t.error = rgb(0xf4, 0x70, 0x67);
  t.success = rgb(0x3f, 0xb9, 0x50);
  Accents acc{{rgb(0xd4, 0xa7, 0x2c), rgb(0xdb, 0x6d, 0x28), rgb(0xf8, 0x51, 0x49), rgb(0xf4, 0x70, 0x67),
               rgb(0x39, 0xc5, 0xcf), rgb(0xa3, 0x71, 0xf7), rgb(0x58, 0xa6, 0xff), rgb(0x3f, 0xb9, 0x50),
               rgb(0xd2, 0x99, 0x22), rgb(0x8b, 0x94, 0x9e)}};
  return with_accents(t, acc, 0.16f);
}

Theme make_sepia() {
  Theme t{};
  t.kind = ThemeKind::Sepia;
  t.page = rgb(0xf7, 0xf1, 0xe3);
  t.panel = rgb(0xef, 0xe6, 0xd3);
  t.chrome = rgb(0xf2, 0xea, 0xd8);
  t.border = rgb(0xd8, 0xcb, 0xae);
  t.text = rgb(0x4a, 0x41, 0x37);
  t.faint = rgb(0x8a, 0x7f, 0x73);
  t.heading = {rgb(0x3b, 0x2e, 0x1e), rgb(0x6b, 0x3e, 0x1e), rgb(0x6b, 0x3e, 0x1e), rgb(0x7a, 0x4e, 0x22),
               rgb(0x82, 0x5a, 0x2c), rgb(0x6c, 0x54, 0x3a), rgb(0x6f, 0x5d, 0x48)};
  t.link = rgb(0x8a, 0x4b, 0x12);
  t.inline_code_bg = rgb(0xeb, 0xe0, 0xc9);
  t.quote_bar = rgb(0xc0, 0xb2, 0x95);
  t.rule = rgb(0xd8, 0xcb, 0xae);
  t.marker = rgb(0x7a, 0x6f, 0x62);
  t.raw = rgb(0x8a, 0x7f, 0x73);
  t.comment = rgb(0x6d, 0x60, 0x55);
  t.math_bg = rgb(0xf0, 0xe8, 0xd6);
  t.code = highlight::Palette::sepia();
  t.code_bg = from_highlight(t.code.background);
  t.code_border = rgb(0xd8, 0xcb, 0xae);
  t.table_border = rgb(0xc9, 0xba, 0x9a);
  t.table_header_bg = rgb(0xeb, 0xe0, 0xc9);
  t.selection = from_highlight(t.code.selection);
  t.cursor = from_highlight(t.code.cursor);
  t.caret_line = rgb(0xf1, 0xe8, 0xd4);
  t.scrollbar = rgb(0xb5, 0xa8, 0x8e);
  t.hover = rgb(0x00, 0x00, 0x00);
  t.active_tab = rgb(0xf7, 0xf1, 0xe3);
  t.find_highlight = rgb(0xe9, 0xc2, 0x6a);
  t.find_current = rgb(0xe0, 0x8a, 0x2e);
  t.error = rgb(0xa3, 0x2a, 0x2a);
  t.success = rgb(0x3f, 0x7a, 0x3f);
  Accents acc{{rgb(0x9a, 0x7a, 0x1a), rgb(0xb0, 0x56, 0x1b), rgb(0xb2, 0x3a, 0x3a), rgb(0x8f, 0x1d, 0x2c),
               rgb(0x2b, 0x7a, 0x78), rgb(0x7a, 0x4f, 0xa3), rgb(0x2b, 0x5f, 0x9e), rgb(0x3f, 0x7a, 0x3f),
               rgb(0x8f, 0x6a, 0x12), rgb(0x6f, 0x64, 0x58)}};
  return with_accents(t, acc, 0.12f);
}

Theme make_solarized_light() {
  Theme t{};
  t.kind = ThemeKind::SolarizedLight;
  t.page = rgb(0xfd, 0xf6, 0xe3);
  t.panel = rgb(0xee, 0xe8, 0xd5);
  t.chrome = rgb(0xf5, 0xee, 0xdb);
  t.border = rgb(0xd5, 0xcd, 0xb8);
  t.text = rgb(0x2f, 0x48, 0x52);
  t.faint = rgb(0x6f, 0x80, 0x87);
  t.heading = {rgb(0x07, 0x36, 0x42), rgb(0x07, 0x36, 0x42), rgb(0x07, 0x36, 0x42), rgb(0x2f, 0x48, 0x52),
               rgb(0x2f, 0x48, 0x52), rgb(0x36, 0x58, 0x62), rgb(0x4a, 0x5f, 0x66)};
  t.link = rgb(0x1b, 0x6a, 0xa8);
  t.inline_code_bg = rgb(0xe4, 0xdd, 0xc8);
  t.quote_bar = rgb(0x93, 0xa1, 0xa1);
  t.rule = rgb(0xd5, 0xcd, 0xb8);
  t.marker = rgb(0x58, 0x6e, 0x75);
  t.raw = rgb(0x6f, 0x80, 0x87);
  t.comment = rgb(0x56, 0x68, 0x70);
  t.math_bg = rgb(0xf3, 0xec, 0xd8);
  t.code = highlight::Palette::solarized_light();
  t.code_bg = from_highlight(t.code.background);
  t.code_border = rgb(0xd5, 0xcd, 0xb8);
  t.table_border = rgb(0xc8, 0xbf, 0xa8);
  t.table_header_bg = rgb(0xe4, 0xdd, 0xc8);
  t.selection = from_highlight(t.code.selection);
  t.cursor = from_highlight(t.code.cursor);
  t.caret_line = rgb(0xf5, 0xee, 0xdb);
  t.scrollbar = rgb(0x93, 0xa1, 0xa1);
  t.hover = rgb(0x00, 0x00, 0x00);
  t.active_tab = rgb(0xfd, 0xf6, 0xe3);
  t.find_highlight = rgb(0xdc, 0xb9, 0x5c);
  t.find_current = rgb(0xcb, 0x4b, 0x16);
  t.error = rgb(0xdc, 0x32, 0x2f);
  t.success = rgb(0x85, 0x99, 0x00);
  Accents acc{{rgb(0x6c, 0x71, 0xc4), rgb(0xcb, 0x4b, 0x16), rgb(0xdc, 0x32, 0x2f), rgb(0xdc, 0x32, 0x2f),
               rgb(0x2a, 0xa1, 0x98), rgb(0x6c, 0x71, 0xc4), rgb(0x26, 0x8b, 0xd2), rgb(0x85, 0x99, 0x00),
               rgb(0xb5, 0x89, 0x00), rgb(0x93, 0xa1, 0xa1)}};
  return with_accents(t, acc, 0.12f);
}

Theme make_solarized_dark() {
  Theme t{};
  t.kind = ThemeKind::SolarizedDark;
  t.page = rgb(0x00, 0x2b, 0x36);
  t.panel = rgb(0x07, 0x36, 0x42);
  t.chrome = rgb(0x04, 0x30, 0x3d);
  t.border = rgb(0x1d, 0x4a, 0x57);
  t.text = rgb(0xa5, 0xb5, 0xb7);
  t.faint = rgb(0x6f, 0x83, 0x8a);
  t.heading = {rgb(0xdc, 0xe3, 0xe3), rgb(0xb5, 0x89, 0x00), rgb(0xb5, 0x89, 0x00), rgb(0x26, 0x8b, 0xd2),
               rgb(0x26, 0x8b, 0xd2), rgb(0x2a, 0xa1, 0x98), rgb(0x93, 0xa1, 0xa1)};
  t.link = rgb(0x4a, 0xa3, 0xe6);
  t.inline_code_bg = rgb(0x07, 0x36, 0x42);
  t.quote_bar = rgb(0x58, 0x6e, 0x75);
  t.rule = rgb(0x1d, 0x4a, 0x57);
  t.marker = rgb(0x83, 0x94, 0x96);
  t.raw = rgb(0x58, 0x6e, 0x75);
  t.comment = rgb(0x78, 0x94, 0x9c);
  t.math_bg = rgb(0x04, 0x30, 0x3d);
  t.code = highlight::Palette::solarized_dark();
  t.code_bg = from_highlight(t.code.background);
  t.code_border = rgb(0x1d, 0x4a, 0x57);
  t.table_border = rgb(0x28, 0x5a, 0x66);
  t.table_header_bg = rgb(0x07, 0x36, 0x42);
  t.selection = from_highlight(t.code.selection);
  t.cursor = from_highlight(t.code.cursor);
  t.caret_line = rgb(0x04, 0x30, 0x3d);
  t.scrollbar = rgb(0x58, 0x6e, 0x75);
  t.hover = rgb(0xff, 0xff, 0xff);
  t.active_tab = rgb(0x00, 0x2b, 0x36);
  t.find_highlight = rgb(0x6b, 0x5a, 0x12);
  t.find_current = rgb(0xb5, 0x89, 0x00);
  t.error = rgb(0xf4, 0x70, 0x67);
  t.success = rgb(0x85, 0x99, 0x00);
  Accents acc{{rgb(0x6c, 0x71, 0xc4), rgb(0xcb, 0x4b, 0x16), rgb(0xdc, 0x32, 0x2f), rgb(0xdc, 0x32, 0x2f),
               rgb(0x2a, 0xa1, 0x98), rgb(0x6c, 0x71, 0xc4), rgb(0x26, 0x8b, 0xd2), rgb(0x85, 0x99, 0x00),
               rgb(0xb5, 0x89, 0x00), rgb(0x93, 0xa1, 0xa1)}};
  return with_accents(t, acc, 0.18f);
}

bool is_code_only_key(const std::string& key) {
  static const char* keys[] = {"plain", "comment", "preproc", "string", "char", "number", "keyword", "type",
                               "function", "constant", "variable", "operator", "punctuation"};
  for (const char* k : keys) {
    if (key == k) return true;
  }
  return false;
}

}  // namespace

Theme Theme::preset(ThemeKind kind) {
  switch (kind) {
    case ThemeKind::Dark: return make_dark();
    case ThemeKind::Sepia: return make_sepia();
    case ThemeKind::SolarizedLight: return make_solarized_light();
    case ThemeKind::SolarizedDark: return make_solarized_dark();
    case ThemeKind::System:
    case ThemeKind::Light: return make_light();
  }
  return make_light();
}

std::string Theme::apply(const std::string& raw_key, const std::string& value) {
  std::string key = raw_key;
  while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) key.erase(key.begin());
  while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
  if (is_code_only_key(key)) {
    std::string err;
    if (!code.apply(key, value, &err)) return err.empty() ? "unknown colour \"" + key + "\"" : err;
    return {};
  }
  auto parsed = highlight::parse_hex(value);
  if (!parsed) return "\"" + value + "\" is not #rrggbb";
  Rgba color = from_highlight(*parsed);
  Rgba* slot = nullptr;
  if (key == "page") slot = &page;
  else if (key == "panel") slot = &panel;
  else if (key == "chrome") slot = &chrome;
  else if (key == "border") slot = &border;
  else if (key == "text" || key == "foreground") slot = &text;
  else if (key == "faint") slot = &faint;
  else if (key == "link") slot = &link;
  else if (key == "inline_code_bg") slot = &inline_code_bg;
  else if (key == "quote_bar") slot = &quote_bar;
  else if (key == "rule") slot = &rule;
  else if (key == "marker") slot = &marker;
  else if (key == "raw") slot = &raw;
  else if (key == "comment") slot = &comment;
  else if (key == "math_bg") slot = &math_bg;
  else if (key == "code_bg" || key == "background") slot = &code_bg;
  else if (key == "code_border") slot = &code_border;
  else if (key == "table_border") slot = &table_border;
  else if (key == "table_header_bg") slot = &table_header_bg;
  else if (key == "caret_line") slot = &caret_line;
  else if (key == "scrollbar") slot = &scrollbar;
  else if (key == "hover") slot = &hover;
  else if (key == "active_tab") slot = &active_tab;
  else if (key == "find_highlight") slot = &find_highlight;
  else if (key == "find_current") slot = &find_current;
  else if (key == "error") slot = &error;
  else if (key == "success") slot = &success;
  else if (key == "selection") slot = &selection;
  else if (key == "cursor") slot = &cursor;
  else if (key == "title") slot = &heading[0];
  else if (key == "heading1") slot = &heading[1];
  else if (key == "heading2") slot = &heading[2];
  else if (key == "heading3") slot = &heading[3];
  else if (key == "heading4") slot = &heading[4];
  else if (key == "heading5") slot = &heading[5];
  else if (key == "heading6") slot = &heading[6];
  else return "unknown colour \"" + key + "\"";
  *slot = color;
  if (key == "page") code.background = to_highlight(color);
  if (key == "background") page = color;
  return {};
}

Theme Theme::build(ThemeKind kind, const std::map<std::string, std::string>& overrides,
                   std::vector<std::string>* rejected) {
  Theme t = Theme::preset(kind);
  for (const auto& [k, v] : overrides) {
    std::string err = t.apply(k, v);
    if (!err.empty() && rejected) rejected->push_back(k);
  }
  return t;
}

Rgba Theme::token(highlight::Token tok) const { return from_highlight(code.get(tok)); }

Rgba Theme::hover_overlay(uint8_t alpha) const { return rgba(hover.r, hover.g, hover.b, alpha); }

}  // namespace macabea::app
