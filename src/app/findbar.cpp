// The find & replace bar: floating over the page, searching text, stepping
// through the matches and replacing them, with native FLTK controls laid out
// like FeatherCode's find bar.
#include "app/shell.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <FL/Enumerations.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Input.H>
#include <FL/fl_draw.H>

#include "app/canvas.h"
#include "app/dialogs.h"
#include "app/doc.h"
#include "app/editor.h"
#include "app/fonts.h"
#include "app/style.h"
#include "app/theme.h"
#include "core/find.h"
#include "i18n/i18n.h"

namespace macabea::app {

namespace {

// How long "Replaced: n" stays visible (seconds).
constexpr double kNoticeSeconds = 4.0;

constexpr int kPad = 6;            // vertical padding of the panel
constexpr int kMargin = 8;         // horizontal margin of the controls
constexpr int kGap = 4;            // vertical gap between rows
constexpr int kColGap = 6;         // horizontal gap between controls
constexpr int kRow1H = 26;
constexpr int kRow2H = 26;
constexpr int kNoticeRowH = 18;
constexpr int kFindFontPx = 13;

bool is_trim_space(unsigned char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

std::string trim_selection(std::string_view s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && is_trim_space(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && is_trim_space(static_cast<unsigned char>(s[b - 1]))) --b;
  return std::string(s.substr(a, b - a));
}

// Number of UTF-8 code points (lead bytes) in s.
size_t utf8_count(std::string_view s) {
  size_t n = 0;
  for (unsigned char c : s) {
    if ((c & 0xC0) != 0x80) ++n;
  }
  return n;
}

Fl_Color fl_color_of(Rgba c) { return fl_rgb_color(c.r, c.g, c.b); }

std::string input_text(const Fl_Input* in) {
  const char* raw = in ? in->value() : nullptr;
  return raw ? std::string(raw) : std::string();
}

// Width in pixels of a native label at the bar's font size.
int ui_text_width(Fl_Font font, const std::string& text) {
  fl_font(font, kFindFontPx);
  return static_cast<int>(std::ceil(fl_width(text.c_str())));
}

// True when a field callback was triggered by Enter (not by an ordinary text
// edit, focus change or IME commit that happens to leave a stale event key).
bool callback_is_enter() {
  const Fl_Callback_Reason reason = Fl::callback_reason();
  if (reason == FL_REASON_ENTER_KEY) return true;
  if (reason == FL_REASON_CHANGED) return false;
  if (Fl::event() != FL_KEYDOWN) return false;
  const int key = Fl::event_key();
  return key == FL_Enter || key == FL_KP_Enter;
}

// The flat popup panel is the group's custom FLTK box type: the fixed
// FindBar declaration in shell.h has no draw() override, so the inherited
// Fl_Group::draw() paints this box first and then draws the children on top.
// The fill is the group's color() (refreshed from the theme in apply_theme())
// and the 1px border comes from g_findbar_border.
constexpr Fl_Boxtype kFindPanelBox = static_cast<Fl_Boxtype>(FL_FREE_BOXTYPE + 10);
Fl_Color g_findbar_border = 0;

void find_panel_box_draw(int x, int y, int w, int h, Fl_Color fill) {
  if (w <= 0 || h <= 0) return;
  fl_color(fill);
  fl_rectf(x, y, w, h);
  fl_color(g_findbar_border);
  fl_line_style(FL_SOLID, 1);
  fl_rect(x, y, w, h);
  fl_line_style(FL_SOLID, 0);
}

}  // namespace

// ---------------------------------------------------------------------------
struct FindBar::Impl {
  Fl_Input* query = nullptr;
  Fl_Input* replace = nullptr;
  Fl_Button* case_btn = nullptr;  // FL_TOGGLE_BUTTON
  Fl_Button* prev_btn = nullptr;
  Fl_Button* next_btn = nullptr;
  Fl_Button* close_btn = nullptr;
  Fl_Button* replace_btn = nullptr;
  Fl_Button* replace_all_btn = nullptr;
  // The match count (end of row 2) and the notice line (optional third row).
  Fl_Box* count_label = nullptr;
  Fl_Box* notice_label = nullptr;

  // The system UI face used for every native label and input text.
  Fl_Font ui_font = FL_HELVETICA;

  // The canvas rectangle the bar floats over; remembered so a change in height
  // (a notice appearing or going) can re-place the bar without help.
  bool has_area = false;
  int area_x = 0, area_y = 0, area_w = 0, area_h = 0;

  // Last text/colour handed to the label boxes, so the 50 ms refresh only
  // touches widgets whose content actually changed.
  std::string count_text;
  Rgba count_color{0, 0, 0, 255};
  std::string notice_text;
  Rgba notice_color{0, 0, 0, 255};
  bool notice_shown = false;

  bool in_refresh = false;
  bool syncing = false;
  // The matches last handed to editor.find (keeps the shared_ptr alive).
  std::shared_ptr<const std::vector<Range>> shared;

  // Colours of the case toggle follow its value() (on = accent).
  void style_case(const Theme& th);
  // Sets the toggle's value and re-styles it.
  void set_case(bool on, const Theme& th);
  // Loads state.query / state.replace / state.match_case into the controls.
  void load_state(const FindState& state, const Theme& th);
  // Updates one label box only when its text or colour changed.
  static bool set_box_text(Fl_Box* label, std::string& cache_text, Rgba& cache_color,
                           const std::string& text, Rgba color);

  static void query_cb(Fl_Widget* w, void* v);
  static void replace_input_cb(Fl_Widget* w, void* v);
  static void case_cb(Fl_Widget* w, void* v);
  static void prev_cb(Fl_Widget* w, void* v);
  static void next_cb(Fl_Widget* w, void* v);
  static void close_cb(Fl_Widget* w, void* v);
  static void replace_btn_cb(Fl_Widget* w, void* v);
  static void replace_all_cb(Fl_Widget* w, void* v);
};

void FindBar::Impl::style_case(const Theme& th) {
  if (!case_btn) return;
  const bool on = case_btn->value() != 0;
  case_btn->box(FL_FLAT_BOX);
  case_btn->down_box(FL_FLAT_BOX);
  case_btn->color(fl_color_of(on ? th.link : th.panel));
  case_btn->labelcolor(fl_color_of(on ? contrast_text(th.link) : th.text));
  case_btn->down_color(fl_color_of(th.link));
  case_btn->selection_color(fl_color_of(th.link));
  case_btn->redraw();
}

void FindBar::Impl::set_case(bool on, const Theme& th) {
  if (!case_btn) return;
  const int want = on ? 1 : 0;
  if (case_btn->value() != want) case_btn->value(want);
  style_case(th);
}

void FindBar::Impl::load_state(const FindState& state, const Theme& th) {
  if (input_text(query) != state.query) query->value(state.query.c_str());
  if (input_text(replace) != state.replace) replace->value(state.replace.c_str());
  set_case(state.match_case, th);
}

bool FindBar::Impl::set_box_text(Fl_Box* label, std::string& cache_text, Rgba& cache_color,
                                 const std::string& text, Rgba color) {
  if (cache_text == text && cache_color == color) return false;
  cache_text = text;
  cache_color = color;
  label->copy_label(cache_text.c_str());
  label->labelcolor(fl_color_of(color));
  label->redraw();
  return true;
}

// ----- child callbacks -----------------------------------------------------
void FindBar::Impl::query_cb(Fl_Widget*, void* v) {
  FindBar* self = static_cast<FindBar*>(v);
  Impl& im = *self->impl_;
  if (im.syncing || im.in_refresh) return;
  if (callback_is_enter()) {
    // Enter steps to the next match (Shift+Enter goes back), like before.
    self->refresh();
    self->step((Fl::event_state() & FL_SHIFT) == 0);
    return;
  }
  std::string value = input_text(im.query);
  FindState& state = self->app_.find_state();
  if (value == state.query) return;
  state.query = std::move(value);
  // computed stays set; refresh() sees the query differ from computed_query and
  // recomputes (and selects the first match at or after the selection start).
  self->refresh();
}

void FindBar::Impl::replace_input_cb(Fl_Widget*, void* v) {
  FindBar* self = static_cast<FindBar*>(v);
  Impl& im = *self->impl_;
  if (im.syncing || im.in_refresh) return;
  if (callback_is_enter()) {
    // Enter in the replace field replaces the current match.
    self->refresh();
    self->replace_current();
    return;
  }
  self->app_.find_state().replace = input_text(im.replace);
}

void FindBar::Impl::case_cb(Fl_Widget*, void* v) {
  FindBar* self = static_cast<FindBar*>(v);
  Impl& im = *self->impl_;
  if (im.syncing || im.in_refresh) return;
  FindState& state = self->app_.find_state();
  const bool on = im.case_btn->value() != 0;
  im.style_case(self->app_.theme());
  if (state.match_case == on) return;
  state.match_case = on;
  self->refresh();
}

void FindBar::Impl::prev_cb(Fl_Widget*, void* v) { static_cast<FindBar*>(v)->step(false); }
void FindBar::Impl::next_cb(Fl_Widget*, void* v) { static_cast<FindBar*>(v)->step(true); }
void FindBar::Impl::close_cb(Fl_Widget*, void* v) { static_cast<FindBar*>(v)->close(); }
void FindBar::Impl::replace_btn_cb(Fl_Widget*, void* v) { static_cast<FindBar*>(v)->replace_current(); }
void FindBar::Impl::replace_all_cb(Fl_Widget*, void* v) { static_cast<FindBar*>(v)->replace_all(); }

// ----- lifecycle -----------------------------------------------------------
FindBar::FindBar(App& app) : Fl_Group(0, 0, 10, 10, nullptr), app_(app), impl_(std::make_unique<Impl>()) {
  Impl& im = *impl_;
  const Theme& theme = app.theme();

  // The interface face for the native FLTK labels and input text (13px).
  Fl_Font f = Fonts::inst().find_face(Fonts::inst().body_family(), 0);
  if (f < 0) f = FL_HELVETICA;
  im.ui_font = f;

  // The panel's flat background and 1px border are the group's box.
  Fl::set_boxtype(kFindPanelBox, find_panel_box_draw, 0, 0, 0, 0);
  box(kFindPanelBox);
  color(fl_color_of(theme.panel));
  resizable(nullptr);
  clip_children(1);

  begin();
  im.query = new Fl_Input(0, 0, 200, kRow1H);
  add(im.query);
  im.case_btn = new Fl_Button(0, 0, 30, kRow1H, "Aa");
  im.case_btn->type(FL_TOGGLE_BUTTON);
  im.case_btn->down_box(FL_FLAT_BOX);
  add(im.case_btn);
  im.prev_btn = new Fl_Button(0, 0, 26, kRow1H, "\xE2\x86\x91");  // ↑
  add(im.prev_btn);
  im.next_btn = new Fl_Button(0, 0, 26, kRow1H, "\xE2\x86\x93");  // ↓
  add(im.next_btn);
  im.close_btn = new Fl_Button(0, 0, 22, kRow1H, "\xC3\x97");      // ×
  add(im.close_btn);
  im.replace = new Fl_Input(0, 0, 200, kRow2H);
  add(im.replace);
  im.replace_btn = new Fl_Button(0, 0, 62, kRow2H, "");
  add(im.replace_btn);
  im.replace_all_btn = new Fl_Button(0, 0, 76, kRow2H, "");
  add(im.replace_all_btn);
  im.count_label = new Fl_Box(0, 0, 10, kRow2H);
  add(im.count_label);
  im.notice_label = new Fl_Box(0, 0, 10, kNoticeRowH);
  add(im.notice_label);
  end();
  im.notice_label->hide();

  // Native control look: flat boxes and the UI font at 13px.
  for (Fl_Input* in : {im.query, im.replace}) {
    in->box(FL_FLAT_BOX);
    in->textfont(im.ui_font);
    in->textsize(kFindFontPx);
  }
  for (Fl_Button* b : {im.case_btn, im.prev_btn, im.next_btn, im.close_btn, im.replace_btn, im.replace_all_btn}) {
    b->box(FL_FLAT_BOX);
    b->labelfont(im.ui_font);
    b->labelsize(kFindFontPx);
  }
  for (Fl_Box* b : {im.count_label, im.notice_label}) {
    b->box(FL_NO_BOX);
    b->labelfont(im.ui_font);
    b->labelsize(kFindFontPx);
    b->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    b->clear_visible_focus();
  }

  // Enter in the query steps (Shift+Enter goes back), Enter in the replace
  // field replaces the current match; Escape is handled by App::handle_escape
  // before the focused control sees it.
  im.query->when(FL_WHEN_CHANGED | FL_WHEN_ENTER_KEY_ALWAYS);
  im.query->callback(&Impl::query_cb, this);
  im.replace->when(FL_WHEN_CHANGED | FL_WHEN_ENTER_KEY_ALWAYS);
  im.replace->callback(&Impl::replace_input_cb, this);
  im.case_btn->callback(&Impl::case_cb, this);
  im.prev_btn->callback(&Impl::prev_cb, this);
  im.next_btn->callback(&Impl::next_cb, this);
  im.close_btn->callback(&Impl::close_cb, this);
  im.replace_btn->callback(&Impl::replace_btn_cb, this);
  im.replace_all_btn->callback(&Impl::replace_all_cb, this);

  apply_theme();  // theme colours, labels, tooltips and button widths
  hide();
}

FindBar::~FindBar() = default;

bool FindBar::is_open() const { return app_.find_state().open; }

// ----- opening / focusing / closing ----------------------------------------
void FindBar::open_for(const std::string& selection) {
  Impl& im = *impl_;
  App& app = app_;
  FindState& state = app.find_state();
  const std::string text = trim_selection(selection);
  if (!text.empty() && text.find('\n') == std::string::npos && utf8_count(text) <= 200) {
    state.query = text;
  }
  state.open = true;

  im.syncing = true;
  im.load_state(state, app.theme());
  im.syncing = false;

  refresh();
  // App positions the bar over the canvas while state.open.
  app.layout_window();
  if (!visible() && im.has_area) place_over(im.area_x, im.area_y, im.area_w, im.area_h);
  redraw();
}

void FindBar::focus_query() {
  Impl& im = *impl_;
  if (!app_.find_state().open) return;
  if (!visible()) show();
  if (!im.query->take_focus()) Fl::focus(im.query);
  // Select the whole query so typing replaces it, like FeatherCode's bar.
  const int n = static_cast<int>(input_text(im.query).size());
  im.query->insert_position(0, n);
  im.query->redraw();
}

void FindBar::close() {
  Impl& im = *impl_;
  App& app = app_;
  FindState& state = app.find_state();
  const bool was_open = state.open;
  state.open = false;

  Editor& ed = app.editor();
  ed.find.reset();
  ed.find_current.reset();
  im.shared.reset();
  im.notice_shown = false;
  im.notice_text.clear();
  im.notice_label->copy_label("");
  im.notice_label->hide();
  hide();
  if (app.canvas) app.canvas->redraw();
  app.focus_editor();
  app.refresh_chrome();
  if (was_open) app.layout_window();
  redraw();
}

void FindBar::sync_state() {
  Impl& im = *impl_;
  App& app = app_;
  FindState& state = app.find_state();

  im.syncing = true;
  im.load_state(state, app.theme());
  im.syncing = false;

  // Another tab's editor is in front now: drop the old shared matches.
  im.shared.reset();
  Editor& ed = app.editor();
  ed.find.reset();
  ed.find_current.reset();

  if (state.open) {
    refresh();
    app.layout_window();
    show();
    redraw();
  } else {
    im.notice_shown = false;
    im.notice_text.clear();
    im.notice_label->copy_label("");
    im.notice_label->hide();
    hide();
    redraw();
  }
  if (app.canvas) app.canvas->redraw();
}

// ----- search --------------------------------------------------------------
void FindBar::refresh() {
  Impl& im = *impl_;
  if (im.in_refresh) return;
  im.in_refresh = true;
  struct Guard {
    bool& flag;
    ~Guard() { flag = false; }
  } guard{im.in_refresh};

  App& app = app_;
  FindState& state = app.find_state();
  Editor& ed = app.editor();
  Document& doc = app.doc();

  if (!state.open) {
    // Closed: the page carries no find highlights.
    const bool had = ed.find != nullptr || ed.find_current.has_value();
    ed.find.reset();
    ed.find_current.reset();
    im.shared.reset();
    if (had && app.canvas) app.canvas->redraw();
    return;
  }

  const double now = app.now();
  // An expired notice goes.
  if (!state.notice.empty() && now >= state.notice_until) {
    state.notice.clear();
    state.notice_until = 0.0;
  }

  const uint64_t ver = doc.structure.version;
  const bool up_to_date = state.computed && state.version == ver && state.computed_query == state.query &&
                          state.computed_case == state.match_case;
  if (!up_to_date) {
    // A new query selects its first match; an edit only moves the list.
    const bool new_query =
        !state.computed || state.computed_query != state.query || state.computed_case != state.match_case;
    std::vector<Range> found;
    if (!state.query.empty()) {
      const std::string text = doc.text(0, doc.len());
      const std::vector<core::ByteRange> raw =
          core::find_text(text, state.query, state.match_case, core::FIND_LIMIT);
      found.reserve(raw.size());
      for (const core::ByteRange& r : raw) found.emplace_back(r.start, r.end);
    }
    // Counting from where the selection starts, so that a query growing letter
    // by letter stays on the match it found first.
    int cur = -1;
    if (!found.empty()) {
      const size_t from = ed.selection().start;
      cur = 0;
      for (size_t i = 0; i < found.size(); ++i) {
        if (found[i].start >= from) {
          cur = static_cast<int>(i);
          break;
        }
      }
    }
    state.matches = std::move(found);
    state.current = cur;
    state.version = ver;
    state.computed_query = state.query;
    state.computed_case = state.match_case;
    state.computed = true;
    im.shared = std::make_shared<const std::vector<Range>>(state.matches);
    if (new_query && cur >= 0) {
      ed.select(state.matches[static_cast<size_t>(cur)]);
    }
  } else if (!im.shared) {
    im.shared = std::make_shared<const std::vector<Range>>(state.matches);
  }

  if (state.matches.empty()) {
    state.current = -1;
  } else if (state.current < 0 || state.current >= static_cast<int>(state.matches.size())) {
    state.current = 0;
  }

  // The selected match is the current one.
  {
    const Range sel = ed.selection();
    auto it = std::lower_bound(state.matches.begin(), state.matches.end(), sel, [](const Range& a, const Range& b) {
      return a.start < b.start || (a.start == b.start && a.end < b.end);
    });
    if (it != state.matches.end() && *it == sel) {
      state.current = static_cast<int>(it - state.matches.begin());
    }
  }

  // Hand the matches to the editor (redraw only when something changed there).
  bool ed_changed = false;
  if (ed.find.get() != im.shared.get()) {
    ed.find = im.shared;
    ed_changed = true;
  }
  std::optional<Range> current_range;
  if (state.current >= 0 && state.current < static_cast<int>(state.matches.size())) {
    current_range = state.matches[static_cast<size_t>(state.current)];
  }
  if (ed.find_current != current_range) {
    ed.find_current = current_range;
    ed_changed = true;
  }
  if (ed_changed && app.canvas) app.canvas->redraw();

  // Controls follow the state (guarded so their callbacks do not echo back).
  // Called on every App::tick while open, so only touch what changed.
  const Theme& th = app.theme();
  bool ui_changed = false;
  im.syncing = true;
  if (input_text(im.query) != state.query) {
    im.query->value(state.query.c_str());
    ui_changed = true;
  }
  if (input_text(im.replace) != state.replace) {
    im.replace->value(state.replace.c_str());
    ui_changed = true;
  }
  if ((im.case_btn->value() != 0) != state.match_case) {
    im.set_case(state.match_case, th);
    ui_changed = true;
  }
  im.syncing = false;

  const bool has_matches = !state.matches.empty();
  const bool can_replace = state.current >= 0 && state.current < static_cast<int>(state.matches.size()) &&
                           !state.matches[static_cast<size_t>(state.current)].is_empty();
  const auto set_active = [&ui_changed](Fl_Widget* widget, bool on) {
    if (on) {
      if (!widget->active()) {
        widget->activate();
        ui_changed = true;
      }
    } else if (widget->active()) {
      widget->deactivate();
      ui_changed = true;
    }
  };
  set_active(im.prev_btn, has_matches);
  set_active(im.next_btn, has_matches);
  set_active(im.replace_btn, can_replace);
  set_active(im.replace_all_btn, has_matches);

  // Match count and notice line.
  std::string count_text;
  Rgba count_color = th.text;
  if (state.matches.empty()) {
    count_text = app.t(i18n::Msg::NoMatches);
    count_color = th.faint;
  } else {
    int cur = state.current;
    if (cur < 0 || cur >= static_cast<int>(state.matches.size())) cur = 0;
    count_text = std::to_string(cur + 1) + "/" + std::to_string(state.matches.size());
  }
  if (Impl::set_box_text(im.count_label, im.count_text, im.count_color, count_text, count_color)) {
    ui_changed = true;
  }

  const bool notice_now = !state.notice.empty() && now < state.notice_until;
  const std::string notice_text = notice_now ? state.notice : std::string();
  if (Impl::set_box_text(im.notice_label, im.notice_text, im.notice_color, notice_text, th.text)) {
    ui_changed = true;
  }

  // The notice row changes the height of the bar: re-place it when it appears
  // or expires (place_over() repaints).
  if (im.has_area && notice_now != im.notice_shown) {
    place_over(im.area_x, im.area_y, im.area_w, im.area_h);
    return;
  }
  if (ui_changed || ed_changed) redraw();
}

// ----- stepping ------------------------------------------------------------
void FindBar::step(bool forward) {
  App& app = app_;
  FindState& state = app.find_state();
  const size_t n = state.matches.size();
  if (n == 0) {
    redraw();
    return;
  }
  Editor& ed = app.editor();
  size_t idx = 0;
  if (forward) {
    // First match whose start is at or after the caret.
    const auto it = std::partition_point(state.matches.begin(), state.matches.end(),
                                         [&ed](const Range& r) { return r.start < ed.caret; });
    idx = it == state.matches.end() ? 0 : static_cast<size_t>(it - state.matches.begin());
  } else {
    // Last match whose end is at or before the anchor.
    const auto it = std::partition_point(state.matches.begin(), state.matches.end(),
                                         [&ed](const Range& r) { return r.end <= ed.anchor; });
    idx = it == state.matches.begin() ? n - 1 : static_cast<size_t>(it - state.matches.begin()) - 1;
  }
  state.current = static_cast<int>(idx);
  ed.select(state.matches[idx]);
  refresh();  // updates editor.find_current, the count and the redraw
  if (app.canvas) app.canvas->redraw();
  app.refresh_chrome();
  redraw();
}

// ----- replacing -----------------------------------------------------------
void FindBar::replace_current() {
  App& app = app_;
  FindState& state = app.find_state();
  if (state.current < 0 || state.current >= static_cast<int>(state.matches.size())) return;
  const Range range = state.matches[static_cast<size_t>(state.current)];
  if (range.is_empty()) return;

  const std::string text = state.replace;
  const long long shift = static_cast<long long>(text.size()) - static_cast<long long>(range.end - range.start);
  const bool has_next = state.current + 1 < static_cast<int>(state.matches.size());
  const Range next = has_next ? state.matches[static_cast<size_t>(state.current + 1)] : Range{};

  Document& doc = app.doc();
  Editor& ed = app.editor();
  ed.replace_ranges(doc, app.style, {{range, text}});
  // On to the next match, which the replacement has moved.
  if (has_next) {
    const long long len = static_cast<long long>(doc.len());
    const long long ns = static_cast<long long>(next.start) + shift;
    const long long ne = static_cast<long long>(next.end) + shift;
    const size_t a = static_cast<size_t>(std::clamp<long long>(ns, 0, len));
    const size_t b = static_cast<size_t>(std::clamp<long long>(ne, 0, len));
    ed.select(Range(a, b < a ? a : b));
  }
  // Replacing one match shows no notice; only Replace All does.
  app.editor_changed();
  refresh();  // the document version changed: recompute the matches
  if (app.canvas) app.canvas->redraw();
  redraw();
}

void FindBar::replace_all() {
  App& app = app_;
  FindState& state = app.find_state();
  if (state.matches.empty()) return;

  std::vector<std::pair<Range, std::string>> ops;
  ops.reserve(state.matches.size());
  for (const Range& r : state.matches) {
    if (!r.is_empty()) ops.emplace_back(r, state.replace);
  }
  const size_t count = ops.empty() ? 0 : app.editor().replace_ranges(app.doc(), app.style, ops);

  // "Replaced: n" stays for 4 seconds (set only here).
  state.notice = app.tf(i18n::Msg::Replaced, {std::to_string(count)});
  state.notice_until = app.now() + kNoticeSeconds;

  if (!ops.empty()) app.editor_changed();
  refresh();  // recomputes (version changed) and re-places the bar for the notice row
  if (app.canvas) app.canvas->redraw();
  redraw();
}

// ----- tick ----------------------------------------------------------------
void FindBar::tick(double now) {
  Impl& im = *impl_;
  FindState& state = app_.find_state();
  if (!state.open) return;
  if (!state.notice.empty() && now >= state.notice_until) {
    state.notice.clear();
    state.notice_until = 0.0;
    im.notice_text.clear();
    im.notice_label->copy_label("");
    if (im.has_area) place_over(im.area_x, im.area_y, im.area_w, im.area_h);
    redraw();
  }
}

// ----- layout --------------------------------------------------------------
void FindBar::place_over(int area_x, int area_y, int area_w, int area_h) {
  Impl& im = *impl_;
  App& app = app_;
  im.area_x = area_x;
  im.area_y = area_y;
  im.area_w = area_w;
  im.area_h = area_h;
  im.has_area = true;

  FindState& state = app.find_state();
  if (!state.open) {
    hide();
    return;
  }

  const auto label = [&app](i18n::Msg m) { return std::string(app.t(m)); };
  const bool notice = !state.notice.empty() && app.now() < state.notice_until;
  im.notice_shown = notice;

  const int width = std::min(480, std::max(240, area_w - 20));
  const int height = kPad * 2 + kRow1H + kGap + kRow2H + (notice ? kGap + kNoticeRowH : 0);
  int x = area_x + area_w - width - 10;
  if (x < area_x + 4) x = area_x + 4;
  if (x < 0) x = 0;
  const int y = area_y + 8;

  // Move/resize the group first: Fl_Group::resize shifts the children by the
  // position delta, and the coordinates below are set afterwards.
  resize(x, y, width, height);

  // ---- row 1: query (stretch) | Aa | prev | next | close ----
  const int close_w = 22;
  const int case_w = 30;
  const int nav_w = 26;
  const int close_x = width - kMargin - close_w;
  const int next_x = close_x - kColGap - nav_w;
  const int prev_x = next_x - kColGap - nav_w;
  const int case_x = prev_x - kColGap - case_w;
  const int query_x = kMargin;
  const int query_w = std::max(60, case_x - kColGap - query_x);

  // FLTK child coordinates are window-relative (not group-relative), so
  // every control is placed at the panel origin plus its local offset.
  im.query->resize(x + query_x, y + kPad, query_w, kRow1H);
  im.case_btn->resize(x + case_x, y + kPad, case_w, kRow1H);
  im.prev_btn->resize(x + prev_x, y + kPad, nav_w, kRow1H);
  im.next_btn->resize(x + next_x, y + kPad, nav_w, kRow1H);
  im.close_btn->resize(x + close_x, y + kPad, close_w, kRow1H);

  // ---- row 2: replace field (stretch) | Replace | Replace All | count ----
  const int y2 = kPad + kRow1H + kGap;
  const int replace_tw = ui_text_width(im.ui_font, label(i18n::Msg::Replace));
  const int replace_all_tw = ui_text_width(im.ui_font, label(i18n::Msg::ReplaceAll));
  const int no_matches_w = ui_text_width(im.ui_font, label(i18n::Msg::NoMatches)) + 4;
  int count_w = std::max(44, no_matches_w);
  int btn_pad = 20;
  int replace_w = std::max(56, replace_tw + btn_pad);
  int replace_all_w = std::max(66, replace_all_tw + btn_pad);
  int budget = width - kMargin * 2 - kColGap * 3 - replace_w - replace_all_w - count_w;
  if (budget < 40) {
    // Narrow area: tighter button padding and count column so the field keeps
    // some room.
    btn_pad = 10;
    replace_w = std::max(44, replace_tw + btn_pad);
    replace_all_w = std::max(52, replace_all_tw + btn_pad);
    budget = width - kMargin * 2 - kColGap * 3 - replace_w - replace_all_w - count_w;
    if (budget < 40) {
      const int cut = 40 - budget;
      count_w = std::max(40, count_w - cut);
      budget = width - kMargin * 2 - kColGap * 3 - replace_w - replace_all_w - count_w;
    }
  }
  const int replace_input_w = std::max(20, budget);
  const int replace_x = kMargin + replace_input_w + kColGap;
  const int replace_all_x = replace_x + replace_w + kColGap;
  const int count_x = replace_all_x + replace_all_w + kColGap;
  const int count_box_w = std::max(0, width - kMargin - count_x);

  im.replace->resize(x + kMargin, y + y2, replace_input_w, kRow2H);
  im.replace_btn->resize(x + replace_x, y + y2, replace_w, kRow2H);
  im.replace_all_btn->resize(x + replace_all_x, y + y2, replace_all_w, kRow2H);
  im.count_label->resize(x + count_x, y + y2, count_box_w, kRow2H);
  im.count_label->show();

  // ---- optional notice row ----
  if (notice) {
    im.notice_label->resize(x + kMargin, y + y2 + kRow2H + kGap,
                            std::max(0, width - kMargin * 2), kNoticeRowH);
    im.notice_label->show();
  } else {
    im.notice_label->resize(x, y, 0, 0);
    im.notice_label->hide();
  }

  if (!visible()) show();
  for (int i = 0; i < children(); ++i) {
    if (Fl_Widget* c = child(i)) c->redraw();
  }
  redraw();
}

// ----- theme / language -----------------------------------------------------
void FindBar::apply_theme() {
  Impl& im = *impl_;
  App& app = app_;
  const Theme& th = app.theme();

  // Panel fill (the group's box colour) and border.
  g_findbar_border = fl_color_of(th.border);
  color(fl_color_of(th.panel));

  // Native controls painted with the theme's colours.
  for (Fl_Input* in : {im.query, im.replace}) {
    in->box(FL_FLAT_BOX);
    in->textfont(im.ui_font);
    in->textsize(kFindFontPx);
    in->color(fl_color_of(th.page));
    in->textcolor(fl_color_of(th.text));
    in->selection_color(fl_color_of(th.link));
    in->cursor_color(fl_color_of(th.link));
    in->redraw();
  }
  for (Fl_Button* b : {im.prev_btn, im.next_btn, im.close_btn, im.replace_btn, im.replace_all_btn}) {
    b->box(FL_FLAT_BOX);
    b->labelfont(im.ui_font);
    b->labelsize(kFindFontPx);
    b->color(fl_color_of(th.panel));
    b->labelcolor(fl_color_of(th.text));
    b->down_color(fl_color_of(th.link));
    b->selection_color(fl_color_of(th.link));
    b->redraw();
  }
  im.style_case(th);

  // Labels, tooltips and hints follow the language as well as the theme.
  im.case_btn->copy_label("Aa");
  im.prev_btn->copy_label("\xE2\x86\x91");   // ↑
  im.next_btn->copy_label("\xE2\x86\x93");   // ↓
  im.close_btn->copy_label("\xC3\x97");      // ×
  im.replace_btn->copy_label(app.t(i18n::Msg::Replace));
  im.replace_all_btn->copy_label(app.t(i18n::Msg::ReplaceAll));

  im.query->copy_tooltip(app.t(i18n::Msg::FindPlaceholder));
  im.replace->copy_tooltip(app.t(i18n::Msg::ReplacePlaceholder));
  im.close_btn->copy_tooltip(app.t(i18n::Msg::Close));
  im.case_btn->copy_tooltip(app.t(i18n::Msg::MatchCase));
  im.prev_btn->copy_tooltip(app.t(i18n::Msg::FindPrev));
  im.next_btn->copy_tooltip(app.t(i18n::Msg::FindNext));

  // Colours of the count and notice texts (the texts themselves stay; the
  // next refresh() fills them in with the current language/state).
  im.count_color = app.find_state().matches.empty() ? th.faint : th.text;
  im.count_label->labelcolor(fl_color_of(im.count_color));
  im.count_label->redraw();
  im.notice_color = th.text;
  im.notice_label->labelcolor(fl_color_of(im.notice_color));
  im.notice_label->redraw();

  // Button widths depend on the labels: re-place when we know where we are.
  if (im.has_area && app.find_state().open) {
    place_over(im.area_x, im.area_y, im.area_w, im.area_h);
  }
  redraw();
}

}  // namespace macabea::app
