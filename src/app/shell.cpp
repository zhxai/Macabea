// The application shell: tabs, files, menus, dialogs and the frame logic.
#include "app/shell.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <deque>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Menu_Item.H>

#include "app/canvas.h"
#include "app/diag.h"
#include "app/dialogs.h"
#include "app/fonts.h"
#include "app/gfx.h"
#include "app/images.h"
#include "app/util.h"
#include "core/format.h"
#include "core/textutil.h"

namespace macabea::app {

namespace {

App* g_app = nullptr;
std::map<const App*, std::string> g_chrome_keys;

constexpr double kForever = std::numeric_limits<double>::infinity();
constexpr double kNoticeSeconds = 6.0;

std::string ascii_lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  }
  return s;
}

std::string trim_ascii(std::string_view s) {
  size_t a = 0, b = s.size();
  auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (a < b && space(s[a])) ++a;
  while (b > a && space(s[b - 1])) --b;
  return std::string(s.substr(a, b - a));
}

std::string fence_tag_of(const std::string& name) {
  std::string out = ascii_lower(trim_ascii(name));
  for (char& c : out) {
    if (c == ' ' || c == '\t') c = '-';
  }
  return out;
}

std::string take_chars(const std::string& s, size_t max_chars) {
  size_t i = 0, n = 0;
  while (i < s.size() && n < max_chars) {
    unsigned char c = (unsigned char)s[i];
    size_t adv = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
    if (adv > s.size() - i) adv = s.size() - i;
    i += adv;
    ++n;
  }
  return s.substr(0, i);
}

std::wstring lower_wide(std::wstring s) {
  for (wchar_t& c : s) {
    if (c >= L'A' && c <= L'Z') c = wchar_t(c - L'A' + L'a');
  }
  return s;
}

std::string slashify(std::string s) {
  for (char& c : s) {
    if (c == '\\') c = '/';
  }
  return s;
}

std::string relative_path_for_doc(const std::string& doc_path, const std::string& src) {
  if (doc_path.empty()) return slashify(src);
  std::string dir = dir_name(doc_path);
  if (dir.empty()) return slashify(src);
  std::error_code ec1, ec2;
  std::filesystem::path from = std::filesystem::canonical(std::filesystem::path(to_wide(dir)), ec1);
  std::filesystem::path to = std::filesystem::canonical(std::filesystem::path(to_wide(src)), ec2);
  if (ec1 || ec2) return slashify(src);
  auto comps = [](const std::filesystem::path& p) {
    std::vector<std::wstring> v;
    for (const auto& c : p) v.push_back(c.wstring());
    return v;
  };
  std::vector<std::wstring> a = comps(from), b = comps(to);
  size_t common = 0;
  while (common < a.size() && common < b.size() && lower_wide(a[common]) == lower_wide(b[common])) ++common;
  std::vector<std::string> parts;
  for (size_t i = common; i < a.size(); ++i) parts.push_back("..");
  for (size_t i = common; i < b.size(); ++i) parts.push_back(from_wide(b[i]));
  std::string out;
  for (const std::string& part : parts) {
    if (!out.empty()) out.push_back('/');
    out += slashify(part);
  }
  return out;
}

std::string file_stem_of(const std::string& path) {
  std::string base = base_name(path);
  size_t dot = base.rfind('.');
  if (dot != std::string::npos && dot > 0) base.erase(dot);
  return base;
}

i18n::Msg doc_language_msg(DocLang lang) {
  switch (lang) {
    case DocLang::Markdown: return i18n::Msg::DocMarkdown;
    case DocLang::Rest: return i18n::Msg::DocRest;
    case DocLang::Scribble: return i18n::Msg::DocScribble;
    case DocLang::AsciiDoc: return i18n::Msg::DocAsciidoc;
  }
  return i18n::Msg::DocMarkdown;
}

i18n::Msg block_msg(const Block& b) {
  switch (b.kind) {
    case Block::Kind::Paragraph: return i18n::Msg::Paragraph;
    case Block::Kind::Heading:
      switch (b.level) {
        case 1: return i18n::Msg::Heading1;
        case 2: return i18n::Msg::Heading2;
        case 3: return i18n::Msg::Heading3;
        case 4: return i18n::Msg::Heading4;
        case 5: return i18n::Msg::Heading5;
        default: return i18n::Msg::Heading6;
      }
    case Block::Kind::Quote: return i18n::Msg::Quote;
    case Block::Kind::Bullet: return i18n::Msg::BulletList;
    case Block::Kind::Numbered: return i18n::Msg::NumberedList;
    case Block::Kind::Code: return i18n::Msg::CodeBlock;
  }
  return i18n::Msg::Paragraph;
}

std::optional<core::Format> format_from_name(const std::string& name) {
  if (name == "Bold") return core::Format::Bold;
  if (name == "Italic") return core::Format::Italic;
  if (name == "Strikethrough") return core::Format::Strikethrough;
  if (name == "Code") return core::Format::Code;
  if (name == "Link") return core::Format::Link;
  if (name == "Underline") return core::Format::Underline;
  if (name == "Subscript") return core::Format::Subscript;
  if (name == "Superscript") return core::Format::Superscript;
  return std::nullopt;
}

std::string chrome_key(const App& a) {
  std::string k;
  k.reserve(128);
  k += a.doc().display_name();
  k.push_back('\x1f');
  k += a.doc().is_dirty() ? '1' : '0';
  k += std::to_string(a.editor().caret);
  k.push_back('\x1f');
  k += std::to_string(a.doc().buffer.version());
  k.push_back('\x1f');
  k += std::to_string(int(a.doc().lang));
  k.push_back('\x1f');
  k += std::to_string(a.active);
  k.push_back('\x1f');
  // The block at the caret drives the TopBar block selector. On the very
  // first paint it can be missing (rows are built by the canvas draw), so
  // include it here and the next tick refreshes the selector once ready.
  if (std::optional<Block> b = a.editor().block_at_caret(a.doc())) {
    k += std::to_string(int(b->kind));
    k.push_back(':');
    k += std::to_string(int(b->level));
  } else {
    k.push_back('-');
  }
  k.push_back('\x1f');
  for (size_t i = 0; i < a.tabs.size(); ++i) {
    k += a.tab_dirty(i) ? '1' : '0';
    k += a.tab_name(i);
    k.push_back('\x1e');
  }
  k.push_back('\x1f');
  k += a.sidebar.open ? '1' : '0';
  k += a.annotations_open ? '1' : '0';
  k += a.table_picker_open() ? '1' : '0';
  k += a.outline_open() ? '1' : '0';
  k += a.menu_open() ? '1' : '0';
  return k;
}

void capture_window_config(Config& cfg, MainWindow* w, bool sidebar_open, bool annotations_open) {
  if (w) {
    if (w->w() > 0 && w->h() > 0) {
      cfg.window.width = float(w->w());
      cfg.window.height = float(w->h());
    }
    cfg.window.x = w->x();
    cfg.window.y = w->y();
    cfg.window.maximized = w->maximize_active() != 0;
  }
  cfg.window.sidebar_open = sidebar_open;
  cfg.window.annotations_open = annotations_open;
}

int global_handler_ev(int event) {
  return g_app ? g_app->global_event(event) : 0;
}

void wake_cb(void* data) {
  App* a = static_cast<App*>(data);
  if (a && a->canvas) a->canvas->redraw();
}

void tick_cb(void* data) {
  App* a = static_cast<App*>(data);
  if (!a || !a->window) return;
  double t = a->now();
  a->tick(t);
  double next = 0.05;
  double diff = a->editor().target - a->editor().scroll;
  if (diff > 0.5 || diff < -0.5) next = 0.016;
  Fl::repeat_timeout(next, tick_cb, data);
}

}  // namespace

// ---------------------------------------------------------------------------

App::App(Config cfg, std::string config_path_, std::optional<std::string> broken, std::optional<std::string> open)
    : config(std::move(cfg)), config_path(std::move(config_path_)) {
  started_at_ = now();
  last_tick_ = started_at_;
  lang = i18n::lang_from_code(config.ui.language).value_or(i18n::Lang::En);
  theme_kind = resolve_theme(theme_kind_from_name(config.ui.theme), system_prefers_dark());
  std::vector<std::string> rejected;
  Theme th = Theme::build(theme_kind, config.colors, &rejected);
  for (const std::string& name : rejected) diag::error("theme", "unknown colour " + name);
  Fonts::inst().configure(config.editor.font_family, config.editor.code_font_family, config.editor.fallback_font_family);
  style = Style::create(config.editor, th);

  DocLang deflang = default_language();
  auto tab = std::make_unique<TabState>();
  if (open) {
    Document doc;
    std::string err;
    if (Document::open(*open, deflang, doc, &err)) {
      tab->doc = std::move(doc);
      config.touch_recent(*open);
    } else {
      notices.push_back(Notice{tf(i18n::Msg::CannotOpen, {*open, err}), true, kForever});
      tab->doc = Document::new_empty(deflang);
    }
  } else {
    tab->doc = Document::new_empty(deflang);
  }
  tabs.push_back(std::move(tab));
  active = 0;

  if (broken && !broken->empty()) {
    notices.push_back(Notice{tf(i18n::Msg::ConfigBroken, {config_path + ".bak"}), true, kForever});
  }
  widgets.set_redraw_callback([this]() { Fl::awake(wake_cb, this); });
}

App::~App() {
  if (attached_) {
    Fl::remove_timeout(tick_cb, this);
    Fl::remove_handler(global_handler_ev);
  }
  if (g_app == this) g_app = nullptr;
  g_chrome_keys.erase(this);
}

double App::now() const {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string App::version_string() const { return "1.0.0"; }

DocLang App::default_language() const {
  return core::lang::from_name(config.editor.default_language).value_or(DocLang::Markdown);
}

std::string App::doc_language_name(DocLang l) const { return i18n::t(lang, doc_language_msg(l)); }

std::string App::tab_name(size_t index) const {
  if (index >= tabs.size()) return {};
  return tabs[index]->doc.display_name();
}

bool App::tab_dirty(size_t index) const {
  return index < tabs.size() && tabs[index]->doc.is_dirty();
}

std::string App::tab_path(size_t index) const {
  if (index >= tabs.size()) return {};
  return tabs[index]->doc.path;
}

void App::notice(std::string text) {
  notices.push_back(Notice{std::move(text), true, now() + kNoticeSeconds});
  if (notices_view) notices_view->refresh();
}

void App::inform(std::string text) {
  notices.push_back(Notice{std::move(text), false, now() + kNoticeSeconds});
  if (notices_view) notices_view->refresh();
}

// ---------------------------------------------------------------------------
// attach / layout / chrome

void App::attach(MainWindow* w) {
  window = w;
  window->app = this;

  topbar = new TopBar(*this);
  window->add(topbar);
  statusbar = new StatusBar(*this);
  window->add(statusbar);
  sidebar_panel = new SidebarPanel(*this);
  window->add(sidebar_panel);
  sidebar_panel->hide();
  annotations_panel = new AnnotationsPanel(*this);
  window->add(annotations_panel);
  annotations_panel->hide();
  tabbar = new TabBar(*this);
  window->add(tabbar);
  canvas = new EditorCanvas(0, 0, 10, 10);
  window->add(canvas);
  canvas->set_style(&style);
  canvas->set_services(WidgetServices{&style, &widgets, &widgets});
  CanvasCallbacks cb;
  cb.on_changed = [this]() { editor_changed(); };
  cb.on_request = [this](Request r) { do_request(r); };
  cb.on_click = [this](const ClickEvent& c) { canvas_click(c); };
  cb.on_paste_image = [this](const ClipboardImage& img) { on_paste_image(img); };
  cb.on_escape = [this]() { return handle_escape(); };
  canvas->set_callbacks(std::move(cb));
  notices_view = new NoticesOverlay(*this);
  window->add(notices_view);
  findbar = new FindBar(*this);
  window->add(findbar);
  findbar->hide();
  menu = nullptr;
  outline_popup = new OutlinePopup(*this);
  window->add(outline_popup);
  outline_popup->hide();
  lang_picker = new LanguagePickerPopup(*this);
  window->add(lang_picker);
  lang_picker->hide();
  table_picker = new TablePickerPopup(*this);
  window->add(table_picker);
  table_picker->hide();

  sync_editor_widgets();
  layout_window();
  attached_ = true;
  g_app = this;
  Fl::add_handler(global_handler_ev);
  Fl::add_timeout(0.05, tick_cb, this);
}

void App::sync_editor_widgets() {
  if (!canvas) return;
  TabState& f = *tabs[active];
  canvas->set_document(&f.doc);
  canvas->set_editor(&f.editor);
  canvas->set_style(&style);
  canvas->set_services(WidgetServices{&style, &widgets, &widgets});
  widgets.set_document(f.doc.path);
  if (findbar) findbar->sync_state();
  if (annotations_panel) annotations_panel->forget();
  if (outline_popup) outline_popup->reset_filter();
  if (statusbar) statusbar->invalidate_counts();
  canvas->redraw();
}

void App::layout_window() {
  if (!window) return;
  int W = std::max(1, window->w()), H = std::max(1, window->h());
  if (topbar) topbar->resize(0, 0, W, kTopBarH);
  if (statusbar) statusbar->resize(0, H - kStatusBarH, W, kStatusBarH);
  int cy = kTopBarH;
  int ch = std::max(0, H - kTopBarH - kStatusBarH);
  int sw = 0;
  if (sidebar.open) {
    sw = int(std::lround(std::clamp(config.window.sidebar_width, kSidebarMin, kSidebarMax)));
    sw = std::min(sw, std::max(120, W / 2));
    sw = std::max(0, sw);
  }
  if (sidebar_panel) {
    if (sidebar.open) {
      sidebar_panel->resize(0, cy, sw, ch);
      sidebar_panel->show();
    } else {
      sidebar_panel->hide();
    }
  }
  int cx = sw;
  int cw = std::max(0, W - sw);
  int aw = 0;
  if (annotations_open) {
    aw = int(std::min(kAnnotationsWidth, float(std::max(160, cw - 240))));
    if (aw < 160) aw = std::max(0, cw / 3);
  }
  if (annotations_panel) {
    if (annotations_open) {
      annotations_panel->resize(W - aw, cy, aw, ch);
      annotations_panel->show();
    } else {
      annotations_panel->hide();
    }
  }
  cw = std::max(0, cw - aw);
  if (tabbar) tabbar->resize(cx, cy, cw, kTabBarH);
  if (canvas) canvas->resize(cx, cy + kTabBarH, cw, std::max(0, ch - kTabBarH));
  if (notices_view) notices_view->resize(0, cy, W, ch);
  if (findbar) {
    if (findbar->is_open() && canvas)
      findbar->place_over(canvas->x(), canvas->y(), canvas->w(), canvas->h());
    else
      findbar->hide();
  }
  window->redraw();
}

void App::relayout_after_theme() { relook(); }

void App::refresh_chrome() {
  update_title();
  if (topbar) topbar->refresh();
  if (tabbar) tabbar->refresh();
  if (statusbar) statusbar->refresh();
  if (notices_view) notices_view->refresh();
  g_chrome_keys[this] = chrome_key(*this);
}

void App::update_title() {
  if (!window) return;
  std::string t = "Macab\xC3\xA9" "a - " + doc().display_name();
  if (doc().is_dirty()) t += " *";
  if (t != title_) {
    title_ = t;
    window->label(title_.c_str());
  }
}

void App::relook() { relook_internal(true); }

void App::relook_internal(bool reconfigure_fonts) {
  lang = i18n::lang_from_code(config.ui.language).value_or(i18n::Lang::En);
  theme_kind = resolve_theme(theme_kind_from_name(config.ui.theme), system_prefers_dark());
  std::vector<std::string> rejected;
  Theme th = Theme::build(theme_kind, config.colors, &rejected);
  for (const std::string& name : rejected) diag::error("theme", "unknown colour " + name);
  if (reconfigure_fonts) {
    Fonts::inst().configure(config.editor.font_family, config.editor.code_font_family,
                            config.editor.fallback_font_family);
  }
  style = Style::create(config.editor, th);
  if (!tabs.empty()) editor().forget_blocks();
  if (findbar) findbar->apply_theme();
  if (sidebar_panel) sidebar_panel->apply_theme();
  if (annotations_panel) annotations_panel->apply_theme();
  if (statusbar) statusbar->invalidate_counts();
  refresh_chrome();
  if (window) window->redraw();
}

void App::update_theme_from_system() {
  if (config.ui.theme != "system") return;
  ThemeKind wanted = resolve_theme(ThemeKind::System, system_prefers_dark());
  if (wanted != theme_kind) relook_internal(false);
}

void App::on_window_resized() {
  if (!attached_) return;
  close_popups();
  layout_window();
  if (window) window->redraw();
}

void App::focus_editor() {
  if (!canvas) return;
  if (dialog) return;
  canvas->request_focus();
}

// ---------------------------------------------------------------------------
// tabs and files

void App::show_tab(size_t index) {
  if (index >= tabs.size()) return;
  active = index;
  close_popups();
  TabState& f = *tabs[active];
  widgets.set_document(f.doc.path);
  if (outline_popup) outline_popup->reset_filter();
  if (annotations_panel) annotations_panel->forget();
  if (statusbar) statusbar->invalidate_counts();
  sync_editor_widgets();
  refresh_chrome();
  layout_window();
  focus_editor();
}

void App::open_path(const std::string& path) {
  const std::string target = normalized_path(path);
  for (size_t i = 0; i < tabs.size(); ++i) {
    if (!tabs[i]->doc.path.empty() && normalized_path(tabs[i]->doc.path) == target) {
      select_tab(i);
      return;
    }
  }
  Document nd;
  std::string err;
  if (!Document::open(path, default_language(), nd, &err)) {
    notice(tf(i18n::Msg::CannotOpen, {path, err}));
    return;
  }
  config.touch_recent(path);
  auto t = std::make_unique<TabState>();
  t->doc = std::move(nd);
  tabs.push_back(std::move(t));
  show_tab(tabs.size() - 1);
}

void App::open_path_dialog() {
  auto path = pick_open_path();
  if (path) open_path(*path);
}

void App::new_document(DocLang l) {
  auto t = std::make_unique<TabState>();
  t->doc = Document::new_empty(l);
  tabs.push_back(std::move(t));
  show_tab(tabs.size() - 1);
}

void App::select_tab(size_t index) {
  if (index >= tabs.size() || index == active) return;
  show_tab(index);
}

void App::request_close(size_t index) {
  if (index >= tabs.size()) return;
  if (tab_dirty(index)) {
    show_save_changes(index, tab_name(index), FollowUp::close(index));
  } else {
    close_tab(index);
  }
}

void App::close_tab(size_t index) {
  if (index >= tabs.size()) return;
  if (tabs.size() == 1) {
    auto t = std::make_unique<TabState>();
    t->doc = Document::new_empty(default_language());
    tabs.clear();
    tabs.push_back(std::move(t));
    active = 0;
    widgets.clear_caches();
    show_tab(0);
    return;
  }
  if (index == active) {
    tabs.erase(tabs.begin() + std::ptrdiff_t(index));
    size_t next = index < tabs.size() ? index : tabs.size() - 1;
    active = next;
    widgets.clear_caches();
    show_tab(next);
  } else {
    tabs.erase(tabs.begin() + std::ptrdiff_t(index));
    if (index < active) --active;
    widgets.clear_caches();
    refresh_chrome();
    layout_window();
    if (canvas) canvas->redraw();
  }
}

void App::close_others() {
  for (size_t i = 0; i < tabs.size(); ++i) {
    if (i != active && tab_dirty(i)) {
      ask_save(i, FollowUp::close_others());
      return;
    }
  }
  for (size_t i = tabs.size(); i-- > 0;) {
    if (i != active) close_tab(i);
  }
}

bool App::first_dirty(size_t* index) const {
  for (size_t i = 0; i < tabs.size(); ++i) {
    if (tabs[i]->doc.is_dirty()) {
      if (index) *index = i;
      return true;
    }
  }
  return false;
}

void App::request_quit() {
  size_t index = 0;
  if (first_dirty(&index)) {
    ask_save(index, FollowUp::quit());
  } else {
    quit();
  }
}

void App::quit() {
  quitting = true;
  save_config();
  if (window) window->hide();
}

bool App::handle_escape() {
  if (dialog) return false;
  if (menu_open_ || any_popup_open()) {
    close_popups();
    return true;
  }
  if (findbar && findbar->is_open()) {
    findbar->close();
    return true;
  }
  if (canvas && Fl::focus() != canvas) {
    focus_editor();
    return true;
  }
  return false;
}

void App::save_config() {
  capture_window_config(config, window, sidebar.open, annotations_open);
  std::string err;
  std::string written = config.save(config_path, &err);
  if (written.empty()) diag::error("config", "configuration not saved: " + err);
}

void App::save_action() {
  std::string err;
  if (save_front(&err)) return;
  if (!err.empty()) {
    show_error(err);
    return;
  }
  save_front_as();
}

bool App::save_front(std::string* err) {
  if (err) err->clear();
  Document& d = doc();
  if (d.path.empty()) return false;
  std::string e;
  if (!d.save(&e)) {
    if (err) *err = tf(i18n::Msg::CannotSave, {d.path, e});
    return false;
  }
  refresh_chrome();
  return true;
}

bool App::save_tab(size_t index, std::string* err) {
  if (err) err->clear();
  if (index >= tabs.size()) return false;
  Document& d = tabs[index]->doc;
  if (d.path.empty()) {
    if (err) *err = tf(i18n::Msg::CannotSave, {std::string(), std::string("no file name")});
    return false;
  }
  std::string e;
  if (!d.save(&e)) {
    if (err) *err = tf(i18n::Msg::CannotSave, {d.path, e});
    return false;
  }
  return true;
}

void App::save_front_as() {
  auto picked = pick_save_path(doc().path, doc().lang);
  if (!picked) return;
  const std::string& path = *picked;
  std::string err;
  if (!doc().save_as(path, &err)) {
    show_error(tf(i18n::Msg::CannotSave, {path, err}));
    return;
  }
  config.touch_recent(path);
  widgets.set_document(doc().path);
  editor().forget_blocks();
  refresh_chrome();
  if (statusbar) statusbar->invalidate_counts();
  canvas->redraw();
}

void App::save_all() {
  std::vector<std::string> errors;
  std::string err;
  save_front(&err);
  if (!err.empty()) errors.push_back(err);
  for (size_t i = 0; i < tabs.size(); ++i) {
    if (i == active) continue;
    Document& d = tabs[i]->doc;
    if (d.path.empty()) continue;
    std::string e;
    if (!d.save(&e)) errors.push_back(tf(i18n::Msg::CannotSave, {d.path, e}));
  }
  refresh_chrome();
  if (!errors.empty()) show_error(errors.front());
}

void App::ask_save(size_t index, FollowUp follow) {
  show_save_changes(index, tab_name(index), follow);
}

void App::follow(FollowUp follow) {
  switch (follow.kind) {
    case FollowUp::Kind::Close:
      close_tab(follow.index);
      break;
    case FollowUp::Kind::CloseOthers:
      for (size_t i = tabs.size(); i-- > 0;) {
        if (i != active) close_tab(i);
      }
      break;
    case FollowUp::Kind::Quit:
      request_quit();
      break;
    case FollowUp::Kind::Image:
      if (pending_image_) {
        ClipboardImage img = std::move(*pending_image_);
        pending_image_.reset();
        paste_image_now(img, active);
      }
      break;
  }
  refresh_chrome();
}

void App::save_changes_done(size_t index, int answer, FollowUp outcome) {
  if (index >= tabs.size()) return;
  if (answer == 1) {
    if (tabs[index]->doc.path.empty()) {
      if (index != active) select_tab(index);
      save_front_as();
      if (doc().path.empty()) return;
    } else {
      std::string err;
      if (!save_tab(index, &err)) {
        if (!err.empty()) show_error(err);
        return;
      }
    }
    follow(outcome);
  } else if (answer == 2) {
    tabs[index]->doc.forget_changes();
    follow(outcome);
  }
  refresh_chrome();
}

void App::changed_on_disk_done(size_t index, bool reload) {
  if (index >= tabs.size()) return;
  if (reload) {
    std::string err;
    if (!reload_tab(index, &err)) show_error(err);
  } else {
    tabs[index]->doc.acknowledge_disk();
  }
  refresh_chrome();
}

bool App::reload_tab(size_t index, std::string* err) {
  if (index >= tabs.size()) {
    if (err) *err = "no such tab";
    return false;
  }
  TabState& t = *tabs[index];
  std::string e;
  if (!t.doc.reload(&e)) {
    if (err) *err = e;
    return false;
  }
  if (index == active) {
    editor().forget_blocks();
    if (statusbar) statusbar->invalidate_counts();
    if (annotations_panel) annotations_panel->forget();
    editor_changed();
    if (canvas) canvas->redraw();
  }
  inform(tf(i18n::Msg::Reloaded, {t.doc.display_name()}));
  refresh_chrome();
  return true;
}

void App::open_recent_entry(const std::string& entry) {
  if (!path_exists(entry)) return;
  if (is_directory(entry))
    open_folder(entry);
  else
    open_path(entry);
}

// ---------------------------------------------------------------------------
// sidebar / annotations / outline

void App::toggle_sidebar() { set_sidebar_open(!sidebar.open); }

void App::set_sidebar_open(bool on) {
  if (sidebar.open == on) {
    layout_window();
    return;
  }
  sidebar.open = on;
  config.window.sidebar_open = on;
  layout_window();
  refresh_chrome();
}

void App::open_folder(const std::string& path) {
  sidebar.open = true;
  config.window.sidebar_open = true;
  if (sidebar_panel) sidebar_panel->set_root(path);
  config.touch_recent(path);
  layout_window();
  refresh_chrome();
}

void App::open_folder_dialog() {
  auto path = pick_folder();
  if (path) open_folder(*path);
}

void App::load_sidebar_root(const std::string& path) {
  if (sidebar_panel) sidebar_panel->set_root(path);
}

void App::set_annotations_open(bool on) {
  annotations_open = on;
  config.window.annotations_open = on;
  if (on && annotations_panel) {
    annotations_panel->forget();
    annotations_panel->sync();
  }
  layout_window();
  refresh_chrome();
}

void App::toggle_outline(RectF anchor_window) {
  if (outline_popup) {
    if (outline_popup->is_open())
      outline_popup->close();
    else
      outline_popup->open_at(anchor_window);
  }
}

void App::open_outline(RectF anchor_window) {
  if (outline_popup) outline_popup->open_at(anchor_window);
}

bool App::outline_open() const { return outline_popup && outline_popup->is_open(); }

void App::jump_to_line(size_t line) {
  size_t at = doc().line_start(line);
  editor().set_caret(at, false);
  focus_editor();
  if (canvas) canvas->redraw();
  refresh_chrome();
}

void App::apply_code_language(size_t line, const std::string& name) {
  editor().set_code_language(doc(), style, line, fence_tag_of(name));
  editor_changed();
  if (canvas) canvas->redraw();
  focus_editor();
}

// ---------------------------------------------------------------------------
// editor events / commands

void App::editor_changed() {
  refresh_chrome();
  if (findbar && findbar->is_open()) findbar->refresh();
  if (annotations_panel && annotations_open) annotations_panel->sync();
  if (canvas) canvas->redraw();
}

void App::do_request(Request r) {
  switch (r) {
    case Request::Save:
      save_action();
      break;
    case Request::Find: {
      Range sel = editor().selection();
      std::string selection = doc().text(sel.start, sel.end);
      if (findbar) {
        findbar->open_for(selection);
        findbar->focus_query();
      }
      break;
    }
    case Request::FindNext:
      if (findbar) {
        findbar->open_for("");
        findbar->step(true);
      }
      break;
    case Request::FindPrev:
      if (findbar) {
        findbar->open_for("");
        findbar->step(false);
      }
      break;
  }
}

void App::canvas_click(const ClickEvent& click) {
  if (click.kind == ClickEvent::Kind::CodeLanguage) {
    RectF anchor;
    if (canvas) {
      anchor = RectF::xywh(float(canvas->x()) + click.anchor.x, float(canvas->y()) + click.anchor.y,
                           click.anchor.w, click.anchor.h);
    } else {
      anchor = click.anchor;
    }
    if (lang_picker) {
      if (lang_picker->is_open() && lang_picker->line() == click.line) {
        lang_picker->close();
        focus_editor();
      } else {
        if (menu && menu->is_open()) menu->close();
        if (table_picker && table_picker->is_open()) table_picker->close();
        lang_picker->show_for(click.line, anchor, click.lang);
      }
    }
  } else {
    if (lang_picker && lang_picker->is_open()) lang_picker->close();
    if (table_picker && table_picker->is_open()) table_picker->close();
    if (menu && menu->is_open()) menu->close();
    float wx = (canvas ? float(canvas->x()) : 0.0f) + click.x;
    float wy = (canvas ? float(canvas->y()) : 0.0f) + click.y;
    show_context_menu(wx, wy);
  }
}

void App::on_paste_image(const ClipboardImage& image) { paste_image(image); }

void App::apply_format(core::Format format) {
  bool changed = toggle_format(editor(), doc(), style, format);
  if (changed) {
    editor_changed();
    if (canvas) canvas->redraw();
  }
  focus_editor();
}

void App::apply_block(Block block) {
  bool changed = editor().toggle_block(doc(), style, block);
  if (changed) {
    editor_changed();
    if (canvas) canvas->redraw();
  }
  focus_editor();
}

void App::insert_rule() {
  if (editor().insert_rule(doc(), style)) {
    editor_changed();
    if (canvas) canvas->redraw();
  }
  focus_editor();
}

void App::insert_math(bool display) {
  if (editor().insert_math(doc(), style, display)) {
    editor_changed();
    if (canvas) canvas->redraw();
  }
  focus_editor();
}

void App::insert_footnote() {
  if (editor().insert_footnote(doc(), style)) {
    editor_changed();
    if (canvas) canvas->redraw();
  }
  focus_editor();
}

void App::insert_margin_note() {
  bool changed = editor().insert_margin_note(doc(), style);
  if (changed) {
    editor_changed();
    if (canvas) canvas->redraw();
  }
  set_annotations_open(true);
  focus_editor();
}

void App::insert_admonition(const std::string& name) {
  if (editor().insert_admonition(doc(), style, name)) {
    editor_changed();
    if (canvas) canvas->redraw();
  }
  focus_editor();
}

void App::insert_table(size_t rows, size_t cols) {
  if (editor().insert_table(doc(), style, rows, cols)) {
    editor_changed();
    if (canvas) canvas->redraw();
  }
  focus_editor();
}

void App::set_doc_language(DocLang l) {
  if (doc().lang == l) return;
  doc().set_language(l);
  editor().forget_blocks();
  if (statusbar) statusbar->invalidate_counts();
  if (annotations_panel) annotations_panel->forget();
  editor_changed();
  if (canvas) canvas->redraw();
  focus_editor();
}

// ---------------------------------------------------------------------------
// dialogs

void App::show_dialog(Dialog* d) {
  if (!d) return;
  if (dialog) {
    Dialog* old = dialog;
    dialog = nullptr;
    Fl::delete_widget(old);
  }
  dialog = d;
  // Native top-level modal window, centred over the main window and clamped
  // to the screen's work area so the title bar and buttons stay reachable.
  const int dw = std::max(1, d->w());
  const int dh = std::max(1, d->h());
  int px = 0, py = 0;
  if (window) {
    px = window->x_root() + std::max(0, (window->w() - dw) / 2);
    py = window->y_root() + std::max(0, (window->h() - dh) / 3);
  }
  int sx = 0, sy = 0, sw = 0, sh = 0;
  Fl::screen_work_area(sx, sy, sw, sh, 0);
  if (sw > 0 && sh > 0) {
    px = std::clamp(px, sx, std::max(sx, sx + sw - dw - 16));
    py = std::clamp(py, sy, std::max(sy, sy + sh - dh - 48));
  }
  d->position(px, py);
  d->set_modal();
  d->show();
  d->take_focus();
  if (window) window->redraw();
}

void App::dialog_closed(Dialog* d) {
  if (dialog != d) return;
  dialog = nullptr;
  if (window)
    Fl::delete_widget(d);
  else
    delete d;
  refocus_ = true;
  if (window) window->redraw();
}

void App::show_save_changes(size_t index, const std::string& name, FollowUp follow) {
  int W = window ? window->w() : 800;
  int H = window ? window->h() : 600;
  bool for_image = follow.kind == FollowUp::Kind::Image;
  auto* d = new SaveChangesDialog(*this, W, H, name, for_image,
                                  [this, index, follow](int answer) { save_changes_done(index, answer, follow); });
  show_dialog(d);
}

void App::show_changed_on_disk(size_t index, const std::string& name) {
  int W = window ? window->w() : 800;
  int H = window ? window->h() : 600;
  auto* d = new ChangedOnDiskDialog(*this, W, H, name,
                                    [this, index](bool reload) { changed_on_disk_done(index, reload); });
  show_dialog(d);
}

void App::open_insert_link() {
  Range sel = editor().selection();
  std::string text = take_chars(doc().text(sel.start, sel.end), 200);
  show_insert_link_dialog(std::move(text));
}

void App::show_insert_link_dialog(std::string text) {
  int W = window ? window->w() : 800;
  int H = window ? window->h() : 600;
  auto* d = new InsertLinkDialog(*this, W, H, std::move(text), std::string(),
                                 [this](std::string t, std::string u) {
                                   bool changed = editor().insert_link_typed(doc(), style, t, u);
                                   if (changed) {
                                     editor_changed();
                                     if (canvas) canvas->redraw();
                                   }
                                   focus_editor();
                                 });
  show_dialog(d);
}

void App::open_insert_image() { show_insert_image_dialog(std::string(), std::string()); }

void App::show_insert_image_dialog(std::string path, std::string alt) {
  int W = window ? window->w() : 800;
  int H = window ? window->h() : 600;
  auto* d = new InsertImageDialog(*this, W, H, std::move(path), std::move(alt),
                                  [this](std::string p, std::string a) {
                                    bool changed = editor().insert_image(doc(), style, p, a);
                                    if (changed) {
                                      editor_changed();
                                      if (canvas) canvas->redraw();
                                    }
                                    focus_editor();
                                  });
  show_dialog(d);
}

void App::show_preferences() {
  int W = window ? window->w() : 800;
  int H = window ? window->h() : 600;
  Config copy = config;
  auto* d = new PreferencesDialog(*this, W, H, copy, [this](const Config& cfg) { apply_preferences(cfg); });
  show_dialog(d);
}

void App::apply_preferences(const Config& cfg) {
  config = cfg.sanitized();
  save_config();
  relook();
}

void App::show_about() {
  int W = window ? window->w() : 800;
  int H = window ? window->h() : 600;
  show_dialog(new AboutDialog(*this, W, H));
}

void App::show_error(std::string text) {
  int W = window ? window->w() : 800;
  int H = window ? window->h() : 600;
  show_dialog(new ErrorDialog(*this, W, H, std::move(text)));
}

// ---------------------------------------------------------------------------
// menus / popups

void App::close_popups() {
  if (outline_popup && outline_popup->is_open()) outline_popup->close();
  if (lang_picker && lang_picker->is_open()) lang_picker->close();
  if (table_picker && table_picker->is_open()) table_picker->close();
}

bool App::any_popup_open() const {
  return menu_open_ || (outline_popup && outline_popup->is_open()) ||
         (lang_picker && lang_picker->is_open()) || (table_picker && table_picker->is_open());
}

bool App::table_picker_open() const { return table_picker && table_picker->is_open(); }
bool App::lang_picker_open() const { return lang_picker && lang_picker->is_open(); }
bool App::menu_open() const { return menu_open_; }

namespace {

// Turns a MenuItem tree into the contiguous Fl_Menu_Item arrays that
// Fl_Menu_Item::popup() expects. Labels live in a deque (stable addresses);
// the arrays borrow those pointers until the popup returns.
class NativeMenu {
 public:
  Fl_Menu_Item* build(const std::vector<MenuItem>& items) {
    arrays_.emplace_back();
    std::vector<Fl_Menu_Item>& out = arrays_.back();
    out.reserve(items.size() + 1);
    std::vector<std::pair<size_t, std::string>> links;
    Fl_Font uif = Fonts::inst().find_face(Fonts::inst().body_family(), 0);
    if (uif < 0) uif = FL_HELVETICA;
    for (const MenuItem& m : items) {
      if (m.kind == MenuItem::Kind::Separator) {
        Fl_Menu_Item it{};
        it.text = "";
        it.flags = FL_MENU_DIVIDER | FL_MENU_INACTIVE;
        out.push_back(it);
        continue;
      }
      Fl_Menu_Item* sub = nullptr;
      if (!m.submenu.empty()) sub = build(m.submenu);
      std::string label;
      label.reserve(m.label.size() + m.hint.size() + 8);
      for (char c : m.label) {
        if (c == '&') label += "&&";
        else label.push_back(c);
      }
      if (!m.hint.empty()) {
        label += '\t';
        label += m.hint;
      }
      texts_.push_back(std::move(label));
      Fl_Menu_Item it{};
      it.text = texts_.back().c_str();
      it.shortcut_ = 0;
      it.callback_ = nullptr;
      it.user_data_ = nullptr;
      it.flags = 0;
      it.labelfont_ = uif;
      it.labelsize_ = 13;
      if (sub) {
        it.flags |= FL_SUBMENU_POINTER;
        it.user_data_ = sub;
      } else {
        if (!m.enabled) it.flags |= FL_MENU_INACTIVE;
        if (m.marked) it.flags |= FL_MENU_TOGGLE | FL_MENU_VALUE;
        if (!m.id.empty()) links.emplace_back(out.size(), m.id);
      }
      out.push_back(it);
    }
    out.push_back(Fl_Menu_Item{});
    for (auto& link : links) ids_[&out[link.first]] = std::move(link.second);
    return out.data();
  }

  std::string id_of(const Fl_Menu_Item* picked) const {
    auto it = ids_.find(picked);
    return it == ids_.end() ? std::string() : it->second;
  }

 private:
  std::deque<std::string> texts_;
  std::deque<std::vector<Fl_Menu_Item>> arrays_;
  std::unordered_map<const Fl_Menu_Item*, std::string> ids_;
};

}  // namespace

void App::show_menu(std::vector<MenuItem> items, RectF anchor,
                    std::function<void(const std::string&)> on_choose) {
  if (outline_popup && outline_popup->is_open()) outline_popup->close();
  if (lang_picker && lang_picker->is_open()) lang_picker->close();
  if (table_picker && table_picker->is_open()) table_picker->close();
  NativeMenu menu;
  Fl_Menu_Item* root = menu.build(items);
  if (!root) return;
  menu_open_ = true;
  const Fl_Menu_Item* picked =
      root->popup(int(std::lround(anchor.x)), int(std::lround(anchor.y + anchor.h)));
  menu_open_ = false;
  std::string id = picked ? menu.id_of(picked) : std::string();
  if (window) window->redraw();
  // Run the action after the popup's nested event loop has ended; it may
  // replace the active document or open a dialog.
  if (!id.empty() && on_choose) on_choose(id);
}

void App::show_file_menu(RectF anchor) {
  std::vector<MenuItem> items;
  items.push_back(MenuItem::item("new:markdown", t(i18n::Msg::NewMarkdown)));
  items.push_back(MenuItem::item("new:rest", t(i18n::Msg::NewRest)));
  items.push_back(MenuItem::item("new:scribble", t(i18n::Msg::NewScribble)));
  items.push_back(MenuItem::item("new:asciidoc", t(i18n::Msg::NewAsciidoc)));
  items.push_back(MenuItem::separator());
  items.push_back(MenuItem::item("open", t(i18n::Msg::Open), "Ctrl+O"));
  items.push_back(MenuItem::item("open_folder", t(i18n::Msg::OpenFolder)));
  {
    std::vector<MenuItem> recent_items;
    for (const std::string& entry : config.recent) {
      if (!path_exists(entry)) continue;
      std::string label = is_directory(entry) ? ("\xF0\x9F\x93\x81 " + entry) : entry;
      recent_items.push_back(MenuItem::item("recent:" + entry, label));
    }
    if (recent_items.empty()) recent_items.push_back(MenuItem::item("", t(i18n::Msg::NoRecentFiles), {}, false));
    items.push_back(MenuItem::submenu_item(t(i18n::Msg::OpenRecent), std::move(recent_items)));
  }
  items.push_back(MenuItem::separator());
  items.push_back(MenuItem::item("save", t(i18n::Msg::Save), "Ctrl+S"));
  items.push_back(MenuItem::item("save_as", t(i18n::Msg::SaveAs)));
  items.push_back(MenuItem::item("save_all", t(i18n::Msg::SaveAll)));
  items.push_back(MenuItem::separator());
  items.push_back(MenuItem::item("close_tab", t(i18n::Msg::CloseTab), "Ctrl+W"));
  items.push_back(MenuItem::item("close_others", t(i18n::Msg::CloseOtherTabs)));
  items.push_back(MenuItem::separator());
  items.push_back(MenuItem::item("preferences", t(i18n::Msg::Preferences)));
  items.push_back(MenuItem::item("about", t(i18n::Msg::About)));
  items.push_back(MenuItem::separator());
  items.push_back(MenuItem::item("quit", t(i18n::Msg::Quit)));
  show_menu(std::move(items), anchor, [this](const std::string& id) { apply_menu_choice(id); });
}

void App::show_block_menu(RectF anchor) {
  const DocLang lang_doc = doc().lang;
  std::optional<Block> current = editor().block_at_caret(doc());
  Block blocks[7] = {Block::paragraph(),     Block::heading(1), Block::heading(2), Block::heading(3),
                     Block::heading(4), Block::heading(5), Block::heading(6)};
  std::vector<MenuItem> items;
  for (const Block& b : blocks) {
    if (!b.supported(lang_doc)) continue;
    std::string id = b.kind == Block::Kind::Paragraph ? "block:paragraph"
                                                      : "block:h" + std::to_string(int(b.level));
    bool marked = current && *current == b;
    items.push_back(MenuItem::item(id, t(block_msg(b)), {}, true, marked));
  }
  show_menu(std::move(items), anchor, [this](const std::string& id) { apply_menu_choice(id); });
}

void App::show_math_menu(RectF anchor) {
  std::vector<MenuItem> items;
  items.push_back(MenuItem::item("math:inline", t(i18n::Msg::Math)));
  items.push_back(MenuItem::item("math:block", t(i18n::Msg::MathBlock)));
  show_menu(std::move(items), anchor, [this](const std::string& id) { apply_menu_choice(id); });
}

void App::show_admonition_menu(RectF anchor) {
  struct Adm {
    const char* name;
    i18n::Msg msg;
  };
  static const Adm adms[] = {
      {"attention", i18n::Msg::AdmAttention}, {"caution", i18n::Msg::AdmCaution},
      {"danger", i18n::Msg::AdmDanger},       {"error", i18n::Msg::AdmError},
      {"hint", i18n::Msg::AdmHint},           {"important", i18n::Msg::AdmImportant},
      {"note", i18n::Msg::AdmNote},           {"tip", i18n::Msg::AdmTip},
      {"warning", i18n::Msg::AdmWarning},
  };
  std::vector<MenuItem> items;
  for (const Adm& a : adms) {
    if (doc().lang == DocLang::AsciiDoc) {
      std::string n = a.name;
      if (!(n == "note" || n == "tip" || n == "important" || n == "warning" || n == "caution")) continue;
    }
    items.push_back(MenuItem::item(std::string("adm:") + a.name, t(a.msg)));
  }
  show_menu(std::move(items), anchor, [this](const std::string& id) { apply_menu_choice(id); });
}

void App::show_document_language_menu(RectF anchor) {
  const DocLang langs[4] = {DocLang::Markdown, DocLang::Rest, DocLang::Scribble, DocLang::AsciiDoc};
  std::vector<MenuItem> items;
  for (DocLang l : langs) {
    std::string id = std::string("lang:") + core::lang::config_name(l);
    items.push_back(MenuItem::item(id, doc_language_name(l), {}, true, l == doc().lang));
  }
  show_menu(std::move(items), anchor, [this](const std::string& id) { apply_menu_choice(id); });
}

void App::show_context_menu(float wx, float wy) {
  const bool has_sel = editor().has_selection();
  const bool can_undo = doc().can_undo();
  const bool can_redo = doc().can_redo();
  std::vector<MenuItem> items;
  items.push_back(MenuItem::item("undo", t(i18n::Msg::Undo), "Ctrl+Z", can_undo));
  items.push_back(MenuItem::item("redo", t(i18n::Msg::Redo), "Ctrl+Y", can_redo));
  items.push_back(MenuItem::separator());
  items.push_back(MenuItem::item("cut", t(i18n::Msg::Cut), "Ctrl+X", has_sel));
  items.push_back(MenuItem::item("copy", t(i18n::Msg::Copy), "Ctrl+C", has_sel));
  items.push_back(MenuItem::item("paste", t(i18n::Msg::Paste), "Ctrl+V"));
  items.push_back(MenuItem::item("select_all", t(i18n::Msg::SelectAll), "Ctrl+A"));
  items.push_back(MenuItem::separator());
  std::optional<TableAt> table = editor().table_at(doc());
  if (table) {
    const TableAt& ta = *table;
    items.push_back(MenuItem::item("tbl:row_above", t(i18n::Msg::InsertRowAbove)));
    items.push_back(MenuItem::item("tbl:row_below", t(i18n::Msg::InsertRowBelow)));
    items.push_back(MenuItem::item("tbl:col_left", t(i18n::Msg::InsertColLeft)));
    items.push_back(MenuItem::item("tbl:col_right", t(i18n::Msg::InsertColRight)));
    items.push_back(MenuItem::separator());
    items.push_back(MenuItem::item("tbl:del_row", t(i18n::Msg::DeleteRow)));
    items.push_back(MenuItem::item("tbl:del_col", t(i18n::Msg::DeleteCol)));
    if (ta.has_headers()) {
      items.push_back(MenuItem::separator());
      items.push_back(MenuItem::item("tbl:header", t(i18n::Msg::HeaderRow)));
    }
    if (ta.has_align()) {
      items.push_back(MenuItem::separator());
      struct AlignOpt {
        i18n::Msg msg;
        core::Align align;
        const char* id;
      };
      const AlignOpt opts[3] = {{i18n::Msg::AlignLeft, core::Align::None, "tbl:align:none"},
                                {i18n::Msg::AlignCenter, core::Align::Center, "tbl:align:center"},
                                {i18n::Msg::AlignRight, core::Align::Right, "tbl:align:right"}};
      for (const AlignOpt& o : opts) {
        bool same = ta.align == o.align || (o.align == core::Align::None && ta.align == core::Align::Left);
        items.push_back(MenuItem::item(o.id, t(o.msg), {}, true, same));
      }
    }
    items.push_back(MenuItem::separator());
    items.push_back(MenuItem::item("tbl:del_table", t(i18n::Msg::DeleteTable)));
  } else {
    struct FmtOpt {
      core::Format fmt;
      i18n::Msg msg;
      const char* keys;
    };
    const FmtOpt formats[5] = {{core::Format::Bold, i18n::Msg::Bold, "Ctrl+B"},
                               {core::Format::Italic, i18n::Msg::Italic, "Ctrl+I"},
                               {core::Format::Underline, i18n::Msg::Underline, "Ctrl+U"},
                               {core::Format::Strikethrough, i18n::Msg::Strikethrough, "Ctrl+Shift+X"},
                               {core::Format::Code, i18n::Msg::Code, "Ctrl+Shift+`"}};
    for (const FmtOpt& f : formats) {
      if (!core::supported(f.fmt, doc().lang)) continue;
      bool marked = format_is_set(editor(), doc(), f.fmt);
      std::string id = std::string("fmt:") + [&]() {
        switch (f.fmt) {
          case core::Format::Bold: return "Bold";
          case core::Format::Italic: return "Italic";
          case core::Format::Underline: return "Underline";
          case core::Format::Strikethrough: return "Strikethrough";
          case core::Format::Code: return "Code";
          case core::Format::Link: return "Link";
          case core::Format::Subscript: return "Subscript";
          case core::Format::Superscript: return "Superscript";
        }
        return "Bold";
      }();
      items.push_back(MenuItem::item(id, t(f.msg), f.keys, true, marked));
    }
  }
  show_menu(std::move(items), RectF::xywh(wx, wy, 0.0f, 0.0f),
            [this](const std::string& id) { apply_menu_choice(id); });
}

void App::toggle_table_picker(RectF anchor) {
  if (!table_picker) return;
  if (table_picker->is_open()) {
    table_picker->close();
    focus_editor();
    return;
  }
  if (menu && menu->is_open()) menu->close();
  if (outline_popup && outline_popup->is_open()) outline_popup->close();
  if (lang_picker && lang_picker->is_open()) lang_picker->close();
  table_picker->show_for(anchor);
}

void App::apply_menu_choice(const std::string& id) {
  if (id == "open") {
    open_path_dialog();
  } else if (id == "open_folder") {
    open_folder_dialog();
  } else if (id.rfind("recent:", 0) == 0) {
    open_recent_entry(id.substr(7));
  } else if (id == "new:markdown") {
    new_document(DocLang::Markdown);
  } else if (id == "new:rest") {
    new_document(DocLang::Rest);
  } else if (id == "new:scribble") {
    new_document(DocLang::Scribble);
  } else if (id == "new:asciidoc") {
    new_document(DocLang::AsciiDoc);
  } else if (id == "save") {
    save_action();
  } else if (id == "save_as") {
    save_front_as();
  } else if (id == "save_all") {
    save_all();
  } else if (id == "close_tab") {
    request_close(active);
  } else if (id == "close_others") {
    close_others();
  } else if (id == "preferences") {
    show_preferences();
  } else if (id == "about") {
    show_about();
  } else if (id == "quit") {
    request_quit();
  } else if (id.rfind("block:", 0) == 0) {
    std::string what = id.substr(6);
    if (what == "paragraph")
      apply_block(Block::paragraph());
    else if (what.size() == 2 && what[0] == 'h' && what[1] >= '1' && what[1] <= '6')
      apply_block(Block::heading(uint8_t(what[1] - '0')));
  } else if (id == "math:inline") {
    insert_math(false);
  } else if (id == "math:block") {
    insert_math(true);
  } else if (id.rfind("adm:", 0) == 0) {
    insert_admonition(id.substr(4));
  } else if (id.rfind("lang:", 0) == 0) {
    if (auto l = core::lang::from_name(id.substr(5))) set_doc_language(*l);
  } else if (id == "undo") {
    editor().undo(doc(), style, false);
    editor_changed();
    if (canvas) canvas->redraw();
    focus_editor();
  } else if (id == "redo") {
    editor().undo(doc(), style, true);
    editor_changed();
    if (canvas) canvas->redraw();
    focus_editor();
  } else if (id == "cut") {
    auto text = editor().cut(doc(), style);
    if (text && !text->empty()) Fl::copy(text->data(), int(text->size()), 1);
    editor_changed();
    if (canvas) canvas->redraw();
    focus_editor();
  } else if (id == "copy") {
    auto text = editor().copy(doc());
    if (text && !text->empty()) Fl::copy(text->data(), int(text->size()), 1);
    focus_editor();
  } else if (id == "paste") {
    focus_editor();
    if (canvas) canvas->paste_clipboard();
  } else if (id == "select_all") {
    editor().select_all(doc());
    editor_changed();
    if (canvas) canvas->redraw();
    focus_editor();
  } else if (id.rfind("fmt:", 0) == 0) {
    if (auto f = format_from_name(id.substr(4))) apply_format(*f);
  } else if (id.rfind("tbl:", 0) == 0) {
    std::string what = id.substr(4);
    TableOp op;
    if (what == "row_above")
      op = TableOp::of(TableOp::Kind::RowAbove);
    else if (what == "row_below")
      op = TableOp::of(TableOp::Kind::RowBelow);
    else if (what == "col_left")
      op = TableOp::of(TableOp::Kind::ColumnLeft);
    else if (what == "col_right")
      op = TableOp::of(TableOp::Kind::ColumnRight);
    else if (what == "del_row")
      op = TableOp::of(TableOp::Kind::DeleteRow);
    else if (what == "del_col")
      op = TableOp::of(TableOp::Kind::DeleteColumn);
    else if (what == "del_table")
      op = TableOp::of(TableOp::Kind::DeleteTable);
    else if (what == "header")
      op = TableOp::of(TableOp::Kind::HeaderRow);
    else if (what == "align:none")
      op = TableOp::align_op(core::Align::None);
    else if (what == "align:center")
      op = TableOp::align_op(core::Align::Center);
    else if (what == "align:right")
      op = TableOp::align_op(core::Align::Right);
    else
      return;
    if (editor().table_op(doc(), style, op)) {
      editor_changed();
      if (canvas) canvas->redraw();
    }
    focus_editor();
  }
}

// ---------------------------------------------------------------------------
// images

std::string App::store_image_file(const std::string& path, std::string* err) {
  if (err) err->clear();
  if (config.images.paste_behavior == "reference") return relative_path_for_doc(doc().path, path);
  std::string bytes, rerr;
  if (!read_file_bytes(path, bytes, &rerr)) return relative_path_for_doc(doc().path, path);
  std::string out_src, out_abs;
  if (!store_image_copy(doc().path, config.images.save_dir, base_name(path), bytes, image_extension(path),
                        out_src, out_abs, &rerr)) {
    return relative_path_for_doc(doc().path, path);
  }
  return out_src;
}

void App::paste_image(const ClipboardImage& image) {
  if (doc().path.empty()) {
    if (!dialog) {
      pending_image_ = image;
      show_save_changes(active, doc().display_name(), FollowUp::image());
    }
    return;
  }
  paste_image_now(image, active);
}

void App::paste_image_after_save(const ClipboardImage& image) { paste_image_now(image, active); }

void App::paste_image_now(const ClipboardImage& image, size_t tab_index) {
  if (tab_index >= tabs.size()) return;
  TabState& t = *tabs[tab_index];
  if (t.doc.path.empty()) return;
  if (image.width <= 0 || image.height <= 0 || image.rgba.size() < size_t(image.width) * size_t(image.height) * 4) {
    notice("clipboard: not an image");
    return;
  }
  std::string out_src, out_abs, err;
  if (!store_rgba_as_png(t.doc.path, config.images.save_dir, "image", image.width, image.height,
                         image.rgba.data(), out_src, out_abs, &err)) {
    notice(err);
    return;
  }
  bool changed = t.editor.insert_image(t.doc, style, out_src, "");
  if (tab_index == active) {
    if (changed) {
      editor_changed();
      if (canvas) canvas->redraw();
    }
    focus_editor();
  }
  refresh_chrome();
}

// ---------------------------------------------------------------------------
// events / lifecycle

int App::global_event(int event) {
  if (!attached_ || !window) return 0;
  if (dialog) return 0;
  if (menu_open_) return 0;
  // FLTK 1.4 turns a key the focused widget did not consume into FL_SHORTCUT
  // (12) and calls the global handlers with that event, not FL_KEYDOWN.
  if (event == FL_KEYDOWN || event == FL_SHORTCUT) {
    const int key = Fl::event_key();
    const int state = Fl::event_state();
    const bool ctrl = (state & FL_CTRL) != 0;
    const bool shift = (state & FL_SHIFT) != 0;
    const bool alt = (state & FL_ALT) != 0;
    if (key == FL_Escape) {
      if (any_popup_open()) {
        close_popups();
        return 1;
      }
      if (findbar && findbar->is_open()) {
        findbar->close();
        return 1;
      }
      return 0;
    }
    if (any_popup_open()) return 0;
    if (ctrl && !alt) {
      if (key == 'W' || key == 'w') {
        request_close(active);
        return 1;
      }
      if (key == 'O' || key == 'o') {
        open_path_dialog();
        return 1;
      }
      if (key == 'N' || key == 'n') {
        new_document(default_language());
        return 1;
      }
      if (key == 'S' || key == 's') {
        save_action();
        return 1;
      }
      if (key == 'F' || key == 'f') {
        do_request(Request::Find);
        return 1;
      }
      if (key == FL_Tab) {
        if (tabs.size() > 1) {
          size_t count = tabs.size();
          size_t idx = shift ? (active + count - 1) % count : (active + 1) % count;
          select_tab(idx);
        }
        return 1;
      }
      if (key == FL_Page_Up || key == FL_Page_Down) {
        if (tabs.size() > 1) {
          size_t count = tabs.size();
          bool prev = key == FL_Page_Up;
          size_t idx = prev ? (active + count - 1) % count : (active + 1) % count;
          select_tab(idx);
        }
        return 1;
      }
    }
    return 0;
  }
  if (event == FL_PUSH) {
    if (!any_popup_open()) return 0;
    const int wx = Fl::event_x_root() - window->x_root();
    const int wy = Fl::event_y_root() - window->y_root();
    bool inside = false;
    bool on_anchor = false;
    if (menu && menu->is_open()) {
      if (menu->contains(wx, wy))
        inside = true;
      else if (menu->hit_anchor(wx, wy))
        on_anchor = true;
    }
    if (outline_popup && outline_popup->is_open()) {
      if (outline_popup->contains(wx, wy))
        inside = true;
      else if (outline_popup->hit_anchor(wx, wy))
        on_anchor = true;
    }
    if (lang_picker && lang_picker->is_open()) {
      if (lang_picker->contains(wx, wy))
        inside = true;
      else if (lang_picker->hit_anchor(wx, wy))
        on_anchor = true;
    }
    if (table_picker && table_picker->is_open()) {
      if (table_picker->contains(wx, wy))
        inside = true;
      else if (table_picker->hit_anchor(wx, wy))
        on_anchor = true;
    }
    if (inside) return 0;
    close_popups();
    if (on_anchor) return 1;
    return 0;
  }
  return 0;
}

void App::tick(double t) {
  if (!window) return;
  double dt = t - last_tick_;
  if (dt < 0.0) dt = 0.0;
  if (dt > 1.0) dt = 1.0;
  last_tick_ = t;
  if (first_frame_) {
    first_frame_ = false;
    if (!dialog) focus_editor();
    seen_widget_gen_ = widgets.generation();
  }
  widgets.begin_frame();
  if (widgets.generation() != seen_widget_gen_) {
    seen_widget_gen_ = widgets.generation();
    if (canvas) canvas->redraw();
  }
  {
    Editor& ed = editor();
    double diff = double(ed.target) - double(ed.scroll);
    if ((diff > 0.5 || diff < -0.5) && canvas) canvas->redraw();
    // Revealing a caret that jumped far away happens after the frame was
    // painted; ask for the follow-up frame that shows the new viewport.
    if (ed.reveal_repaint) {
      ed.reveal_repaint = false;
      if (canvas) canvas->redraw();
    }
  }
  std::string key = chrome_key(*this);
  auto it = g_chrome_keys.find(this);
  if (it == g_chrome_keys.end() || it->second != key) {
    refresh_chrome();
  }
  bool notices_changed = false;
  for (auto ni = notices.begin(); ni != notices.end();) {
    if (ni->until != 0.0 && t >= ni->until) {
      ni = notices.erase(ni);
      notices_changed = true;
    } else {
      ++ni;
    }
  }
  if (notices_changed && notices_view) notices_view->refresh();
  if (statusbar) statusbar->tick(t);
  if (findbar) {
    findbar->tick(t);
    if (findbar->is_open()) findbar->refresh();
  }
  if (annotations_panel && annotations_open) annotations_panel->sync();
  theme_clock_ += dt;
  if (theme_clock_ >= 1.0) {
    theme_clock_ = 0.0;
    update_theme_from_system();
  }
  {
    double interval = double(config.autosave.interval_seconds);
    if (interval <= 0.0 || doc().path.empty() || !doc().is_dirty()) {
      autosave_clock_ = 0.0;
    } else {
      autosave_clock_ += dt;
      if (autosave_clock_ >= interval) {
        autosave_clock_ = 0.0;
        std::string err;
        save_front(&err);
        if (!err.empty()) notice(err);
      }
    }
  }
  watch_clock_ += dt;
  if (watch_clock_ >= 2.0 && !dialog) {
    watch_clock_ = 0.0;
    if (!doc().path.empty() && doc().changed_on_disk()) {
      if (doc().is_dirty()) {
        show_changed_on_disk(active, doc().display_name());
      } else {
        std::string err;
        if (!reload_tab(active, &err)) notice(err);
      }
    } else {
      for (size_t i = 0; i < tabs.size(); ++i) {
        if (i == active) continue;
        Document& d = tabs[i]->doc;
        if (d.path.empty() || !d.changed_on_disk()) continue;
        if (d.is_dirty()) {
          show_changed_on_disk(i, d.display_name());
        } else {
          std::string err;
          if (!reload_tab(i, &err)) notice(err);
        }
        break;
      }
    }
  }
  if (refocus_ && !dialog && !any_popup_open()) {
    refocus_ = false;
    focus_editor();
  } else if (!dialog && !any_popup_open()) {
    Fl_Widget* f = Fl::focus();
    if (f && !f->visible()) focus_editor();
  }
  capture_window_config(config, window, sidebar.open, annotations_open);
}

// ---------------------------------------------------------------------------
// crash recovery

std::vector<std::string> App::recover() {
  std::vector<std::string> saved;
  std::string base = config_path.empty() ? Config::primary_path() : config_path;
  std::string parent = dir_name(base);
  std::string dir = join_path(parent.empty() ? app_data_dir() : parent, "recovery");
  make_dirs(dir);
  std::string now_ts = diag::timestamp_utc(uint64_t(std::time(nullptr)));
  std::string stamp;
  if (now_ts.size() >= 19) {
    for (int i = 0; i < 10; ++i)
      if (now_ts[size_t(i)] != '-') stamp.push_back(now_ts[size_t(i)]);
    stamp.push_back('-');
    for (int i = 11; i < 19; ++i)
      if (now_ts[size_t(i)] != ':') stamp.push_back(now_ts[size_t(i)]);
  } else {
    stamp = "00000000-000000";
  }
  std::vector<Document*> docs;
  if (!tabs.empty()) {
    docs.push_back(&tabs[active]->doc);
    for (size_t i = 0; i < tabs.size(); ++i) {
      if (i != active) docs.push_back(&tabs[i]->doc);
    }
  }
  size_t index = 0;
  for (Document* d : docs) {
    size_t this_index = index++;
    if (!d->is_dirty()) continue;
    std::string name;
    if (!d->path.empty()) name = file_stem_of(d->path);
    if (name.empty()) name = t(i18n::Msg::Untitled);
    std::string file = stamp + "-" + std::to_string(this_index) + "-" + name + "." +
                       core::lang::extension(d->lang);
    std::string path = join_path(dir, file);
    std::string err;
    if (write_file_atomic(path, d->buffer.to_file_text(), &err)) {
      saved.push_back(path);
    } else {
      diag::error("app", "could not write " + path + ": " + err);
    }
  }
  return saved;
}

std::string App::crash_report(const std::string& message, const std::vector<std::string>& saved) const {
  std::string text = t(i18n::Msg::Crashed);
  text += "\n\n";
  text += message;
  if (!saved.empty()) {
    text += "\n\n";
    text += t(i18n::Msg::RecoveredTo);
    for (const std::string& path : saved) {
      text += "\n";
      text += path;
    }
  }
  text += "\n\n";
  text += diag::log_path();
  return text;
}

// ---------------------------------------------------------------------------

MainWindow::MainWindow(int w, int h, const char* title) : Fl_Double_Window(w, h, title) {
  // FLTK 1.4 reports the window-manager close request (FL_REASON_CLOSED) and an
  // unconsumed Escape (FL_REASON_CANCELLED) to the window callback instead of
  // handle(FL_CLOSE). Closing asks about unsaved changes; Escape never hides
  // the editor window.
  callback(
      [](Fl_Widget*, void* v) {
        MainWindow* self = static_cast<MainWindow*>(v);
        if (!self->app) return;
        const Fl_Callback_Reason reason = Fl::callback_reason();
        if (reason == FL_REASON_CLOSED) {
          self->app->request_quit();
        } else if (reason == FL_REASON_CANCELLED) {
          self->app->handle_escape();
        }
      },
      this);
}

void MainWindow::resize(int x, int y, int w, int h) {
  Fl_Double_Window::resize(x, y, w, h);
  if (app) app->on_window_resized();
}

int MainWindow::handle(int event) {
  if ((event == FL_KEYBOARD || event == FL_SHORTCUT) && Fl::event_key() == FL_Escape) {
    // Escape dismisses the find bar or a popup; it must never close the main
    // window through Fl_Window's default FL_REASON_CANCELLED handling.
    if (app) app->handle_escape();
    return 1;
  }
  return Fl_Double_Window::handle(event);
}

}  // namespace macabea::app
