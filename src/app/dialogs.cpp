// Themed controls, modal dialogs and native file pickers for the FLTK shell.

#include "app/dialogs.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Spinner.H>
#include <FL/Fl_Window.H>

#include "app/fonts.h"
#include "app/gfx.h"
#include "app/shell.h"
#include "app/util.h"
#include "core/model.h"

namespace macabea::app {

namespace {

// ---- layout constants ------------------------------------------------------

constexpr int kPadX = 20;          // panel inner horizontal padding
constexpr int kPadBottom = 16;     // space under the buttons
constexpr int kBodyOffset = 50;    // body top, relative to the panel top
constexpr int kTitleSep = 38;      // separator y, relative to the panel top
constexpr int kBtnH = 30;
constexpr int kBtnGap = 8;
constexpr int kFieldH = 28;
constexpr int kDialogW = 420;      // 380 px of content

constexpr float kTitlePx = 16.0f;
constexpr float kMsgPx = 14.0f;
constexpr float kLabelPx = 13.0f;
constexpr int kMsgLineH = 21;
constexpr int kHintLineH = 18;
constexpr int kErrorLineH = 19;

constexpr int kPrefRowCount = 15;
constexpr int kPrefRowH = 28;
constexpr int kPrefRowGap = 8;
constexpr int kPrefContentH = kPrefRowCount * kPrefRowH + (kPrefRowCount - 1) * kPrefRowGap;
constexpr int kPrefMaxScroll = 540;

// "Macabéa" as UTF-8 bytes (kept out of the source encoding).
constexpr char kAppTitle[] = "Macab\xC3\xA9" "a";
constexpr char kEmDash[] = " \xE2\x80\x94 ";

// ---- small text helpers ----------------------------------------------------

char ascii_lower_char(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }

bool equals_ci(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (ascii_lower_char(a[i]) != ascii_lower_char(b[i])) return false;
  }
  return true;
}

std::string_view trim_sv(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return s.substr(a, b - a);
}

std::string trim_str(std::string_view s) { return std::string(trim_sv(s)); }

size_t utf8_step(const std::string& s, size_t i) {
  const unsigned char c = static_cast<unsigned char>(s[i]);
  size_t n = 1;
  if ((c & 0xE0) == 0xC0) n = 2;
  else if ((c & 0xF0) == 0xE0) n = 3;
  else if ((c & 0xF8) == 0xF0) n = 4;
  if (i + n > s.size()) n = 1;
  return n;
}

// Greedy word wrap with UTF-8 awareness; "\n" forces a line break and overlong
// words are broken at character boundaries.
std::vector<std::string> wrap_lines(const std::string& text, float max_w, FontFace face, float px) {
  std::vector<std::string> out;
  if (text.empty()) return out;
  const float limit = std::max(8.0f, max_w);
  size_t pos = 0;
  for (;;) {
    const size_t nl = text.find('\n', pos);
    std::string para = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    if (!para.empty() && para.back() == '\r') para.pop_back();
    if (para.empty()) {
      out.emplace_back();
    } else {
      size_t start = 0;
      while (start < para.size()) {
        size_t i = start;
        size_t last_space = std::string::npos;
        float w = 0.0f;
        while (i < para.size()) {
          const size_t n = utf8_step(para, i);
          const float cw = gfx::text_width(std::string_view(para).substr(i, n), face, px);
          if (w + cw > limit && i > start) break;
          w += cw;
          const bool space = (n == 1 && para[i] == ' ');
          i += n;
          if (space) last_space = i;
        }
        size_t end = i;
        if (i < para.size() && last_space != std::string::npos && last_space > start) end = last_space;
        std::string line = para.substr(start, end - start);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
        out.push_back(std::move(line));
        start = end;
        while (start < para.size() && (para[start] == ' ' || para[start] == '\t')) ++start;
      }
    }
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  if (out.empty()) out.emplace_back();
  return out;
}

// Vertical centring of text drawn with gfx::text in a box of height 'height'.
float baseline_in(float top, float height, FontFace face, float px) {
  float asc = Fonts::inst().ascent(face, px);
  float desc = Fonts::inst().descent(face, px);
  if (!(asc > 0.0f) || desc < 0.0f || asc + desc > px * 3.0f) {
    asc = px * 0.80f;
    desc = px * 0.22f;
  }
  return top + (height - (asc + desc)) * 0.5f + asc;
}

Fl_Color fl_color_of(Rgba c) { return fl_rgb_color(c.r, c.g, c.b); }

// The FLTK face used for editable Fl_Input / Fl_Choice text (the interface
// body family, which also carries CJK on Windows).
Fl_Font ui_fltk_font(bool bold = false) {
  const Fonts& fonts = Fonts::inst();
  Fl_Font face = fonts.find_face(fonts.body_family(), bold ? FL_BOLD : 0);
  if (face < 0) face = bold ? FL_HELVETICA_BOLD : FL_HELVETICA;
  return face;
}

int button_width(const std::string& text, bool bold, int font_px = 14, int pad = 16) {
  const float tw = gfx::text_width(text, bold ? FontFace::BodyBold : FontFace::Body, float(font_px));
  return std::max(56, int(std::ceil(tw)) + 2 * pad);
}

void center_panel(int ww, int wh, int pw, int ph, int& px, int& py) {
  px = std::max(0, (ww - pw) / 2);
  py = std::max(0, (wh - ph) / 2);
}

// ---- per-dialog callbacks --------------------------------------------------

Dialog* ancestor_dialog(Fl_Widget* w) {
  for (Fl_Group* g = w ? w->parent() : nullptr; g; g = g->parent()) {
    if (auto* d = dynamic_cast<Dialog*>(g)) return d;
  }
  return nullptr;
}

// ---- static text drawn with gfx -------------------------------------------

class LabelWidget : public Fl_Widget {
 public:
  enum class Role { Text, Faint, Error };

  LabelWidget(const Theme* theme, std::string text, float px, FontFace face, Role role, float line_h)
      : Fl_Widget(0, 0, 10, 10), theme_(theme), text_(std::move(text)), px_(px), face_(face), role_(role), line_h_(line_h) {
    box(FL_NO_BOX);
    labeltype(FL_NO_LABEL);
  }

  void set_text(std::string t) {
    if (t == text_) return;
    text_ = std::move(t);
    redraw();
  }
  const std::string& text() const { return text_; }

  float single_width() const {
    float w = 0.0f;
    size_t pos = 0;
    for (;;) {
      const size_t nl = text_.find('\n', pos);
      const size_t len = (nl == std::string::npos ? text_.size() : nl) - pos;
      w = std::max(w, gfx::text_width(std::string_view(text_).substr(pos, len), face_, px_));
      if (nl == std::string::npos) break;
      pos = nl + 1;
    }
    return w;
  }

  int height_for_width(int width) const {
    if (text_.empty()) return 0;
    const auto lines = wrap_lines(text_, float(std::max(1, width)), face_, px_);
    return int(std::lround(lines.size() * line_h_));
  }

  Rgba color(const Theme& th) const {
    switch (role_) {
      case Role::Faint: return th.faint;
      case Role::Error: return th.error;
      case Role::Text:
      default: return th.text;
    }
  }

  void draw() override {
    if (!theme_ || text_.empty() || w() <= 0 || h() <= 0) return;
    gfx::set_origin(float(x()), float(y()));
    gfx::push_clip(0.0f, 0.0f, float(w()), float(h()));
    gfx::set_backing(theme_->panel);
    const auto lines = wrap_lines(text_, float(w()), face_, px_);
    const float base = baseline_in(0.0f, line_h_, face_, px_);
    const Rgba c = color(*theme_);
    for (size_t i = 0; i < lines.size(); ++i) {
      if (lines[i].empty()) continue;
      const float y = base + float(i) * line_h_;
      if (y - line_h_ >= float(h())) break;
      gfx::text(0.0f, y, lines[i], face_, px_, c);
    }
    gfx::pop_clip();
    gfx::set_origin(0.0f, 0.0f);
  }

 private:
  const Theme* theme_;
  std::string text_;
  float px_;
  FontFace face_;
  Role role_;
  float line_h_;
};

// The n-th direct child of 'g' that is a LabelWidget / FlatButton (children
// are searched in creation order).
LabelWidget* label_at(Fl_Group* g, int n) {
  int k = 0;
  for (int i = 0; i < g->children(); ++i) {
    if (auto* l = dynamic_cast<LabelWidget*>(g->child(i))) {
      if (k == n) return l;
      ++k;
    }
  }
  return nullptr;
}

FlatButton* button_at(Fl_Group* g, int n) {
  int k = 0;
  for (int i = 0; i < g->children(); ++i) {
    if (auto* b = dynamic_cast<FlatButton*>(g->child(i))) {
      if (k == n) return b;
      ++k;
    }
  }
  return nullptr;
}

// A KeyInput that reports edits (typing, paste, cut...) through on_change.
class EditInput : public KeyInput {
 public:
  using KeyInput::KeyInput;
  std::function<void()> on_change;

  int handle(int event) override {
    const std::string before = value() ? value() : "";
    const int r = KeyInput::handle(event);
    const std::string after = value() ? value() : "";
    if (after != before && on_change) on_change();
    return r;
  }
};

// Fl_Choice that lets Escape / Enter reach the enclosing dialog.
class ChoiceEx : public Fl_Choice {
 public:
  ChoiceEx(int x, int y, int w, int h, const Theme* theme) : Fl_Choice(x, y, w, h), theme_(theme) {
    box(FL_FLAT_BOX);
    color(fl_color_of(field_background(*theme)));
    textcolor(fl_color_of(theme->text));
    textfont(ui_fltk_font(false));
    textsize(13);
    labeltype(FL_NO_LABEL);
  }

  int handle(int event) override {
    if (event == FL_KEYDOWN) {
      const int key = Fl::event_key();
      if (key == FL_Escape || key == FL_Enter || key == FL_KP_Enter) {
        if (Dialog* d = ancestor_dialog(this)) return d->handle(event);
      }
    }
    return Fl_Choice::handle(event);
  }

 private:
  const Theme* theme_;
};

struct FontLink {
  Fl_Choice* choice = nullptr;
  KeyInput* input = nullptr;
};

void font_choice_cb(Fl_Widget* w, void* v) {
  auto* link = static_cast<FontLink*>(v);
  if (!link || !link->input) return;
  auto* choice = static_cast<Fl_Choice*>(w);
  const char* picked = choice->text();
  if (picked && *picked) link->input->value(picked);
}

// ---- number formatting / parsing ------------------------------------------

std::string fmt_fixed(float v, int decimals) {
  char buf[48];
  std::snprintf(buf, sizeof(buf), "%.*f", decimals, double(v));
  return std::string(buf);
}

// Whole numbers without a decimal point; others with up to two decimals.
std::string fmt_number(float v) {
  if (std::fabs(v - std::round(v)) < 0.005f) return std::to_string(int(std::lround(v)));
  std::string s = fmt_fixed(v, 2);
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

bool parse_float_text(const std::string& raw, float* out) {
  std::string s = trim_str(raw);
  if (s.empty()) return false;
  for (char& c : s) {
    if (c == ',') c = '.';
  }
  errno = 0;
  char* end = nullptr;
  const float v = std::strtof(s.c_str(), &end);
  if (end == s.c_str() || !end) return false;
  while (*end == ' ' || *end == '\t') ++end;
  if (*end != '\0') return false;
  if (!std::isfinite(v)) return false;
  *out = v;
  return true;
}

bool parse_int_text(const std::string& raw, int* out) {
  const std::string s = trim_str(raw);
  if (s.empty()) return false;
  errno = 0;
  char* end = nullptr;
  const long v = std::strtol(s.c_str(), &end, 10);
  if (end == s.c_str() || !end) return false;
  while (*end == ' ' || *end == '\t') ++end;
  if (*end != '\0') return false;
  *out = int(std::clamp<long>(v, -1000000L, 1000000L));
  return true;
}

// Whether a script needs a font of its own (CJK, Hangul, Thai).
bool needs_own_font(std::string_view text) {
  size_t i = 0;
  while (i < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    uint32_t cp = c;
    size_t n = 1;
    if (c >= 0xF0) { cp = c & 0x07; n = 4; }
    else if (c >= 0xE0) { cp = c & 0x0F; n = 3; }
    else if (c >= 0xC0) { cp = c & 0x1F; n = 2; }
    if (i + n > text.size()) n = 1;
    for (size_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
    i += n;
    if ((cp >= 0x2E80 && cp <= 0x33FF) || (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) ||
        (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFFEF) ||
        (cp >= 0x20000 && cp <= 0x3FFFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0x1100 && cp <= 0x11FF) ||
        (cp >= 0x0E00 && cp <= 0x0E7F)) {
      return true;
    }
  }
  return false;
}

std::optional<std::string> run_native_picker(Fl_Native_File_Chooser& fc) {
  if (fc.show() != 0) return std::nullopt;  // -1 error, 1 cancel
  const char* name = fc.filename();
  if (!name || !*name) return std::nullopt;
  return std::string(name);
}

}  // namespace

// ===========================================================================
// Themed controls
// ===========================================================================

Rgba field_background(const Theme& theme) { return blend(theme.text, theme.page, 0.05f); }

Rgba contrast_text(Rgba background) {
  auto lin = [](uint8_t v) {
    const double c = double(v) / 255.0;
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
  };
  const double luminance = 0.2126 * lin(background.r) + 0.7152 * lin(background.g) + 0.0722 * lin(background.b);
  if (luminance > 0.45) return rgb(0x18, 0x1a, 0x1f);
  return rgb(0xff, 0xff, 0xff);
}

// ---- FlatButton ------------------------------------------------------------

FlatButton::FlatButton(int x, int y, int w, int h, const Theme* theme, std::string text)
    : Fl_Button(x, y, w, h), theme_(theme), text_(std::move(text)) {
  box(FL_NO_BOX);
  labeltype(FL_NO_LABEL);
}

void FlatButton::set_text(std::string t) {
  text_ = std::move(t);
  redraw();
}

void FlatButton::cb(Fl_Widget* w, void*) {
  auto* self = static_cast<FlatButton*>(w);
  if (self && self->on_click) self->on_click();
}

void FlatButton::draw() {
  const Theme* th = theme_;
  if (!th) {
    Fl_Button::draw();
    return;
  }
  const float ww = float(w());
  const float hh = float(h());
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0.0f, 0.0f, ww, hh);

  const Rgba base = th->panel;
  gfx::set_backing(base);
  const bool enabled = active() != 0;
  const bool hovered = enabled && !pressed_ && Fl::belowmouse() == this;
  const bool down = enabled && pressed_ && Fl::event_inside(this) != 0;
  const bool focused = enabled && Fl::focus() == this;

  Rgba fill, border, fg;
  constexpr float rad = 5.0f;
  if (!enabled) {
    fill = blend(th->text, base, 0.03f);
    border = blend(th->border, base, 0.55f);
    fg = th->faint;
  } else if (primary_) {
    const Rgba link = th->link;
    fill = link;
    if (hovered) fill = blend(th->hover, link, 0.10f);
    if (down) fill = blend(th->hover, link, 0.22f);
    border = blend(th->text, link, 0.18f);
    fg = contrast_text(link);
  } else if (selected_) {
    const Rgba sel = gfx::blend_over(th->selection, base);
    fill = sel;
    if (hovered) fill = blend(th->hover, sel, 0.08f);
    if (down) fill = blend(th->hover, sel, 0.18f);
    border = th->link;
    fg = contrast_text(sel);
  } else {
    fill = blend(th->text, base, 0.055f);
    border = th->border;
    fg = th->text;
    if (hovered) fill = blend(th->hover, base, 0.13f);
    if (down) fill = blend(th->hover, base, 0.22f);
  }

  gfx::fill_rounded(0.0f, 0.0f, ww, hh, rad, fill);
  gfx::stroke_rounded(0.5f, 0.5f, ww - 1.0f, hh - 1.0f, rad, border, 1.0f);
  if (focused) {
    const Rgba ring = primary_ ? contrast_text(th->link) : th->link;
    gfx::stroke_rounded(2.0f, 2.0f, ww - 4.0f, hh - 4.0f, std::max(1.0f, rad - 1.0f), ring, 1.0f);
  }

  const FontFace face = primary_ ? FontFace::BodyBold : FontFace::Body;
  const float px = float(font_px_ > 0 ? font_px_ : 14);
  const float tw = gfx::text_width(text_, face, px);
  float tx = align_left_ ? float(std::max(pad_x_, 2)) : std::floor((ww - tw) * 0.5f);
  if (tx < 2.0f) tx = 2.0f;
  const float ty = baseline_in(0.0f, hh, face, px) + (down ? 1.0f : 0.0f);
  gfx::push_clip(2.0f, 0.0f, std::max(0.0f, ww - 4.0f), hh);
  gfx::text(tx, ty, text_, face, px, fg);
  gfx::pop_clip();

  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);
}

int FlatButton::handle(int event) {
  switch (event) {
    case FL_ENTER:
      redraw();
      return 1;
    case FL_LEAVE:
      if (pressed_) pressed_ = false;
      redraw();
      return 1;
    case FL_PUSH:
      if (Fl::event_button() != FL_LEFT_MOUSE) return 0;
      if (!active()) return 1;
      take_focus();
      pressed_ = true;
      redraw();
      return 1;
    case FL_DRAG:
      if (pressed_) {
        redraw();
        return 1;
      }
      return 0;
    case FL_RELEASE:
      if (Fl::event_button() == FL_LEFT_MOUSE && pressed_) {
        pressed_ = false;
        const bool inside = Fl::event_inside(this) != 0;
        redraw();
        if (inside && active()) {
          Fl_Callback* cb_fn = callback();
          if (cb_fn) do_callback();
          if (on_click && cb_fn != &FlatButton::cb) on_click();
        }
        return 1;
      }
      pressed_ = false;
      return 0;
    case FL_FOCUS:
    case FL_UNFOCUS:
      redraw();
      return 1;
    case FL_KEYDOWN: {
      const int key = Fl::event_key();
      if (key == ' ') {
        if (active()) {
          Fl_Callback* cb_fn = callback();
          if (cb_fn) do_callback();
          if (on_click && cb_fn != &FlatButton::cb) on_click();
        }
        return 1;
      }
      if (key == FL_Enter || key == FL_KP_Enter || key == FL_Escape) {
        // Enter runs the dialog's default action, Escape cancels it.
        if (Dialog* d = ancestor_dialog(this)) return d->handle(event);
        return 0;
      }
      return 0;
    }
    default:
      return 0;
  }
}

// ---- FlatToggle ------------------------------------------------------------

FlatToggle::FlatToggle(int x, int y, int w, int h, const Theme* theme, std::string text)
    : Fl_Button(x, y, w, h), theme_(theme), text_(std::move(text)) {
  box(FL_NO_BOX);
  labeltype(FL_NO_LABEL);
  // dialogs.h declares no handle() override for FlatToggle; FLTK's own
  // toggle-button handling flips value() on a click and runs the callback.
  type(FL_TOGGLE_BUTTON);
}

void FlatToggle::set_text(std::string t) {
  text_ = std::move(t);
  redraw();
}

void FlatToggle::cb(Fl_Widget* w, void*) {
  if (w) w->redraw();
}

void FlatToggle::draw() {
  const Theme* th = theme_;
  if (!th) {
    Fl_Button::draw();
    return;
  }
  const float ww = float(w());
  const float hh = float(h());
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0.0f, 0.0f, ww, hh);
  gfx::set_backing(th->panel);
  const bool enabled = active() != 0;
  const bool hovered = enabled && Fl::belowmouse() == this;
  if (hovered) gfx::fill_rounded(0.0f, 0.0f, ww, hh, 4.0f, blend(th->hover, th->panel, 0.08f));

  const float box_sz = 15.0f;
  const float bx = 2.0f;
  const float by = std::floor((hh - box_sz) * 0.5f);
  const bool on = value() != 0;
  Rgba border = on ? th->link : th->border;
  if (!enabled) border = blend(th->border, th->panel, 0.5f);
  gfx::fill_rounded(bx, by, box_sz, box_sz, 3.0f, field_background(*th));
  gfx::stroke_rounded(bx + 0.5f, by + 0.5f, box_sz - 1.0f, box_sz - 1.0f, 3.0f, border, 1.0f);
  if (on) {
    gfx::fill_rounded(bx, by, box_sz, box_sz, 3.0f, enabled ? th->link : blend(th->link, th->panel, 0.5f));
    const Rgba mark = enabled ? contrast_text(th->link) : blend(contrast_text(th->link), th->link, 0.5f);
    const float cx = bx + box_sz * 0.5f;
    const float cy = by + box_sz * 0.5f;
    gfx::polyline({{cx - 3.6f, cy + 0.2f}, {cx - 1.0f, cy + 2.8f}, {cx + 3.8f, cy - 2.6f}}, mark, 2.0f);
  }
  if (enabled && Fl::focus() == this) {
    gfx::stroke_rounded(bx - 1.5f, by - 1.5f, box_sz + 3.0f, box_sz + 3.0f, 4.0f, th->link, 1.0f);
  }

  const float px = 13.0f;
  const float tx = bx + box_sz + 8.0f;
  const float base = baseline_in(0.0f, hh, FontFace::Body, px);
  gfx::push_clip(tx, 0.0f, std::max(0.0f, ww - tx - 2.0f), hh);
  gfx::text(tx, base, text_, FontFace::Body, px, enabled ? th->text : th->faint);
  gfx::pop_clip();

  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);
}

// ---- KeyInput / KeyMultiInput ---------------------------------------------

KeyInput::KeyInput(int x, int y, int w, int h, const Theme* theme) : Fl_Input(x, y, w, h), theme_(theme) {
  box(FL_NO_BOX);
  labeltype(FL_NO_LABEL);
  if (theme_) {
    style_for(*theme_, 13);
  } else {
    textfont(ui_fltk_font(false));
    textsize(13);
  }
}

void KeyInput::style_for(const Theme& theme, int font_px) {
  const int px = std::max(1, font_px);
  textfont(ui_fltk_font(false));
  textsize(px);
  textcolor(fl_color_of(theme.text));
  const Rgba field = field_background(theme);
  color(fl_color_of(field));
  selection_color(fl_color_of(gfx::blend_over(theme.selection, field)));
  cursor_color(fl_color_of(theme.cursor));
  box(FL_NO_BOX);
  labeltype(FL_NO_LABEL);
  redraw();
}

void KeyInput::draw() {
  const Theme* th = theme_;
  if (!th) {
    Fl_Input::draw();
    return;
  }
  const float ww = float(w());
  const float hh = float(h());
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0.0f, 0.0f, ww, hh);
  gfx::set_backing(th->panel);
  const bool focused = Fl::focus() == this;
  const bool enabled = active() != 0;
  const Rgba bg = field_background(*th);
  Rgba border = focused ? th->link : th->border;
  if (!enabled) border = blend(th->border, bg, 0.5f);
  gfx::fill_rounded(0.0f, 0.0f, ww, hh, float(radius_), bg);
  gfx::stroke_rounded(0.5f, 0.5f, ww - 1.0f, hh - 1.0f, float(radius_), border, focused ? 1.5f : 1.0f);

  const char* v = value();
  if (!hint_.empty() && (v == nullptr || v[0] == '\0')) {
    const float px = float(textsize());
    const float base = baseline_in(0.0f, hh, FontFace::Body, px);
    gfx::push_clip(float(pad_ + 1), 0.0f, std::max(0.0f, ww - 2.0f * float(pad_ + 1)), hh);
    gfx::text(float(pad_ + 2), base, hint_, FontFace::Body, px, th->faint);
    gfx::pop_clip();
  }
  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);

  // Editable text, selection and caret are drawn by FLTK inside the padded
  // area (the widget's own box is FL_NO_BOX, so nothing else is painted).
  const int tx = x() + pad_ + 1;
  const int tw = std::max(1, w() - 2 * (pad_ + 1));
  drawtext(tx, y(), tw, h());
}

int KeyInput::handle(int event) {
  if (event == FL_KEYDOWN) {
    const int key = Fl::event_key();
    if (on_keydown && on_keydown(key)) return 1;
  }
  const int r = Fl_Input::handle(event);
  if (r) redraw();
  return r;
}

KeyMultiInput::KeyMultiInput(int x, int y, int w, int h, const Theme* theme)
    : Fl_Multiline_Input(x, y, w, h), theme_(theme) {
  box(FL_NO_BOX);
  labeltype(FL_NO_LABEL);
  if (theme_) {
    style_for(*theme_, 13);
  } else {
    textfont(ui_fltk_font(false));
    textsize(13);
  }
}

void KeyMultiInput::style_for(const Theme& theme, int font_px) {
  const int px = std::max(1, font_px);
  textfont(ui_fltk_font(false));
  textsize(px);
  textcolor(fl_color_of(theme.text));
  const Rgba field = field_background(theme);
  color(fl_color_of(field));
  selection_color(fl_color_of(gfx::blend_over(theme.selection, field)));
  cursor_color(fl_color_of(theme.cursor));
  box(FL_NO_BOX);
  labeltype(FL_NO_LABEL);
  redraw();
}

void KeyMultiInput::draw() {
  const Theme* th = theme_;
  if (!th) {
    Fl_Multiline_Input::draw();
    return;
  }
  const float ww = float(w());
  const float hh = float(h());
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0.0f, 0.0f, ww, hh);
  gfx::set_backing(th->panel);
  const bool focused = Fl::focus() == this;
  const bool enabled = active() != 0;
  const Rgba bg = field_background(*th);
  Rgba border = focused ? th->link : th->border;
  if (!enabled) border = blend(th->border, bg, 0.5f);
  gfx::fill_rounded(0.0f, 0.0f, ww, hh, float(radius_), bg);
  gfx::stroke_rounded(0.5f, 0.5f, ww - 1.0f, hh - 1.0f, float(radius_), border, focused ? 1.5f : 1.0f);

  constexpr int pad = 4;
  const char* v = value();
  if (!hint_.empty() && (v == nullptr || v[0] == '\0')) {
    const float px = float(textsize());
    const float line_h = px * 1.4f;
    const float base = baseline_in(float(pad), line_h, FontFace::Body, px);
    gfx::push_clip(float(pad), 0.0f, std::max(0.0f, ww - 2.0f * float(pad)), hh);
    gfx::text(float(pad), base, hint_, FontFace::Body, px, th->faint);
    gfx::pop_clip();
  }
  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);

  drawtext(x() + pad, y() + pad, std::max(1, w() - 2 * pad), std::max(1, h() - 2 * pad));
}

int KeyMultiInput::handle(int event) {
  if (event == FL_KEYDOWN) {
    const int key = Fl::event_key();
    if (on_keydown && on_keydown(key)) return 1;
  }
  const int r = Fl_Multiline_Input::handle(event);
  if (r) redraw();
  return r;
}

// ===========================================================================
// Native file pickers
// ===========================================================================

std::optional<std::string> pick_open_path() {
  Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
  fc.title(kAppTitle);
  fc.filter("Documents\t*.md;*.markdown;*.rst;*.rest;*.scrbl;*.adoc;*.asciidoc\nAll files\t*\n");
  return run_native_picker(fc);
}

std::optional<std::string> pick_folder() {
  Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_DIRECTORY);
  fc.title(kAppTitle);
  return run_native_picker(fc);
}

std::optional<std::string> pick_save_path(const std::string& current_path, core::DocLang lang) {
  Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
  fc.title(kAppTitle);
  fc.options(Fl_Native_File_Chooser::SAVEAS_CONFIRM | Fl_Native_File_Chooser::USE_FILTER_EXT);
  const std::string dir = current_path.empty() ? std::string() : dir_name(current_path);
  if (!dir.empty()) fc.directory(dir.c_str());
  std::string stem = "Untitled";
  if (!current_path.empty()) {
    std::string base = base_name(current_path);
    const size_t dot = base.rfind('.');
    if (dot != std::string::npos && dot > 0) base.resize(dot);
    if (!base.empty()) stem = base;
  }
  const std::string ext = core::lang::extension(lang);
  const std::string preset = stem + "." + ext;
  fc.preset_file(preset.c_str());
  const std::string filter = "Documents\t*." + ext + "\n";
  fc.filter(filter.c_str());
  return run_native_picker(fc);
}

std::optional<std::string> pick_image_path() {
  Fl_Native_File_Chooser fc(Fl_Native_File_Chooser::BROWSE_FILE);
  fc.title(kAppTitle);
  fc.filter("Images\t*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp;*.svg\nAll files\t*\n");
  return run_native_picker(fc);
}

// ===========================================================================
// Interface language / preference labels
// ===========================================================================

std::vector<std::pair<std::string, std::string>> language_list() {
  std::vector<std::pair<std::string, std::string>> out;
  for (i18n::Lang lang : i18n::ALL_LANGS) {
    const std::string native = i18n::lang_native_name(lang);
    std::string display;
    if (needs_own_font(native)) {
      display = std::string(i18n::lang_english_name(lang)) + kEmDash + native;
    } else {
      display = native;
    }
    out.emplace_back(i18n::lang_code(lang), std::move(display));
  }
  return out;
}

i18n::Msg theme_msg(ThemeKind kind) {
  switch (kind) {
    case ThemeKind::System: return i18n::Msg::ThemeSystem;
    case ThemeKind::Light: return i18n::Msg::ThemeLight;
    case ThemeKind::Dark: return i18n::Msg::ThemeDark;
    case ThemeKind::Sepia: return i18n::Msg::ThemeSepia;
    case ThemeKind::SolarizedLight: return i18n::Msg::ThemeSolarizedLight;
    case ThemeKind::SolarizedDark: return i18n::Msg::ThemeSolarizedDark;
  }
  return i18n::Msg::ThemeLight;
}

i18n::Msg autosave_msg(uint64_t seconds) {
  switch (seconds) {
    case 60: return i18n::Msg::Autosave1Min;
    case 300: return i18n::Msg::Autosave5Min;
    case 600: return i18n::Msg::Autosave10Min;
    default: return i18n::Msg::AutosaveOff;
  }
}

i18n::Msg paste_msg(const std::string& behaviour) {
  if (behaviour == "reference") return i18n::Msg::PasteReference;
  return i18n::Msg::PasteCopy;
}

// ===========================================================================
// Dialog base
// ===========================================================================

namespace {

// ---- native dialog helpers -------------------------------------------------

constexpr int kDlgPad = 20;        // horizontal inner padding
constexpr int kDlgPadTop = 18;     // top inner padding
constexpr int kDlgPadBottom = 16;  // bottom inner padding
constexpr int kDlgGap = 12;        // between content and the button row
constexpr int kDlgBtnH = 30;
constexpr int kDlgBtnGap = 8;
constexpr int kDlgBtnMinW = 76;
constexpr int kDlgFieldH = 28;
constexpr int kDlgPx = 13;
constexpr int kDlgTitlePx = 15;
constexpr int kDlgLineH = 20;      // wrapped text line height
constexpr int kDlgErrLines = 2;    // error lines reserved in InsertImageDialog
constexpr int kDlgErrH = kDlgErrLines * 18;

// The system interface face for native controls. Bold falls back to the
// regular face when the body family has no bold face.
Fl_Font ui_font(bool bold = false) {
  const Fonts& fonts = Fonts::inst();
  Fl_Font f = fonts.find_face(fonts.body_family(), bold ? FL_BOLD : 0);
  if (f < 0) f = fonts.find_face(fonts.body_family(), 0);
  if (f < 0) f = FL_HELVETICA;
  return f;
}

int ui_text_width(const std::string& text, bool bold = false, int px = kDlgPx) {
  if (text.empty()) return 0;
  fl_font(ui_font(bold), px);
  return int(std::ceil(fl_width(text.c_str())));
}

// Wraps text with the editor's wrap_lines() (UTF-8 aware, same measure as
// before) leaving a few pixels for the Fl_Box inner margin.
std::string wrap_label_text(const std::string& text, int box_w, int* height_out = nullptr) {
  const float max_w = float(std::max(8, box_w - 8));
  const std::vector<std::string> lines = wrap_lines(text, max_w, FontFace::Body, float(kDlgPx));
  if (height_out) *height_out = std::max(1, int(lines.size())) * kDlgLineH;
  std::string joined;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i) joined += '\n';
    joined += lines[i];
  }
  return joined;
}

int wrapped_text_height(const std::string& text, int box_w) {
  const float max_w = float(std::max(8, box_w - 8));
  const std::vector<std::string> lines = wrap_lines(text, max_w, FontFace::Body, float(kDlgPx));
  return std::max(1, int(lines.size())) * kDlgLineH;
}

// An Fl_Input that paints a faint hint inside the field while it is empty.
// The font-family fields in Preferences use it: an empty value means "use the
// system default", and a tooltip alone left the box looking broken.
class HintInput : public Fl_Input {
 public:
  HintInput(int x, int y, int w, int h, std::string hint, Fl_Color hint_color)
      : Fl_Input(x, y, w, h), hint_(std::move(hint)), hint_color_(hint_color) {}

  void draw() override {
    Fl_Input::draw();
    if ((value() && *value()) || hint_.empty()) return;
    fl_color(hint_color_);
    fl_font(textfont(), textsize());
    const int bx = x() + Fl::box_dx(box());
    const int by = y() + Fl::box_dy(box());
    const int bw = w() - Fl::box_dw(box());
    const int bh = h() - Fl::box_dh(box());
    fl_push_clip(bx, by, bw, bh);
    fl_draw(hint_.c_str(), bx + 4, by, bw - 8, bh, FL_ALIGN_LEFT | FL_ALIGN_CLIP);
    fl_pop_clip();
  }

 private:
  std::string hint_;
  Fl_Color hint_color_;
};

void style_input(Fl_Input* in, const Theme& th) {
  in->box(FL_FLAT_BOX);
  in->color(fl_color_of(th.page));
  in->textcolor(fl_color_of(th.text));
  in->selection_color(fl_color_of(th.link));
  in->cursor_color(fl_color_of(th.text));
  in->textfont(ui_font(false));
  in->textsize(kDlgPx);
  in->labelfont(ui_font(false));
  in->labelsize(kDlgPx);
  in->labelcolor(fl_color_of(th.text));
  in->labeltype(FL_NO_LABEL);
}

void style_choice(Fl_Choice* c, const Theme& th) {
  c->box(FL_FLAT_BOX);
  c->color(fl_color_of(th.page));
  c->textcolor(fl_color_of(th.text));
  c->selection_color(fl_color_of(th.link));
  c->textfont(ui_font(false));
  c->textsize(kDlgPx);
  c->labelfont(ui_font(false));
  c->labelsize(kDlgPx);
  c->labelcolor(fl_color_of(th.text));
  c->labeltype(FL_NO_LABEL);
}

void style_spinner(Fl_Spinner* s, const Theme& th) {
  s->box(FL_FLAT_BOX);
  s->color(fl_color_of(th.page));
  s->textcolor(fl_color_of(th.text));
  s->selection_color(fl_color_of(th.link));
  s->textfont(ui_font(false));
  s->textsize(kDlgPx);
  // Fl_Spinner's inner input otherwise swallows Enter. With this flag it
  // commits the value and fires the spinner callback, which let the dialog
  // run its default action (see the spinner callbacks in PreferencesDialog).
  if (s->children() > 0) {
    if (auto* inner = dynamic_cast<Fl_Input*>(s->child(0))) {
      inner->when(FL_WHEN_ENTER_KEY_ALWAYS);
      inner->cursor_color(fl_color_of(th.text));
    }
  }
}

void style_button(Fl_Button* b, const Theme& th, bool primary) {
  b->box(FL_FLAT_BOX);
  b->down_box(FL_FLAT_BOX);
  if (primary) {
    b->color(fl_color_of(th.link));
    b->selection_color(fl_color_of(blend(th.hover, th.link, 0.16f)));
    b->labelcolor(fl_color_of(contrast_text(th.link)));
  } else {
    b->color(fl_color_of(th.page));
    b->selection_color(fl_color_of(blend(th.hover, th.page, 0.12f)));
    b->labelcolor(fl_color_of(th.text));
  }
  b->labelfont(ui_font(primary));
  b->labelsize(kDlgPx);
}

int button_width_for(const std::string& text, bool primary) {
  return std::max(kDlgBtnMinW, ui_text_width(text, primary) + 28);
}

Fl_Button* make_button(int x, int y, int w, int h, const std::string& text, const Theme& th, bool primary) {
  Fl_Button* b = new Fl_Button(x, y, w, h, nullptr);
  b->copy_label(text.c_str());
  style_button(b, th, primary);
  return b;
}

Fl_Box* make_label_box(int x, int y, int w, int h, const std::string& text, const Theme& th, Rgba color,
                       bool bold = false, int px = kDlgPx, bool top_align = false) {
  Fl_Box* b = new Fl_Box(x, y, w, h, nullptr);
  b->box(FL_FLAT_BOX);
  b->color(fl_color_of(th.panel));
  b->copy_label(text.c_str());
  b->labelcolor(fl_color_of(color));
  if (top_align) {
    b->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_TOP);
  } else {
    b->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
  }
  b->labelfont(ui_font(bold));
  b->labelsize(px);
  return b;
}

// Creates and themes a native Fl_Spinner. 'integral' selects the integer
// representation (tab width); otherwise the floating point one is used with
// the given printf format (e.g. "%g" or "%.2f").
Fl_Spinner* make_spinner(int x, int y, int w, int h, const Theme& th, bool integral, const char* fmt,
                         double lo, double hi, double step, double value) {
  Fl_Spinner* s = new Fl_Spinner(x, y, w, h);
  if (!integral) {
    s->type(1);
    if (fmt) s->format(fmt);
  }
  s->range(lo, hi);
  s->step(step);
  s->wrap(0);
  s->value(std::clamp(value, lo, hi));
  style_spinner(s, th);
  return s;
}

}  // namespace

Dialog::Dialog(App& app, int w, int h, const char* title) : Fl_Window(w, h, title), app_(app) {
  box(FL_FLAT_BOX);
  color(fl_color_of(app.theme().panel));
  // FLTK 1.4 delivers the window-manager close request (FL_REASON_CLOSED) and
  // unconsumed Escape (FL_REASON_CANCELLED) to the window callback instead of
  // handle(FL_CLOSE); route both to cancel().
  callback([](Fl_Widget*, void* v) { static_cast<Dialog*>(v)->cancel(); }, this);
  begin();
}

Dialog::~Dialog() = default;

void Dialog::cancel() { request_close(); }

void Dialog::default_action() {}

int Dialog::handle(int event) {
  switch (event) {
    case FL_CLOSE:
      cancel();
      return 1;
    case FL_KEYBOARD:
    case FL_SHORTCUT: {
      const int key = Fl::event_key();
      if (key == FL_Escape) {
        cancel();
        return 1;
      }
      if (key == FL_Enter || key == FL_KP_Enter) {
        // Keep Enter for newlines if a multiline editor ever takes focus.
        if (dynamic_cast<Fl_Multiline_Input*>(Fl::focus()) != nullptr) return 0;
        default_action();
        return 1;
      }
      break;
    }
    default:
      break;
  }
  return Fl_Window::handle(event);
}

void Dialog::request_close() {
  if (closing_) return;
  closing_ = true;
  app_.dialog_closed(this);
}

// ===========================================================================
// SaveChangesDialog
// ===========================================================================

namespace {

constexpr int kSaveW = 420;

std::string save_changes_message(const App& app, const std::string& name, bool for_image) {
  if (for_image) return std::string(app.t(i18n::Msg::SaveFirstForImages));
  return app.tf(i18n::Msg::SaveChanges, {name});
}

int save_changes_height(const App& app, const std::string& name, bool for_image) {
  const std::string msg = save_changes_message(app, name, for_image);
  return kDlgPadTop + wrapped_text_height(msg, kSaveW - 2 * kDlgPad) + kDlgGap + kDlgBtnH + kDlgPadBottom;
}

}  // namespace

SaveChangesDialog::SaveChangesDialog(App& app, int w, int h, std::string name, bool for_image,
                                     std::function<void(int)> done)
    : Dialog(app, kSaveW, save_changes_height(app, name, for_image), kAppTitle),
      name_(std::move(name)),
      for_image_(for_image),
      done_(std::move(done)) {
  (void)w;
  (void)h;
  const Theme& th = app_.theme();
  const int cw = kSaveW - 2 * kDlgPad;
  const std::string message = save_changes_message(app_, name_, for_image_);
  int msg_h = kDlgLineH;
  const std::string wrapped = wrap_label_text(message, cw, &msg_h);
  make_label_box(kDlgPad, kDlgPadTop, cw, msg_h, wrapped, th, th.text, false, kDlgPx, true);

  const int y = kDlgPadTop + msg_h + kDlgGap;
  const std::string save_text(app_.t(i18n::Msg::Save));
  const std::string dont_text(for_image_ ? std::string() : std::string(app_.t(i18n::Msg::DontSave)));
  const std::string cancel_text(app_.t(i18n::Msg::Cancel));
  const int save_w = button_width_for(save_text, true);
  const int dont_w = for_image_ ? 0 : button_width_for(dont_text, false);
  const int cancel_w = button_width_for(cancel_text, false);
  const int total = save_w + (for_image_ ? 0 : dont_w + kDlgBtnGap) + kDlgBtnGap + cancel_w;
  int x = kSaveW - kDlgPad - total;

  btn_save_ = make_button(x, y, save_w, kDlgBtnH, save_text, th, true);
  x += save_w + kDlgBtnGap;
  if (!for_image_) {
    btn_dont_ = make_button(x, y, dont_w, kDlgBtnH, dont_text, th, false);
    x += dont_w + kDlgBtnGap;
  }
  btn_cancel_ = make_button(x, y, cancel_w, kDlgBtnH, cancel_text, th, false);
  end();

  btn_save_->callback([](Fl_Widget*, void* v) { static_cast<SaveChangesDialog*>(v)->finish(1); }, this);
  if (btn_dont_) {
    btn_dont_->callback([](Fl_Widget*, void* v) { static_cast<SaveChangesDialog*>(v)->finish(2); }, this);
  }
  btn_cancel_->callback([](Fl_Widget*, void* v) { static_cast<SaveChangesDialog*>(v)->finish(0); }, this);
  btn_save_->take_focus();
}

void SaveChangesDialog::finish(int answer) {
  answer_ = answer;
  std::function<void(int)> done;
  done.swap(done_);
  request_close();
  if (done) done(answer);
}

void SaveChangesDialog::cancel() { finish(0); }

void SaveChangesDialog::default_action() { finish(1); }

// ===========================================================================
// ChangedOnDiskDialog
// ===========================================================================

namespace {

constexpr int kChangedW = 420;

int changed_on_disk_height(const App& app, const std::string& name) {
  const std::string msg = app.tf(i18n::Msg::ChangedOnDisk, {name});
  const std::string hint(app.t(i18n::Msg::ChangedOnDiskHint));
  const int cw = kChangedW - 2 * kDlgPad;
  return kDlgPadTop + wrapped_text_height(msg, cw) + 4 + wrapped_text_height(hint, cw) + kDlgGap +
         kDlgBtnH + kDlgPadBottom;
}

}  // namespace

ChangedOnDiskDialog::ChangedOnDiskDialog(App& app, int w, int h, std::string name,
                                         std::function<void(bool)> done)
    : Dialog(app, kChangedW, changed_on_disk_height(app, name), kAppTitle),
      name_(std::move(name)),
      done_(std::move(done)) {
  (void)w;
  (void)h;
  const Theme& th = app_.theme();
  const int cw = kChangedW - 2 * kDlgPad;

  const std::string msg = app_.tf(i18n::Msg::ChangedOnDisk, {name_});
  int msg_h = kDlgLineH;
  const std::string msg_wrapped = wrap_label_text(msg, cw, &msg_h);
  make_label_box(kDlgPad, kDlgPadTop, cw, msg_h, msg_wrapped, th, th.text, false, kDlgPx, true);
  int y = kDlgPadTop + msg_h + 4;

  const std::string hint(app_.t(i18n::Msg::ChangedOnDiskHint));
  int hint_h = kDlgLineH;
  const std::string hint_wrapped = wrap_label_text(hint, cw, &hint_h);
  make_label_box(kDlgPad, y, cw, hint_h, hint_wrapped, th, th.faint, false, kDlgPx, true);
  y += hint_h + kDlgGap;

  const std::string reload_text(app_.t(i18n::Msg::Reload));
  const std::string keep_text(app_.t(i18n::Msg::KeepMine));
  const int reload_w = button_width_for(reload_text, true);
  const int keep_w = button_width_for(keep_text, false);
  int x = kChangedW - kDlgPad - (reload_w + kDlgBtnGap + keep_w);
  Fl_Button* reload = make_button(x, y, reload_w, kDlgBtnH, reload_text, th, true);
  x += reload_w + kDlgBtnGap;
  Fl_Button* keep = make_button(x, y, keep_w, kDlgBtnH, keep_text, th, false);
  end();

  reload->callback([](Fl_Widget*, void* v) { static_cast<ChangedOnDiskDialog*>(v)->finish(true); }, this);
  keep->callback([](Fl_Widget*, void* v) { static_cast<ChangedOnDiskDialog*>(v)->finish(false); }, this);
  reload->take_focus();
}

void ChangedOnDiskDialog::finish(bool do_reload) {
  std::function<void(bool)> done;
  done.swap(done_);
  request_close();
  if (done) done(do_reload);
}

// Closing the dialog (Escape, window close) keeps the user's text,
// the same as "Keep mine".
void ChangedOnDiskDialog::cancel() { finish(false); }

void ChangedOnDiskDialog::default_action() { finish(true); }

// ===========================================================================
// InsertLinkDialog
// ===========================================================================

namespace {

int insert_link_label_width(const App& app) {
  return std::max(ui_text_width(app.t(i18n::Msg::LinkText)), ui_text_width(app.t(i18n::Msg::LinkTarget)));
}

int insert_link_width(const App& app) {
  return std::clamp(insert_link_label_width(app) + 10 + 250 + 2 * kDlgPad, 420, 620);
}

int insert_link_height() {
  return kDlgPadTop + kDlgFieldH + 8 + kDlgFieldH + kDlgGap + kDlgBtnH + kDlgPadBottom;
}

}  // namespace

InsertLinkDialog::InsertLinkDialog(App& app, int w, int h, std::string text, std::string url,
                                   std::function<void(std::string, std::string)> on_insert)
    : Dialog(app, insert_link_width(app), insert_link_height(), app.t(i18n::Msg::InsertLink)),
      on_insert_(std::move(on_insert)) {
  (void)w;
  (void)h;
  const Theme& th = app_.theme();
  const int win_w = insert_link_width(app_);
  const int cw = win_w - 2 * kDlgPad;
  const std::string text_lbl(app_.t(i18n::Msg::LinkText));
  const std::string url_lbl(app_.t(i18n::Msg::LinkTarget));
  const int lw = std::min(std::max(ui_text_width(text_lbl), ui_text_width(url_lbl)), std::max(0, cw - 140));
  const int field_x = kDlgPad + lw + 10;
  const int field_w = std::max(80, win_w - kDlgPad - field_x);

  int y = kDlgPadTop;
  make_label_box(kDlgPad, y, lw, kDlgFieldH, text_lbl, th, th.text);
  text_in_ = new Fl_Input(field_x, y, field_w, kDlgFieldH);
  style_input(text_in_, th);
  text_in_->value(text.c_str());
  y += kDlgFieldH + 8;
  make_label_box(kDlgPad, y, lw, kDlgFieldH, url_lbl, th, th.text);
  url_in_ = new Fl_Input(field_x, y, field_w, kDlgFieldH);
  style_input(url_in_, th);
  url_in_->value(url.c_str());
  y += kDlgFieldH + kDlgGap;

  const std::string insert_text(app_.t(i18n::Msg::Insert));
  const std::string cancel_text(app_.t(i18n::Msg::Cancel));
  const int insert_w = button_width_for(insert_text, true);
  const int cancel_w = button_width_for(cancel_text, false);
  int x = win_w - kDlgPad - (insert_w + kDlgBtnGap + cancel_w);
  insert_btn_ = make_button(x, y, insert_w, kDlgBtnH, insert_text, th, true);
  x += insert_w + kDlgBtnGap;
  cancel_btn_ = make_button(x, y, cancel_w, kDlgBtnH, cancel_text, th, false);
  end();

  insert_btn_->callback([](Fl_Widget*, void* v) { static_cast<InsertLinkDialog*>(v)->insert(); }, this);
  cancel_btn_->callback([](Fl_Widget*, void* v) { static_cast<InsertLinkDialog*>(v)->request_close(); }, this);
  text_in_->take_focus();
}

void InsertLinkDialog::default_action() {
  if (text_in_ && Fl::focus() == text_in_) {
    const char* u = url_in_ && url_in_->value() ? url_in_->value() : "";
    if (trim_sv(u).empty()) {
      if (url_in_) url_in_->take_focus();
      return;
    }
  }
  insert();
}

void InsertLinkDialog::insert() {
  if (!on_insert_) return;
  const std::string text = text_in_ && text_in_->value() ? text_in_->value() : "";
  const std::string url = url_in_ && url_in_->value() ? url_in_->value() : "";
  auto cb = std::move(on_insert_);
  on_insert_ = nullptr;
  request_close();
  if (cb) cb(text, url);
}

// ===========================================================================
// InsertImageDialog
// ===========================================================================

namespace {

struct ImageDialogMetrics {
  int w = 420;
  int h = 180;
  int label_w = 60;
  int field_x = 90;
  int field_w = 250;
  int field_h = 28;
  int browse_w = 70;
  int path_y = 18;
  int alt_y = 54;
  int err_y = 88;
  int err_h = kDlgErrH;
  int btn_y = 134;
  int cw = 380;
};

ImageDialogMetrics image_dialog_metrics(const App& app) {
  ImageDialogMetrics m;
  const std::string path_lbl(app.t(i18n::Msg::ImagePath));
  const std::string alt_lbl(app.t(i18n::Msg::ImageAltText));
  const std::string browse_lbl(app.t(i18n::Msg::Browse));
  m.label_w = std::max(ui_text_width(path_lbl), ui_text_width(alt_lbl));
  m.browse_w = std::max(56, ui_text_width(browse_lbl) + 24);
  m.w = std::clamp(m.label_w + 10 + 250 + 6 + m.browse_w + 2 * kDlgPad, 420, 620);
  if (m.label_w + 10 + 250 + 6 + m.browse_w > m.w - 2 * kDlgPad) {
    m.label_w = std::max(30, m.w - 2 * kDlgPad - 10 - 250 - 6 - m.browse_w);
  }
  m.cw = m.w - 2 * kDlgPad;
  m.field_x = kDlgPad + m.label_w + 10;
  m.field_w = std::max(80, m.w - kDlgPad - m.field_x - 6 - m.browse_w);
  m.field_h = kDlgFieldH;
  m.path_y = kDlgPadTop;
  m.alt_y = m.path_y + m.field_h + 8;
  m.err_y = m.alt_y + m.field_h + 6;
  m.err_h = kDlgErrH;
  m.btn_y = m.err_y + m.err_h + 10;
  m.h = m.btn_y + kDlgBtnH + kDlgPadBottom;
  return m;
}

}  // namespace

InsertImageDialog::InsertImageDialog(App& app, int w, int h, std::string path, std::string alt,
                                     std::function<void(std::string, std::string)> on_insert)
    : Dialog(app, image_dialog_metrics(app).w, image_dialog_metrics(app).h, app.t(i18n::Msg::InsertImage)),
      on_insert_(std::move(on_insert)) {
  (void)w;
  (void)h;
  const Theme& th = app_.theme();
  const ImageDialogMetrics m = image_dialog_metrics(app_);
  const int label_col = m.field_x - 10 - kDlgPad;

  // Row 1: image path + Browse.
  make_label_box(kDlgPad, m.path_y, label_col, m.field_h, std::string(app_.t(i18n::Msg::ImagePath)), th, th.text);
  path_in_ = new Fl_Input(m.field_x, m.path_y, m.field_w, m.field_h);
  style_input(path_in_, th);
  path_in_->value(path.c_str());
  path_in_->when(FL_WHEN_CHANGED);
  const int browse_x = m.field_x + m.field_w + 6;
  const int browse_w = std::min(m.browse_w, std::max(40, m.w - kDlgPad - browse_x));
  browse_btn_ = make_button(browse_x, m.path_y, browse_w, m.field_h, std::string(app_.t(i18n::Msg::Browse)), th, false);

  // Row 2: alt text.
  make_label_box(kDlgPad, m.alt_y, label_col, m.field_h, std::string(app_.t(i18n::Msg::ImageAltText)), th, th.text);
  alt_in_ = new Fl_Input(m.field_x, m.alt_y, std::max(80, m.w - kDlgPad - m.field_x), m.field_h);
  style_input(alt_in_, th);
  alt_in_->value(alt.c_str());

  // Error area (reserved; empty until an image fails to load).
  error_box_ = new Fl_Box(kDlgPad, m.err_y, m.cw, m.err_h, nullptr);
  error_box_->box(FL_FLAT_BOX);
  error_box_->color(fl_color_of(th.panel));
  error_box_->labelcolor(fl_color_of(th.error));
  error_box_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_TOP);
  error_box_->labelfont(ui_font(false));
  error_box_->labelsize(kDlgPx);

  // Buttons.
  const std::string insert_text(app_.t(i18n::Msg::Insert));
  const std::string cancel_text(app_.t(i18n::Msg::Cancel));
  const int insert_w = button_width_for(insert_text, true);
  const int cancel_w = button_width_for(cancel_text, false);
  int x = m.w - kDlgPad - (insert_w + kDlgBtnGap + cancel_w);
  insert_btn_ = make_button(x, m.btn_y, insert_w, kDlgBtnH, insert_text, th, true);
  x += insert_w + kDlgBtnGap;
  cancel_btn_ = make_button(x, m.btn_y, cancel_w, kDlgBtnH, cancel_text, th, false);
  end();

  path_in_->callback([](Fl_Widget*, void* v) { static_cast<InsertImageDialog*>(v)->sync_enabled(); }, this);
  browse_btn_->callback([](Fl_Widget*, void* v) { static_cast<InsertImageDialog*>(v)->browse(); }, this);
  insert_btn_->callback([](Fl_Widget*, void* v) { static_cast<InsertImageDialog*>(v)->insert(); }, this);
  cancel_btn_->callback([](Fl_Widget*, void* v) { static_cast<InsertImageDialog*>(v)->request_close(); }, this);

  sync_enabled();
  path_in_->take_focus();
}

bool InsertImageDialog::path_ok() const {
  const char* v = path_in_ && path_in_->value() ? path_in_->value() : "";
  return !trim_sv(v).empty();
}

void InsertImageDialog::sync_enabled() {
  if (!insert_btn_) return;
  if (path_ok()) {
    insert_btn_->activate();
  } else {
    insert_btn_->deactivate();
  }
  insert_btn_->redraw();
}

void InsertImageDialog::set_error(const std::string& text) {
  if (!error_box_) return;
  if (text.empty()) {
    error_box_->copy_label("");
    error_box_->redraw();
    return;
  }
  const int cw = std::max(40, w() - 2 * kDlgPad);
  const std::vector<std::string> lines = wrap_lines(text, float(std::max(8, cw - 8)), FontFace::Body, float(kDlgPx));
  std::string joined;
  for (int i = 0; i < int(lines.size()) && i < kDlgErrLines; ++i) {
    if (i) joined += '\n';
    joined += lines[size_t(i)];
  }
  if (int(lines.size()) > kDlgErrLines) joined += "\xE2\x80\xA6";
  error_box_->copy_label(joined.c_str());
  error_box_->redraw();
}

void InsertImageDialog::browse() {
  auto picked = pick_image_path();
  if (!picked) return;
  std::string err;
  const std::string src = app_.store_image_file(*picked, &err);
  if (!src.empty()) {
    if (path_in_) path_in_->value(src.c_str());
    set_error(std::string());
  } else {
    if (err.empty()) err = app_.tf(i18n::Msg::CannotLoadImage, {base_name(*picked)});
    set_error(err);
  }
  sync_enabled();
}

void InsertImageDialog::insert() {
  if (!on_insert_) return;
  const std::string path = trim_str(path_in_ && path_in_->value() ? path_in_->value() : "");
  if (path.empty()) return;
  const std::string alt = trim_str(alt_in_ && alt_in_->value() ? alt_in_->value() : "");
  auto cb = std::move(on_insert_);
  on_insert_ = nullptr;
  request_close();
  if (cb) cb(path, alt);
}

void InsertImageDialog::default_action() {
  if (path_ok()) insert();
}

// ===========================================================================
// AboutDialog
// ===========================================================================

namespace {

constexpr int kAboutW = 420;
constexpr int kAboutNameH = 22;

std::string about_version_text(const App& app) { return app.tf(i18n::Msg::Version, {app.version_string()}); }

std::string about_body_text(const App& app) {
  std::string text = app.t(i18n::Msg::AboutText);
  text += "\n\nLicense: GPL v3 or later (GPL-3.0-or-later)\n";
  text += "Formulas typeset by RaTeX, MIT\n";
  text += "Syntax highlighting data by Pygments, BSD-2-Clause\n";
  text += "Regex parser by PCRE2, BSD-3-Clause with PCRE2 exception\n";
  text += "KaTeX fonts are licensed under the SIL Open Font License 1.1\n";
  text += "Macab\xC3\xA9" "a is based in part on the work of the FLTK project (https://www.fltk.org).\n\n";
  text += "(c) 2027, H. Zhan\n";
  text += "Developed with DeepSeek-Flash-1214";
  return text;
}

int about_dialog_height(const App& app) {
  const int cw = kAboutW - 2 * kDlgPad;
  const int ver_h = wrapped_text_height(about_version_text(app), cw);
  const int body_h = wrapped_text_height(about_body_text(app), cw);
  return kDlgPadTop + kAboutNameH + 2 + ver_h + 8 + body_h + kDlgGap + kDlgBtnH + kDlgPadBottom;
}

}  // namespace

AboutDialog::AboutDialog(App& app, int w, int h)
    : Dialog(app, kAboutW, about_dialog_height(app), app.t(i18n::Msg::About)) {
  (void)w;
  (void)h;
  const Theme& th = app_.theme();
  const int cw = kAboutW - 2 * kDlgPad;
  int y = kDlgPadTop;

  // Application name.
  make_label_box(kDlgPad, y, cw, kAboutNameH, std::string(kAppTitle), th, th.text, true, kDlgTitlePx);
  y += kAboutNameH + 2;

  // Version.
  int ver_h = kDlgLineH;
  const std::string ver_wrapped = wrap_label_text(about_version_text(app_), cw, &ver_h);
  make_label_box(kDlgPad, y, cw, ver_h, ver_wrapped, th, th.faint, false, kDlgPx, true);
  y += ver_h + 8;

  // Description, licence, third-party notices and credits.
  int body_h = kDlgLineH;
  const std::string body_wrapped = wrap_label_text(about_body_text(app_), cw, &body_h);
  make_label_box(kDlgPad, y, cw, body_h, body_wrapped, th, th.text, false, kDlgPx, true);
  y += body_h + kDlgGap;

  const std::string ok_text(app_.t(i18n::Msg::Ok));
  const int ok_w = button_width_for(ok_text, true);
  Fl_Button* ok = make_button(kAboutW - kDlgPad - ok_w, y, ok_w, kDlgBtnH, ok_text, th, true);
  end();

  ok->callback([](Fl_Widget*, void* v) { static_cast<AboutDialog*>(v)->request_close(); }, this);
  ok->take_focus();
}

void AboutDialog::default_action() { request_close(); }

// ===========================================================================
// ErrorDialog
// ===========================================================================

namespace {

constexpr int kErrorW = 460;

int error_dialog_height(const std::string& text) {
  return kDlgPadTop + wrapped_text_height(text, kErrorW - 2 * kDlgPad) + kDlgGap + kDlgBtnH + kDlgPadBottom;
}

}  // namespace

ErrorDialog::ErrorDialog(App& app, int w, int h, std::string text)
    : Dialog(app, kErrorW, error_dialog_height(text), kAppTitle), text_(std::move(text)) {
  (void)w;
  (void)h;
  const Theme& th = app_.theme();
  const int cw = kErrorW - 2 * kDlgPad;
  wrap(cw - 8);
  std::string joined;
  for (size_t i = 0; i < lines_.size(); ++i) {
    if (i) joined += '\n';
    joined += lines_[i];
  }
  const int msg_h = std::max(1, int(lines_.size())) * kDlgLineH;
  make_label_box(kDlgPad, kDlgPadTop, cw, msg_h, joined, th, th.error, false, kDlgPx, true);

  const int y = kDlgPadTop + msg_h + kDlgGap;
  const std::string ok_text(app_.t(i18n::Msg::Ok));
  const int ok_w = button_width_for(ok_text, true);
  Fl_Button* ok = make_button(kErrorW - kDlgPad - ok_w, y, ok_w, kDlgBtnH, ok_text, th, true);
  end();

  ok->callback([](Fl_Widget*, void* v) { static_cast<ErrorDialog*>(v)->request_close(); }, this);
  ok->take_focus();
}

void ErrorDialog::wrap(int width) {
  lines_ = wrap_lines(text_, float(std::max(1, width)), FontFace::Body, float(kDlgPx));
}

void ErrorDialog::default_action() { request_close(); }

// ===========================================================================
// PreferencesDialog
// ===========================================================================

struct PreferencesDialog::Impl {
  Fl_Choice* theme = nullptr;
  Fl_Choice* language = nullptr;
  Fl_Choice* doclang = nullptr;
  Fl_Input* font = nullptr;
  Fl_Choice* font_choice = nullptr;
  Fl_Spinner* font_size = nullptr;
  Fl_Input* fallback = nullptr;
  Fl_Choice* fallback_choice = nullptr;
  Fl_Input* code_font = nullptr;
  Fl_Choice* code_font_choice = nullptr;
  Fl_Spinner* code_size = nullptr;
  Fl_Spinner* tab_width = nullptr;
  Fl_Spinner* line_spacing = nullptr;
  Fl_Spinner* math_scale = nullptr;
  Fl_Check_Button* auto_pair = nullptr;
  Fl_Choice* autosave = nullptr;
  Fl_Choice* paste = nullptr;
  Fl_Input* image_folder = nullptr;
  Fl_Button* ok_btn = nullptr;
  Fl_Button* cancel_btn = nullptr;

  std::vector<std::string> theme_keys;
  std::vector<std::string> lang_codes;
  std::vector<std::string> doclang_keys;
  std::vector<std::string> autosave_keys;
  std::vector<std::string> paste_keys;
  std::vector<std::string> families;
  bool built = false;
};

namespace {

constexpr int kPrefW = 600;
constexpr int kPrefRows = 15;
constexpr int kPrefRowHeight = 26;
constexpr int kPrefRowSpacing = 6;
constexpr int kPrefRowsHeight = kPrefRows * kPrefRowHeight + (kPrefRows - 1) * kPrefRowSpacing;
constexpr int kPrefOkY = kDlgPadTop + kPrefRowsHeight + kDlgGap;
constexpr int kPrefWindowH = kPrefOkY + kDlgBtnH + kDlgPadBottom;

}  // namespace

PreferencesDialog::PreferencesDialog(App& app, int w, int h, Config config,
                                     std::function<void(const Config&)> on_apply)
    : Dialog(app, kPrefW, kPrefWindowH, app.t(i18n::Msg::Preferences)),
      impl_(new Impl()),
      config_(std::move(config)),
      on_apply_(std::move(on_apply)) {
  (void)w;
  (void)h;
  build_controls();
  end();
  if (impl_ && impl_->theme) impl_->theme->take_focus();
}

PreferencesDialog::~PreferencesDialog() {
  delete impl_;
  impl_ = nullptr;
}

void PreferencesDialog::default_action() { apply(); }

void PreferencesDialog::build_controls() {
  if (!impl_ || impl_->built) return;
  impl_->built = true;
  Impl& u = *impl_;
  const Theme& th = app_.theme();

  // The family list is enumerated on first use; init() is idempotent.
  Fonts::inst().init();
  const std::vector<std::string>& fams = Fonts::inst().families();
  u.families.assign(fams.begin(), fams.end());

  static const i18n::Msg kRowMsgs[kPrefRows] = {
      i18n::Msg::PrefTheme,       i18n::Msg::PrefLanguage,      i18n::Msg::PrefDefaultLanguage,
      i18n::Msg::PrefFont,        i18n::Msg::PrefFontSize,      i18n::Msg::PrefFallbackFont,
      i18n::Msg::PrefCodeFont,    i18n::Msg::PrefCodeFontSize,  i18n::Msg::PrefTabWidth,
      i18n::Msg::PrefLineSpacing, i18n::Msg::PrefMathScale,     i18n::Msg::AutoPair,
      i18n::Msg::PrefAutosave,    i18n::Msg::PrefPasteBehavior, i18n::Msg::PrefImageFolder};

  int max_label = 0;
  for (int i = 0; i < kPrefRows; ++i) {
    max_label = std::max(max_label, ui_text_width(std::string(app_.t(kRowMsgs[i]))));
  }
  const int label_col = std::clamp(max_label + 4, 60, 240);
  const int ctrl_x = kDlgPad + label_col + 16;
  const int ctrl_w = std::max(120, kPrefW - kDlgPad - ctrl_x);
  auto row_y = [](int row) { return kDlgPadTop + row * (kPrefRowHeight + kPrefRowSpacing); };
  for (int i = 0; i < kPrefRows; ++i) {
    make_label_box(kDlgPad, row_y(i), label_col, kPrefRowHeight, std::string(app_.t(kRowMsgs[i])), th, th.text);
  }
  const int choice_w = std::min(ctrl_w, 300);
  const int input_w = std::min(220, std::max(110, ctrl_w - 6 - 140));
  const int pair_choice_w = std::max(80, ctrl_w - input_w - 6);

  // ---- theme -------------------------------------------------------------
  u.theme = new Fl_Choice(ctrl_x, row_y(0), choice_w, kPrefRowHeight);
  style_choice(u.theme, th);
  {
    const ThemeKind kinds[6] = {ThemeKind::System, ThemeKind::Light, ThemeKind::Dark, ThemeKind::Sepia,
                                ThemeKind::SolarizedLight, ThemeKind::SolarizedDark};
    for (ThemeKind k : kinds) {
      u.theme_keys.emplace_back(theme_kind_name(k));
      u.theme->add(app_.t(theme_msg(k)));
    }
    bool ok = false;
    ThemeKind current = theme_kind_from_name(config_.ui.theme, &ok);
    if (!ok) current = ThemeKind::System;
    const std::string key = theme_kind_name(current);
    int sel = 0;
    for (int i = 0; i < int(u.theme_keys.size()); ++i) {
      if (u.theme_keys[i] == key) sel = i;
    }
    u.theme->value(sel);
  }

  // ---- interface language ------------------------------------------------
  u.language = new Fl_Choice(ctrl_x, row_y(1), choice_w, kPrefRowHeight);
  style_choice(u.language, th);
  {
    for (const auto& entry : language_list()) {
      u.lang_codes.push_back(entry.first);
      u.language->add(entry.second.c_str());
    }
    int sel = 0;
    for (int i = 0; i < int(u.lang_codes.size()); ++i) {
      if (equals_ci(u.lang_codes[i], config_.ui.language)) {
        sel = i;
        break;
      }
    }
    u.language->value(sel);
  }

  // ---- default document language ----------------------------------------
  u.doclang = new Fl_Choice(ctrl_x, row_y(2), choice_w, kPrefRowHeight);
  style_choice(u.doclang, th);
  {
    struct DL {
      core::DocLang lang;
      i18n::Msg msg;
    };
    const DL langs[4] = {{core::DocLang::Markdown, i18n::Msg::DocMarkdown},
                         {core::DocLang::Rest, i18n::Msg::DocRest},
                         {core::DocLang::Scribble, i18n::Msg::DocScribble},
                         {core::DocLang::AsciiDoc, i18n::Msg::DocAsciidoc}};
    for (const DL& dl : langs) {
      u.doclang_keys.emplace_back(core::lang::config_name(dl.lang));
      u.doclang->add(app_.t(dl.msg));
    }
    int sel = 0;
    if (auto cur = core::lang::from_name(config_.editor.default_language)) {
      for (int i = 0; i < int(u.doclang_keys.size()); ++i) {
        if (u.doclang_keys[i] == core::lang::config_name(*cur)) sel = i;
      }
    }
    u.doclang->value(sel);
  }

  // ---- inputs ------------------------------------------------------------
  auto make_input = [&](int x, int y, int w, const std::string& initial, const std::string& hint) -> Fl_Input* {
    Fl_Input* in = hint.empty() ? new Fl_Input(x, y, w, kPrefRowHeight)
                                : static_cast<Fl_Input*>(new HintInput(x, y, w, kPrefRowHeight, hint,
                                                                       fl_color_of(th.faint)));
    style_input(in, th);
    if (!initial.empty()) in->value(initial.c_str());
    if (!hint.empty()) in->copy_tooltip(hint.c_str());
    return in;
  };
  auto make_family_choice = [&](int row, Fl_Input* input) -> Fl_Choice* {
    Fl_Choice* ch = new Fl_Choice(ctrl_x + input_w + 6, row_y(row), pair_choice_w, kPrefRowHeight);
    style_choice(ch, th);
    for (const std::string& fam : u.families) ch->add(fam.c_str());
    ch->callback(
        [](Fl_Widget* w_, void* v) {
          auto* target = static_cast<Fl_Input*>(v);
          const char* picked = static_cast<Fl_Choice*>(w_)->text();
          if (target && picked && *picked) target->value(picked);
        },
        input);
    const std::string cur = trim_str(input->value() ? input->value() : "");
    for (int i = 0; i < int(u.families.size()); ++i) {
      if (equals_ci(u.families[i], cur)) {
        ch->value(i);
        break;
      }
    }
    return ch;
  };

  const std::string default_font_label(app_.t(i18n::Msg::DefaultFont));
  u.font = make_input(ctrl_x, row_y(3), input_w, config_.editor.font_family, default_font_label);
  u.font_choice = make_family_choice(3, u.font);

  u.font_size = make_spinner(ctrl_x, row_y(4), 96, kPrefRowHeight, th, false, "%g", 9.0, 48.0, 1.0,
                             double(config_.editor.font_size));
  make_label_box(ctrl_x + 96 + 4, row_y(4), 30, kPrefRowHeight, " pt", th, th.faint);

  u.fallback = make_input(ctrl_x, row_y(5), input_w, config_.editor.fallback_font_family,
                          std::string(app_.t(i18n::Msg::PrefFallbackFontHint)));
  u.fallback_choice = make_family_choice(5, u.fallback);

  u.code_font = make_input(ctrl_x, row_y(6), input_w, config_.editor.code_font_family, default_font_label);
  u.code_font_choice = make_family_choice(6, u.code_font);

  u.code_size = make_spinner(ctrl_x, row_y(7), 96, kPrefRowHeight, th, false, "%g", 8.0, 40.0, 1.0,
                             double(config_.editor.code_font_size));
  make_label_box(ctrl_x + 96 + 4, row_y(7), 30, kPrefRowHeight, " pt", th, th.faint);

  u.tab_width = make_spinner(ctrl_x, row_y(8), 96, kPrefRowHeight, th, true, nullptr, 1.0, 16.0, 1.0,
                             double(config_.editor.tab_width));
  u.line_spacing = make_spinner(ctrl_x, row_y(9), 96, kPrefRowHeight, th, false, "%.2f", 1.0, 2.5, 0.1,
                                double(config_.editor.line_spacing));
  u.math_scale = make_spinner(ctrl_x, row_y(10), 96, kPrefRowHeight, th, false, "%.2f", 0.5, 2.0, 0.1,
                              double(config_.editor.math_scale));

  // Enter inside a spinner commits the value and fires its callback; run the
  // dialog's default action (apply) just as Enter from any other control.
  auto spin_cb = [](Fl_Widget*, void* v) {
    const int ev = Fl::event();
    const int key = Fl::event_key();
    if ((ev == FL_KEYBOARD || ev == FL_SHORTCUT) && (key == FL_Enter || key == FL_KP_Enter)) {
      static_cast<PreferencesDialog*>(v)->apply();
    }
  };
  u.font_size->callback(spin_cb, this);
  u.code_size->callback(spin_cb, this);
  u.tab_width->callback(spin_cb, this);
  u.line_spacing->callback(spin_cb, this);
  u.math_scale->callback(spin_cb, this);

  // ---- auto pair ---------------------------------------------------------
  u.auto_pair = new Fl_Check_Button(ctrl_x, row_y(11), ctrl_w, kPrefRowHeight);
  u.auto_pair->copy_label(app_.t(i18n::Msg::AutoPairHint));
  u.auto_pair->color(fl_color_of(th.page));
  u.auto_pair->selection_color(fl_color_of(th.link));
  u.auto_pair->labelcolor(fl_color_of(th.text));
  u.auto_pair->labelfont(ui_font(false));
  u.auto_pair->labelsize(kDlgPx);
  u.auto_pair->value(config_.editor.auto_pair ? 1 : 0);

  // ---- autosave interval -------------------------------------------------
  u.autosave = new Fl_Choice(ctrl_x, row_y(12), choice_w, kPrefRowHeight);
  style_choice(u.autosave, th);
  {
    for (uint64_t s : Config::INTERVAL_CHOICES) {
      u.autosave_keys.push_back(std::to_string(s));
      u.autosave->add(app_.t(autosave_msg(s)));
    }
    int sel = 0;
    for (int i = 0; i < int(u.autosave_keys.size()); ++i) {
      if (Config::INTERVAL_CHOICES[i] == config_.autosave.interval_seconds) sel = i;
    }
    u.autosave->value(sel);
  }

  // ---- image paste behaviour ---------------------------------------------
  u.paste = new Fl_Choice(ctrl_x, row_y(13), choice_w, kPrefRowHeight);
  style_choice(u.paste, th);
  {
    const char* keys[2] = {"copy", "reference"};
    for (const char* key : keys) {
      u.paste_keys.emplace_back(key);
      u.paste->add(app_.t(paste_msg(key)));
    }
    int sel = 0;
    for (int i = 0; i < int(u.paste_keys.size()); ++i) {
      if (u.paste_keys[i] == config_.images.paste_behavior) sel = i;
    }
    u.paste->value(sel);
  }

  // ---- image folder ------------------------------------------------------
  u.image_folder = make_input(ctrl_x, row_y(14), std::min(ctrl_w, 240), config_.images.save_dir, "assets");

  // ---- OK / Cancel -------------------------------------------------------
  const std::string ok_text(app_.t(i18n::Msg::Ok));
  const std::string cancel_text(app_.t(i18n::Msg::Cancel));
  const int ok_w = button_width_for(ok_text, true);
  const int cancel_w = button_width_for(cancel_text, false);
  int bx = kPrefW - kDlgPad - (ok_w + kDlgBtnGap + cancel_w);
  u.ok_btn = make_button(bx, kPrefOkY, ok_w, kDlgBtnH, ok_text, th, true);
  bx += ok_w + kDlgBtnGap;
  u.cancel_btn = make_button(bx, kPrefOkY, cancel_w, kDlgBtnH, cancel_text, th, false);
  u.ok_btn->callback([](Fl_Widget*, void* v) { static_cast<PreferencesDialog*>(v)->apply(); }, this);
  u.cancel_btn->callback([](Fl_Widget*, void* v) { static_cast<PreferencesDialog*>(v)->request_close(); }, this);
}

void PreferencesDialog::apply() {
  if (!impl_) {
    request_close();
    return;
  }
  Impl& u = *impl_;
  if (u.theme) {
    const int i = u.theme->value();
    if (i >= 0 && i < int(u.theme_keys.size())) config_.ui.theme = u.theme_keys[i];
  }
  if (u.language) {
    const int i = u.language->value();
    if (i >= 0 && i < int(u.lang_codes.size())) config_.ui.language = u.lang_codes[i];
  }
  if (u.doclang) {
    const int i = u.doclang->value();
    if (i >= 0 && i < int(u.doclang_keys.size())) config_.editor.default_language = u.doclang_keys[i];
  }
  auto text_of = [](Fl_Input* in) -> std::string {
    if (!in || !in->value()) return std::string();
    return trim_str(in->value());
  };
  config_.editor.font_family = text_of(u.font);
  config_.editor.fallback_font_family = text_of(u.fallback);
  config_.editor.code_font_family = text_of(u.code_font);

  auto spin_value = [](Fl_Spinner* sp) -> double { return sp ? sp->value() : 0.0; };
  if (u.font_size) {
    const float fv = float(spin_value(u.font_size));
    if (std::isfinite(fv)) config_.editor.font_size = std::clamp(fv, 9.0f, 48.0f);
  }
  if (u.code_size) {
    const float fv = float(spin_value(u.code_size));
    if (std::isfinite(fv)) config_.editor.code_font_size = std::clamp(fv, 8.0f, 40.0f);
  }
  if (u.tab_width) {
    const int iv = int(std::lround(spin_value(u.tab_width)));
    config_.editor.tab_width = std::clamp(iv, 1, 16);
  }
  if (u.line_spacing) {
    const float fv = float(spin_value(u.line_spacing));
    if (std::isfinite(fv)) config_.editor.line_spacing = std::clamp(fv, 1.0f, 2.5f);
  }
  if (u.math_scale) {
    const float fv = float(spin_value(u.math_scale));
    if (std::isfinite(fv)) config_.editor.math_scale = std::clamp(fv, 0.5f, 2.0f);
  }
  if (u.auto_pair) config_.editor.auto_pair = u.auto_pair->value() != 0;

  if (u.autosave) {
    const int i = u.autosave->value();
    if (i >= 0 && i < int(u.autosave_keys.size())) {
      config_.autosave.interval_seconds = std::strtoull(u.autosave_keys[i].c_str(), nullptr, 10);
    }
  }
  if (u.paste) {
    const int i = u.paste->value();
    if (i >= 0 && i < int(u.paste_keys.size())) config_.images.paste_behavior = u.paste_keys[i];
  }
  config_.images.save_dir = text_of(u.image_folder);

  auto cb = on_apply_;
  on_apply_ = nullptr;
  const Config out = config_;
  request_close();
  if (cb) cb(out);
}

}  // namespace macabea::app
