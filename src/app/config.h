#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace macabea::app {

// User preferences (config.ini, INI format), kept next to the executable.
struct Config {
  struct Ui {
    std::string theme = "system";
    std::string language = "en";
  } ui;
  struct Editor {
    std::string font_family;
    float font_size = 16.0f;
    std::string code_font_family;
    float code_font_size = 14.0f;
    std::string fallback_font_family;
    std::string default_language = "markdown";
    int tab_width = 4;
    float line_spacing = 1.5f;
    float math_scale = 1.0f;
    bool auto_pair = true;
  } editor;
  struct Images {
    std::string paste_behavior = "copy";
    std::string save_dir;
  } images;
  struct Autosave {
    uint64_t interval_seconds = 0;
  } autosave;
  struct Window {
    float width = 1280.0f;
    float height = 820.0f;
    int x = 0;
    int y = 0;
    bool maximized = false;
    bool sidebar_open = false;
    float sidebar_width = 260.0f;
    bool annotations_open = false;
  } window;
  // Theme overrides: colour name -> "#rrggbb".
  std::map<std::string, std::string> colors;
  // Recently opened files and folders, most recent first.
  std::vector<std::string> recent;

  static constexpr size_t RECENT_MAX = 16;
  static constexpr uint64_t INTERVAL_CHOICES[4] = {0, 60, 300, 600};

  void touch_recent(const std::string& entry);
  void forget_recent(const std::string& entry);
  Config sanitized() const;

  static Config defaults() { return Config{}; }
  static std::string primary_path();   // <exe dir>/config.ini
  static std::string fallback_path();  // %APPDATA%/Macabea/config.ini

  static struct ConfigLoadResult load();
  // Writes atomically; falls back to the per-user directory. Returns the path
  // actually written (empty on failure) and sets *err.
  std::string save(const std::string& path, std::string* err = nullptr) const;
};

struct ConfigLoadResult {
  Config config;
  std::string path;   // where future saves go
  std::string error;  // non-empty when a file was corrupt (now set aside as .bak)
};

}  // namespace macabea::app
