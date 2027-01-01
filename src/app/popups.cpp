// Popups: the shared menu (with one level of submenus), the outline, the code
// language picker and the table-size picker.
//
// Each popup is a direct child of the main window and positions itself in
// window coordinates; App shows and hides them and closes them on outside
// clicks.

#include "app/shell.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Widget.H>
#include <FL/Fl_Window.H>

#include "app/fonts.h"
#include "app/gfx.h"
#include "app/style.h"
#include "app/theme.h"
#include "core/textutil.h"
#include "highlight/highlight.h"

namespace macabea::app {
namespace {

// ---------------------------------------------------------------------------
// UI metrics. Interface text uses fixed sizes (never the document's style).

constexpr float kUiPx = 14.0f;     // egui Body text
constexpr float kSmallPx = 13.0f;  // labels and empty-state messages

// Menu (LINE = 24, RULE = 9).
constexpr float kMenuLineH = 24.0f;
constexpr float kMenuRuleH = 9.0f;
constexpr float kMenuPadLeft = 27.0f;
constexpr float kMenuPadRight = 12.0f;
constexpr float kMenuGap = 24.0f;   // between a label and its hint
constexpr float kMenuArrow = 16.0f; // reserved for a submenu chevron
constexpr float kMenuMinW = 160.0f;
constexpr float kMenuWheelStep = 54.0f;

// Outline popup.
constexpr float kOutlineWidth = 320.0f;
constexpr float kPanelPad = 8.0f;
constexpr float kOutlineFieldH = 26.0f;
constexpr float kOutlineGap = 4.0f;
constexpr float kOutlineRowH = 24.0f;
constexpr float kOutlineListMaxH = 380.0f;

// Language picker.
constexpr float kLangWidth = 300.0f;
constexpr float kLangFieldH = 28.0f;
constexpr float kLangRowH = 24.0f;
constexpr float kLangListMaxH = 320.0f;
constexpr float kLangEmptyListH = 12.0f;  // gives ~60 px for an empty picker

// Table picker.
constexpr int kTablePick = 10;
constexpr float kTableCellW = 22.0f;
constexpr float kTableCellH = 18.0f;
constexpr float kTableGap = 3.0f;
constexpr float kTablePad = 10.0f;
constexpr float kTableTitleH = 18.0f;
constexpr float kTableGapY = 8.0f;
constexpr float kTableSummaryH = 18.0f;
constexpr float kTableGridW = kTablePick * kTableCellW + (kTablePick - 1) * kTableGap;  // 247
constexpr float kTableGridH = kTablePick * kTableCellH + (kTablePick - 1) * kTableGap;  // 207
constexpr float kTablePanelW = kTablePad * 2.0f + kTableGridW;                           // 267
constexpr float kTablePanelH = kTablePad + kTableTitleH + kTableGapY + kTableGridH +
                               kTableGapY + kTableSummaryH + kTablePad;  // 279

constexpr float kWheelListStep = 72.0f;  // three 24 px rows per wheel notch

// ---------------------------------------------------------------------------
// Small helpers.

float clampf(float v, float lo, float hi) {
  if (hi < lo) return lo;
  return v < lo ? lo : (v > hi ? hi : v);
}

// Baseline that vertically centres a line of text inside [top, top + h).
float baseline_in(float top, float h, FontFace face, float px) {
  const float asc = Fonts::inst().ascent(face, px);
  const float desc = Fonts::inst().descent(face, px);
  return top + (h + asc - desc) * 0.5f;
}

// Trims ASCII whitespace plus the common Unicode spaces (NBSP, ideographic
// space).
std::string_view trim_ws(std::string_view s) {
  auto is_ws = [](unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
  };
  size_t a = 0, b = s.size();
  while (a < b && is_ws(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && is_ws(static_cast<unsigned char>(s[b - 1]))) --b;
  s = s.substr(a, b - a);
  auto starts_space = [&s]() {
    if (s.size() >= 2 && static_cast<unsigned char>(s[0]) == 0xC2 &&
        static_cast<unsigned char>(s[1]) == 0xA0)
      return 2;
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xE3 &&
        static_cast<unsigned char>(s[1]) == 0x80 && static_cast<unsigned char>(s[2]) == 0x80)
      return 3;
    return 0;
  };
  auto ends_space = [&s]() {
    if (s.size() >= 2 && static_cast<unsigned char>(s[s.size() - 2]) == 0xC2 &&
        static_cast<unsigned char>(s[s.size() - 1]) == 0xA0)
      return 2;
    if (s.size() >= 3 && static_cast<unsigned char>(s[s.size() - 3]) == 0xE3 &&
        static_cast<unsigned char>(s[s.size() - 2]) == 0x80 &&
        static_cast<unsigned char>(s[s.size() - 1]) == 0x80)
      return 3;
    return 0;
  };
  while (size_t n = starts_space()) s.remove_prefix(n);
  while (size_t n = ends_space()) s.remove_suffix(n);
  return s;
}

std::string lower_utf8(std::string_view s) { return core::utf8_to_lower(s); }

bool starts_with_sv(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

// Fence tag: trim, lowercase, and replace spaces with hyphens.
std::string fence_tag(std::string_view name) {
  const std::string lowered = lower_utf8(trim_ws(name));
  std::string tag;
  tag.reserve(lowered.size());
  for (char c : lowered) tag.push_back(c == ' ' ? '-' : c);
  return tag;
}

// Language matching: the language the filter names, then the block's present
// language (while the filter is empty, or when it matches the filter too),
// then names beginning with the filter, then names containing it. At most 400.
std::vector<std::string> matching_languages(const std::string& filter_in,
                                            const std::string& present_in) {
  const std::string filter = fence_tag(filter_in);
  const std::string present = fence_tag(present_in);
  std::vector<std::string> first, prefix, inside;
  const std::vector<highlight::LanguageInfo>& languages = highlight::Registry::global().languages();
  first.reserve(languages.size());
  prefix.reserve(languages.size());
  inside.reserve(languages.size());
  for (const highlight::LanguageInfo& language : languages) {
    const std::string& name = language.name;
    const std::string tag = fence_tag(name);
    const std::string lower = lower_utf8(name);
    const bool begins = starts_with_sv(tag, filter) || starts_with_sv(lower, filter);
    if ((!filter.empty() && tag == filter) ||
        (!present.empty() && tag == present && (filter.empty() || begins))) {
      first.push_back(name);
    } else if (filter.empty() || begins) {
      prefix.push_back(name);
    } else if (tag.find(filter) != std::string::npos ||
               lower.find(filter) != std::string::npos) {
      inside.push_back(name);
    }
  }
  first.insert(first.end(), prefix.begin(), prefix.end());
  first.insert(first.end(), inside.begin(), inside.end());
  if (first.size() > 400) first.resize(400);
  return first;
}

// Bubbles a sibling widget to the end of its parent's child list so that it is
// drawn (and hit-tested) above the other widgets. FLTK 1.4 has no raise();
// Fl_Group::add() on an existing child moves it to the end.
void bring_to_front(Fl_Widget* w) {
  Fl_Group* p = w ? w->parent() : nullptr;
  if (!p) return;
  const int n = p->children();
  if (n <= 0 || p->child(n - 1) == w) return;
  p->add(w);
}

// The popup frame: the page colour, a hairline border, rounded 6 (as egui's
// Frame::popup does with the app theme).
void draw_popup_frame(float w, float h, const Theme& th) {
  if (w <= 0.0f || h <= 0.0f) return;
  gfx::fill_rounded(0.0f, 0.0f, w, h, 6.0f, th.page);
  // gfx::stroke_rounded draws inside its box, so the frame's exact bounds
  // keep the right and bottom edges visible within the widget's clip.
  gfx::stroke_rounded(0.0f, 0.0f, w, h, 6.0f, th.border, 1.0f);
}

// Slim scrollbar thumb at x (3 px wide) inside [track_y, track_y + track_h].
void draw_scrollbar(float x, float track_y, float track_h, float content_h, float view_h,
                    float scroll, const Theme& th) {
  if (content_h <= view_h + 0.5f || track_h <= 0.0f) return;
  float thumb_h = std::max(20.0f, track_h * clampf(view_h / content_h, 0.0f, 1.0f));
  if (thumb_h > track_h) thumb_h = track_h;
  const float max_scroll = content_h - view_h;
  const float t = max_scroll > 0.0f ? clampf(scroll / max_scroll, 0.0f, 1.0f) : 0.0f;
  const float y = track_y + t * (track_h - thumb_h);
  gfx::fill_rounded(x, y, 3.0f, thumb_h, 1.5f, th.scrollbar);
}

// Positive when the wheel scrolls down (FLTK: down is positive).
float wheel_delta(float step) { return float(Fl::event_dy()) * step; }

bool point_in_widget(const Fl_Widget& w, int wx, int wy) {
  return wx >= w.x() && wx <= w.x() + w.w() && wy >= w.y() && wy <= w.y() + w.h();
}

// ---------------------------------------------------------------------------
// One-line filter field state shared by the outline and language picker.
// Offsets are bytes into UTF-8 text and always stay on code point boundaries.

struct TextField {
  std::string text;
  size_t caret = 0;

  void clear() {
    text.clear();
    caret = 0;
  }
  void insert(std::string_view s) {
    if (s.empty()) return;
    if (caret > text.size()) caret = text.size();
    text.insert(caret, s);
    caret += s.size();
  }
  void backspace() {
    if (caret == 0 || text.empty()) return;
    if (caret > text.size()) caret = text.size();
    const size_t prev = core::utf8_prev_boundary(text, caret);
    text.erase(prev, caret - prev);
    caret = prev;
  }
  void del() {
    if (caret >= text.size()) return;
    const size_t next = core::utf8_next_boundary(text, caret);
    text.erase(caret, next - caret);
  }
  void left() { caret = core::utf8_prev_boundary(text, std::min(caret, text.size())); }
  void right() { caret = core::utf8_next_boundary(text, std::min(caret, text.size())); }
  void home() { caret = 0; }
  void end() { caret = text.size(); }
};

enum class FieldKey { None, Moved, Edited };

// Editing keys (and printable text) for a filter field. Enter, Escape, Up and
// Down are handled by the caller before this is consulted.
FieldKey field_key(TextField& tf) {
  const int key = Fl::event_key();
  const std::string before = tf.text;
  switch (key) {
    case FL_BackSpace:
      tf.backspace();
      break;
    case FL_Delete:
      tf.del();
      break;
    case FL_Left:
      tf.left();
      return FieldKey::Moved;
    case FL_Right:
      tf.right();
      return FieldKey::Moved;
    case FL_Home:
      tf.home();
      return FieldKey::Moved;
    case FL_End:
      tf.end();
      return FieldKey::Moved;
    default: {
      const int len = Fl::event_length();
      const char* txt = Fl::event_text();
      if (len <= 0 || !txt) return FieldKey::None;
      std::string ins;
      ins.reserve(size_t(len));
      for (int i = 0; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(txt[i]);
        // Bytes >= 0x80 are UTF-8 continuation/lead bytes and are kept.
        if (c >= 0x20 && c != 0x7f) ins.push_back(static_cast<char>(c));
      }
      if (ins.empty()) return FieldKey::None;
      tf.insert(ins);
      return FieldKey::Edited;
    }
  }
  return tf.text != before ? FieldKey::Edited : FieldKey::Moved;
}

// Draws a rounded filter field with its text (or placeholder) and caret.
// Returns the horizontal scroll offset of the text inside the field.
float draw_text_field(float fx, float fy, float fw, float fh, const TextField& tf,
                      std::string_view placeholder, const Theme& th) {
  const float radius = 4.0f;
  gfx::fill_rounded(fx, fy, fw, fh, radius, blend(th.text, th.page, 0.05f));
  gfx::stroke_rounded(fx, fy, fw, fh, radius, th.link, 1.0f);
  const float pad = 8.0f;
  const float inner_w = std::max(4.0f, fw - 2.0f * pad);
  const float base = baseline_in(fy, fh, FontFace::Body, kUiPx);
  if (tf.text.empty()) {
    gfx::push_clip(fx + 2.0f, fy + 2.0f, fw - 4.0f, fh - 4.0f);
    gfx::text(fx + pad, base, placeholder, FontFace::Body, kUiPx, th.faint);
    gfx::pop_clip();
    gfx::line(fx + pad, fy + 6.0f, fx + pad, fy + fh - 6.0f, th.text, 1.5f);
    return 0.0f;
  }
  const size_t caret = std::min(tf.caret, tf.text.size());
  const float prefix_w =
      gfx::text_width(std::string_view(tf.text).substr(0, caret), FontFace::Body, kUiPx);
  const float full_w = gfx::text_width(tf.text, FontFace::Body, kUiPx);
  float off = 0.0f;
  if (full_w <= inner_w) {
    off = 0.0f;
  } else {
    if (prefix_w + 2.0f > inner_w) off = prefix_w + 2.0f - inner_w;
    off = std::min(off, full_w - inner_w);
    off = std::max(off, 0.0f);
  }
  gfx::push_clip(fx + 2.0f, fy + 2.0f, fw - 4.0f, fh - 4.0f);
  gfx::text(fx + pad - off, base, tf.text, FontFace::Body, kUiPx, th.text);
  const float cx = fx + pad + prefix_w - off;
  gfx::line(cx, fy + 6.0f, cx, fy + fh - 6.0f, th.text, 1.5f);
  gfx::pop_clip();
  return off;
}

// Moves the caret to the UTF-8 boundary nearest to a click at text-local x.
void place_caret_at(TextField& tf, float text_local_x) {
  float best = 1e30f;
  size_t best_pos = 0;
  size_t pos = 0;
  for (;;) {
    const float w =
        gfx::text_width(std::string_view(tf.text).substr(0, pos), FontFace::Body, kUiPx);
    const float d = std::fabs(w - text_local_x);
    if (d < best) {
      best = d;
      best_pos = pos;
    }
    if (pos >= tf.text.size()) break;
    const size_t next = core::utf8_next_boundary(tf.text, pos);
    if (next <= pos) break;
    pos = next;
  }
  tf.caret = best_pos;
}

// ---------------------------------------------------------------------------
// Menu list layout and painting (shared by the menu and its submenu).

bool menu_item_enabled(const MenuItem& it) {
  return it.kind == MenuItem::Kind::Item && it.enabled;
}
bool menu_item_has_sub(const MenuItem& it) {
  return it.kind == MenuItem::Kind::Item && !it.submenu.empty();
}
float menu_item_height(const MenuItem& it) {
  return it.kind == MenuItem::Kind::Separator ? kMenuRuleH : kMenuLineH;
}

float menu_content_height(const std::vector<MenuItem>& items) {
  float h = 0.0f;
  for (const MenuItem& it : items) h += menu_item_height(it);
  return h;
}

float menu_content_y(const std::vector<MenuItem>& items, int index) {
  float y = 0.0f;
  for (int i = 0; i < index && i < int(items.size()); ++i) y += menu_item_height(items[size_t(i)]);
  return y;
}

// Desired menu width: max over items of
//   left 27 + label + (gap 24 + hint) + (arrow 16 for submenus) + right 12,
// at least 160.
float menu_desired_width(const std::vector<MenuItem>& items) {
  float widest = 0.0f;
  for (const MenuItem& it : items) {
    if (it.kind != MenuItem::Kind::Item) continue;
    float w = kMenuPadLeft + kMenuPadRight + gfx::text_width(it.label, FontFace::Body, kUiPx);
    if (!it.hint.empty()) w += kMenuGap + gfx::text_width(it.hint, FontFace::Body, kUiPx);
    if (!it.submenu.empty()) w += kMenuArrow;
    widest = std::max(widest, w);
  }
  return std::max(kMenuMinW, std::ceil(widest));
}

// The next enabled item stepping by step (wrapping). With from < 0 the first
// enabled item is returned.
int menu_step(const std::vector<MenuItem>& items, int from, int step) {
  const int n = int(items.size());
  if (n == 0) return -1;
  if (from < 0) {
    for (int i = 0; i < n; ++i)
      if (menu_item_enabled(items[size_t(i)])) return i;
    return -1;
  }
  for (int k = 1; k <= n; ++k) {
    int i = (from + step * k) % n;
    if (i < 0) i += n;
    if (menu_item_enabled(items[size_t(i)])) return i;
  }
  return -1;
}

int menu_last_enabled(const std::vector<MenuItem>& items) {
  for (int i = int(items.size()) - 1; i >= 0; --i)
    if (menu_item_enabled(items[size_t(i)])) return i;
  return -1;
}

// The item under local y, or -1 for a separator, the empty area below the
// last item or a point outside the view.
int menu_item_at(const std::vector<MenuItem>& items, float scroll, float ly, float view_h) {
  if (ly < 0.0f || ly >= view_h) return -1;
  float y = -scroll;
  for (int i = 0; i < int(items.size()); ++i) {
    const float ih = menu_item_height(items[size_t(i)]);
    if (ly >= y && ly < y + ih) return items[size_t(i)].kind == MenuItem::Kind::Item ? i : -1;
    y += ih;
  }
  return -1;
}

// Paints the items (and the scrollbar thumb) of a menu inside the current
// clip, whose top-left is the current origin.
void draw_menu_list(const std::vector<MenuItem>& items, int sel, float scroll, float w, float h,
                    const Theme& th) {
  const float content_h = menu_content_height(items);
  float y = -scroll;
  for (int i = 0; i < int(items.size()); ++i) {
    const MenuItem& it = items[size_t(i)];
    const float ih = menu_item_height(it);
    const float top = y;
    const float bottom = top + ih;
    y = bottom;
    if (bottom <= 0.0f || top >= h) continue;
    if (it.kind == MenuItem::Kind::Separator) {
      const float mid = std::round(top + kMenuRuleH * 0.5f);
      gfx::line(8.0f, mid, w - 8.0f, mid, th.border, 1.0f);
      continue;
    }
    const bool enabled = it.enabled;
    const bool active = enabled && i == sel;
    const Rgba color = enabled ? th.text : th.faint;
    if (active) gfx::fill_rounded(3.0f, top + 1.0f, w - 6.0f, kMenuLineH - 2.0f, 3.0f, th.selection);
    const float base = baseline_in(top, kMenuLineH, FontFace::Body, kUiPx);
    if (it.marked) gfx::circle_filled(15.0f, top + kMenuLineH * 0.5f, 3.0f, color);
    gfx::text(kMenuPadLeft, base, it.label, FontFace::Body, kUiPx, color);
    const bool has_sub = !it.submenu.empty();
    if (!it.hint.empty()) {
      const float hw = gfx::text_width(it.hint, FontFace::Body, kUiPx);
      const float right = w - kMenuPadRight - (has_sub ? kMenuArrow : 0.0f);
      gfx::text(right - hw, base, it.hint, FontFace::Body, kUiPx, th.faint);
    }
    if (has_sub) {
      // Right-pointing chevron near the right edge.
      const float cx = w - kMenuPadRight - 8.0f;
      const float cy = top + kMenuLineH * 0.5f;
      const Rgba ac = enabled ? th.text : th.faint;
      gfx::line(cx - 2.5f, cy - 4.0f, cx + 2.5f, cy, ac, 1.5f);
      gfx::line(cx + 2.5f, cy, cx - 2.5f, cy + 4.0f, ac, 1.5f);
    }
  }
  draw_scrollbar(w - 6.0f, 4.0f, h - 8.0f, content_h, h, scroll, th);
}

// The submenu is a widget of its own so FLTK routes the pointer over it to us.
// It forwards painting and events back to the owning MenuPopup implementation.
class SubMenuWidget : public Fl_Widget {
 public:
  struct Handler {
    virtual ~Handler() = default;
    virtual void submenu_draw(SubMenuWidget& w) = 0;
    virtual int submenu_handle(SubMenuWidget& w, int event) = 0;
  };
  SubMenuWidget() : Fl_Widget(0, 0, 10, 10) {}
  void draw() override {
    if (alive_.expired()) return;
    if (handler_) handler_->submenu_draw(*this);
  }
  int handle(int event) override {
    if (alive_.expired()) return 0;
    return handler_ ? handler_->submenu_handle(*this, event) : 0;
  }
  Handler* handler_ = nullptr;
  // FLTK destroys a group's children from the last to the first, so this
  // widget (added lazily after its MenuPopup) is deleted before the popup.
  // The token lets it notice a MenuPopup that went away first instead of
  // calling through a stale handler_.
  std::weak_ptr<char> alive_;
};

}  // namespace

// ===========================================================================
// MenuPopup
// ===========================================================================

struct MenuPopup::Impl : SubMenuWidget::Handler {
  Impl(MenuPopup& w, App& a) : widget(w), app(a), alive(std::make_shared<char>(0)) {}
  ~Impl() override = default;

  MenuPopup& widget;
  App& app;
  // Expires with this Impl; SubMenuWidget (owned by the window) checks it.
  std::shared_ptr<char> alive;

  bool open = false;
  std::vector<MenuItem> items;
  RectF anchor;
  std::function<void(const std::string&)> on_choose;
  int sel = -1;           // highlighted / chosen item in items
  float scroll = 0.0f;    // pixels scrolled into the list

  // One level of submenu.
  bool sub_open = false;
  int sub_parent = -1;  // index in items whose submenu is open
  std::vector<MenuItem> sub_items;
  int sub_sel = -1;
  float sub_scroll = 0.0f;
  bool sub_active = false;  // keyboard focus is in the submenu
  SubMenuWidget* sub_widget = nullptr;

  float win_w() const { return float(app.window ? app.window->w() : 800); }
  float win_h() const { return float(app.window ? app.window->h() : 600); }

  float main_max_scroll() const {
    return std::max(0.0f, menu_content_height(items) - float(widget.h()));
  }
  float sub_max_scroll() const {
    return std::max(0.0f, menu_content_height(sub_items) - float(sub_widget ? sub_widget->h() : 0));
  }
  void clamp_main_scroll() { scroll = clampf(scroll, 0.0f, main_max_scroll()); }
  void clamp_sub_scroll() { sub_scroll = clampf(sub_scroll, 0.0f, sub_max_scroll()); }

  void ensure_visible(int idx) {
    if (idx < 0 || idx >= int(items.size())) return;
    const float view_h = float(widget.h());
    const float top = menu_content_y(items, idx);
    const float bottom = top + menu_item_height(items[size_t(idx)]);
    if (top - scroll < 0.0f) scroll = top;
    else if (bottom - scroll > view_h) scroll = bottom - view_h;
    clamp_main_scroll();
  }

  void ensure_sub_visible() {
    if (!sub_widget || sub_sel < 0 || sub_sel >= int(sub_items.size())) return;
    const float view_h = float(sub_widget->h());
    const float top = menu_content_y(sub_items, sub_sel);
    const float bottom = top + menu_item_height(sub_items[size_t(sub_sel)]);
    if (top - sub_scroll < 0.0f) sub_scroll = top;
    else if (bottom - sub_scroll > view_h) sub_scroll = bottom - view_h;
    clamp_sub_scroll();
  }

  // ----- submenu geometry and lifecycle ------------------------------------

  // Beside the parent item (right when it fits, else left), clamped to the
  // window.
  void submenu_rect(float& sx, float& sy, float& sw, float& sh) const {
    const float ww = win_w(), wh = win_h();
    const float desired_w = menu_desired_width(sub_items);
    const float content_h = menu_content_height(sub_items);
    sw = std::min(desired_w, std::max(80.0f, ww - 8.0f));
    sh = std::min(content_h, std::max(kMenuLineH, wh - 20.0f));
    sx = float(widget.x()) + float(widget.w()) - 2.0f;
    if (sx + sw > ww - 4.0f) sx = float(widget.x()) + 2.0f - sw;
    sx = clampf(sx, 4.0f, std::max(4.0f, ww - 4.0f - sw));
    const float item_top = float(widget.y()) + menu_content_y(items, sub_parent) - scroll;
    sy = item_top;
    if (sy + sh > wh - 4.0f) sy = wh - 4.0f - sh;
    if (sy < 4.0f) sy = 4.0f;
    if (sy + sh > wh - 4.0f) sy = std::max(4.0f, wh - 4.0f - sh);
  }

  void hide_sub_widget() {
    if (sub_widget && sub_widget->visible()) sub_widget->hide();
  }

  void close_submenu() {
    const bool had = sub_open || sub_parent >= 0;
    sub_open = false;
    sub_parent = -1;
    sub_items.clear();
    sub_sel = -1;
    sub_scroll = 0.0f;
    sub_active = false;
    hide_sub_widget();
    if (had && open) widget.redraw();
  }

  void open_submenu(int idx, bool keyboard) {
    if (idx < 0 || idx >= int(items.size())) return;
    const MenuItem& it = items[size_t(idx)];
    if (!menu_item_enabled(it) || it.submenu.empty()) return;
    if (!app.window) return;
    if (sub_open && sub_parent == idx) {
      if (keyboard) sub_active = true;
      return;
    }
    if (!sub_widget) {
      // Created lazily, added to the window and owned by it from then on (the
      // window deletes its children; MenuPopup never deletes this widget).
      sub_widget = new SubMenuWidget();
      sub_widget->handler_ = this;
      sub_widget->alive_ = alive;
      app.window->add(sub_widget);
      sub_widget->hide();
    }
    sub_items = it.submenu;
    sub_parent = idx;
    sub_sel = menu_step(sub_items, -1, 1);
    sub_scroll = 0.0f;
    sub_active = keyboard;
    sel = idx;
    ensure_visible(idx);

    float sx = 0.0f, sy = 0.0f, sw = 0.0f, sh = 0.0f;
    submenu_rect(sx, sy, sw, sh);
    sub_widget->resize(int(std::lround(sx)), int(std::lround(sy)), int(std::lround(sw)),
                       int(std::lround(sh)));
    sub_open = true;
    ensure_sub_visible();
    clamp_sub_scroll();
    sub_widget->show();
    bring_to_front(sub_widget);
    sub_widget->redraw();
    widget.redraw();
  }

  // ----- painting ------------------------------------------------------------

  void draw_main() {
    const Theme& th = app.theme();
    const float w = float(widget.w());
    const float h = float(widget.h());
    draw_popup_frame(w, h, th);
    gfx::push_clip(0.0f, 0.0f, w, h);
    draw_menu_list(items, sel, scroll, w, h, th);
    gfx::pop_clip();
  }

  void submenu_draw(SubMenuWidget& sw) override {
    if (!sub_open) return;
    gfx::set_origin(float(sw.x()), float(sw.y()));
    gfx::push_clip(0.0f, 0.0f, float(sw.w()), float(sw.h()));
    const Theme& th = app.theme();
    draw_popup_frame(float(sw.w()), float(sw.h()), th);
    draw_menu_list(sub_items, sub_sel, sub_scroll, float(sw.w()), float(sw.h()), th);
    gfx::pop_clip();
    gfx::set_origin(0.0f, 0.0f);
  }

  // ----- choosing ------------------------------------------------------------

  // The menu closes first, then the callback runs (it may open another popup
  // or dialog). App handles refocusing the editor after the choice.
  void choose(const std::string& id) {
    // Copies first: closing or the callback itself (which may reopen this very
    // menu) can replace items/on_choose while the call is in flight.
    const std::string chosen = id;
    auto cb = on_choose;
    widget.close();
    if (cb) cb(chosen);
  }

  void activate_main(int idx) {
    if (idx < 0 || idx >= int(items.size())) return;
    const MenuItem& it = items[size_t(idx)];
    if (!menu_item_enabled(it)) return;
    if (!it.submenu.empty()) {
      open_submenu(idx, true);
      return;
    }
    choose(it.id);
  }

  void activate_sub(int idx) {
    if (idx < 0 || idx >= int(sub_items.size())) return;
    const MenuItem& it = sub_items[size_t(idx)];
    if (!menu_item_enabled(it)) return;
    if (!it.submenu.empty()) {
      // Only one level of submenus is offered; a nested parent picks itself
      // when it has an id.
      if (!it.id.empty()) choose(it.id);
      return;
    }
    choose(it.id);
  }

  // ----- keyboard ------------------------------------------------------------

  void main_moved() {
    if (sub_open && sub_parent >= 0 && sub_parent != sel) close_submenu();
    ensure_visible(sel);
    widget.redraw();
  }

  bool key_main() {
    switch (Fl::event_key()) {
      case FL_Up:
        sel = menu_step(items, sel, -1);
        main_moved();
        return true;
      case FL_Down:
        sel = menu_step(items, sel, +1);
        main_moved();
        return true;
      case FL_Home:
        sel = menu_step(items, -1, 1);
        main_moved();
        return true;
      case FL_End:
        sel = menu_last_enabled(items);
        main_moved();
        return true;
      case FL_Enter:
      case FL_KP_Enter:
      case ' ':
        activate_main(sel);
        return true;
      case FL_Right:
        if (sub_open && sub_parent >= 0) {
          // Move the keyboard into the submenu.
          sub_active = true;
          if (sub_sel < 0) sub_sel = menu_step(sub_items, -1, 1);
          ensure_sub_visible();
          if (sub_widget) sub_widget->redraw();
        } else if (sel >= 0 && sel < int(items.size()) &&
                   menu_item_has_sub(items[size_t(sel)])) {
          open_submenu(sel, true);
        }
        return true;
      case FL_Left:
        if (sub_open) close_submenu();
        return true;
      case FL_Escape:
        if (sub_open) {
          close_submenu();
        } else {
          widget.close();
          app.focus_editor();
        }
        return true;
      default:
        return false;
    }
  }

  bool key_sub() {
    switch (Fl::event_key()) {
      case FL_Up:
        sub_sel = menu_step(sub_items, sub_sel, -1);
        ensure_sub_visible();
        if (sub_widget) sub_widget->redraw();
        return true;
      case FL_Down:
        sub_sel = menu_step(sub_items, sub_sel, +1);
        ensure_sub_visible();
        if (sub_widget) sub_widget->redraw();
        return true;
      case FL_Home:
        sub_sel = menu_step(sub_items, -1, 1);
        ensure_sub_visible();
        if (sub_widget) sub_widget->redraw();
        return true;
      case FL_End:
        sub_sel = menu_last_enabled(sub_items);
        ensure_sub_visible();
        if (sub_widget) sub_widget->redraw();
        return true;
      case FL_Enter:
      case FL_KP_Enter:
      case ' ':
        activate_sub(sub_sel);
        return true;
      case FL_Left:
      case FL_Escape:
        close_submenu();
        return true;
      case FL_Right:
        return true;
      default:
        return false;
    }
  }

  bool on_key() {
    if (sub_open && sub_active) return key_sub();
    return key_main();
  }

  // ----- mouse on the main menu ----------------------------------------------

  int mouse_main(int event) {
    const float ly = float(Fl::event_y() - widget.y());
    switch (event) {
      case FL_ENTER:
      case FL_MOVE: {
        const int idx = menu_item_at(items, scroll, ly, float(widget.h()));
        if (idx < 0 || !menu_item_enabled(items[size_t(idx)])) return 1;
        if (menu_item_has_sub(items[size_t(idx)])) {
          // Hovering a submenu parent opens its submenu at once.
          const bool already = sub_open && sub_parent == idx;
          if (sel != idx) {
            sel = idx;
            ensure_visible(sel);
            widget.redraw();
          }
          if (!already) open_submenu(idx, false);
        } else {
          bool changed = false;
          if (sel != idx) {
            sel = idx;
            ensure_visible(sel);
            changed = true;
          }
          if (sub_open) {
            close_submenu();
            changed = false;
          }
          if (changed) widget.redraw();
        }
        return 1;
      }
      case FL_PUSH: {
        if (Fl::event_button() != FL_LEFT_MOUSE) return 1;
        const int idx = menu_item_at(items, scroll, ly, float(widget.h()));
        if (idx < 0) return 1;
        const MenuItem& it = items[size_t(idx)];
        if (!menu_item_enabled(it)) return 1;
        sel = idx;
        if (!it.submenu.empty()) {
          if (sub_open && sub_parent == idx) close_submenu();
          else open_submenu(idx, false);
          widget.redraw();
        } else {
          choose(it.id);
        }
        return 1;
      }
      case FL_MOUSEWHEEL: {
        if (Fl::event_dy() != 0) {
          scroll = clampf(scroll + wheel_delta(kMenuWheelStep), 0.0f, main_max_scroll());
          widget.redraw();
        }
        return 1;
      }
      case FL_FOCUS:
      case FL_UNFOCUS:
      case FL_LEAVE:
        return 1;
      default:
        return 0;
    }
  }

  // ----- mouse on the submenu widget -----------------------------------------

  int submenu_handle(SubMenuWidget& sw, int event) override {
    if (!sub_open) return 0;
    const float ly = float(Fl::event_y() - sw.y());
    switch (event) {
      case FL_ENTER:
      case FL_MOVE: {
        const int idx = menu_item_at(sub_items, sub_scroll, ly, float(sw.h()));
        if (idx >= 0 && menu_item_enabled(sub_items[size_t(idx)])) {
          const bool changed = sub_sel != idx;
          sub_sel = idx;
          sub_active = true;
          if (changed) sw.redraw();
        }
        return 1;
      }
      case FL_PUSH: {
        if (Fl::event_button() != FL_LEFT_MOUSE) return 1;
        const int idx = menu_item_at(sub_items, sub_scroll, ly, float(sw.h()));
        if (idx < 0 || !menu_item_enabled(sub_items[size_t(idx)])) return 1;
        sub_sel = idx;
        sub_active = true;
        activate_sub(idx);
        return 1;
      }
      case FL_MOUSEWHEEL: {
        if (Fl::event_dy() != 0) {
          sub_scroll = clampf(sub_scroll + wheel_delta(kMenuWheelStep), 0.0f, sub_max_scroll());
          sw.redraw();
        }
        return 1;
      }
      case FL_FOCUS:
      case FL_UNFOCUS:
      case FL_LEAVE:
        return 1;
      default:
        return 0;
    }
  }

  // ----- opening -------------------------------------------------------------

  void show(std::vector<MenuItem> new_items, RectF anchor_rect,
            std::function<void(const std::string&)> cb) {
    // Hide any submenu of the previous menu.
    sub_open = false;
    sub_parent = -1;
    sub_items.clear();
    sub_sel = -1;
    sub_scroll = 0.0f;
    sub_active = false;
    hide_sub_widget();

    items = std::move(new_items);
    anchor = anchor_rect;
    on_choose = std::move(cb);
    scroll = 0.0f;
    sel = menu_step(items, -1, 1);

    // A menu with no lines at all closes at once; a menu whose lines are all
    // disabled still opens (with nothing selectable), and without a window
    // there is nowhere to show it.
    bool has_line = false;
    for (const MenuItem& it : items) {
      if (it.kind == MenuItem::Kind::Item) {
        has_line = true;
        break;
      }
    }
    if (!has_line || !app.window) {
      open = false;
      if (widget.visible()) widget.hide();
      return;
    }

    const float ww = win_w(), wh = win_h();
    float w = menu_desired_width(items);
    w = std::min(w, std::max(80.0f, ww - 8.0f));
    const float content = menu_content_height(items);
    const float h = std::min(content, std::max(kMenuLineH, wh - 20.0f));

    float x = anchor.x;
    if (x + w > ww - 4.0f) x = ww - 4.0f - w;
    if (x < 4.0f) x = 4.0f;
    float y = anchor.bottom() + 2.0f;
    if (y + h > wh - 4.0f) y = anchor.top() - 2.0f - h;  // flip above the anchor
    if (y < 4.0f) y = std::max(4.0f, wh - 4.0f - h);
    if (y + h > wh - 4.0f) y = std::max(4.0f, wh - 4.0f - h);
    widget.resize(int(std::lround(x)), int(std::lround(y)), int(std::lround(w)),
                  int(std::lround(h)));

    open = true;
    clamp_main_scroll();
    widget.show();
    bring_to_front(&widget);
    widget.take_focus();
    widget.redraw();
  }
};

MenuPopup::MenuPopup(App& app)
    : Fl_Widget(0, 0, 10, 10), app_(app), impl_(std::make_unique<Impl>(*this, app)) {
  hide();
}

MenuPopup::~MenuPopup() = default;

void MenuPopup::show_items(std::vector<MenuItem> items, RectF anchor,
                           std::function<void(const std::string&)> on_choose) {
  impl_->show(std::move(items), anchor, std::move(on_choose));
}

void MenuPopup::close() {
  impl_->close_submenu();
  const bool was_open = impl_->open;
  impl_->open = false;
  impl_->sel = -1;
  impl_->scroll = 0.0f;
  if (visible()) hide();
  if (was_open) redraw();
}

bool MenuPopup::is_open() const { return impl_->open; }

bool MenuPopup::contains(int wx, int wy) const {
  if (!impl_->open) return false;
  if (point_in_widget(*this, wx, wy)) return true;
  if (impl_->sub_open && impl_->sub_widget && point_in_widget(*impl_->sub_widget, wx, wy)) return true;
  return false;
}

bool MenuPopup::hit_anchor(int wx, int wy) const {
  return impl_->open && impl_->anchor.contains(float(wx), float(wy));
}

void MenuPopup::draw() {
  if (!impl_->open) return;
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0.0f, 0.0f, float(w()), float(h()));
  impl_->draw_main();
  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);
}

int MenuPopup::handle(int event) {
  if (!impl_->open) return 0;
  switch (event) {
    case FL_FOCUS:
    case FL_UNFOCUS:
      return 1;
    case FL_KEYDOWN:
      return impl_->on_key() ? 1 : 0;
    default:
      return impl_->mouse_main(event);
  }
}

// ===========================================================================
// OutlinePopup
// ===========================================================================

struct OutlinePopup::Impl {
  Impl(OutlinePopup& w, App& a) : widget(w), app(a) {}
  OutlinePopup& widget;
  App& app;

  bool open = false;
  TextField filter;
  RectF anchor;
  double opened_at = 0.0;
  float scroll = 0.0f;
  int selected = -1;  // index among the shown headings; -1 = none
  float field_xoff = 0.0f;

  // Layout in widget-local coordinates, refreshed by relayout().
  float field_x = kPanelPad;
  float field_y = kPanelPad;
  float field_w = kOutlineWidth - 2.0f * kPanelPad;
  float field_h = kOutlineFieldH;
  float list_x = kPanelPad;
  float list_y = kPanelPad + kOutlineFieldH + kOutlineGap;
  float list_w = kOutlineWidth - 2.0f * kPanelPad;
  float list_h = kOutlineRowH;

  float win_w() const { return float(app.window ? app.window->w() : 800); }
  float win_h() const { return float(app.window ? app.window->h() : 600); }

  const std::vector<core::HeadingEntry>& headings() const {
    return app.doc().structure.defs.headings;
  }

  std::string query() const { return lower_utf8(trim_ws(filter.text)); }

  // The headings that pass the filter, in document order.
  std::vector<const core::HeadingEntry*> shown() const {
    const std::string q = query();
    const std::vector<core::HeadingEntry>& all = headings();
    std::vector<const core::HeadingEntry*> out;
    out.reserve(all.size());
    for (const core::HeadingEntry& h : all) {
      if (q.empty() || lower_utf8(h.text).find(q) != std::string::npos) out.push_back(&h);
    }
    return out;
  }

  float max_scroll(size_t count) const {
    return std::max(0.0f, float(count) * kOutlineRowH - list_h);
  }
  void clamp_scroll(size_t count) { scroll = clampf(scroll, 0.0f, max_scroll(count)); }

  void ensure_selected_visible(size_t count) {
    if (selected < 0 || selected >= int(count)) return;
    const float top = float(selected) * kOutlineRowH;
    const float bottom = top + kOutlineRowH;
    if (top - scroll < 0.0f) scroll = top;
    else if (bottom - scroll > list_h) scroll = bottom - list_h;
    clamp_scroll(count);
  }

  // Sizes and places the popup for the current headings and filter.
  void relayout() {
    if (!open) return;
    const float ww = win_w(), wh = win_h();
    const size_t count = shown().size();
    const int lines = std::max<int>(1, int(count));
    const float width = std::min(kOutlineWidth, std::max(80.0f, ww - 20.0f));
    float want_list = std::min(kOutlineListMaxH, float(lines) * kOutlineRowH);
    const float chrome = kPanelPad + kOutlineFieldH + kOutlineGap + kPanelPad;
    // In a very short window the list gives way so the panel stays visible.
    const float max_list = std::max(kOutlineRowH, wh - 8.0f - chrome);
    if (want_list > max_list) want_list = max_list;
    const float height = chrome + want_list;

    // Right-aligned under the anchor (the outline button), kept in the window.
    float x = std::max(anchor.right() - width, 10.0f);
    x = clampf(x, 4.0f, std::max(4.0f, ww - 4.0f - width));
    float y = anchor.bottom() + 2.0f;
    if (y + height > wh - 4.0f) y = std::max(4.0f, wh - 4.0f - height);
    if (y < 4.0f) y = 4.0f;
    widget.resize(int(std::lround(x)), int(std::lround(y)), int(std::lround(width)),
                  int(std::lround(height)));
    const float iw = float(widget.w());
    const float ih = float(widget.h());
    field_x = kPanelPad;
    field_y = kPanelPad;
    field_w = iw - 2.0f * kPanelPad;
    field_h = kOutlineFieldH;
    list_x = kPanelPad;
    list_y = kPanelPad + kOutlineFieldH + kOutlineGap;
    list_w = iw - 2.0f * kPanelPad;
    list_h = std::max(kOutlineRowH, ih - chrome);
    clamp_scroll(count);
    ensure_selected_visible(count);
  }

  bool in_field(float lx, float ly) const {
    return lx >= field_x && lx <= field_x + field_w && ly >= field_y && ly <= field_y + field_h;
  }

  // Index of the shown row under local y, or -1.
  int row_at(float ly, size_t count) const {
    if (ly < list_y || ly >= list_y + list_h) return -1;
    const float local = ly - list_y + scroll;
    const int i = int(std::floor(local / kOutlineRowH));
    return (i >= 0 && i < int(count)) ? i : -1;
  }

  void jump_to(const core::HeadingEntry& h) {
    const size_t line = size_t(h.line);
    widget.close();
    app.jump_to_line(line);
  }

  void activate_selected() {
    const std::vector<const core::HeadingEntry*> rows = shown();
    if (rows.empty()) return;
    int idx = selected;
    if (idx < 0 || idx >= int(rows.size())) idx = 0;
    jump_to(*rows[size_t(idx)]);
  }

  void draw() {
    const Theme& th = app.theme();
    const float w = float(widget.w());
    const float h = float(widget.h());
    draw_popup_frame(w, h, th);
    field_xoff = draw_text_field(field_x, field_y, field_w, field_h, filter,
                                 app.t(i18n::Msg::FilterPlaceholder), th);

    const std::vector<const core::HeadingEntry*> rows = shown();
    gfx::push_clip(list_x, list_y, list_w, list_h);
    if (rows.empty()) {
      const char* msg =
          headings().empty() ? app.t(i18n::Msg::NoHeadings) : app.t(i18n::Msg::NoMatches);
      const float base = baseline_in(list_y, kOutlineRowH, FontFace::Body, kSmallPx);
      gfx::text(list_x + 4.0f, base, msg, FontFace::Body, kSmallPx, th.faint);
    } else {
      for (int i = 0; i < int(rows.size()); ++i) {
        const float top = list_y + float(i) * kOutlineRowH - scroll;
        if (top + kOutlineRowH <= list_y || top >= list_y + list_h) continue;
        const core::HeadingEntry& hd = *rows[size_t(i)];
        const float px = hd.level <= 1 ? 15.0f : 14.0f;
        const float indent = 12.0f * float(hd.level > 0 ? hd.level - 1 : 0);
        if (i == selected) gfx::fill_rounded(list_x, top, list_w, kOutlineRowH, 3.0f, th.selection);
        const std::string title =
            hd.text.empty() ? std::string(app.t(i18n::Msg::Untitled)) : hd.text;
        const float base = baseline_in(top, kOutlineRowH, FontFace::Body, px);
        gfx::text(list_x + indent + 4.0f, base, title, FontFace::Body, px, th.text);
      }
    }
    gfx::pop_clip();
    draw_scrollbar(w - 7.0f, list_y, list_h, float(rows.size()) * kOutlineRowH, list_h, scroll, th);
  }

  bool on_key() {
    switch (Fl::event_key()) {
      case FL_Escape:
        widget.close();
        app.focus_editor();
        return true;
      case FL_Up:
      case FL_Down: {
        const int n = int(shown().size());
        if (n > 0) {
          const int dir = Fl::event_key() == FL_Down ? 1 : -1;
          if (selected < 0) selected = dir > 0 ? 0 : n - 1;
          else selected = (selected + dir + n) % n;
          ensure_selected_visible(size_t(n));
        }
        widget.redraw();
        return true;
      }
      case FL_Enter:
      case FL_KP_Enter:
        activate_selected();
        return true;
      default:
        break;
    }
    const FieldKey fk = field_key(filter);
    if (fk == FieldKey::None) return false;
    if (fk == FieldKey::Edited) {
      selected = -1;
      scroll = 0.0f;
      relayout();
    }
    widget.redraw();
    return true;
  }

  int on_mouse(int event) {
    switch (event) {
      case FL_ENTER:
      case FL_MOVE: {
        const float lx = float(Fl::event_x() - widget.x());
        const float ly = float(Fl::event_y() - widget.y());
        int idx = -1;
        if (lx >= list_x && lx <= list_x + list_w) idx = row_at(ly, shown().size());
        if (idx != selected) {
          selected = idx;
          widget.redraw();
        }
        return 1;
      }
      case FL_PUSH: {
        if (Fl::event_button() != FL_LEFT_MOUSE) return 1;
        const float lx = float(Fl::event_x() - widget.x());
        const float ly = float(Fl::event_y() - widget.y());
        if (in_field(lx, ly)) {
          place_caret_at(filter, lx - (field_x + 8.0f - field_xoff));
          widget.redraw();
          return 1;
        }
        const std::vector<const core::HeadingEntry*> rows = shown();
        if (lx >= list_x && lx <= list_x + list_w) {
          const int idx = row_at(ly, rows.size());
          if (idx >= 0) {
            selected = idx;
            jump_to(*rows[size_t(idx)]);
            return 1;
          }
        }
        return 1;
      }
      case FL_MOUSEWHEEL: {
        if (Fl::event_dy() != 0) {
          const size_t n = shown().size();
          scroll = clampf(scroll + wheel_delta(kWheelListStep), 0.0f, max_scroll(n));
          widget.redraw();
        }
        return 1;
      }
      case FL_LEAVE:
        if (selected >= 0) {
          selected = -1;
          widget.redraw();
        }
        return 1;
      case FL_FOCUS:
      case FL_UNFOCUS:
        return 1;
      default:
        return 0;
    }
  }
};

OutlinePopup::OutlinePopup(App& app)
    : Fl_Widget(0, 0, 10, 10), app_(app), impl_(std::make_unique<Impl>(*this, app)) {
  hide();
}

OutlinePopup::~OutlinePopup() = default;

void OutlinePopup::open_at(RectF anchor_window) {
  impl_->open = true;
  impl_->filter.clear();
  impl_->anchor = anchor_window;
  impl_->opened_at = app_.now();
  impl_->scroll = 0.0f;
  impl_->selected = -1;
  impl_->relayout();
  show();
  bring_to_front(this);
  take_focus();
  redraw();
}

void OutlinePopup::close() {
  impl_->open = false;
  if (visible()) hide();
}

void OutlinePopup::reset_filter() {
  impl_->filter.clear();
  impl_->selected = -1;
  impl_->scroll = 0.0f;
  if (impl_->open) {
    impl_->relayout();
    redraw();
  }
}

bool OutlinePopup::is_open() const { return impl_->open; }

bool OutlinePopup::contains(int wx, int wy) const {
  return impl_->open && point_in_widget(*this, wx, wy);
}

bool OutlinePopup::hit_anchor(int wx, int wy) const {
  return impl_->open && impl_->anchor.contains(float(wx), float(wy));
}

void OutlinePopup::draw() {
  if (!impl_->open) return;
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0.0f, 0.0f, float(w()), float(h()));
  impl_->draw();
  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);
}

int OutlinePopup::handle(int event) {
  if (!impl_->open) return 0;
  switch (event) {
    case FL_FOCUS:
    case FL_UNFOCUS:
      return 1;
    case FL_KEYDOWN:
      return impl_->on_key() ? 1 : 0;
    default:
      return impl_->on_mouse(event);
  }
}

// ===========================================================================
// LanguagePickerPopup
// ===========================================================================

struct LanguagePickerPopup::Impl {
  Impl(LanguagePickerPopup& w, App& a) : widget(w), app(a) {}
  LanguagePickerPopup& widget;
  App& app;

  bool open = false;
  size_t line_no = 0;
  RectF anchor;
  std::string present;  // the block's current language (any case / tag)
  TextField filter;
  std::vector<std::string> matches;
  int selected = -1;
  float scroll = 0.0f;
  float field_xoff = 0.0f;

  float field_x = kPanelPad;
  float field_y = kPanelPad;
  float field_w = kLangWidth - 2.0f * kPanelPad;
  float field_h = kLangFieldH;
  float list_x = kPanelPad;
  float list_y = kPanelPad + kLangFieldH + kOutlineGap;
  float list_w = kLangWidth - 2.0f * kPanelPad;
  float list_h = kLangEmptyListH;

  float win_w() const { return float(app.window ? app.window->w() : 800); }
  float win_h() const { return float(app.window ? app.window->h() : 600); }

  float max_scroll() const {
    return std::max(0.0f, float(matches.size()) * kLangRowH - list_h);
  }
  void clamp_scroll() { scroll = clampf(scroll, 0.0f, max_scroll()); }

  void ensure_selected_visible() {
    if (selected < 0 || selected >= int(matches.size())) return;
    const float top = float(selected) * kLangRowH;
    const float bottom = top + kLangRowH;
    if (top - scroll < 0.0f) scroll = top;
    else if (bottom - scroll > list_h) scroll = bottom - list_h;
    clamp_scroll();
  }

  // Recomputes matches after the filter changed; back to the first row.
  void refilter() {
    matches = matching_languages(filter.text, present);
    selected = matches.empty() ? -1 : 0;
    scroll = 0.0f;
    relayout();
  }

  void relayout() {
    if (!open) return;
    const float ww = win_w(), wh = win_h();
    const float width = std::min(kLangWidth, std::max(80.0f, ww - 20.0f));
    const float chrome = kPanelPad + kLangFieldH + kOutlineGap + kPanelPad;
    float want_list = matches.empty()
                          ? kLangEmptyListH
                          : std::min(kLangListMaxH, float(matches.size()) * kLangRowH);
    const float max_list = std::max(0.0f, wh - 8.0f - chrome);
    if (want_list > max_list) want_list = std::max(kLangEmptyListH, max_list);
    const float height = chrome + want_list;

    float x = anchor.x;
    const float max_x = std::max(4.0f, ww - 4.0f - width);
    x = clampf(x, 8.0f, max_x);
    float y = anchor.bottom() + 2.0f;
    if (y + height > wh - 4.0f) y = anchor.top() - 2.0f - height;
    if (y < 4.0f) y = std::max(4.0f, wh - 4.0f - height);
    if (y + height > wh - 4.0f) y = std::max(4.0f, wh - 4.0f - height);
    widget.resize(int(std::lround(x)), int(std::lround(y)), int(std::lround(width)),
                  int(std::lround(height)));
    const float iw = float(widget.w());
    const float ih = float(widget.h());
    field_x = kPanelPad;
    field_y = kPanelPad;
    field_w = iw - 2.0f * kPanelPad;
    field_h = kLangFieldH;
    list_x = kPanelPad;
    list_y = kPanelPad + kLangFieldH + kOutlineGap;
    list_w = iw - 2.0f * kPanelPad;
    list_h = matches.empty() ? kLangEmptyListH : std::max(0.0f, ih - chrome);
    clamp_scroll();
    ensure_selected_visible();
  }

  bool in_field(float lx, float ly) const {
    return lx >= field_x && lx <= field_x + field_w && ly >= field_y && ly <= field_y + field_h;
  }

  int row_at(float ly) const {
    if (ly < list_y || ly >= list_y + list_h) return -1;
    const float local = ly - list_y + scroll;
    const int i = int(std::floor(local / kLangRowH));
    return (i >= 0 && i < int(matches.size())) ? i : -1;
  }

  // Closes the popup first; App applies the language and refocuses the editor.
  void pick(const std::string& name) {
    const size_t line = line_no;
    widget.close();
    app.apply_code_language(line, name);
  }

  void draw() {
    const Theme& th = app.theme();
    const float w = float(widget.w());
    const float h = float(widget.h());
    draw_popup_frame(w, h, th);
    field_xoff = draw_text_field(field_x, field_y, field_w, field_h, filter,
                                 "Type a language, or pick one below", th);
    const float gap_w = gfx::text_width("    ", FontFace::Body, kUiPx);
    gfx::push_clip(list_x, list_y, list_w, list_h);
    for (int i = 0; i < int(matches.size()); ++i) {
      const float top = list_y + float(i) * kLangRowH - scroll;
      if (top + kLangRowH <= list_y || top >= list_y + list_h) continue;
      const std::string& name = matches[size_t(i)];
      if (i == selected) gfx::fill_rounded(list_x, top, list_w, kLangRowH, 2.0f, th.selection);
      const float base = baseline_in(top, kLangRowH, FontFace::Body, kUiPx);
      const float tx = list_x + 6.0f;
      const float name_w = gfx::text(tx, base, name, FontFace::Body, kUiPx, th.text);
      const std::string tag = fence_tag(name);
      gfx::text(tx + name_w + gap_w, base, tag, FontFace::Body, kUiPx, th.faint);
    }
    gfx::pop_clip();
    draw_scrollbar(w - 7.0f, list_y, list_h, float(matches.size()) * kLangRowH, list_h, scroll, th);
  }

  bool on_key() {
    switch (Fl::event_key()) {
      case FL_Escape:
        widget.close();
        app.focus_editor();
        return true;
      case FL_Enter:
      case FL_KP_Enter: {
        if (!matches.empty()) {
          int idx = selected;
          if (idx < 0 || idx >= int(matches.size())) idx = 0;
          const std::string name = matches[size_t(idx)];
          pick(name);
        }
        return true;
      }
      case FL_Up:
      case FL_Down: {
        const int n = int(matches.size());
        if (n > 0) {
          if (selected < 0) selected = 0;
          else if (Fl::event_key() == FL_Down) selected = std::min(selected + 1, n - 1);
          else selected = std::max(selected - 1, 0);
          ensure_selected_visible();
          widget.redraw();
        }
        return true;
      }
      case FL_Page_Up:
      case FL_Page_Down: {
        const int n = int(matches.size());
        if (n > 0) {
          const int page = std::max(1, int(list_h / kLangRowH));
          if (selected < 0) selected = 0;
          else if (Fl::event_key() == FL_Page_Down) selected = std::min(selected + page, n - 1);
          else selected = std::max(selected - page, 0);
          ensure_selected_visible();
          widget.redraw();
        }
        return true;
      }
      default:
        break;
    }
    const FieldKey fk = field_key(filter);
    if (fk == FieldKey::None) return false;
    if (fk == FieldKey::Edited) {
      refilter();
    }
    widget.redraw();
    return true;
  }

  int on_mouse(int event) {
    switch (event) {
      case FL_ENTER:
      case FL_MOVE: {
        const float ly = float(Fl::event_y() - widget.y());
        const int idx = row_at(ly);
        if (idx >= 0 && idx != selected) {
          selected = idx;
          widget.redraw();
        }
        return 1;
      }
      case FL_PUSH: {
        if (Fl::event_button() != FL_LEFT_MOUSE) return 1;
        const float lx = float(Fl::event_x() - widget.x());
        const float ly = float(Fl::event_y() - widget.y());
        if (in_field(lx, ly)) {
          place_caret_at(filter, lx - (field_x + 8.0f - field_xoff));
          widget.redraw();
          return 1;
        }
        const int idx = row_at(ly);
        if (idx >= 0) {
          selected = idx;
          const std::string name = matches[size_t(idx)];
          pick(name);
          return 1;
        }
        return 1;
      }
      case FL_MOUSEWHEEL: {
        if (Fl::event_dy() != 0) {
          scroll = clampf(scroll + wheel_delta(kWheelListStep), 0.0f, max_scroll());
          widget.redraw();
        }
        return 1;
      }
      case FL_FOCUS:
      case FL_UNFOCUS:
      case FL_LEAVE:
        return 1;
      default:
        return 0;
    }
  }
};

LanguagePickerPopup::LanguagePickerPopup(App& app)
    : Fl_Widget(0, 0, 10, 10), app_(app), impl_(std::make_unique<Impl>(*this, app)) {
  hide();
}

LanguagePickerPopup::~LanguagePickerPopup() = default;

void LanguagePickerPopup::show_for(size_t line, RectF anchor_window,
                                   const std::string& current_lang) {
  impl_->line_no = line;
  impl_->anchor = anchor_window;
  impl_->present = current_lang;
  impl_->filter.clear();
  impl_->matches = matching_languages("", impl_->present);
  impl_->selected = impl_->matches.empty() ? -1 : 0;
  impl_->scroll = 0.0f;
  impl_->open = true;
  impl_->relayout();
  show();
  bring_to_front(this);
  take_focus();
  redraw();
}

void LanguagePickerPopup::close() {
  impl_->open = false;
  if (visible()) hide();
}

std::optional<size_t> LanguagePickerPopup::line() const {
  if (!impl_->open) return std::nullopt;
  return impl_->line_no;
}

bool LanguagePickerPopup::is_open() const { return impl_->open; }

bool LanguagePickerPopup::contains(int wx, int wy) const {
  return impl_->open && point_in_widget(*this, wx, wy);
}

bool LanguagePickerPopup::hit_anchor(int wx, int wy) const {
  return impl_->open && impl_->anchor.contains(float(wx), float(wy));
}

void LanguagePickerPopup::draw() {
  if (!impl_->open) return;
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0.0f, 0.0f, float(w()), float(h()));
  impl_->draw();
  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);
}

int LanguagePickerPopup::handle(int event) {
  if (!impl_->open) return 0;
  switch (event) {
    case FL_FOCUS:
    case FL_UNFOCUS:
      return 1;
    case FL_KEYDOWN:
      return impl_->on_key() ? 1 : 0;
    default:
      return impl_->on_mouse(event);
  }
}

// ===========================================================================
// TablePickerPopup
// ===========================================================================

struct TablePickerPopup::Impl {
  Impl(TablePickerPopup& w, App& a) : widget(w), app(a) {}
  TablePickerPopup& widget;
  App& app;

  bool open = false;
  RectF anchor;
  // Rows and columns under the pointer (1..10 for the highlighted block);
  // 0, 0 when the pointer is not over the grid.
  int hover_r = 0, hover_c = 0;

  // Layout in widget-local coordinates.
  float title_x = kTablePad;
  float title_y = kTablePad;
  float grid_x = kTablePad;
  float grid_y = kTablePad + kTableTitleH + kTableGapY;
  float summary_y = kTablePad + kTableTitleH + kTableGapY + kTableGridH + kTableGapY;

  float win_w() const { return float(app.window ? app.window->w() : 800); }
  float win_h() const { return float(app.window ? app.window->h() : 600); }

  void position() {
    const float ww = win_w(), wh = win_h();
    float x = anchor.x;
    if (x + kTablePanelW > ww - 4.0f) x = ww - 4.0f - kTablePanelW;
    if (x < 4.0f) x = 4.0f;
    float y = anchor.bottom() + 2.0f;
    if (y + kTablePanelH > wh - 4.0f) y = anchor.top() - 2.0f - kTablePanelH;
    if (y < 4.0f) y = std::max(4.0f, wh - 4.0f - kTablePanelH);
    if (y + kTablePanelH > wh - 4.0f) y = std::max(4.0f, wh - 4.0f - kTablePanelH);
    widget.resize(int(std::lround(x)), int(std::lround(y)), int(std::lround(kTablePanelW)),
                  int(std::lround(kTablePanelH)));
    title_x = kTablePad;
    title_y = kTablePad;
    grid_x = kTablePad;
    grid_y = kTablePad + kTableTitleH + kTableGapY;
    summary_y = kTablePad + kTableTitleH + kTableGapY + kTableGridH + kTableGapY;
  }

  // Which table size the local point (lx, ly) asks for; (0, 0) outside.
  void cell_counts(float lx, float ly, int& rows, int& cols) const {
    rows = cols = 0;
    const float gx = lx - grid_x;
    const float gy = ly - grid_y;
    if (gx < 0.0f || gy < 0.0f || gx >= kTableGridW || gy >= kTableGridH) return;
    const int c = int(std::floor(gx / (kTableCellW + kTableGap)));
    const int r = int(std::floor(gy / (kTableCellH + kTableGap)));
    if (r >= 0 && r < kTablePick && c >= 0 && c < kTablePick) {
      rows = r + 1;
      cols = c + 1;
    }
  }

  void insert(int rows, int cols) {
    widget.close();
    app.insert_table(size_t(rows), size_t(cols));
  }

  void move_hover(int dr, int dc) {
    if (hover_r <= 0 || hover_c <= 0) {
      hover_r = hover_c = 1;
    } else {
      hover_r = std::clamp(hover_r + dr, 1, kTablePick);
      hover_c = std::clamp(hover_c + dc, 1, kTablePick);
    }
    widget.redraw();
  }

  bool on_key() {
    switch (Fl::event_key()) {
      case FL_Escape:
        widget.close();
        app.focus_editor();
        return true;
      case FL_Enter:
      case FL_KP_Enter:
        if (hover_r > 0 && hover_c > 0) insert(hover_r, hover_c);
        return true;
      case FL_Left:
        move_hover(0, -1);
        return true;
      case FL_Right:
        move_hover(0, 1);
        return true;
      case FL_Up:
        move_hover(-1, 0);
        return true;
      case FL_Down:
        move_hover(1, 0);
        return true;
      default:
        return false;
    }
  }

  int on_mouse(int event) {
    switch (event) {
      case FL_ENTER:
      case FL_MOVE: {
        const float lx = float(Fl::event_x() - widget.x());
        const float ly = float(Fl::event_y() - widget.y());
        int r = 0, c = 0;
        cell_counts(lx, ly, r, c);
        if (r != hover_r || c != hover_c) {
          hover_r = r;
          hover_c = c;
          widget.redraw();
        }
        return 1;
      }
      case FL_PUSH: {
        if (Fl::event_button() != FL_LEFT_MOUSE) return 1;
        const float lx = float(Fl::event_x() - widget.x());
        const float ly = float(Fl::event_y() - widget.y());
        int r = 0, c = 0;
        cell_counts(lx, ly, r, c);
        if (r > 0 && c > 0) insert(r, c);
        return 1;
      }
      case FL_MOUSEWHEEL:
        return 1;
      case FL_LEAVE:
        if (hover_r != 0 || hover_c != 0) {
          hover_r = hover_c = 0;
          widget.redraw();
        }
        return 1;
      case FL_FOCUS:
      case FL_UNFOCUS:
        return 1;
      default:
        return 0;
    }
  }

  void draw() {
    const Theme& th = app.theme();
    const float w = float(widget.w());
    const float h = float(widget.h());
    draw_popup_frame(w, h, th);

    const float title_base = baseline_in(title_y, kTableTitleH, FontFace::BodyBold, kSmallPx);
    gfx::text(title_x, title_base, app.t(i18n::Msg::InsertTable), FontFace::BodyBold, kSmallPx,
              th.text);

    const Rgba off_fill = blend(th.text, th.page, 0.08f);
    for (int r = 0; r < kTablePick; ++r) {
      for (int c = 0; c < kTablePick; ++c) {
        const float cx = grid_x + float(c) * (kTableCellW + kTableGap);
        const float cy = grid_y + float(r) * (kTableCellH + kTableGap);
        const bool on = r < hover_r && c < hover_c;
        gfx::fill_rounded(cx, cy, kTableCellW, kTableCellH, 2.0f, on ? th.selection : off_fill);
        gfx::stroke_rounded(cx, cy, kTableCellW, kTableCellH, 2.0f, on ? th.link : th.border, 1.0f);
      }
    }

    std::string summary;
    if (hover_r > 0 && hover_c > 0) {
      summary = app.tf(i18n::Msg::TableSize,
                       {std::to_string(hover_r), std::to_string(hover_c)});
    } else {
      summary = std::string(app.t(i18n::Msg::Rows)) + " × " + app.t(i18n::Msg::Columns);
    }
    const float sum_base = baseline_in(summary_y, kTableSummaryH, FontFace::Body, kSmallPx);
    gfx::text(title_x, sum_base, summary, FontFace::Body, kSmallPx, th.text);
  }
};

TablePickerPopup::TablePickerPopup(App& app)
    : Fl_Widget(0, 0, 10, 10), app_(app), impl_(std::make_unique<Impl>(*this, app)) {
  hide();
}

TablePickerPopup::~TablePickerPopup() = default;

void TablePickerPopup::show_for(RectF anchor_window) {
  impl_->anchor = anchor_window;
  impl_->hover_r = 0;
  impl_->hover_c = 0;
  impl_->open = true;
  impl_->position();
  show();
  bring_to_front(this);
  take_focus();
  redraw();
}

void TablePickerPopup::close() {
  impl_->open = false;
  impl_->hover_r = 0;
  impl_->hover_c = 0;
  if (visible()) hide();
}

bool TablePickerPopup::is_open() const { return impl_->open; }

bool TablePickerPopup::contains(int wx, int wy) const {
  return impl_->open && point_in_widget(*this, wx, wy);
}

bool TablePickerPopup::hit_anchor(int wx, int wy) const {
  return impl_->open && impl_->anchor.contains(float(wx), float(wy));
}

void TablePickerPopup::draw() {
  if (!impl_->open) return;
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0.0f, 0.0f, float(w()), float(h()));
  impl_->draw();
  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);
}

int TablePickerPopup::handle(int event) {
  if (!impl_->open) return 0;
  switch (event) {
    case FL_FOCUS:
    case FL_UNFOCUS:
      return 1;
    case FL_KEYDOWN:
      return impl_->on_key() ? 1 : 0;
    default:
      return impl_->on_mouse(event);
  }
}

}  // namespace macabea::app
