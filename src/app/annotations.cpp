// The annotations sidebar: margin notes (Scribble) and footnote definitions
// (Markdown, reStructuredText, AsciiDoc) with editable text bodies.
#include "app/shell.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Widget.H>
#include <FL/fl_draw.H>

#include "app/canvas.h"
#include "app/dialogs.h"
#include "app/doc.h"
#include "app/editor.h"
#include "app/editor_format.h"
#include "app/fonts.h"
#include "app/gfx.h"
#include "app/theme.h"
#include "core/model.h"
#include "i18n/i18n.h"

namespace macabea::app {

namespace {

constexpr int kHeaderH = 36;
constexpr int kPad = 8;            // gap around and between cards
constexpr int kScrollGutter = 10;  // room kept at the right for the scrollbar
constexpr int kCardPad = 8;        // padding inside a card
constexpr int kRowH = 24;          // top row (buttons)
constexpr int kBtnGap = 4;
constexpr int kRowGap = 6;         // between the top row and the text body
constexpr int kDelW = 22;
constexpr int kBtnPadX = 8;
constexpr int kFontPx = 13;
constexpr int kLineH = 18;
constexpr int kMinInputH = 2 * kLineH + 8;
constexpr int kMaxInputH = 220;
constexpr int kScrollStep = 40;
constexpr int kMinThumb = 24;
constexpr int kScrollBarW = 5;
constexpr int kScrollBarRight = 4;
constexpr int kCloseSize = 22;

// Vertical centre of a line of text inside [top, top + h): its baseline.
float baseline_in(float top, float h, FontFace face, float px) {
  Fonts& f = Fonts::inst();
  const float asc = f.ascent(face, px);
  const float desc = f.descent(face, px);
  return top + (h - (asc + desc)) * 0.5f + asc;
}

// UTF-8 aware truncation with an ellipsis when the text is wider than avail.
std::string fit_text(const std::string& text, float avail, FontFace face, float px) {
  if (gfx::text_width(text, face, px) <= avail) return text;
  static constexpr std::string_view kEll = "\xE2\x80\xA6";  // …
  const float ew = gfx::text_width(kEll, face, px);
  std::string out;
  size_t i = 0;
  while (i < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    size_t len = 1;
    if ((c & 0xF8) == 0xF0) len = 4;
    else if ((c & 0xF0) == 0xE0) len = 3;
    else if ((c & 0xE0) == 0xC0) len = 2;
    if (i + len > text.size()) len = text.size() - i;
    const std::string cand = text.substr(0, i + len);
    if (gfx::text_width(cand, face, px) + ew > avail) break;
    out = cand;
    i += len;
  }
  out += kEll;
  return out;
}

// Lines one paragraph takes when word wrapped at avail (greedy, like FLTK).
int para_lines(std::string_view p, float avail, float px) {
  if (p.empty()) return 1;
  int lines = 1;
  float cur = 0.0f;
  size_t i = 0;
  while (i < p.size()) {
    size_t j = i;
    while (j < p.size() && p[j] != ' ' && p[j] != '\t') ++j;
    size_t k = j;
    while (k < p.size() && (p[k] == ' ' || p[k] == '\t')) ++k;
    const std::string_view word = p.substr(i, k - i);
    const float w = gfx::text_width(word, FontFace::Body, px);
    if (j == i) {
      cur += w;  // only spaces
    } else {
      if (cur > 0.0f && cur + w > avail) {
        ++lines;
        cur = 0.0f;
      }
      if (w > avail) {
        const int extra = int(std::ceil(w / avail));
        if (extra > 1) {
          lines += extra - 1;
          cur = w - float(extra - 1) * avail;
        } else {
          cur += w;
        }
      } else {
        cur += w;
      }
    }
    i = k;
  }
  return lines;
}

int wrapped_lines(std::string_view text, float avail, float px) {
  if (text.empty()) return 1;
  if (avail < 8.0f) avail = 8.0f;
  int lines = 0;
  size_t pos = 0;
  for (;;) {
    const size_t nl = text.find('\n', pos);
    const std::string_view para =
        nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
    lines += para_lines(para, avail, px);
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }
  return std::max(lines, 1);
}

}  // namespace

// A control inside the panel: the mouse wheel over it scrolls the card list.
// FLTK 1.4 delivers FL_MOUSEWHEEL either to the widget under the pointer or to
// the focused one; intercepting it on every control keeps scrolling reliable
// whichever way the event is routed.
template <class Base>
class WheelAware : public Base {
 public:
  using Base::Base;
  std::function<int(int)> on_wheel;
  int handle(int event) override {
    if (event == FL_MOUSEWHEEL && on_wheel) {
      const int r = on_wheel(Fl::event_dy());
      if (r) return r;
    }
    return Base::handle(event);
  }
};

// The viewport that hosts the card controls. Her children are clipped to her
// bounds, so cards scrolled out of view neither paint nor take clicks.
class AnnotationsBody : public Fl_Group {
 public:
  AnnotationsBody(int x, int y, int w, int h) : Fl_Group(x, y, w, h) {
    box(FL_NO_BOX);
    clip_children(1);
  }
  std::function<int(int)> on_wheel;
  int handle(int event) override {
    if (event == FL_MOUSEWHEEL && on_wheel) return on_wheel(Fl::event_dy());
    return Fl_Group::handle(event);
  }
};

// ---------------------------------------------------------------------------
struct AnnotationsPanel::Impl {
  enum class ItemKind { Note, Definition };

  // One margin note / footnote (Scribble) or footnote definition (other
  // languages) and where its parts are, as document byte offsets.
  struct Item {
    ItemKind kind = ItemKind::Note;
    bool footnote = false;
    size_t number = 0;  // 1-based, definitions only
    std::string label;
    Range whole, name, body;
    std::string text;
  };

  using Btn = WheelAware<FlatButton>;
  using Field = WheelAware<KeyMultiInput>;

  struct Card {
    Impl* impl = nullptr;
    size_t index = 0;
    // Widgets, owned by body.
    Btn* margin_btn = nullptr;
    Btn* footnote_btn = nullptr;
    Btn* delete_btn = nullptr;
    Btn* jump_btn = nullptr;
    Field* input = nullptr;
    // Geometry in panel-local coordinates, before scrolling.
    int y = 0;
    int h = 0;
    int input_y = 0;
    int input_h = kMinInputH;
    int margin_w = 28;
    int footnote_w = 28;
    int jump_w = 28;
    int kind_pad_x = kBtnPadX;
    bool stacked = false;
    std::string label_text;  // "number label", fitted to the card
  };

  struct ScrollGeom {
    float track_top = 0.0f, track_h = 0.0f, thumb_top = 0.0f, thumb_h = 0.0f, span = 0.0f;
  };

  AnnotationsPanel* self = nullptr;
  App* app = nullptr;
  AnnotationsBody* body = nullptr;

  std::vector<Item> items;
  std::vector<std::unique_ptr<Card>> cards;

  uint64_t cached_version = UINT64_MAX;
  core::DocLang cached_lang = core::DocLang::Markdown;
  bool force_rebuild = true;
  bool pending_sync = false;
  bool dirty_layout = true;
  bool in_callback = false;
  bool timer_scheduled = false;

  int content_h = 0;
  int scroll_y = 0;
  bool dragging_scroll = false;
  float drag_grab = 0.0f;
  bool hover_close = false;

  ~Impl() {
    // body is still alive here: it is a child of the panel's Fl_Group base,
    // which is destroyed after the members.
    clear_widgets();
  }

  // ----- reading the document -------------------------------------------

  // Every margin note and footnote of a Scribble document, in order.
  static std::vector<Item> notes(const Document& doc) {
    std::vector<Item> found;
    const core::Structure& st = doc.structure;
    for (size_t top = 0; top < st.tops.size(); ++top) {
      const core::TopBlock& block = st.tops[top];
      for (size_t el = 0; el < block.elements.size(); ++el) {
        const std::optional<RowText> row = RowText::make(doc, top, el);
        if (!row || !row->inline_doc) continue;
        for (const core::InlineSpan& span : row->inline_doc->spans) {
          if (span.kind.tag != core::InlineTag::Note) continue;
          const size_t whole_start = row->to_doc(span.start);
          const size_t whole_end = row->to_doc(span.end);
          const size_t content_start = row->to_doc(span.content_start);
          const size_t content_end = row->to_doc(span.content_end);
          const std::string source = doc.text(whole_start, whole_end);
          size_t name_len = source.size();
          const size_t bracket = source.find_first_of("[{");
          if (bracket != std::string::npos) name_len = bracket;
          Item it;
          it.kind = ItemKind::Note;
          it.footnote = span.kind.note.footnote;
          it.whole = Range(whole_start, whole_end);
          it.name = Range(whole_start, whole_start + name_len);
          it.body = Range(content_start, content_end);
          it.text = doc.text(content_start, content_end);
          found.push_back(std::move(it));
        }
      }
    }
    return found;
  }

  // Every footnote definition of a Markdown / reStructuredText / AsciiDoc
  // document, in order.
  static std::vector<Item> definitions(const Document& doc) {
    std::vector<Item> found;
    const core::Structure& st = doc.structure;
    const core::TextBuffer& buf = doc.buffer;
    const std::vector<core::FootnoteEntry>& fns = st.defs.footnotes;
    for (size_t i = 0; i < fns.size(); ++i) {
      const std::string& label = fns[i].label;
      const uint32_t line = fns[i].line;
      const std::optional<size_t> top = st.top_at_line(line);
      if (!top || *top >= st.tops.size()) continue;
      const core::TopBlock& block = st.tops[*top];
      const uint32_t rel = line - block.lines.start;
      const core::Element* el = nullptr;
      for (const core::Element& e : block.elements) {
        if (e.lines.start > rel) continue;
        const core::TextEl* t = e.text_el();
        if (t && t->kind.tag == core::TextKind::Tag::FootnoteDef && t->kind.label == label) {
          el = &e;
          break;
        }
      }
      if (!el) continue;
      const size_t first = size_t(block.lines.start) + size_t(el->lines.start);
      if (first >= buf.line_count()) continue;
      size_t last = first + (el->lines.len() > 0 ? size_t(el->lines.len()) - 1 : 0);
      if (last >= buf.line_count()) last = buf.line_count() - 1;
      const size_t hidden = el->hidden_start.empty() ? 0 : size_t(el->hidden_start[0]);
      const std::string_view line_text = buf.line_text(first);
      const size_t hid = std::min(hidden, line_text.size());
      // The indentation spaces after the label go with the body.
      size_t lead = 0;
      while (hid + lead < line_text.size() && line_text[hid + lead] == ' ') ++lead;
      const size_t start = buf.line_start(first) + hid + lead;
      size_t end = std::min(buf.line_end(last), size_t(buf.len()));
      if (end < start) end = start;
      Item it;
      it.kind = ItemKind::Definition;
      it.number = i + 1;
      it.label = label;
      it.body = Range(start, end);
      it.text = doc.text(start, end);
      found.push_back(std::move(it));
    }
    return found;
  }

  static std::vector<Item> compute_items(const Document& doc) {
    if (doc.lang == core::DocLang::Scribble) return notes(doc);
    return definitions(doc);
  }

  // Whether two items are still shown by the same kind of card (the card's
  // widgets and label stay valid when only footnote or the text changed).
  static bool same_structure(const Item& a, const Item& b) {
    return a.kind == b.kind && a.number == b.number && a.label == b.label;
  }

  // ----- geometry ---------------------------------------------------------

  int view_h() const { return self ? std::max(0, self->h() - kHeaderH) : 0; }
  int max_scroll() const { return std::max(0, content_h - view_h()); }
  int card_w() const { return std::max(120, self->w() - 2 * kPad - kScrollGutter); }

  bool close_contains(int lx, int ly) const {
    const int cx = self->w() - 10 - kCloseSize;
    const int cy = (kHeaderH - kCloseSize) / 2;
    return lx >= cx && lx < cx + kCloseSize && ly >= cy && ly < cy + kCloseSize;
  }

  bool scroll_geom(ScrollGeom& g) const {
    const int vh = view_h();
    if (vh <= 0 || content_h <= vh) return false;
    g.track_top = float(kHeaderH + 4);
    g.track_h = float(vh - 8);
    g.thumb_h = std::max(float(kMinThumb), g.track_h * float(vh) / float(content_h));
    if (g.thumb_h > g.track_h) g.thumb_h = g.track_h;
    g.span = g.track_h - g.thumb_h;
    const int maxs = max_scroll();
    const float frac = maxs > 0 ? float(scroll_y) / float(maxs) : 0.0f;
    g.thumb_top = g.track_top + g.span * std::clamp(frac, 0.0f, 1.0f);
    return true;
  }

  void measure_card(Card& c, const Item& it) {
    const int cw = card_w();
    const int inner_w = cw - 2 * kCardPad;
    const float fpx = float(kFontPx);
    c.jump_w = std::max(
        28, int(std::ceil(gfx::text_width(app->t(i18n::Msg::JumpTo), FontFace::Body, fpx))) + 16);
    int rows = 1;
    c.stacked = false;
    c.kind_pad_x = kBtnPadX;
    if (it.kind == ItemKind::Note) {
      const int right_w = kDelW + kBtnGap + c.jump_w;
      const int avail = std::max(24, inner_w - right_w - kBtnGap);
      const char* mt = app->t(i18n::Msg::MarginNote);
      const char* ft = app->t(i18n::Msg::MarkAsFootnote);
      const float mw_text = gfx::text_width(mt, FontFace::Body, fpx);
      const float fw_text = gfx::text_width(ft, FontFace::Body, fpx);
      const int mw = std::max(24, int(std::ceil(mw_text)) + 2 * kBtnPadX);
      const int fw = std::max(24, int(std::ceil(fw_text)) + 2 * kBtnPadX);
      if (mw + kBtnGap + fw <= avail) {
        c.margin_w = mw;
        c.footnote_w = fw;
      } else {
        const int mw2 = std::max(20, int(std::ceil(mw_text)) + 10);
        const int fw2 = std::max(20, int(std::ceil(fw_text)) + 10);
        if (mw2 + kBtnGap + fw2 <= avail) {
          c.kind_pad_x = 5;
          c.margin_w = mw2;
          c.footnote_w = fw2;
        } else {
          // Long labels in narrow panels: the second kind goes on its own row.
          c.stacked = true;
          c.margin_w = std::min(mw, avail);
          c.footnote_w = std::min(fw, inner_w);
        }
      }
      if (c.margin_btn) c.margin_btn->set_pad_x(c.kind_pad_x);
      if (c.footnote_btn) c.footnote_btn->set_pad_x(c.kind_pad_x);
      rows = c.stacked ? 2 : 1;
    }
    if (c.delete_btn) c.delete_btn->set_pad_x(0);
    const int rows_h = rows * kRowH + (rows - 1) * kBtnGap;
    c.input_y = kCardPad + rows_h + kRowGap;
    const int iw = cw - 2 * kCardPad;
    const int lines = wrapped_lines(it.text, float(std::max(16, iw - 10)), fpx);
    c.input_h = std::clamp(lines * kLineH + 8, kMinInputH, kMaxInputH);
    c.h = c.input_y + c.input_h + kCardPad;
    if (it.kind == ItemKind::Definition) {
      const int lavail = std::max(20, inner_w - c.jump_w - kBtnGap);
      c.label_text =
          fit_text(std::to_string(it.number) + " " + it.label, float(lavail), FontFace::Body, fpx);
    } else {
      c.label_text.clear();
    }
  }

  // Put every control where the current card geometry and scroll offset say.
  void position_widgets() {
    if (!body) return;
    const int base_x = self->x();
    const int base_y = self->y() + kHeaderH;
    const int cw = card_w();
    for (auto& cp : cards) {
      Card& c = *cp;
      const int cy = base_y + c.y - scroll_y;
      const int cx = base_x + kPad;
      const int row_y = cy + kCardPad;
      if (c.margin_btn && c.footnote_btn && c.delete_btn && c.jump_btn) {
        c.margin_btn->resize(cx + kCardPad, row_y, c.margin_w, kRowH);
        c.delete_btn->resize(cx + cw - kCardPad - kDelW, row_y, kDelW, kRowH);
        c.jump_btn->resize(cx + cw - kCardPad - kDelW - kBtnGap - c.jump_w, row_y, c.jump_w, kRowH);
        if (c.stacked) {
          c.footnote_btn->resize(cx + kCardPad, row_y + kRowH + kBtnGap, c.footnote_w, kRowH);
        } else {
          c.footnote_btn->resize(cx + kCardPad + c.margin_w + kBtnGap, row_y, c.footnote_w, kRowH);
        }
      } else if (c.jump_btn) {
        c.jump_btn->resize(cx + cw - kCardPad - c.jump_w, row_y, c.jump_w, kRowH);
      }
      if (c.input) c.input->resize(cx + kCardPad, cy + c.input_y, cw - 2 * kCardPad, c.input_h);
    }
  }

  void relayout_cards() {
    int y = kPad;
    for (size_t i = 0; i < cards.size() && i < items.size(); ++i) {
      Card& c = *cards[i];
      measure_card(c, items[i]);
      c.y = y;
      y += c.h + kPad;
    }
    content_h = cards.empty() ? 0 : y;
    scroll_y = std::clamp(scroll_y, 0, max_scroll());
    position_widgets();
    dirty_layout = false;
    if (self) self->redraw();
  }

  void relayout() {
    if (!body) return;
    body->resize(self->x(), self->y() + kHeaderH, self->w(), std::max(0, self->h() - kHeaderH));
    relayout_cards();
  }

  // ----- widgets ----------------------------------------------------------

  void kill_widget(Fl_Widget* w) {
    if (!w) return;
    if (body) body->remove(w);
    delete w;
  }

  void destroy_card(Card& c) {
    kill_widget(c.margin_btn);
    kill_widget(c.footnote_btn);
    kill_widget(c.delete_btn);
    kill_widget(c.jump_btn);
    kill_widget(c.input);
    c.margin_btn = nullptr;
    c.footnote_btn = nullptr;
    c.delete_btn = nullptr;
    c.jump_btn = nullptr;
    c.input = nullptr;
  }

  void clear_widgets() {
    for (auto& cp : cards) destroy_card(*cp);
    cards.clear();
  }

  // Builds the controls of every card from scratch. Only called outside any
  // widget callback (from sync()), so deleting the old controls is safe.
  void rebuild_widgets() {
    clear_widgets();
    if (!body) return;
    const Theme* th = &app->theme();
    const std::function<int(int)> wheel_cb = [this](int dy) { return scroll_wheel(dy); };
    Fl_Group* prev = Fl_Group::current();
    body->begin();
    for (size_t i = 0; i < items.size(); ++i) {
      const Item& it = items[i];
      auto cp = std::make_unique<Card>();
      Card* c = cp.get();
      c->impl = this;
      c->index = i;
      auto add_btn = [&](const char* text, int width, bool selected) -> Btn* {
        auto* b = new Btn(0, 0, width, kRowH, th, std::string(text ? text : ""));
        b->set_font_px(kFontPx);
        b->set_pad_x(kBtnPadX);
        b->set_selected(selected);
        b->on_wheel = wheel_cb;
        body->add(b);
        return b;
      };
      if (it.kind == ItemKind::Note) {
        c->margin_btn = add_btn(app->t(i18n::Msg::MarginNote), 28, !it.footnote);
        c->margin_btn->on_click = [this, i]() { set_kind(i, false); };
        c->footnote_btn = add_btn(app->t(i18n::Msg::MarkAsFootnote), 28, it.footnote);
        c->footnote_btn->on_click = [this, i]() { set_kind(i, true); };
        c->delete_btn = add_btn("\xC3\x97", kDelW, false);  // ×
        c->delete_btn->set_pad_x(0);
        c->delete_btn->tooltip(app->t(i18n::Msg::Delete));
        c->delete_btn->on_click = [this, i]() { remove_note(i); };
      }
      c->jump_btn = add_btn(app->t(i18n::Msg::JumpTo), 28, false);
      c->jump_btn->on_click = [this, i]() { jump_to(i); };
      auto* in = new Field(0, 0, 10, kMinInputH, th);
      in->set_theme(th);
      in->style_for(*th, kFontPx);
      in->on_wheel = wheel_cb;
      in->wrap(1);
      in->when(FL_WHEN_CHANGED);
      in->callback(&Impl::input_cb, c);
      in->value(it.text.c_str());
      body->add(in);
      c->input = in;
      cards.push_back(std::move(cp));
    }
    body->end();
    Fl_Group::current(prev);
    relayout_cards();
  }

  // Copy document text into the bodies that are not being edited right now.
  void refresh_input_values() {
    for (size_t i = 0; i < cards.size() && i < items.size(); ++i) {
      Card& c = *cards[i];
      Field* in = c.input;
      if (!in) continue;
      const char* raw = in->value();
      const int len = in->size();
      std::string cur;
      if (raw && len > 0) cur.assign(raw, size_t(len));
      if (cur == items[i].text) continue;
      if (Fl::focus() == static_cast<Fl_Widget*>(in)) continue;
      in->value(items[i].text.c_str());
      in->redraw();
    }
  }

  void refresh_selected_states() {
    for (size_t i = 0; i < cards.size() && i < items.size(); ++i) {
      Card& c = *cards[i];
      if (items[i].kind != ItemKind::Note) continue;
      if (c.margin_btn && c.margin_btn->selected() == items[i].footnote) {
        c.margin_btn->set_selected(!items[i].footnote);
      }
      if (c.footnote_btn && c.footnote_btn->selected() != items[i].footnote) {
        c.footnote_btn->set_selected(items[i].footnote);
      }
    }
  }

  // ----- scheduled work (safe outside the current widget callback) --------

  static void timeout_cb(void* data) {
    Impl* d = static_cast<Impl*>(data);
    if (!d) return;
    d->timer_scheduled = false;
    if (d->self) d->self->sync();
  }

  void schedule() {
    if (timer_scheduled) return;
    timer_scheduled = true;
    Fl::add_timeout(0.02, &Impl::timeout_cb, this);
  }

  // ----- sync -------------------------------------------------------------

  void sync() {
    if (!self) return;
    if (in_callback) {
      pending_sync = true;
      return;
    }
    Document& doc = app->doc();
    const uint64_t ver = doc.structure.version;
    const core::DocLang lang = doc.lang;
    const bool changed = force_rebuild || pending_sync || cached_version != ver || cached_lang != lang;
    if (!changed) {
      // Quiet document changes (caret moves etc.): keep the bodies in step
      // with edits made in the page, at most one cheap string compare each.
      refresh_input_values();
      if (dirty_layout) relayout();
      return;
    }
    std::vector<Item> fresh = compute_items(doc);
    bool rebuild = force_rebuild || cached_lang != lang || fresh.size() != items.size();
    if (!rebuild) {
      for (size_t i = 0; i < fresh.size(); ++i) {
        if (!same_structure(items[i], fresh[i])) {
          rebuild = true;
          break;
        }
      }
    }
    cached_version = ver;
    cached_lang = lang;
    force_rebuild = false;
    pending_sync = false;
    if (rebuild) {
      items = std::move(fresh);
      rebuild_widgets();
      return;
    }
    bool text_changed = false;
    for (size_t i = 0; i < fresh.size(); ++i) {
      if (fresh[i].text != items[i].text) text_changed = true;
    }
    items = std::move(fresh);
    refresh_selected_states();
    refresh_input_values();
    if (text_changed || dirty_layout) {
      relayout_cards();
    } else {
      self->redraw();
    }
  }

  void forget() {
    cached_version = UINT64_MAX;
    force_rebuild = true;
    pending_sync = false;
    hover_close = false;
    dragging_scroll = false;
    if (in_callback) return;  // cleared by the next sync, outside the callback
    scroll_y = 0;
    if (!items.empty() || !cards.empty()) {
      items.clear();
      clear_widgets();
      content_h = 0;
      if (self) self->redraw();
    }
  }

  void apply_theme() {
    const Theme* th = &app->theme();
    for (auto& cp : cards) {
      Card& c = *cp;
      for (Btn* b : {c.margin_btn, c.footnote_btn, c.delete_btn, c.jump_btn}) {
        if (!b) continue;
        b->set_theme(th);
        b->set_font_px(kFontPx);
        b->redraw();
      }
      if (c.input) {
        c.input->set_theme(th);
        c.input->style_for(app->theme(), kFontPx);
        c.input->redraw();
      }
    }
    relayout();
    if (self) self->redraw();
  }

  // ----- actions ----------------------------------------------------------

  // Re-read the items from the current document; false when the cards no
  // longer match (a rebuild is then scheduled and the click is dropped).
  bool refresh_items() {
    std::vector<Item> fresh = compute_items(app->doc());
    if (fresh.size() != items.size()) {
      pending_sync = true;
      schedule();
      return false;
    }
    for (size_t i = 0; i < fresh.size(); ++i) {
      if (!same_structure(items[i], fresh[i])) {
        pending_sync = true;
        schedule();
        return false;
      }
    }
    items = std::move(fresh);
    return true;
  }

  // Called with in_callback still set, so the sync() that editor_changed()
  // triggers right away leaves the widgets alone; the timeout (or the next
  // App::tick) does the rebuild after this widget callback has returned.
  void after_document_edit() {
    pending_sync = true;
    app->editor_changed();
    if (app->canvas) app->canvas->redraw();
    in_callback = false;
    schedule();
  }

  void set_kind(size_t idx, bool to_footnote) {
    if (in_callback) return;
    if (!refresh_items()) return;
    if (idx >= items.size() || items[idx].kind != ItemKind::Note) return;
    if (items[idx].footnote == to_footnote) return;
    in_callback = true;
    app->editor().edit_outside(app->doc(), app->style, items[idx].name,
                               to_footnote ? "@footnote" : "@margin-note");
    after_document_edit();
  }

  void remove_note(size_t idx) {
    if (in_callback) return;
    if (!refresh_items()) return;
    if (idx >= items.size() || items[idx].kind != ItemKind::Note) return;
    Range r = items[idx].whole;
    Document& doc = app->doc();
    // The space before the note goes with it.
    if (r.start > 0 && r.start <= doc.len() && doc.text(r.start - 1, r.start) == " ") r.start -= 1;
    in_callback = true;
    app->editor().edit_outside(doc, app->style, r, std::string_view{});
    after_document_edit();
  }

  void jump_to(size_t idx) {
    if (in_callback) return;
    if (!refresh_items()) return;
    if (idx >= items.size()) return;
    const Item& it = items[idx];
    const size_t at = it.kind == ItemKind::Note ? it.whole.start : it.body.start;
    in_callback = true;
    Editor& ed = app->editor();
    ed.set_caret(at, false);
    ed.reveal_caret = true;
    app->focus_editor();
    app->editor_changed();
    if (app->canvas) app->canvas->redraw();
    in_callback = false;
  }

  static void input_cb(Fl_Widget*, void* data) {
    Card* c = static_cast<Card*>(data);
    if (c && c->impl) c->impl->on_input_changed(*c);
  }

  void on_input_changed(Card& c) {
    if (in_callback) return;
    if (c.index >= items.size() || !c.input) return;
    const char* raw = c.input->value();
    const int len = c.input->size();
    std::string val;
    if (raw && len > 0) val.assign(raw, size_t(len));
    if (val == items[c.index].text) return;
    in_callback = true;
    Document& doc = app->doc();
    app->editor().edit_outside(doc, app->style, items[c.index].body, val);
    // Keep the cached ranges in step with the edit right away (the body range
    // moves with every keystroke); the signatures are unchanged, so the cards
    // stay as they are and the next sync only refreshes geometry.
    std::vector<Item> fresh = compute_items(doc);
    bool same = fresh.size() == items.size();
    if (same) {
      for (size_t i = 0; i < fresh.size(); ++i) {
        if (!same_structure(items[i], fresh[i])) {
          same = false;
          break;
        }
      }
    }
    if (same) {
      items = std::move(fresh);
    } else if (c.input) {
      // The edit changed the note structure (a brace or a nested note was
      // typed): stop further keystrokes on this field until the deferred
      // rebuild replaces the cards with fresh ranges.
      c.input->deactivate();
    }
    dirty_layout = true;
    after_document_edit();
  }

  // ----- scrolling --------------------------------------------------------

  int scroll_wheel(int dy) {
    if (dy == 0) return 0;
    int notches = dy;
    if (std::abs(dy) >= 120) notches = dy / 120;
    const int maxs = max_scroll();
    if (maxs <= 0) return 0;
    const int ns = std::clamp(scroll_y + notches * kScrollStep, 0, maxs);
    if (ns == scroll_y) return 0;
    scroll_y = ns;
    position_widgets();
    self->redraw();
    return 1;
  }

  void scroll_from_thumb(float thumb_top, const ScrollGeom& g) {
    if (g.span <= 0.0f) return;
    const float frac = std::clamp((thumb_top - g.track_top) / g.span, 0.0f, 1.0f);
    const int ns = std::clamp(int(std::lround(frac * float(max_scroll()))), 0, max_scroll());
    if (ns == scroll_y) return;
    scroll_y = ns;
    position_widgets();
    self->redraw();
  }

  bool scrollbar_press(int lx, int ly) {
    ScrollGeom g;
    if (!scroll_geom(g)) return false;
    const int bar_x = self->w() - kScrollBarRight - kScrollBarW;
    if (lx < bar_x - 5) return false;
    if (ly < kHeaderH || ly >= self->h()) return false;
    const float rel = float(ly) - g.track_top;
    if (rel >= g.thumb_top && rel <= g.thumb_top + g.thumb_h) {
      drag_grab = rel - g.thumb_top;
    } else {
      drag_grab = g.thumb_h * 0.5f;
      scroll_from_thumb(float(ly) - drag_grab, g);
    }
    dragging_scroll = true;
    return true;
  }

  void scrollbar_drag(int ly) {
    ScrollGeom g;
    if (!scroll_geom(g)) return;
    scroll_from_thumb(float(ly) - drag_grab, g);
  }

  // ----- drawing ----------------------------------------------------------

  void draw() {
    const Theme& th = app->theme();
    gfx::set_origin(float(self->x()), float(self->y()));
    const int W = self->w(), H = self->h();
    // Background and the border towards the page.
    gfx::fill_rect(0.0f, 0.0f, float(W), float(H), th.panel);
    gfx::fill_rect(0.0f, 0.0f, 1.0f, float(H), th.border);

    // Header: title at the left, close button at the right.
    gfx::text(12.0f, baseline_in(0.0f, float(kHeaderH), FontFace::BodyBold, 14.0f),
              app->t(i18n::Msg::Annotations), FontFace::BodyBold, 14.0f, th.text);
    const int cxp = W - 10 - kCloseSize;
    const int cyp = (kHeaderH - kCloseSize) / 2;
    if (hover_close) {
      gfx::fill_rounded(float(cxp), float(cyp), float(kCloseSize), float(kCloseSize), 5.0f, th.hover);
    }
    const char* xg = "\xC3\x97";  // ×
    const float xw = gfx::text_width(xg, FontFace::Body, 15.0f);
    gfx::text(float(cxp) + (float(kCloseSize) - xw) * 0.5f,
              baseline_in(float(cyp), float(kCloseSize), FontFace::Body, 15.0f), xg, FontFace::Body,
              15.0f, hover_close ? th.text : th.faint);
    gfx::fill_rect(0.0f, float(kHeaderH - 1), float(W), 1.0f, th.border);

    const int body_top = kHeaderH;
    const int vh = H - body_top;
    if (items.empty()) {
      if (vh > 16) {
        gfx::text(float(kPad + 4),
                  float(body_top + 10) + Fonts::inst().ascent(FontFace::Body, float(kFontPx)),
                  app->t(i18n::Msg::NoAnnotations), FontFace::Body, float(kFontPx), th.faint);
      }
    } else if (vh > 0) {
      // Card backgrounds (the controls on top of them are child widgets that
      // draw after this), clipped to the scrolling viewport.
      gfx::push_clip(0.0f, float(body_top), float(W), float(vh));
      const int cw = card_w();
      for (size_t i = 0; i < cards.size() && i < items.size(); ++i) {
        const Card& c = *cards[i];
        const float cx = float(kPad);
        const float cy = float(body_top + c.y - scroll_y);
        const float cfw = float(cw), cfh = float(c.h);
        if (cy + cfh < float(body_top) || cy > float(H)) continue;
        gfx::fill_rounded(cx, cy, cfw, cfh, 6.0f, blend(th.text, th.panel, 0.045f));
        gfx::stroke_rounded(cx, cy, cfw, cfh, 6.0f, th.border);
        if (items[i].kind == ItemKind::Definition && !c.label_text.empty()) {
          const float lw = cfw - 2.0f * kCardPad - float(c.jump_w + kBtnGap);
          gfx::push_clip(cx + float(kCardPad), cy + float(kCardPad), std::max(0.0f, lw), float(kRowH));
          gfx::text(cx + float(kCardPad),
                    baseline_in(cy + float(kCardPad), float(kRowH), FontFace::Body, float(kFontPx)),
                    c.label_text, FontFace::Body, float(kFontPx), th.link);
          gfx::pop_clip();
        }
      }
      gfx::pop_clip();

      // Scrollbar, only while the cards are taller than the viewport.
      ScrollGeom g;
      if (scroll_geom(g)) {
        const float bx = float(W - kScrollBarRight - kScrollBarW);
        gfx::fill_rounded(bx, g.track_top, float(kScrollBarW), g.track_h, 2.5f,
                          blend(th.text, th.panel, 0.06f));
        gfx::fill_rounded(bx, g.thumb_top, float(kScrollBarW), g.thumb_h, 2.5f, th.scrollbar);
      }
    }
    gfx::set_origin(0.0f, 0.0f);
  }

  // Returns -1 when the event is not handled here (the group then passes it
  // on to the body and its controls).
  int handle(int event, int lx, int ly) {
    switch (event) {
      case FL_MOUSEWHEEL:
        return scroll_wheel(Fl::event_dy());
      case FL_PUSH:
        if (Fl::event_button() == FL_LEFT_MOUSE) {
          if (close_contains(lx, ly)) {
            app->set_annotations_open(false);
            return 1;
          }
          if (scrollbar_press(lx, ly)) {
            // Claim the push so FL_DRAG / FL_RELEASE for the thumb come here.
            Fl::pushed(self);
            return 1;
          }
        }
        return -1;
      case FL_DRAG:
        if (dragging_scroll) {
          scrollbar_drag(ly);
          return 1;
        }
        return -1;
      case FL_RELEASE:
        if (dragging_scroll) {
          dragging_scroll = false;
          Fl::pushed(nullptr);
          self->redraw();
          return 1;
        }
        return -1;
      case FL_MOVE: {
        const bool hov = close_contains(lx, ly);
        if (hov != hover_close) {
          hover_close = hov;
          self->redraw();
        }
        return -1;
      }
      case FL_LEAVE:
        if (hover_close) {
          hover_close = false;
          self->redraw();
        }
        return -1;
      default:
        return -1;
    }
  }
};

// ---------------------------------------------------------------------------
AnnotationsPanel::AnnotationsPanel(App& app)
    : Fl_Group(0, 0, int(kAnnotationsWidth), 100), app_(app) {
  box(FL_NO_BOX);
  impl_ = std::make_unique<Impl>();
  impl_->self = this;
  impl_->app = &app;
  Fl_Group* prev = Fl_Group::current();
  begin();
  impl_->body = new AnnotationsBody(0, kHeaderH, int(kAnnotationsWidth), 100 - kHeaderH);
  Impl* d = impl_.get();
  impl_->body->on_wheel = [d](int dy) { return d->scroll_wheel(dy); };
  add(impl_->body);
  end();
  Fl_Group::current(prev);
  impl_->relayout();
}

AnnotationsPanel::~AnnotationsPanel() {
  Fl::remove_timeout(&Impl::timeout_cb, impl_.get());
  // impl_ (and with it the card controls) is released right after this; the
  // body group itself belongs to Fl_Group and outlives the member.
}

void AnnotationsPanel::sync() { impl_->sync(); }

void AnnotationsPanel::forget() { impl_->forget(); }

void AnnotationsPanel::apply_theme() { impl_->apply_theme(); }

void AnnotationsPanel::relayout() { impl_->relayout(); }

void AnnotationsPanel::draw() {
  impl_->draw();
  draw_children();
}

int AnnotationsPanel::handle(int event) {
  const int lx = Fl::event_x() - x();
  const int ly = Fl::event_y() - y();
  const int r = impl_->handle(event, lx, ly);
  if (r >= 0) return r;
  return Fl_Group::handle(event);
}

void AnnotationsPanel::resize(int x, int y, int w, int h) {
  Fl_Group::resize(x, y, w, h);
  impl_->relayout();
}

}  // namespace macabea::app
