// The FLTK widget that shows one editor: paints the page through Editor::show
// and turns FLTK events into the editor's input API.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include <FL/Fl.H>
#include <FL/Fl_Widget.H>

#include "app/editor.h"
#include "app/images.h"
#include "app/layout.h"
#include "app/style.h"

namespace macabea::app {

struct CanvasCallbacks {
  // Text or caret changed: the shell updates title, status bar and tabs.
  std::function<void()> on_changed;
  // The editor asked for something: save, find.
  std::function<void(Request)> on_request;
  // A thing in the page that is not text was clicked (language label,
  // context menu).
  std::function<void(const ClickEvent&)> on_click;
  // Ctrl+V with an image on the clipboard.
  std::function<void(const ClipboardImage&)> on_paste_image;
  // Escape pressed while the canvas has the keyboard focus. Returns true when
  // the shell consumed it (closed the find bar or a popup).
  std::function<bool()> on_escape;
};

class EditorCanvas : public Fl_Widget {
 public:
  EditorCanvas(int x, int y, int w, int h);

  void set_document(Document* doc) { doc_ = doc; }
  void set_editor(Editor* editor) { editor_ = editor; }
  void set_style(const Style* style);
  void set_services(const WidgetServices& services) { services_ = services; }
  void set_callbacks(CanvasCallbacks callbacks) { cb_ = std::move(callbacks); }

  void draw() override;
  int handle(int event) override;

  // Give the keyboard focus to the page.
  void request_focus();
  bool has_focus() const { return focused_; }
  // Paste what the clipboard holds: its text, or an image through the
  // image-paste callback.
  void paste_clipboard();

 private:
  bool on_push();
  bool on_drag();
  bool on_release();
  bool on_keydown();
  bool on_paste();
  void finish(const Outcome& out);
  void do_copy();
  void do_cut();
  // Geometry of the scrollbar; false when the document fits the viewport.
  bool scrollbar_geom(float& track_top, float& span, float& reach, float& thumb_top, float& thumb_h) const;

  Document* doc_ = nullptr;
  Editor* editor_ = nullptr;
  const Style* style_ = nullptr;
  WidgetServices services_{};
  CanvasCallbacks cb_;

  bool focused_ = false;
  bool dragging_ = false;
  bool sb_drag_ = false;
  float sb_grab_ = 0.0f;
  bool badge_press_ = false;
  float badge_x_ = 0.0f, badge_y_ = 0.0f;
  std::string paste_text_;
  bool received_paste_ = false;
};

}  // namespace macabea::app
