// The application shell: the tab in front, the other tabs, the toolbar, the
// side panels, the status bar, popups, dialogs and the file actions.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Widget.H>

#include "app/config.h"
#include "app/doc.h"
#include "app/editor.h"
#include "app/editor_format.h"
#include "app/layout.h"
#include "app/style.h"
#include "app/theme.h"
#include "app/widgets.h"
#include "core/model.h"
#include "i18n/i18n.h"

namespace macabea::app {

class App;
class Dialog;
class MainWindow;
class EditorCanvas;
class TopBar;
class TabBar;
class StatusBar;
class NoticesOverlay;
class FindBar;
class SidebarPanel;
class AnnotationsPanel;
class OutlinePopup;
class LanguagePickerPopup;
class TablePickerPopup;
class MenuPopup;

constexpr int kTopBarH = 30;
constexpr int kTabBarH = 34;
constexpr int kStatusBarH = 26;
constexpr float kSidebarMin = 160.0f;
constexpr float kSidebarMax = 560.0f;
constexpr float kAnnotationsWidth = 280.0f;

// A message shown for a while at the bottom of the window.
struct Notice {
  std::string text;
  bool error = false;
  double until = 0.0;  // 0 = forever
};

// What to do once the user has answered "save changes?".
struct FollowUp {
  enum class Kind { Close, CloseOthers, Quit, Image };
  Kind kind = Kind::Quit;
  size_t index = 0;
  static FollowUp close(size_t i) { FollowUp f; f.kind = Kind::Close; f.index = i; return f; }
  static FollowUp close_others() { FollowUp f; f.kind = Kind::CloseOthers; return f; }
  static FollowUp quit() { FollowUp f; f.kind = Kind::Quit; return f; }
  static FollowUp image() { FollowUp f; f.kind = Kind::Image; return f; }
};

// The find & replace bar's state, one per tab.
struct FindState {
  bool open = false;
  std::string query;
  std::string replace;
  bool match_case = false;
  std::vector<Range> matches;
  int current = -1;  // index into matches; -1 when none
  uint64_t version = 0;
  bool computed = false;
  std::string computed_query;
  bool computed_case = false;
  double notice_until = 0.0;
  std::string notice;
};

// One entry of the folder tree in the sidebar.
struct SidebarNode {
  std::string name;
  std::string path;
  bool is_dir = false;
  std::vector<SidebarNode> children;
};

struct SidebarState {
  bool open = false;
  std::string root;
  std::vector<SidebarNode> tree;
  std::set<std::string> expanded;
  std::string error;
};

// One open document with its editor and find bar state.
struct TabState {
  Document doc;
  Editor editor;
  FindState find;
  TabState() = default;
};

// An entry of a popup menu.
struct MenuItem {
  enum class Kind { Item, Separator };
  Kind kind = Kind::Item;
  std::string id;     // passed to the choose callback
  std::string label;
  std::string hint;   // right-aligned shortcut text, e.g. "Ctrl+S"
  bool enabled = true;
  bool marked = false;  // shows a bullet (selected / checked)
  std::vector<MenuItem> submenu;
  static MenuItem item(std::string id, std::string label, std::string hint = {},
                       bool enabled = true, bool marked = false) {
    MenuItem m;
    m.id = std::move(id);
    m.label = std::move(label);
    m.hint = std::move(hint);
    m.enabled = enabled;
    m.marked = marked;
    return m;
  }
  static MenuItem separator() {
    MenuItem m;
    m.kind = Kind::Separator;
    return m;
  }
  static MenuItem submenu_item(std::string label, std::vector<MenuItem> sub) {
    MenuItem m;
    m.label = std::move(label);
    m.submenu = std::move(sub);
    return m;
  }
};

// ---------------------------------------------------------------------------
class App {
 public:
  // ----- model / configuration ------------------------------------------
  Config config;
  std::string config_path;
  i18n::Lang lang = i18n::Lang::En;
  ThemeKind theme_kind = ThemeKind::System;  // resolved (never System)
  Style style;
  Widgets widgets;
  std::vector<std::unique_ptr<TabState>> tabs;
  size_t active = 0;
  SidebarState sidebar;
  bool annotations_open = false;
  std::vector<Notice> notices;
  bool quitting = false;

  // ----- widgets (owned by the main window, raw pointers) -------------
  MainWindow* window = nullptr;
  EditorCanvas* canvas = nullptr;
  TopBar* topbar = nullptr;
  TabBar* tabbar = nullptr;
  StatusBar* statusbar = nullptr;
  NoticesOverlay* notices_view = nullptr;
  FindBar* findbar = nullptr;
  SidebarPanel* sidebar_panel = nullptr;
  AnnotationsPanel* annotations_panel = nullptr;
  MenuPopup* menu = nullptr;
  OutlinePopup* outline_popup = nullptr;
  LanguagePickerPopup* lang_picker = nullptr;
  TablePickerPopup* table_picker = nullptr;
  Dialog* dialog = nullptr;

  App(Config cfg, std::string config_path, std::optional<std::string> broken,
      std::optional<std::string> open);
  ~App();
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  // Creates the controls inside the window and lays them out.
  void attach(MainWindow* w);
  void layout_window();
  void refresh_chrome();
  void relayout_after_theme();
  void relook();
  void tick(double now);
  double now() const;

  // ----- accessors ---------------------------------------------------
  const Theme& theme() const { return style.theme; }
  const char* t(i18n::Msg m) const { return i18n::t(lang, m); }
  std::string tf(i18n::Msg m, std::vector<std::string> args) const { return i18n::tf(lang, m, args); }
  TabState& front() { return *tabs[active]; }
  const TabState& front() const { return *tabs[active]; }
  Document& doc() { return front().doc; }
  const Document& doc() const { return front().doc; }
  Editor& editor() { return front().editor; }
  const Editor& editor() const { return front().editor; }
  FindState& find_state() { return front().find; }
  size_t tab_count() const { return tabs.size(); }
  size_t active_index() const { return active; }
  std::string tab_name(size_t index) const;
  bool tab_dirty(size_t index) const;
  std::string tab_path(size_t index) const;  // empty when untitled
  DocLang default_language() const;
  std::string doc_language_name(DocLang lang) const;
  std::string version_string() const;

  // ----- notices ------------------------------------------------------
  void notice(std::string text);  // error (red)
  void inform(std::string text);  // something that happened

  // ----- tabs and files -----------------------------------------------
  void open_path(const std::string& path);
  void open_path_dialog();
  void new_document(DocLang lang);
  void select_tab(size_t index);
  void request_close(size_t index);
  void close_tab(size_t index);
  void close_others();
  void request_quit();
  void quit();
  void save_config();
  void update_title();
  // Save the front tab to its file. Returns true on success / false when it
  // has no path yet; *err is the failure message when non-empty.
  bool save_front(std::string* err);
  // Save the tab at index; returns false and sets *err on failure.
  bool save_tab(size_t index, std::string* err);
  void save_action();  // save front, or Save As when untitled, or Error dialog
  void save_front_as();
  void save_all();
  void ask_save(size_t index, FollowUp follow);
  void follow(FollowUp follow);
  // Dialog results.
  void save_changes_done(size_t index, int answer, FollowUp follow);
  void changed_on_disk_done(size_t index, bool reload);
  bool reload_tab(size_t index, std::string* err);
  void focus_editor();
  void open_recent_entry(const std::string& entry);

  // ----- sidebar / annotations / outline ------------------------------
  void toggle_sidebar();
  void set_sidebar_open(bool on);
  void open_folder(const std::string& path);
  void open_folder_dialog();
  void set_annotations_open(bool on);
  void toggle_outline(RectF anchor_window);
  void open_outline(RectF anchor_window);
  bool outline_open() const;
  void jump_to_line(size_t line);
  void apply_code_language(size_t line, const std::string& name);

  // ----- editor events / commands -------------------------------------
  void editor_changed();  // from EditorCanvas::on_changed
  void do_request(Request r);
  void canvas_click(const ClickEvent& click);
  void on_paste_image(const ClipboardImage& image);
  void apply_format(core::Format format);
  void apply_block(Block block);
  void insert_rule();
  void insert_math(bool display);
  void insert_footnote();
  void insert_margin_note();
  void insert_admonition(const std::string& name);
  void insert_table(size_t rows, size_t cols);
  void set_doc_language(DocLang lang);

  // ----- dialogs --------------------------------------------------------
  void open_insert_link();   // uses the selection (first 200 chars) as text
  void open_insert_image();
  void show_insert_link_dialog(std::string text);
  void show_insert_image_dialog(std::string path, std::string alt);
  void show_preferences();
  void show_about();
  void show_error(std::string text);
  void show_save_changes(size_t index, const std::string& name, FollowUp follow);
  void show_changed_on_disk(size_t index, const std::string& name);
  // Takes ownership of the dialog (adds it to the window on top).
  void show_dialog(Dialog* d);
  // Called by Dialog::request_close(); deletes the dialog safely.
  void dialog_closed(Dialog* d);
  Dialog* current_dialog() const { return dialog; }
  bool has_dialog() const { return dialog != nullptr; }
  void apply_preferences(const Config& cfg);

  // ----- popups / menus --------------------------------------------------
  void close_popups();
  bool any_popup_open() const;
  bool table_picker_open() const;
  bool lang_picker_open() const;
  bool menu_open() const;
  // Shows the shared menu popup for anchor (window coords); items' ids are
  // passed to on_choose. The popup positions itself below (or above) anchor.
  void show_menu(std::vector<MenuItem> items, RectF anchor,
                 std::function<void(const std::string&)> on_choose);
  void show_file_menu(RectF anchor);
  void show_block_menu(RectF anchor);
  void show_math_menu(RectF anchor);
  void show_admonition_menu(RectF anchor);
  void show_document_language_menu(RectF anchor);
  void show_context_menu(float wx, float wy);  // window coords
  void toggle_table_picker(RectF anchor);
  void apply_menu_choice(const std::string& id);

  // ----- images -----------------------------------------------------------
  // Stores a chosen image next to the document; returns the src to write in
  // the document ("" on failure and sets *err).
  std::string store_image_file(const std::string& path, std::string* err);
  // Ctrl+V with an image (or the SaveChanges follow-up after asking for a name).
  void paste_image(const ClipboardImage& image);
  void paste_image_now(const ClipboardImage& image, size_t tab_index);
  void paste_image_after_save(const ClipboardImage& image);

  // ----- events / lifecycle ------------------------------------------------
  // Called from the global FLTK event handler. Returns 1 when consumed.
  int global_event(int event);
  // Escape: closes a popup or the find bar, or returns focus to the page.
  // Returns true when it was consumed.
  bool handle_escape();
  void on_window_resized();

  // Crash recovery: copy every dirty document into <config dir>/recovery.
  std::vector<std::string> recover();
  std::string crash_report(const std::string& message, const std::vector<std::string>& saved) const;

 private:
  void show_tab(size_t index);
  void sync_editor_widgets();
  void relook_internal(bool reconfigure_fonts);
  void autosave_tick(double now);
  void watch_files_tick(double now);
  void update_theme_from_system();
  void load_sidebar_root(const std::string& path);
  bool first_dirty(size_t* index) const;

  std::string title_;
  double started_at_ = 0.0;
  double last_tick_ = 0.0;
  double autosave_clock_ = 0.0;
  double watch_clock_ = 99.0;
  double theme_clock_ = 0.0;
  uint64_t seen_widget_gen_ = 0;
  bool refocus_ = false;
  bool attached_ = false;
  bool menu_open_ = false;
  bool first_frame_ = true;
  std::optional<ClipboardImage> pending_image_;
};

// ---------------------------------------------------------------------------
// The main window: resizes the shell's parts and asks before closing when
// something is unsaved.
class MainWindow : public Fl_Double_Window {
 public:
  MainWindow(int w, int h, const char* title);
  void resize(int x, int y, int w, int h) override;
  int handle(int event) override;
  App* app = nullptr;
};

// ---------------------------------------------------------------------------
// The bar at the top: sidebar switch, File menu, toolbar (styles, blocks,
// insertions) and the outline button at the far right.
class TopBar : public Fl_Widget {
 public:
  explicit TopBar(App& app);
  ~TopBar() override;
  void draw() override;
  int handle(int event) override;
  void refresh() { redraw(); }
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// The strip of tabs above the page.
class TabBar : public Fl_Widget {
 public:
  explicit TabBar(App& app);
  ~TabBar() override;
  void draw() override;
  int handle(int event) override;
  void refresh() { redraw(); }
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// The bar at the bottom: caret position, word/char counts, save state and
// the document language menu.
class StatusBar : public Fl_Widget {
 public:
  explicit StatusBar(App& app);
  ~StatusBar() override;
  void draw() override;
  int handle(int event) override;
  void refresh() { redraw(); }
  // Forget the cached word counts (document switched or reloaded).
  void invalidate_counts();
  // Debounced word counting; called from App::tick.
  void tick(double now);
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Floating notices at the lower right of the editing area.
class NoticesOverlay : public Fl_Widget {
 public:
  explicit NoticesOverlay(App& app);
  ~NoticesOverlay() override;
  void draw() override;
  int handle(int event) override { return 0; }
  void refresh() { redraw(); }
  App& app() { return app_; }

 private:
  App& app_;
};

// ---------------------------------------------------------------------------
// The find & replace bar, floating at the upper right of the page.
class FindBar : public Fl_Group {
 public:
  explicit FindBar(App& app);
  ~FindBar() override;
  // Open the bar; `selection` becomes the query when it is suitable.
  void open_for(const std::string& selection);
  void focus_query();
  void close();
  void step(bool forward);
  void replace_current();
  void replace_all();
  // Recompute matches, update buttons/labels and editor.find. Called when
  // the document changed and from tick while open.
  void refresh();
  // Tab switched: load the new tab's FindState into the controls.
  void sync_state();
  // Position over the page area (canvas rectangle, window coordinates).
  void place_over(int area_x, int area_y, int area_w, int area_h);
  void apply_theme();
  void tick(double now);
  bool is_open() const;
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// ---------------------------------------------------------------------------
// The folder sidebar.
class SidebarPanel : public Fl_Widget {
 public:
  explicit SidebarPanel(App& app);
  ~SidebarPanel() override;
  // Set the folder shown and refresh the tree.
  void set_root(const std::string& path);
  void refresh();
  void draw() override;
  int handle(int event) override;
  void apply_theme() { redraw(); }
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// The annotations sidebar: margin notes (Scribble) or footnotes (other
// languages) with editable bodies.
class AnnotationsPanel : public Fl_Group {
 public:
  explicit AnnotationsPanel(App& app);
  ~AnnotationsPanel() override;
  void sync();
  void forget();
  void apply_theme();
  void relayout();
  void draw() override;
  int handle(int event) override;
  void resize(int x, int y, int w, int h) override;
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// ---------------------------------------------------------------------------
// Popup menus and pickers. Each is a child of the main window; App shows and
// hides them and a global handler closes them on clicks outside.
class MenuPopup : public Fl_Widget {
 public:
  explicit MenuPopup(App& app);
  ~MenuPopup() override;
  // Open at anchor: aligned to its left edge, just below it (flipped up /
  // shifted when the window edge would be crossed).
  void show_items(std::vector<MenuItem> items, RectF anchor,
                  std::function<void(const std::string&)> on_choose);
  void close();
  bool is_open() const;
  bool contains(int wx, int wy) const;    // menu or its submenu
  bool hit_anchor(int wx, int wy) const;  // the anchor rectangle
  void draw() override;
  int handle(int event) override;
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class OutlinePopup : public Fl_Widget {
 public:
  explicit OutlinePopup(App& app);
  ~OutlinePopup() override;
  void open_at(RectF anchor_window);
  void close();
  void reset_filter();  // document switched
  bool is_open() const;
  bool contains(int wx, int wy) const;
  bool hit_anchor(int wx, int wy) const;
  void draw() override;
  int handle(int event) override;
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class LanguagePickerPopup : public Fl_Widget {
 public:
  explicit LanguagePickerPopup(App& app);
  ~LanguagePickerPopup() override;
  void show_for(size_t line, RectF anchor_window, const std::string& current_lang);
  void close();
  std::optional<size_t> line() const;
  bool is_open() const;
  bool contains(int wx, int wy) const;
  bool hit_anchor(int wx, int wy) const;
  void draw() override;
  int handle(int event) override;
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class TablePickerPopup : public Fl_Widget {
 public:
  explicit TablePickerPopup(App& app);
  ~TablePickerPopup() override;
  void show_for(RectF anchor_window);
  void close();
  bool is_open() const;
  bool contains(int wx, int wy) const;
  bool hit_anchor(int wx, int wy) const;
  void draw() override;
  int handle(int event) override;
  App& app() { return app_; }

 private:
  App& app_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace macabea::app
