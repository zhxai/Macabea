// Themed controls, modal dialogs and native file pickers for the FLTK shell.
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_Spinner.H>
#include <FL/Fl_Window.H>

#include "app/config.h"
#include "app/theme.h"
#include "core/model.h"
#include "i18n/i18n.h"

namespace macabea::app {

class App;

// ---- themed controls -------------------------------------------------------

// A flat, rounded push button drawn with the interface fonts.
class FlatButton : public Fl_Button {
 public:
  FlatButton(int x, int y, int w, int h, const Theme* theme, std::string text);
  void set_theme(const Theme* t) { theme_ = t; }
  void set_text(std::string t);
  const std::string& text() const { return text_; }
  void set_selected(bool on) { selected_ = on; redraw(); }
  bool selected() const { return selected_; }
  void set_primary(bool on) { primary_ = on; redraw(); }
  void set_font_px(int px) { font_px_ = px; redraw(); }
  void set_align_left(bool on) { align_left_ = on; redraw(); }
  void set_pad_x(int px) { pad_x_ = px; }
  // Called after a click (in addition to any FLTK callback).
  std::function<void()> on_click;
  void draw() override;
  int handle(int event) override;

 protected:
  const Theme* theme_ = nullptr;
  std::string text_;
  bool selected_ = false;
  bool primary_ = false;
  bool align_left_ = false;
  int font_px_ = 14;
  int pad_x_ = 8;
  bool pressed_ = false;
  static void cb(Fl_Widget*, void*);
};

// A checkbox with a label.
class FlatToggle : public Fl_Button {
 public:
  FlatToggle(int x, int y, int w, int h, const Theme* theme, std::string text);
  void set_theme(const Theme* t) { theme_ = t; }
  void set_text(std::string t);
  const std::string& text() const { return text_; }
  bool checked() const { return value() != 0; }
  void set_checked(bool on) { value(on ? 1 : 0); redraw(); }
  void draw() override;
  static void cb(Fl_Widget*, void*);

 protected:
  const Theme* theme_ = nullptr;
  std::string text_;
};

// A single-line input painted with the theme's colours.
class KeyInput : public Fl_Input {
 public:
  KeyInput(int x, int y, int w, int h, const Theme* theme);
  void set_theme(const Theme* t) { theme_ = t; redraw(); }
  // Return true when the key was handled here (Escape, Enter...).
  std::function<bool(int key)> on_keydown;
  // Placeholder text drawn while the field is empty.
  void set_hint(std::string hint) { hint_ = std::move(hint); redraw(); }
  void draw() override;
  int handle(int event) override;
  void style_for(const Theme& theme, int font_px);

 protected:
  const Theme* theme_ = nullptr;
  int radius_ = 4;
  int pad_ = 4;
  std::string hint_;
};

// A multiline input painted with the theme's colours.
class KeyMultiInput : public Fl_Multiline_Input {
 public:
  KeyMultiInput(int x, int y, int w, int h, const Theme* theme);
  void set_theme(const Theme* t) { theme_ = t; redraw(); }
  std::function<bool(int key)> on_keydown;
  void set_hint(std::string hint) { hint_ = std::move(hint); redraw(); }
  void draw() override;
  int handle(int event) override;
  void style_for(const Theme& theme, int font_px);

 protected:
  const Theme* theme_ = nullptr;
  int radius_ = 4;
  std::string hint_;
};

// Text drawn with the theme's colours (a helper for dialog labels).
Rgba field_background(const Theme& theme);
Rgba contrast_text(Rgba background);

// ---- native file pickers ---------------------------------------------------

std::optional<std::string> pick_open_path();
std::optional<std::string> pick_folder();
std::optional<std::string> pick_save_path(const std::string& current_path, core::DocLang lang);
std::optional<std::string> pick_image_path();

// The interface languages to choose from: (code, display name). A language
// whose own name is not Latin is also named in English.
std::vector<std::pair<std::string, std::string>> language_list();
i18n::Msg theme_msg(ThemeKind kind);
i18n::Msg autosave_msg(uint64_t seconds);
i18n::Msg paste_msg(const std::string& behaviour);

// ---- modal dialogs ---------------------------------------------------------

// A modal top-level window hosting native FLTK controls. App::show_dialog()
// positions and shows it; request_close() asks the app to delete it safely.
class Dialog : public Fl_Window {
 public:
  // w and h are the dialog's own size (not the main window's).
  Dialog(App& app, int w, int h, const char* title);
  ~Dialog() override;
  App& app() { return app_; }
  // Asks the app to close and delete this dialog (safe inside callbacks).
  void request_close();

  // Public like Fl_Widget::handle(); FlatButton forwards keys through a
  // Dialog* pointer to the dialog's handler.
  int handle(int event) override;

 protected:
  App& app_;
  bool closing_ = false;
  // Escape, the window close button or a Cancel button; default request_close().
  virtual void cancel();
  // Enter in the dialog; default does nothing.
  virtual void default_action();
};

class SaveChangesDialog : public Dialog {
 public:
  SaveChangesDialog(App& app, int w, int h, std::string name, bool for_image,
                    std::function<void(int)> done);

 protected:
  void cancel() override;
  void default_action() override;

 private:
  void finish(int answer);
  std::string name_;
  bool for_image_;
  std::function<void(int)> done_;
  Fl_Button* btn_save_ = nullptr;
  Fl_Button* btn_dont_ = nullptr;
  Fl_Button* btn_cancel_ = nullptr;
  int answer_ = 0;
};

class ChangedOnDiskDialog : public Dialog {
 public:
  ChangedOnDiskDialog(App& app, int w, int h, std::string name, std::function<void(bool)> done);

 protected:
  void cancel() override;
  void default_action() override;

 private:
  void finish(bool do_reload);
  std::string name_;
  std::function<void(bool)> done_;
};

class InsertLinkDialog : public Dialog {
 public:
  InsertLinkDialog(App& app, int w, int h, std::string text, std::string url,
                   std::function<void(std::string, std::string)> on_insert);

 protected:
  void default_action() override;

 private:
  Fl_Input* text_in_ = nullptr;
  Fl_Input* url_in_ = nullptr;
  Fl_Button* insert_btn_ = nullptr;
  Fl_Button* cancel_btn_ = nullptr;
  std::function<void(std::string, std::string)> on_insert_;
  void insert();
};

class InsertImageDialog : public Dialog {
 public:
  InsertImageDialog(App& app, int w, int h, std::string path, std::string alt,
                    std::function<void(std::string, std::string)> on_insert);

 protected:
  void default_action() override;

 private:
  Fl_Input* path_in_ = nullptr;
  Fl_Input* alt_in_ = nullptr;
  Fl_Button* browse_btn_ = nullptr;
  Fl_Button* insert_btn_ = nullptr;
  Fl_Button* cancel_btn_ = nullptr;
  Fl_Box* error_box_ = nullptr;
  std::function<void(std::string, std::string)> on_insert_;
  void insert();
  void browse();
  bool path_ok() const;
  void sync_enabled();
  void set_error(const std::string& text);
};

class AboutDialog : public Dialog {
 public:
  AboutDialog(App& app, int w, int h);

 protected:
  void default_action() override;
};

class ErrorDialog : public Dialog {
 public:
  ErrorDialog(App& app, int w, int h, std::string text);

 protected:
  void default_action() override;

 private:
  std::string text_;
  std::vector<std::string> lines_;
  void wrap(int width);
};

class PreferencesDialog : public Dialog {
 public:
  PreferencesDialog(App& app, int w, int h, Config config, std::function<void(const Config&)> on_apply);
  ~PreferencesDialog() override;

 protected:
  void default_action() override;

 private:
  struct Impl;
  Impl* impl_ = nullptr;
  Config config_;
  std::function<void(const Config&)> on_apply_;
  void build_controls();
  void apply();
};

}  // namespace macabea::app
