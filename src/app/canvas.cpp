#include "app/canvas.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <utility>

#include <FL/Fl.H>
#include <FL/Enumerations.H>
#include <FL/fl_draw.H>

#include "app/fonts.h"
#include "app/gfx.h"

namespace macabea::app {
namespace {

// The key code as the editor's shortcuts expect it: upper-case letters,
// digits and the unshifted punctuation.
char shortcut_char(int key) {
  if (key >= 'a' && key <= 'z') return char(key - 'a' + 'A');
  if (key >= 'A' && key <= 'Z') return char(key);
  if (key >= '0' && key <= '9') return char(key);
  switch (key) {
    case 96:  // backtick
    case '~':
      return 96;
    case '-':
    case '_':
      return '-';
    case '=':
    case '+':
      return '=';
    case '[':
    case '{':
      return '[';
    case ']':
    case '}':
      return ']';
    case '\\':
    case '|':
      return '\\';
    case ';':
    case ':':
      return ';';
    case '\'':
    case '"':
      return '\'';
    case ',':
    case '<':
      return ',';
    case '.':
    case '>':
      return '.';
    case '/':
    case '?':
      return '/';
    default:
      return 0;
  }
}

// Command-key characters that Editor::key acts on. Anything else is left
// unhandled so FLTK promotes the key to FL_SHORTCUT and the shell's global
// handler can see Ctrl+W/O/N, Ctrl+Tab and friends.
bool editor_shortcut(char ch, bool shift) {
  switch (ch) {
    case 'A':
    case 'B':
    case 'F':
    case 'I':
    case 'K':
    case 'S':
    case 'U':
    case 'Y':
    case 'Z':
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
      return true;
    case '7':
    case '8':
    case 'Q':
    case 'X':
    case '`':
      return shift;
    default:
      return false;
  }
}

std::string normalize_newlines(std::string s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\r') {
      if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
      out += '\n';
    } else {
      out += s[i];
    }
  }
  return out;
}

}  // namespace

EditorCanvas::EditorCanvas(int x, int y, int w, int h) : Fl_Widget(x, y, w, h) {
  box(FL_NO_BOX);
  // Keep the visible-focus flag set: FLTK's take_focus() refuses widgets without
  // it, so clearing it leaves the editor unable to ever receive the keyboard.
  set_visible_focus();
}

void EditorCanvas::set_style(const Style* style) {
  style_ = style;
  if (style_) services_.style = style_;
  redraw();
}

void EditorCanvas::request_focus() {
  take_focus();
  focused_ = true;
  if (editor_) editor_->focused = true;
  redraw();
}

void EditorCanvas::draw() {
  if (!doc_ || !editor_ || !style_ || !services_.style) {
    fl_color(255, 255, 255);
    fl_rectf(x(), y(), w(), h());
    return;
  }
  gfx::set_origin(float(x()), float(y()));
  FrameArea area{0.0f, 0.0f, float(w()), float(h())};
  Outcome out = editor_->show(*doc_, services_, area, focused_);
  gfx::set_origin(0.0f, 0.0f);
  // Keep the Windows input method's composition/candidate window anchored to
  // the caret. fl_set_spot takes window coordinates (see FeatherCode).
  if (focused_ && Fl::focus() == this) {
    if (Fl_Window* win = window()) {
      if (auto r = editor_->caret_screen_rect()) {
        const Fonts& fonts = Fonts::inst();
        Fl_Font font = fonts.find_face(fonts.body_family(), 0);
        int cx = int(std::lround(float(x()) + r->x));
        int cy = int(std::lround(float(y()) + r->y + r->h));
        int ch = std::max(int(std::lround(r->h)), 1);
        fl_set_spot(font, int(style_->body_size), cx, cy, 2, ch, win);
      }
    }
  }
  if (!out.clicks.empty() && cb_.on_click) {
    for (const ClickEvent& c : out.clicks) cb_.on_click(c);
  }
  if (out.request && cb_.on_request) cb_.on_request(*out.request);
  if (out.changed || out.caret_moved) {
    if (cb_.on_changed) cb_.on_changed();
  }
}

void EditorCanvas::finish(const Outcome& out) {
  if (out.changed || out.caret_moved) {
    redraw();
    if (cb_.on_changed) cb_.on_changed();
  }
  if (out.request && cb_.on_request) cb_.on_request(*out.request);
  for (const ClickEvent& c : out.clicks) {
    if (cb_.on_click) cb_.on_click(c);
  }
  if (out.release_focus) {
    focused_ = false;
    if (editor_) editor_->focused = false;
    fl_reset_spot();
    redraw();
  }
}

bool EditorCanvas::scrollbar_geom(float& track_top, float& span, float& reach, float& thumb_top,
                                  float& thumb_h) const {
  if (!editor_ || !style_) return false;
  float viewport = editor_->viewport > 0.0f ? editor_->viewport : float(h());
  float total = top_pad(*style_) + editor_->rows.total_height() + 2.0f * style_->em();
  if (total <= viewport) return false;
  track_top = 4.0f;
  float track_h = std::max(float(h()) - 8.0f, 1.0f);
  thumb_h = std::max(track_h * viewport / total, 24.0f);
  span = std::max(track_h - thumb_h, 1.0f);
  reach = std::max(scroll_limit(editor_->rows.total_height(), viewport, *style_), 1.0f);
  thumb_top = track_top + (editor_->scroll / reach) * span;
  return true;
}

bool EditorCanvas::on_push() {
  if (!doc_ || !editor_ || !style_) return false;
  take_focus();
  if (!focused_) {
    focused_ = true;
    editor_->focused = true;
  }
  const float lx = float(Fl::event_x() - x());
  const float ly = float(Fl::event_y() - y());
  const int button = Fl::event_button();
  if (button == FL_RIGHT_MOUSE) {
    size_t off = editor_->hit(*doc_, lx, ly);
    Range sel = editor_->selection();
    if (!editor_->has_selection() || off < sel.start || off > sel.end) {
      editor_->pointer_press(*doc_, lx, ly, false);
    }
    redraw();
    if (cb_.on_changed) cb_.on_changed();
    ClickEvent ce;
    ce.kind = ClickEvent::Kind::ContextMenu;
    ce.x = lx;
    ce.y = ly;
    if (cb_.on_click) cb_.on_click(ce);
    return true;
  }
  if (button != FL_LEFT_MOUSE) return false;

  // The language label of a code block is a button of its own.
  for (const auto& lab : editor_->language_labels(*doc_, *style_)) {
    if (lab.second.contains(lx, ly)) {
      ClickEvent ce;
      ce.kind = ClickEvent::Kind::CodeLanguage;
      ce.line = lab.first;
      ce.anchor = lab.second;
      ce.lang = Editor::code_language(*doc_, lab.first).value_or("");
      if (cb_.on_click) cb_.on_click(ce);
      return true;
    }
  }

  // The scrollbar's thumb.
  float track_top = 0, span = 0, reach = 0, thumb_top = 0, thumb_h = 0;
  if (scrollbar_geom(track_top, span, reach, thumb_top, thumb_h) && lx >= float(w()) - 12.0f &&
      lx <= float(w()) - 1.0f && ly >= thumb_top - 3.0f && ly <= thumb_top + thumb_h + 3.0f) {
    sb_drag_ = true;
    sb_grab_ = ly - thumb_top;
    return true;
  }

  // A footnote number: the press waits for the release.
  if (editor_->badge_at(lx, ly)) {
    badge_press_ = true;
    badge_x_ = lx;
    badge_y_ = ly;
    return true;
  }

  const int clicks = Fl::event_clicks() + 1;
  if (clicks >= 2) {
    editor_->pointer_clicks(*doc_, lx, ly, uint8_t(std::min(clicks, 3)));
    dragging_ = false;
    redraw();
    if (cb_.on_changed) cb_.on_changed();
    return true;
  }
  const bool shift = (Fl::event_state(FL_SHIFT) & FL_SHIFT) != 0;
  editor_->pointer_press(*doc_, lx, ly, shift);
  dragging_ = true;
  redraw();
  if (cb_.on_changed) cb_.on_changed();
  return true;
}

bool EditorCanvas::on_drag() {
  if (!doc_ || !editor_ || !style_) return false;
  const float lx = float(Fl::event_x() - x());
  const float ly = float(Fl::event_y() - y());
  if (sb_drag_) {
    float track_top = 0, span = 0, reach = 0, thumb_top = 0, thumb_h = 0;
    if (scrollbar_geom(track_top, span, reach, thumb_top, thumb_h)) {
      float top = std::clamp(ly - sb_grab_, track_top, track_top + span);
      editor_->scroll = std::clamp((top - track_top) / span * reach, 0.0f, reach);
      editor_->target = editor_->scroll;
      editor_->reveal_caret = false;
      redraw();
    }
    return true;
  }
  if (dragging_) {
    editor_->pointer_drag(*doc_, lx, ly, float(w()), float(h()));
    redraw();
    if (cb_.on_changed) cb_.on_changed();
    return true;
  }
  return false;
}

bool EditorCanvas::on_release() {
  if (!doc_ || !editor_ || !style_) return false;
  if (sb_drag_) {
    sb_drag_ = false;
    return true;
  }
  if (badge_press_) {
    badge_press_ = false;
    const float lx = float(Fl::event_x() - x());
    const float ly = float(Fl::event_y() - y());
    if (editor_->badge_at(lx, ly)) {
      if (editor_->click_at(*doc_, lx, ly)) {
        redraw();
        if (cb_.on_changed) cb_.on_changed();
        return true;
      }
      const bool shift = (Fl::event_state(FL_SHIFT) & FL_SHIFT) != 0;
      editor_->pointer_press(*doc_, lx, ly, shift);
      dragging_ = false;
      redraw();
      if (cb_.on_changed) cb_.on_changed();
      return true;
    }
  }
  if (dragging_) {
    dragging_ = false;
    redraw();
    return true;
  }
  return false;
}

void EditorCanvas::do_copy() {
  if (!doc_ || !editor_) return;
  auto text = editor_->copy(*doc_);
  if (text && !text->empty()) Fl::copy(text->data(), int(text->size()), 1);
}

void EditorCanvas::do_cut() {
  if (!doc_ || !editor_ || !style_) return;
  auto text = editor_->cut(*doc_, *style_);
  if (text && !text->empty()) {
    Fl::copy(text->data(), int(text->size()), 1);
    redraw();
    if (cb_.on_changed) cb_.on_changed();
  }
}

void EditorCanvas::paste_clipboard() {
  if (!doc_ || !editor_ || !style_) return;
  paste_text_.clear();
  received_paste_ = false;
  Fl::paste(*this, 1);
  if (!paste_text_.empty()) {
    std::string text = normalize_newlines(paste_text_);
    paste_text_.clear();
    if (!text.empty()) {
      editor_->paste(*doc_, *style_, text);
      redraw();
      if (cb_.on_changed) cb_.on_changed();
    }
    return;
  }
  if (cb_.on_paste_image) Fl::paste(*this, 1, Fl::clipboard_image);
}

bool EditorCanvas::on_paste() {
  if (Fl::event_clipboard_type() == Fl::clipboard_image) {
    if (cb_.on_paste_image && Fl::event_clipboard()) {
      ClipboardImage img;
      if (clipboard_image_to_rgba(Fl::event_clipboard(), img)) cb_.on_paste_image(img);
    }
    return true;
  }
  received_paste_ = true;
  const char* t = Fl::event_text();
  paste_text_.assign(t ? t : "", size_t(std::max(Fl::event_length(), 0)));
  return true;
}

bool EditorCanvas::on_keydown() {
  if (!doc_ || !editor_ || !style_ || !services_.style) return false;
  if (!focused_) return false;
  const int key = Fl::event_key();
  const int state = Fl::event_state();
  const bool ctrl = (state & FL_CTRL) != 0;
  const bool shift = (state & FL_SHIFT) != 0;
  const bool alt = (state & FL_ALT) != 0;
  const bool meta = (state & FL_META) != 0;
  const bool cmd = ctrl || meta;

  // Let the shell close the find bar or a popup before the editor treats
  // Escape as "release focus".
  if (key == FL_Escape && cb_.on_escape && cb_.on_escape()) return true;

  KeyPress kp;
  kp.shift = shift;
  kp.ctrl = ctrl;
  kp.alt = alt;
  kp.meta = meta;
  bool special = true;
  switch (key) {
    case FL_Enter:
    case FL_KP_Enter:
      kp.code = KeyCode::Enter;
      break;
    case FL_Tab:
      kp.code = KeyCode::Tab;
      break;
    case FL_BackSpace:
      kp.code = KeyCode::Backspace;
      break;
    case FL_Delete:
      kp.code = KeyCode::Delete;
      break;
    case FL_Escape:
      kp.code = KeyCode::Escape;
      break;
    case FL_Left:
      kp.code = KeyCode::Left;
      break;
    case FL_Right:
      kp.code = KeyCode::Right;
      break;
    case FL_Up:
      kp.code = KeyCode::Up;
      break;
    case FL_Down:
      kp.code = KeyCode::Down;
      break;
    case FL_Home:
      kp.code = KeyCode::Home;
      break;
    case FL_End:
      kp.code = KeyCode::End;
      break;
    case FL_Page_Up:
      kp.code = KeyCode::PageUp;
      break;
    case FL_Page_Down:
      kp.code = KeyCode::PageDown;
      break;
    default:
      if (key == FL_F + 3) {
        kp.code = KeyCode::F3;
      } else if (key == FL_F + 10) {
        kp.code = KeyCode::F10;
      } else {
        special = false;
      }
      break;
  }
  if (special) {
    // The shell handles tab and page switching.
    if ((kp.code == KeyCode::Tab || kp.code == KeyCode::PageUp || kp.code == KeyCode::PageDown) && cmd) return false;
    finish(editor_->key_press(*doc_, services_, kp));
    return true;
  }

  if (cmd) {
    char ch = shortcut_char(key);
    if (!ch && Fl::event_length() > 0) ch = shortcut_char((unsigned char)Fl::event_text()[0]);
    if (!ch) return false;
    if (ch == 'C' && !alt) {
      do_copy();
      return true;
    }
    if (ch == 'X' && !alt) {
      do_cut();
      return true;
    }
    if (ch == 'V' && !alt) {
      paste_clipboard();
      return true;
    }
    if (!editor_shortcut(ch, shift)) return false;
    kp.code = KeyCode::Char;
    kp.ch = ch;
    finish(editor_->key_press(*doc_, services_, kp));
    return true;
  }

  if (alt) return true;

  if (Fl::event_length() > 0) {
    std::string text(Fl::event_text(), size_t(Fl::event_length()));
    if (text == "\n" || text == "\r" || text == "\t") return true;
    finish(editor_->text_event(*doc_, *style_, text, false, false));
    return true;
  }
  return false;
}

int EditorCanvas::handle(int event) {
  switch (event) {
    case FL_FOCUS:
      focused_ = true;
      if (editor_) editor_->focused = true;
      redraw();
      return 1;
    case FL_UNFOCUS:
      focused_ = false;
      if (editor_) editor_->focused = false;
      dragging_ = false;
      sb_drag_ = false;
      badge_press_ = false;
      fl_reset_spot();
      redraw();
      return 1;
    case FL_ENTER:
    case FL_LEAVE:
      return 1;
    case FL_PUSH:
      return on_push() ? 1 : 0;
    case FL_DRAG:
      return on_drag() ? 1 : 0;
    case FL_RELEASE:
      return on_release() ? 1 : 0;
    case FL_MOUSEWHEEL: {
      if (!editor_ || !style_) return 0;
      int dy = Fl::event_dy();
      if (dy != 0) {
        editor_->scroll_wheel(float(dy) * style_->line_height * 3.0f);
        redraw();
      }
      return 1;
    }
    case FL_KEYDOWN:
      return on_keydown() ? 1 : 0;
    case FL_PASTE:
      return on_paste() ? 1 : 0;
    case FL_KEYUP:
      return 1;
    default:
      break;
  }
  return Fl_Widget::handle(event);
}

}  // namespace macabea::app
