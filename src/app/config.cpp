#include "app/config.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#include "app/util.h"
#include "core/model.h"
#include "i18n/i18n.h"

namespace macabea::app {
namespace {

std::string trim_ws(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
  return std::string(s.substr(a, b - a));
}

std::string lower_ascii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  }
  return s;
}

bool parse_bool(const std::string& v, bool& out) {
  std::string l = lower_ascii(v);
  if (l == "true" || l == "1" || l == "yes" || l == "on") { out = true; return true; }
  if (l == "false" || l == "0" || l == "no" || l == "off") { out = false; return true; }
  return false;
}

bool parse_float(const std::string& v, float& out) {
  char* end = nullptr;
  errno = 0;
  float f = std::strtof(v.c_str(), &end);
  if (end == v.c_str() || *end != '\0' || !std::isfinite(f)) return false;
  out = f;
  return true;
}

bool parse_u64(const std::string& v, uint64_t& out) {
  if (v.empty()) return false;
  char* end = nullptr;
  errno = 0;
  unsigned long long n = std::strtoull(v.c_str(), &end, 10);
  if (end == v.c_str() || *end != '\0' || errno != 0 || v[0] == '-') return false;
  out = n;
  return true;
}

bool parse_i64(const std::string& v, long long& out) {
  if (v.empty()) return false;
  char* end = nullptr;
  errno = 0;
  long long n = std::strtoll(v.c_str(), &end, 10);
  if (end == v.c_str() || *end != '\0' || errno != 0) return false;
  out = n;
  return true;
}

std::string unquote(const std::string& raw, bool& ok) {
  ok = true;
  if (raw.size() < 2 || raw.front() != '"') return raw;
  if (raw.back() != '"') { ok = false; return raw; }
  std::string out;
  for (size_t i = 1; i + 1 < raw.size(); ++i) {
    char c = raw[i];
    if (c == '\\') {
      if (i + 2 > raw.size() - 1) { ok = false; return raw; }
      char e = raw[++i];
      switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case '\\': out += '\\'; break;
        case '"': out += '"'; break;
        case ';': out += ';'; break;
        case '#': out += '#'; break;
        default: out += e; break;
      }
    } else {
      out += c;
    }
  }
  return out;
}

std::string quote_if_needed(const std::string& v) {
  bool need = v.empty() || v.front() == ' ' || v.back() == ' ' || v.front() == '"' || v.front() == '#' ||
              v.front() == ';' || v.find('=') != std::string::npos || v.find('\n') != std::string::npos ||
              v.find('\r') != std::string::npos;
  if (!need) return v;
  std::string out = "\"";
  for (char c : v) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '"': out += "\\\""; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out += c; break;
    }
  }
  out += '"';
  return out;
}

std::string fmt_float(float f) {
  char buf[48];
  std::snprintf(buf, sizeof(buf), "%.6g", double(f));
  return buf;
}

}  // namespace

void Config::touch_recent(const std::string& entry) {
  recent.erase(std::remove(recent.begin(), recent.end(), entry), recent.end());
  recent.insert(recent.begin(), entry);
  if (recent.size() > RECENT_MAX) recent.resize(RECENT_MAX);
}

void Config::forget_recent(const std::string& entry) {
  recent.erase(std::remove(recent.begin(), recent.end(), entry), recent.end());
}

Config Config::sanitized() const {
  Config c = *this;
  auto clamp = [](float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); };
  c.editor.font_size = clamp(c.editor.font_size, 9.0f, 48.0f);
  c.editor.code_font_size = clamp(c.editor.code_font_size, 8.0f, 40.0f);
  if (c.editor.tab_width < 1) c.editor.tab_width = 1;
  if (c.editor.tab_width > 16) c.editor.tab_width = 16;
  c.editor.line_spacing = clamp(c.editor.line_spacing, 1.0f, 2.5f);
  c.editor.math_scale = clamp(c.editor.math_scale, 0.5f, 2.0f);
  auto trim_inplace = [](std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    s = s.substr(a, b - a);
  };
  trim_inplace(c.editor.font_family);
  trim_inplace(c.editor.code_font_family);
  trim_inplace(c.editor.fallback_font_family);
  if (!i18n::lang_from_code(c.ui.language).has_value()) c.ui.language = "en";
  if (!core::lang::from_name(c.editor.default_language).has_value()) c.editor.default_language = "markdown";
  if (c.images.paste_behavior != "copy" && c.images.paste_behavior != "reference") {
    c.images.paste_behavior = "copy";
  }
  c.window.width = clamp(c.window.width, 640.0f, 20000.0f);
  c.window.height = clamp(c.window.height, 400.0f, 20000.0f);
  c.window.sidebar_width = clamp(c.window.sidebar_width, 160.0f, 560.0f);
  if (c.recent.size() > RECENT_MAX) c.recent.resize(RECENT_MAX);
  return c;
}

std::string Config::primary_path() { return join_path(exe_dir(), "config.ini"); }
std::string Config::fallback_path() { return join_path(app_data_dir(), "config.ini"); }

namespace {

bool parse_ini(const std::string& text, Config& cfg, std::string& err) {
  size_t pos = 0;
  // Strip UTF-8 BOM.
  if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
      (unsigned char)text[2] == 0xBF) {
    pos = 3;
  }
  std::string section;
  std::map<int, std::string> recent_items;
  int line_no = 0;
  while (pos <= text.size()) {
    size_t nl = text.find('\n', pos);
    std::string line = nl == std::string::npos ? text.substr(pos) : text.substr(pos, nl - pos);
    pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
    line_no++;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::string t = trim_ws(line);
    if (t.empty() || t[0] == ';' || t[0] == '#') continue;
    if (t.front() == '[') {
      if (t.back() != ']') {
        err = "line " + std::to_string(line_no) + ": malformed section";
        return false;
      }
      section = lower_ascii(trim_ws(t.substr(1, t.size() - 2)));
      continue;
    }
    size_t eq = t.find('=');
    if (eq == std::string::npos) {
      err = "line " + std::to_string(line_no) + ": expected key=value";
      return false;
    }
    std::string key = trim_ws(t.substr(0, eq));
    std::string raw = trim_ws(t.substr(eq + 1));
    bool ok = false;
    std::string val = unquote(raw, ok);
    if (!ok) {
      err = "line " + std::to_string(line_no) + ": malformed string";
      return false;
    }
    std::string lkey = lower_ascii(key);
    if (section == "ui") {
      if (lkey == "theme") cfg.ui.theme = val;
      else if (lkey == "language") cfg.ui.language = val;
    } else if (section == "editor") {
      if (lkey == "font_family") cfg.editor.font_family = val;
      else if (lkey == "code_font_family") cfg.editor.code_font_family = val;
      else if (lkey == "fallback_font_family") cfg.editor.fallback_font_family = val;
      else if (lkey == "default_language") cfg.editor.default_language = val;
      else if (lkey == "font_size") {
        if (!parse_float(val, cfg.editor.font_size)) { err = "line " + std::to_string(line_no) + ": bad number"; return false; }
      } else if (lkey == "code_font_size") {
        if (!parse_float(val, cfg.editor.code_font_size)) { err = "line " + std::to_string(line_no) + ": bad number"; return false; }
      } else if (lkey == "tab_width") {
        long long n = 0;
        if (!parse_i64(val, n)) { err = "line " + std::to_string(line_no) + ": bad number"; return false; }
        cfg.editor.tab_width = int(std::max<long long>(-1000, std::min<long long>(1000, n)));
      } else if (lkey == "line_spacing") {
        if (!parse_float(val, cfg.editor.line_spacing)) { err = "line " + std::to_string(line_no) + ": bad number"; return false; }
      } else if (lkey == "math_scale") {
        if (!parse_float(val, cfg.editor.math_scale)) { err = "line " + std::to_string(line_no) + ": bad number"; return false; }
      } else if (lkey == "auto_pair") {
        if (!parse_bool(val, cfg.editor.auto_pair)) { err = "line " + std::to_string(line_no) + ": bad boolean"; return false; }
      }
    } else if (section == "images") {
      if (lkey == "paste_behavior") cfg.images.paste_behavior = val;
      else if (lkey == "save_dir") cfg.images.save_dir = val;
    } else if (section == "autosave") {
      if (lkey == "interval_seconds") {
        if (!parse_u64(val, cfg.autosave.interval_seconds)) { err = "line " + std::to_string(line_no) + ": bad number"; return false; }
      }
    } else if (section == "window") {
      if (lkey == "width") { if (!parse_float(val, cfg.window.width)) { err = "bad number"; return false; } }
      else if (lkey == "height") { if (!parse_float(val, cfg.window.height)) { err = "bad number"; return false; } }
      else if (lkey == "x") { long long n; if (!parse_i64(val, n)) { err = "bad number"; return false; } cfg.window.x = int(n); }
      else if (lkey == "y") { long long n; if (!parse_i64(val, n)) { err = "bad number"; return false; } cfg.window.y = int(n); }
      else if (lkey == "maximized") { if (!parse_bool(val, cfg.window.maximized)) { err = "bad boolean"; return false; } }
      else if (lkey == "sidebar_open") { if (!parse_bool(val, cfg.window.sidebar_open)) { err = "bad boolean"; return false; } }
      else if (lkey == "sidebar_width") { if (!parse_float(val, cfg.window.sidebar_width)) { err = "bad number"; return false; } }
      else if (lkey == "annotations_open") { if (!parse_bool(val, cfg.window.annotations_open)) { err = "bad boolean"; return false; } }
    } else if (section == "colors") {
      cfg.colors[key] = val;
    } else if (section == "recent") {
      long long idx = 0;
      if (parse_i64(lkey, idx) && idx >= 0 && idx < 1000) {
        recent_items[int(idx)] = val;
      }
    }
  }
  cfg.recent.clear();
  for (auto& [i, p] : recent_items) cfg.recent.push_back(p);
  return true;
}

std::string serialize_ini(const Config& c) {
  std::ostringstream o;
  o << "[ui]\n";
  o << "theme=" << c.ui.theme << "\n";
  o << "language=" << c.ui.language << "\n\n";
  o << "[editor]\n";
  o << "font_family=" << quote_if_needed(c.editor.font_family) << "\n";
  o << "font_size=" << fmt_float(c.editor.font_size) << "\n";
  o << "code_font_family=" << quote_if_needed(c.editor.code_font_family) << "\n";
  o << "code_font_size=" << fmt_float(c.editor.code_font_size) << "\n";
  o << "fallback_font_family=" << quote_if_needed(c.editor.fallback_font_family) << "\n";
  o << "default_language=" << c.editor.default_language << "\n";
  o << "tab_width=" << c.editor.tab_width << "\n";
  o << "line_spacing=" << fmt_float(c.editor.line_spacing) << "\n";
  o << "math_scale=" << fmt_float(c.editor.math_scale) << "\n";
  o << "auto_pair=" << (c.editor.auto_pair ? "true" : "false") << "\n\n";
  o << "[images]\n";
  o << "paste_behavior=" << c.images.paste_behavior << "\n";
  o << "save_dir=" << quote_if_needed(c.images.save_dir) << "\n\n";
  o << "[autosave]\n";
  o << "interval_seconds=" << c.autosave.interval_seconds << "\n\n";
  o << "[window]\n";
  o << "width=" << fmt_float(c.window.width) << "\n";
  o << "height=" << fmt_float(c.window.height) << "\n";
  o << "x=" << c.window.x << "\n";
  o << "y=" << c.window.y << "\n";
  o << "maximized=" << (c.window.maximized ? "true" : "false") << "\n";
  o << "sidebar_open=" << (c.window.sidebar_open ? "true" : "false") << "\n";
  o << "sidebar_width=" << fmt_float(c.window.sidebar_width) << "\n";
  o << "annotations_open=" << (c.window.annotations_open ? "true" : "false") << "\n";
  if (!c.colors.empty()) {
    o << "\n[colors]\n";
    for (const auto& [k, v] : c.colors) o << k << "=" << v << "\n";
  }
  if (!c.recent.empty()) {
    o << "\n[recent]\n";
    for (size_t i = 0; i < c.recent.size(); ++i) o << i << "=" << quote_if_needed(c.recent[i]) << "\n";
  }
  return o.str();
}

}  // namespace

ConfigLoadResult Config::load() {
  ConfigLoadResult res;
  res.config = Config::defaults();
  std::string primary = primary_path();
  std::string text;
  auto try_read = [&](const std::string& path) -> bool {
    std::string err;
    return read_file_bytes(path, text, &err);
  };
  if (try_read(primary)) {
    res.path = primary;
    Config cfg = Config::defaults();
    std::string err;
    if (parse_ini(text, cfg, err)) {
      res.config = cfg.sanitized();
    } else {
      copy_file_path(primary, primary + ".bak");
      res.error = err;
    }
    return res;
  }
  std::string fallback = fallback_path();
  if (try_read(fallback)) {
    res.path = fallback;
    Config cfg = Config::defaults();
    std::string err;
    if (parse_ini(text, cfg, err)) {
      res.config = cfg.sanitized();
    } else {
      copy_file_path(fallback, fallback + ".bak");
      res.error = err;
    }
    return res;
  }
  res.path = primary;
  return res;
}

std::string Config::save(const std::string& path, std::string* err) const {
  std::string text = serialize_ini(*this);
  std::string e;
  if (write_file_atomic(path, text, &e)) return path;
  std::string fallback = fallback_path();
  std::string e2;
  if (fallback != path && write_file_atomic(fallback, text, &e2)) return fallback;
  if (err) *err = e2.empty() ? e : e2;
  return {};
}

}  // namespace macabea::app
