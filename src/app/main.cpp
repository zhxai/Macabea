// Macabéa — a what-you-see-is-what-you-get editor for Markdown, reStructuredText,
// Scribble and AsciiDoc documents, with typeset mathematics. FLTK shell entry.
#include <algorithm>
#include <exception>
#include <optional>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <FL/Fl.H>

#include "app/config.h"
#include "app/diag.h"
#include "app/shell.h"
#include "app/util.h"
#include "i18n/i18n.h"

using namespace macabea::app;

namespace {

void show_crash(const std::string& message) {
  std::string report = macabea::i18n::t(macabea::i18n::Lang::En, macabea::i18n::Msg::Crashed);
  report += "\n\n";
  report += message;
  report += "\n\n";
  report += diag::log_path();
  std::wstring wide = to_wide(report);
  std::wstring title = to_wide("Macab\xC3\xA9" "a");
  MessageBoxW(nullptr, wide.c_str(), title.c_str(), MB_OK | MB_ICONERROR);
}

}  // namespace

int main(int argc, char** argv) {
  (void)argc;
  (void)argv;
  std::string err;
  if (!diag::init(&err)) {
    // The app still runs when the log cannot be opened.
  }
  diag::info("app", "starting");
  ConfigLoadResult loaded = Config::load();
  if (!loaded.error.empty()) diag::error("config", "configuration file unreadable: " + loaded.error);

  std::optional<std::string> file;
  for (const std::string& a : command_line_args()) {
    if (!a.empty() && a[0] != '-') {
      file = a;
      break;
    }
  }
  const Config::Window& wcfg = loaded.config.window;
  const int ox = wcfg.x, oy = wcfg.y;
  const bool maximized = wcfg.maximized;
  std::optional<std::string> broken;
  if (!loaded.error.empty()) broken = loaded.error;

  // Fit the window inside the screen's work area (FLTK logical pixels) like
  // FeatherCode does: leave room for the frame and taskbar on small or
  // high-DPI screens, otherwise the bottom of the window is covered.
  int sx = 0, sy = 0, sw = 0, sh = 0;
  Fl::screen_work_area(sx, sy, sw, sh, 0);
  int W = std::max(640, std::min(20000, int(wcfg.width + 0.5f)));
  int H = std::max(400, std::min(20000, int(wcfg.height + 0.5f)));
  if (sw > 0 && sh > 0) {
    W = std::min(W, std::max(640, sw - 80));
    H = std::min(H, std::max(400, sh - 100));
  }

  MainWindow win(W, H, "Macab\xC3\xA9" "a");
  win.size_range(640, 400);
  if (sw > 0 && sh > 0) {
    int px = sx + std::max(0, (sw - W) / 2);
    int py = sy + std::max(0, (sh - H) / 2);
    if (ox != 0 || oy != 0) {
      // Keep a restored position inside the work area, leaving room for the
      // title bar and the window frame.
      px = std::clamp(ox, sx, std::max(sx, sx + sw - W - 16));
      py = std::clamp(oy, sy, std::max(sy, sy + sh - H - 40));
    }
    win.position(px, py);
  } else if (ox != 0 || oy != 0) {
    win.position(ox, oy);
  }

  try {
    App app(loaded.config, loaded.path, broken, file);
    app.attach(&win);
    win.show();
    if (maximized) win.maximize();
    app.layout_window();
    app.focus_editor();
    Fl::run();
  } catch (const std::exception& e) {
    diag::error("app", std::string("closing after a panic: ") + e.what());
    show_crash(e.what());
    return 1;
  } catch (...) {
    diag::error("app", "closing after a panic: unknown error");
    show_crash("unknown error");
    return 1;
  }
  return 0;
}
