#include "math/math_internal.h"

#include <windows.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace macabea::math {
namespace {

constexpr float MAX_EM = 1.0e5f;
constexpr size_t MAX_ITEMS = 65536;

// ---------------------------------------------------------------------------
// Minimal JSON reader (only what RaTeX's DisplayList JSON needs).

struct Json {
  enum class Type { Null, Bool, Number, String, Array, Object } type = Type::Null;
  bool boolean = false;
  double number = 0;
  std::string string;
  std::vector<Json> array;
  std::vector<std::pair<std::string, Json>> object;

  const Json* find(std::string_view key) const {
    if (type != Type::Object) return nullptr;
    for (const auto& kv : object) {
      if (kv.first == key) return &kv.second;
    }
    return nullptr;
  }
  double num(const char* key, double dflt = 0.0) const {
    const Json* v = find(key);
    return (v && v->type == Type::Number) ? v->number : dflt;
  }
  bool has(const char* key) const { return find(key) != nullptr; }
};

struct JsonParser {
  const char* p;
  const char* end;
  bool fail = false;
  int depth = 0;

  void skip_ws() {
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++;
  }
  bool consume(char c) {
    if (p < end && *p == c) { p++; return true; }
    return false;
  }
  bool parse(Json& out) {
    if (++depth > 128) { fail = true; return false; }
    skip_ws();
    if (p >= end) { fail = true; return false; }
    char c = *p;
    bool ok = false;
    if (c == '{') ok = parse_object(out);
    else if (c == '[') ok = parse_array(out);
    else if (c == '"') { out.type = Json::Type::String; ok = parse_string(out.string); }
    else if (c == 't' && end - p >= 4 && std::memcmp(p, "true", 4) == 0) { p += 4; out.type = Json::Type::Bool; out.boolean = true; ok = true; }
    else if (c == 'f' && end - p >= 5 && std::memcmp(p, "false", 5) == 0) { p += 5; out.type = Json::Type::Bool; out.boolean = false; ok = true; }
    else if (c == 'n' && end - p >= 4 && std::memcmp(p, "null", 4) == 0) { p += 4; out.type = Json::Type::Null; ok = true; }
    else if (c == '-' || (c >= '0' && c <= '9')) ok = parse_number(out);
    else fail = true;
    depth--;
    return ok && !fail;
  }
  bool parse_object(Json& out) {
    out.type = Json::Type::Object;
    p++;  // '{'
    skip_ws();
    if (consume('}')) return true;
    while (true) {
      skip_ws();
      std::string key;
      if (!parse_string(key)) return false;
      skip_ws();
      if (!consume(':')) { fail = true; return false; }
      Json val;
      if (!parse(val)) return false;
      out.object.emplace_back(std::move(key), std::move(val));
      skip_ws();
      if (consume(',')) continue;
      if (consume('}')) return true;
      fail = true;
      return false;
    }
  }
  bool parse_array(Json& out) {
    out.type = Json::Type::Array;
    p++;  // '['
    skip_ws();
    if (consume(']')) return true;
    while (true) {
      Json val;
      if (!parse(val)) return false;
      out.array.push_back(std::move(val));
      skip_ws();
      if (consume(',')) continue;
      if (consume(']')) return true;
      fail = true;
      return false;
    }
  }
  static void append_utf8(std::string& s, uint32_t cp) {
    if (cp <= 0x7F) s += char(cp);
    else if (cp <= 0x7FF) { s += char(0xC0 | (cp >> 6)); s += char(0x80 | (cp & 0x3F)); }
    else if (cp <= 0xFFFF) { s += char(0xE0 | (cp >> 12)); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
    else { s += char(0xF0 | (cp >> 18)); s += char(0x80 | ((cp >> 12) & 0x3F)); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
  }
  bool parse_string(std::string& out) {
    if (!consume('"')) return false;
    out.clear();
    while (p < end) {
      unsigned char c = static_cast<unsigned char>(*p++);
      if (c == '"') return true;
      if (c == '\\') {
        if (p >= end) return false;
        char e = *p++;
        switch (e) {
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          case '/': out += '/'; break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'n': out += '\n'; break;
          case 'r': out += '\r'; break;
          case 't': out += '\t'; break;
          case 'u': {
            if (end - p < 4) return false;
            auto hex4 = [&]() -> uint32_t {
              uint32_t v = 0;
              for (int i = 0; i < 4; ++i) {
                char h = *p++;
                v <<= 4;
                if (h >= '0' && h <= '9') v |= uint32_t(h - '0');
                else if (h >= 'a' && h <= 'f') v |= uint32_t(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') v |= uint32_t(h - 'A' + 10);
              }
              return v;
            };
            uint32_t cp = hex4();
            if (cp >= 0xD800 && cp <= 0xDBFF && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
              p += 2;
              uint32_t lo = hex4();
              if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            append_utf8(out, cp);
            break;
          }
          default: out += e; break;
        }
      } else {
        out += char(c);
      }
    }
    return false;
  }
  bool parse_number(Json& out) {
    const char* start = p;
    if (*p == '-') p++;
    while (p < end && *p >= '0' && *p <= '9') p++;
    if (p < end && *p == '.') { p++; while (p < end && *p >= '0' && *p <= '9') p++; }
    if (p < end && (*p == 'e' || *p == 'E')) {
      p++;
      if (p < end && (*p == '+' || *p == '-')) p++;
      while (p < end && *p >= '0' && *p <= '9') p++;
    }
    if (p == start) { fail = true; return false; }
    std::string tmp(start, p - start);
    out.type = Json::Type::Number;
    out.number = std::strtod(tmp.c_str(), nullptr);
    return true;
  }
};

std::wstring utf8_to_wide(std::string_view s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

std::wstring exe_dir() {
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) return {};
  std::wstring s(buf, n);
  size_t slash = s.find_last_of(L"\\/");
  return slash == std::wstring::npos ? std::wstring() : s.substr(0, slash);
}

detail::RatexFfi load_ffi() {
  detail::RatexFfi ffi;
  HMODULE mod = nullptr;
  std::vector<std::wstring> candidates;
  std::wstring dir = exe_dir();
  if (!dir.empty()) candidates.push_back(dir + L"\\ratex_ffi.dll");
  candidates.push_back(L"ratex_ffi.dll");
  if (const wchar_t* env = _wgetenv(L"MACABEA_RATEX_DLL")) candidates.emplace_back(env);
  candidates.push_back(L"third_party\\ratex\\ratex_ffi.dll");
  wchar_t cwd[MAX_PATH * 4];
  if (GetCurrentDirectoryW(DWORD(std::size(cwd)), cwd) > 0) {
    candidates.push_back(std::wstring(cwd) + L"\\third_party\\ratex\\ratex_ffi.dll");
  }
  for (const auto& path : candidates) {
    mod = LoadLibraryW(path.c_str());
    if (mod) break;
  }
  if (!mod) return ffi;
  ffi.parse_and_layout = reinterpret_cast<decltype(ffi.parse_and_layout)>(GetProcAddress(mod, "ratex_parse_and_layout"));
  ffi.parse_and_layout_with_fallback_metrics =
      reinterpret_cast<decltype(ffi.parse_and_layout_with_fallback_metrics)>(
          GetProcAddress(mod, "ratex_parse_and_layout_with_fallback_metrics"));
  ffi.free_display_list = reinterpret_cast<decltype(ffi.free_display_list)>(GetProcAddress(mod, "ratex_free_display_list"));
  ffi.get_last_error = reinterpret_cast<decltype(ffi.get_last_error)>(GetProcAddress(mod, "ratex_get_last_error"));
  ffi.loaded = ffi.parse_and_layout && ffi.free_display_list;
  return ffi;
}

bool check_num(double v, float& out) {
  if (!std::isfinite(v) || std::fabs(v) > double(MAX_EM)) return false;
  out = float(v);
  return true;
}

bool read_color(const Json* c, bool& has_color, Color32& out) {
  if (!c || c->type != Json::Type::Object) return true;
  auto chan = [&](const char* key) -> uint8_t {
    double v = c->num(key, 0.0) * 255.0;
    if (!std::isfinite(v)) v = 0;
    v = std::floor(v + 0.5);
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return static_cast<uint8_t>(v);
  };
  uint8_t r = chan("r"), g = chan("g"), b = chan("b"), a = chan("a");
  if (r == 0 && g == 0 && b == 0 && a == 255) {
    has_color = false;
    return true;
  }
  has_color = true;
  out.r = static_cast<uint8_t>(unsigned(r) * a / 255);
  out.g = static_cast<uint8_t>(unsigned(g) * a / 255);
  out.b = static_cast<uint8_t>(unsigned(b) * a / 255);
  out.a = a;
  return true;
}

// Formula::from_display_list
TypesetResult from_json(std::string_view latex, bool display, const Json& root) {
  TypesetResult res;
  if (root.type != Json::Type::Object) {
    res.error = MathErrorInfo{MathError::Parse, "malformed display list"};
    return res;
  }
  auto formula = std::make_shared<Formula>();
  formula->latex = std::string(latex);
  formula->display = display;
  if (!check_num(root.num("width", 0), formula->width) || !check_num(root.num("height", 0), formula->height) ||
      !check_num(root.num("depth", 0), formula->depth)) {
    res.error = make_error(MathError::Limit);
    return res;
  }
  const Json* items = root.find("items");
  if (!items || items->type != Json::Type::Array) {
    res.error = MathErrorInfo{MathError::Parse, "display list has no items"};
    return res;
  }
  if (items->array.size() > MAX_ITEMS) {
    res.error = make_error(MathError::Limit);
    return res;
  }
  formula->items.reserve(items->array.size());
  auto bad = [&]() {
    res.error = make_error(MathError::Limit);
    return res;
  };
  for (const Json& ji : items->array) {
    if (ji.type != Json::Type::Object) continue;
    const Json* type = ji.find("type");
    if (!type || type->type != Json::Type::String) continue;
    const std::string& t = type->string;
    Item item;
    if (t == "GlyphPath") {
      float x, y, scale;
      if (!check_num(ji.num("x"), x) || !check_num(ji.num("y"), y) || !check_num(ji.num("scale"), scale)) return bad();
      const Json* f = ji.find("font");
      const Json* cc = ji.find("char_code");
      uint32_t code = (cc && cc->type == Json::Type::Number) ? static_cast<uint32_t>(cc->number) : 0;
      bool has_color = false;
      Color32 col;
      read_color(ji.find("color"), has_color, col);
      if (f && f->type == Json::Type::String) {
        if (auto fi = font_index(f->string)) {
          item.kind = ItemKind::Glyph;
          item.x = x; item.y = y; item.scale = scale;
          item.font = *fi; item.code = code;
          item.has_color = has_color; item.color = col;
          formula->items.push_back(std::move(item));
          continue;
        }
      }
      // CJK / emoji fallback fonts have no embedded outlines: draw as text.
      bool valid = code <= 0x10FFFF && !(code >= 0xD800 && code <= 0xDFFF);
      if (!valid) continue;
      item.kind = ItemKind::Text;
      item.x = x; item.y = y; item.scale = scale;
      item.code = code;
      item.has_color = has_color; item.color = col;
      formula->items.push_back(std::move(item));
    } else if (t == "Line") {
      float x, y, w, th;
      if (!check_num(ji.num("x"), x) || !check_num(ji.num("y"), y) || !check_num(ji.num("width"), w) ||
          !check_num(ji.num("thickness"), th)) return bad();
      item.kind = ItemKind::Line;
      item.x = x; item.y = y; item.w = w; item.h = th;
      const Json* dashed = ji.find("dashed");
      item.dashed = dashed && dashed->type == Json::Type::Bool && dashed->boolean;
      read_color(ji.find("color"), item.has_color, item.color);
      formula->items.push_back(std::move(item));
    } else if (t == "Rect") {
      float x, y, w, h;
      if (!check_num(ji.num("x"), x) || !check_num(ji.num("y"), y) || !check_num(ji.num("width"), w) ||
          !check_num(ji.num("height"), h)) return bad();
      item.kind = ItemKind::Rect;
      item.x = x; item.y = y; item.w = w; item.h = h;
      read_color(ji.find("color"), item.has_color, item.color);
      formula->items.push_back(std::move(item));
    } else if (t == "Path") {
      float x, y;
      if (!check_num(ji.num("x"), x) || !check_num(ji.num("y"), y)) return bad();
      item.kind = ItemKind::Path;
      item.x = x; item.y = y;
      const Json* fill = ji.find("fill");
      item.fill = !(fill && fill->type == Json::Type::Bool && !fill->boolean);
      read_color(ji.find("color"), item.has_color, item.color);
      const Json* cmds = ji.find("commands");
      if (cmds && cmds->type == Json::Type::Array) {
        item.cmds.reserve(cmds->array.size());
        for (const Json& jc : cmds->array) {
          if (jc.type != Json::Type::Object) continue;
          const Json* ct = jc.find("type");
          if (!ct || ct->type != Json::Type::String) continue;
          PathCmd cmd;
          const std::string& kind = ct->string;
          if (kind == "MoveTo" || kind == "LineTo") {
            float px, py;
            if (!check_num(jc.num("x"), px) || !check_num(jc.num("y"), py)) return bad();
            cmd.kind = (kind == "MoveTo") ? PathCmdKind::Move : PathCmdKind::Line;
            cmd.v[0] = px; cmd.v[1] = py;
          } else if (kind == "QuadTo") {
            float x1, y1, px, py;
            if (!check_num(jc.num("x1"), x1) || !check_num(jc.num("y1"), y1) || !check_num(jc.num("x"), px) ||
                !check_num(jc.num("y"), py)) return bad();
            cmd.kind = PathCmdKind::Quad;
            cmd.v[0] = x1; cmd.v[1] = y1; cmd.v[2] = px; cmd.v[3] = py;
          } else if (kind == "CubicTo") {
            float x1, y1, x2, y2, px, py;
            if (!check_num(jc.num("x1"), x1) || !check_num(jc.num("y1"), y1) || !check_num(jc.num("x2"), x2) ||
                !check_num(jc.num("y2"), y2) || !check_num(jc.num("x"), px) || !check_num(jc.num("y"), py)) return bad();
            cmd.kind = PathCmdKind::Cubic;
            cmd.v[0] = x1; cmd.v[1] = y1; cmd.v[2] = x2; cmd.v[3] = y2; cmd.v[4] = px; cmd.v[5] = py;
          } else if (kind == "Close") {
            cmd.kind = PathCmdKind::Close;
          } else {
            continue;
          }
          item.cmds.push_back(cmd);
        }
      }
      formula->items.push_back(std::move(item));
    }
    // Unknown item types are ignored for forward compatibility.
  }
  size_t bytes = sizeof(Formula) + latex.size() + formula->items.size() * sizeof(Item);
  for (const auto& it : formula->items) bytes += it.cmds.size() * sizeof(PathCmd);
  formula->bytes = bytes;
  res.formula = std::move(formula);
  return res;
}

TypesetResult layout(std::string_view src, std::string_view latex, bool display) {
  const detail::RatexFfi& ffi = detail::ratex_ffi();
  if (!ffi.loaded) {
    TypesetResult res;
    res.error = MathErrorInfo{MathError::Internal, "ratex_ffi.dll not found"};
    return res;
  }
  std::string src_z(src);
  RatexOptions opts{};
  opts.struct_size = sizeof(RatexOptions);
  opts.display_mode = display ? 1 : 0;
  opts.color = nullptr;

  RatexResult r{nullptr, 0};
  auto metrics = detail::fallback_metrics(src);
  if (!metrics.empty() && ffi.parse_and_layout_with_fallback_metrics) {
    r = ffi.parse_and_layout_with_fallback_metrics(src_z.c_str(), &opts, metrics.data(), metrics.size());
  } else {
    r = ffi.parse_and_layout(src_z.c_str(), &opts);
  }
  if (r.error_code != 0 || !r.data) {
    std::string msg = "layout failed";
    if (ffi.get_last_error) {
      if (const char* e = ffi.get_last_error(); e && *e) msg = e;
    }
    TypesetResult res;
    if (msg == "Recursion limit exceeded") res.error = make_error(MathError::TooDeep);
    else if (msg.find("resource limit") != std::string::npos) res.error = make_error(MathError::Limit);
    else res.error = MathErrorInfo{MathError::Parse, msg};
    return res;
  }
  Json root;
  JsonParser parser{r.data, r.data + std::strlen(r.data)};
  bool ok = parser.parse(root);
  ffi.free_display_list(r.data);
  if (!ok) {
    TypesetResult res;
    res.error = MathErrorInfo{MathError::Internal, "could not decode display list"};
    return res;
  }
  return from_json(latex, display, root);
}

}  // namespace

namespace detail {

const RatexFfi& ratex_ffi() {
  static const RatexFfi ffi = load_ffi();
  return ffi;
}

}  // namespace detail

TypesetResult typeset(std::string_view latex, bool display) {
  if (auto err = precheck(latex, display)) {
    TypesetResult res;
    res.error = make_error(*err);
    return res;
  }
  if (auto fixed = brace_labels(latex, display)) {
    TypesetResult r = layout(*fixed, latex, display);
    if (r.ok()) return r;
    // Should RaTeX refuse the rewritten form, the source as written decides.
    return layout(latex, latex, display);
  }
  return layout(latex, latex, display);
}

}  // namespace macabea::math
