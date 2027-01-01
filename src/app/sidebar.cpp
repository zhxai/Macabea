// The folder sidebar: the documents under a folder, as a tree, each one a
// click away from a tab.
#include "app/shell.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Tooltip.H>
#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>

#include "app/fonts.h"
#include "app/gfx.h"
#include "app/theme.h"
#include "app/util.h"
#include "core/model.h"

namespace macabea::app {
namespace {

// How deep the tree goes.
constexpr int kMaxDepth = 8;

// Layout, in the panel's local coordinates.
constexpr float kHeaderH = 30.0f;
constexpr float kHeaderPadLeft = 8.0f;
constexpr float kOpenRowY = kHeaderH;                          // right below the header
constexpr float kOpenRowH = 28.0f;
constexpr float kOpenPadX = 8.0f;
constexpr float kContentTop = kHeaderH + kOpenRowH + 4.0f;     // 62
constexpr float kRowH = 24.0f;
constexpr float kRowHoverH = 22.0f;
constexpr float kIndentStep = 14.0f;
constexpr float kTextIndent = 12.0f;
constexpr float kPadLeft = 8.0f;
constexpr float kWrapPad = 12.0f;
constexpr float kWrapLineH = 18.0f;
constexpr float kBodyPx = 13.5f;   // interface text is fixed size, not style.body_size
constexpr float kTitlePx = 14.0f;
constexpr float kTimesPx = 16.0f;
constexpr float kResizeZone = 4.0f;
constexpr float kWindowReserve = 200.0f;
constexpr float kWheelRows = 3.0f;
constexpr float kRowRightPad = 16.0f;
constexpr float kHoverTint = 0.10f;
constexpr float kOpenFillTint = 0.06f;

const char* const kEllipsis = "\xE2\x80\xA6";  // U+2026 horizontal ellipsis
const char* const kTimes = "\xC3\x97";         // U+00D7 multiplication sign

// Bytes of the UTF-8 code point starting at i.
size_t next_cp(std::string_view s, size_t i) {
  if (i >= s.size()) return s.size();
  unsigned char c = static_cast<unsigned char>(s[i]);
  size_t len = 1;
  if (c >= 0xF0) len = 4;
  else if (c >= 0xE0) len = 3;
  else if (c >= 0xC0) len = 2;
  if (i + len > s.size()) len = 1;
  return i + len;
}

// Baseline that vertically centres one line of text on center_y.
float line_baseline(float center_y, FontFace face, float px) {
  float asc = Fonts::inst().ascent(face, px);
  float desc = Fonts::inst().descent(face, px);
  return center_y + (asc - desc) * 0.5f;
}

// The longest prefix of text whose width fits max_w, with an ellipsis
// appended when anything had to be dropped. Never splits a code point.
std::string ellipsize(std::string_view text, float max_w, FontFace face, float px) {
  if (text.empty() || max_w <= 0.0f) return std::string();
  if (gfx::text_width(text, face, px) <= max_w) return std::string(text);
  const float ell_w = gfx::text_width(kEllipsis, face, px);
  if (ell_w > max_w) return std::string();
  size_t fit = 0;
  size_t i = 0;
  while (i < text.size()) {
    size_t next = next_cp(text, i);
    if (gfx::text_width(text.substr(0, next), face, px) + ell_w > max_w) break;
    fit = next;
    i = next;
  }
  while (fit > 0 && text[fit - 1] == ' ') --fit;
  return std::string(text.substr(0, fit)) + kEllipsis;
}

// Greedy word wrap using the rendered widths; breaks inside a word (or a
// Chinese run without spaces) only when a line cannot hold it.
std::vector<std::string> wrap_text(std::string_view text, float max_w, FontFace face, float px) {
  std::vector<std::string> lines;
  if (max_w <= 0.0f) return lines;
  const size_t n = text.size();
  size_t i = 0;
  while (i < n) {
    while (i < n && (text[i] == ' ' || text[i] == '\n' || text[i] == '\r')) ++i;
    if (i >= n) break;
    const size_t start = i;
    size_t j = i;
    size_t last_space = std::string_view::npos;  // just past the last space of this line
    size_t line_end = n;
    size_t resume = n;
    bool done = false;
    while (j < n) {
      if (text[j] == '\n' || text[j] == '\r') {
        line_end = j;
        resume = j + 1;
        done = true;
        break;
      }
      size_t next = next_cp(text, j);
      float w = gfx::text_width(text.substr(start, next - start), face, px);
      if (w > max_w) {
        if (j > start) {
          if (last_space != std::string_view::npos && last_space > start) {
            line_end = last_space;
            resume = last_space;
          } else {
            line_end = j;
            resume = j;
          }
        } else {
          // One code point wider than the whole line: keep it rather than loop.
          line_end = next;
          resume = next;
        }
        done = true;
        break;
      }
      if (text[j] == ' ') last_space = next;
      j = next;
    }
    if (!done) {
      line_end = n;
      resume = n;
    }
    size_t end = line_end;
    while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\r')) --end;
    lines.push_back(std::string(text.substr(start, end - start)));
    i = resume;
  }
  return lines;
}

// Name shown at the top of the panel: the folder's own name, or the whole
// path for a drive root ("C:\") where there is no name to show.
std::string root_title(const std::string& root) {
  std::string name = base_name(root);
  if (!name.empty()) return name;
  size_t end = root.size();
  while (end > 1 && (root[end - 1] == '\\' || root[end - 1] == '/')) --end;
  std::string trimmed = root.substr(0, end);
  name = base_name(trimmed);
  if (name.empty() || (name.size() == 2 && name[1] == ':')) return root;
  return name;
}

// Why list_directory could not read dir.
std::string dir_error_message(const std::string& dir) {
  std::error_code ec;
  std::filesystem::directory_iterator(to_wide(dir), ec);
  if (ec) {
    std::string msg = ec.message();
    if (!msg.empty()) return msg;
  }
  return "Cannot read folder";
}

// The tree under dir: folders first, then documents, both sorted by name
// (list_directory does both); hidden dot entries are left out; a folder that
// cannot be read is shown empty, not as an error. Top-level failures go to
// *error as "{dir}: {err}".
bool read_tree(const std::string& dir, int depth, std::vector<SidebarNode>& out, std::string* error) {
  std::vector<DirEntry> entries;
  if (!list_directory(dir, entries, true)) {
    if (error) *error = dir + ": " + dir_error_message(dir);
    return false;
  }
  std::vector<SidebarNode> folders;
  std::vector<SidebarNode> files;
  for (const DirEntry& e : entries) {
    if (e.name.empty() || e.name[0] == '.') continue;
    // The same construction on every refresh, so expanded paths stay valid.
    std::string path = join_path(dir, e.name);
    if (e.is_dir) {
      SidebarNode node;
      node.name = e.name;
      node.path = path;
      node.is_dir = true;
      if (depth < kMaxDepth) {
        std::vector<SidebarNode> children;
        std::string ignored;
        if (read_tree(path, depth + 1, children, &ignored)) node.children = std::move(children);
      }
      folders.push_back(std::move(node));
    } else if (core::lang::is_document_file(path)) {
      SidebarNode node;
      node.name = e.name;
      node.path = path;
      node.is_dir = false;
      files.push_back(std::move(node));
    }
  }
  out.clear();
  out.reserve(folders.size() + files.size());
  for (SidebarNode& n : folders) out.push_back(std::move(n));
  for (SidebarNode& n : files) out.push_back(std::move(n));
  return true;
}

// Disclosure triangle: pointing right when collapsed, down when open.
void draw_disclosure(float x, float cy, bool open, Rgba color) {
  std::vector<std::pair<float, float>> pts;
  if (open) {
    pts = {{x - 0.5f, cy - 3.0f}, {x + 5.5f, cy - 3.0f}, {x + 2.5f, cy + 3.0f}};
  } else {
    pts = {{x + 0.5f, cy - 3.0f}, {x + 0.5f, cy + 3.0f}, {x + 5.0f, cy}};
  }
  gfx::polygon_filled(pts, color);
}

// The refresh icon: a nearly closed clockwise arc with an arrow head.
void draw_refresh_icon(float cx, float cy, Rgba color) {
  const float pi = 3.14159265358979323846f;
  const float radius = 5.0f;
  auto point = [&](float deg) {
    float r = deg * pi / 180.0f;
    return std::pair<float, float>{cx + radius * std::cos(r), cy + radius * std::sin(r)};
  };
  const float start = -55.0f;
  const float sweep = 285.0f;
  const int segs = 18;
  std::pair<float, float> prev = point(start);
  for (int i = 1; i <= segs; ++i) {
    std::pair<float, float> cur = point(start + sweep * float(i) / float(segs));
    gfx::line(prev.first, prev.second, cur.first, cur.second, color, 1.6f);
    prev = cur;
  }
  const float end_deg = start + sweep;
  std::pair<float, float> tip = point(end_deg);
  const float er = end_deg * pi / 180.0f;
  const float tx = -std::sin(er), ty = std::cos(er);  // clockwise tangent
  const float nx = std::cos(er), ny = std::sin(er);   // radial
  const float ahead = 2.2f, back = 1.8f, half = 3.0f;
  std::vector<std::pair<float, float>> head = {
      {tip.first + tx * ahead, tip.second + ty * ahead},
      {tip.first - tx * back + nx * half, tip.second - ty * back + ny * half},
      {tip.first - tx * back - nx * half, tip.second - ty * back - ny * half},
  };
  gfx::polygon_filled(head, color);
}

}  // namespace

// ---------------------------------------------------------------------------
struct SidebarPanel::Impl {
  struct RowRef {
    int depth = 0;
    const SidebarNode* node = nullptr;
    bool open = false;  // folder expanded
  };

  float scroll = 0.0f;       // content pixels scrolled
  int hover_row = -1;        // index into rows; -1 none
  int hover_button = 0;      // 0 none, 1 close, 2 refresh, 3 open folder
  bool resizing = false;     // dragging the right edge
  bool dragging_thumb = false;
  float thumb_grab = 0.0f;   // pointer offset inside the scrollbar thumb

  std::vector<RowRef> rows;  // flattened visible tree, rebuilt by layout()
  // Fl_Tooltip keeps the char pointer it is handed, so every tip lives here
  // for good; a deque keeps element addresses stable as it grows.
  std::deque<std::string> tips;
  std::string tip_key;

  // Geometry, recomputed by layout() at the start of draw() and handle().
  float w = 0.0f, h = 0.0f;
  bool has_root = false;
  bool show_refresh = false;
  bool show_scrollbar = false;
  float content_top = kContentTop;
  float view_h = 0.0f;
  float total_h = 0.0f;
  float max_scroll = 0.0f;
  float track_top = 0.0f, track_h = 0.0f;
  float thumb_top = 0.0f, thumb_h = 0.0f, thumb_span = 0.0f;
  RectF close_rect, refresh_rect, title_rect, open_rect;

  void flatten(const std::vector<SidebarNode>& nodes, int depth, const std::set<std::string>& expanded);
  void layout(const App& app, float width, float height);
  int row_at(float lx, float ly) const;
  int button_at(float lx, float ly) const;
  bool title_hovered(float lx, float ly) const;
  void update_hover(float lx, float ly);

  void enter_tip(SidebarPanel& panel, const std::string& key, const std::string& text, float ax, float ay,
                 float aw, float ah);
  void leave_tip(Fl_Widget* widget);

  void paint(SidebarPanel& panel);
  void paint_header(SidebarPanel& panel, Rgba bg);
  void paint_open_button(SidebarPanel& panel, Rgba bg);
  void paint_content(SidebarPanel& panel, Rgba bg);
  void paint_wrapped(SidebarPanel& panel, const std::string& text, Rgba color);
  void paint_tree(SidebarPanel& panel, Rgba bg);
  void paint_scrollbar(SidebarPanel& panel);

  int on_move(SidebarPanel& panel, float lx, float ly);
  int on_push(SidebarPanel& panel, float lx, float ly);
  int on_drag(SidebarPanel& panel, float lx, float ly);
  int on_release(SidebarPanel& panel);
  int handle(SidebarPanel& panel, int event);
};

void SidebarPanel::Impl::flatten(const std::vector<SidebarNode>& nodes, int depth,
                                 const std::set<std::string>& expanded) {
  for (const SidebarNode& node : nodes) {
    bool open = false;
    if (node.is_dir) open = expanded.find(node.path) != expanded.end();
    rows.push_back(RowRef{depth, &node, open});
    if (node.is_dir && open) flatten(node.children, depth + 1, expanded);
  }
}

void SidebarPanel::Impl::layout(const App& app, float width, float height) {
  w = width;
  h = height;
  const SidebarState& sb = app.sidebar;
  has_root = !sb.root.empty();
  show_refresh = has_root;
  // Right-aligned header buttons, 20 px wide each: × at w-24..w-4, refresh at w-46..w-26.
  close_rect = RectF{width - 24.0f, 0.0f, 20.0f, kHeaderH};
  refresh_rect = RectF{width - 46.0f, 0.0f, 20.0f, kHeaderH};
  title_rect = RectF{0.0f, 0.0f, std::max(0.0f, width - 48.0f), kHeaderH};
  open_rect = RectF{kOpenPadX, kOpenRowY, std::max(0.0f, width - 2.0f * kOpenPadX), kOpenRowH};
  content_top = kContentTop;
  view_h = std::max(0.0f, height - content_top);

  rows.clear();
  if (has_root && sb.error.empty()) flatten(sb.tree, 0, sb.expanded);
  total_h = float(rows.size()) * kRowH;
  max_scroll = std::max(0.0f, total_h - view_h);
  scroll = std::clamp(scroll, 0.0f, max_scroll);
  if (rows.empty() || hover_row >= int(rows.size())) hover_row = -1;

  show_scrollbar = max_scroll > 0.0f && view_h > 0.0f;
  if (show_scrollbar) {
    track_top = content_top + 4.0f;
    track_h = std::max(view_h - 8.0f, 1.0f);
    thumb_h = std::min(std::max(track_h * view_h / total_h, 24.0f), track_h);
    thumb_span = std::max(track_h - thumb_h, 1.0f);
    thumb_top = track_top + (scroll / max_scroll) * thumb_span;
  } else {
    track_top = track_h = thumb_top = thumb_h = thumb_span = 0.0f;
  }
}

int SidebarPanel::Impl::row_at(float lx, float ly) const {
  if (rows.empty() || ly < content_top || ly >= h) return -1;
  if (lx < 0.0f || lx >= w - 4.0f) return -1;
  if (show_scrollbar && lx >= w - 12.0f) return -1;
  float rel = ly - content_top + scroll;
  if (rel < 0.0f) return -1;
  int idx = int(std::floor(rel / kRowH));
  if (idx < 0 || idx >= int(rows.size())) return -1;
  return idx;
}

int SidebarPanel::Impl::button_at(float lx, float ly) const {
  if (open_rect.contains(lx, ly)) return 3;
  if (ly >= 0.0f && ly < kHeaderH) {
    if (close_rect.contains(lx, ly)) return 1;
    if (show_refresh && refresh_rect.contains(lx, ly)) return 2;
  }
  return 0;
}

bool SidebarPanel::Impl::title_hovered(float lx, float ly) const {
  return has_root && ly >= 0.0f && ly < kHeaderH && lx >= 0.0f && lx < title_rect.w;
}

void SidebarPanel::Impl::update_hover(float lx, float ly) {
  int b = button_at(lx, ly);
  int r = b == 0 ? row_at(lx, ly) : -1;
  hover_button = b;
  hover_row = r;
}

void SidebarPanel::Impl::enter_tip(SidebarPanel& panel, const std::string& key, const std::string& text,
                                   float ax, float ay, float aw, float ah) {
  if (key.empty() || text.empty()) {
    if (!tip_key.empty()) leave_tip(&panel);
    return;
  }
  if (key == tip_key) return;  // same target: let the tooltip timer run
  tip_key = key;
  tips.push_back(text);
  if (Fl_Tooltip::enter) {
    Fl_Tooltip::enter_area(&panel, panel.x() + int(std::lround(ax)), panel.y() + int(std::lround(ay)),
                           std::max(1, int(std::lround(aw))), std::max(0, int(std::lround(ah))),
                           tips.back().c_str());
  }
}

void SidebarPanel::Impl::leave_tip(Fl_Widget* widget) {
  tip_key.clear();
  if (Fl_Tooltip::exit) Fl_Tooltip::exit(widget);
}

// ----- painting -------------------------------------------------------------

void SidebarPanel::Impl::paint(SidebarPanel& panel) {
  const Theme& th = panel.app_.theme();
  const Rgba bg = th.chrome;
  gfx::set_origin(float(panel.x()), float(panel.y()));
  gfx::push_clip(0.0f, 0.0f, float(panel.w()), float(panel.h()));
  Rgba old_backing = gfx::backing();
  gfx::set_backing(bg);

  layout(panel.app_, float(panel.w()), float(panel.h()));

  gfx::fill_rect(0.0f, 0.0f, float(panel.w()), float(panel.h()), bg);
  if (panel.w() >= 2) gfx::fill_rect(float(panel.w() - 1), 0.0f, 1.0f, float(panel.h()), th.border);

  paint_header(panel, bg);
  paint_open_button(panel, bg);
  paint_content(panel, bg);
  paint_scrollbar(panel);

  gfx::set_backing(old_backing);
  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);
}

void SidebarPanel::Impl::paint_header(SidebarPanel& panel, Rgba bg) {
  const Theme& th = panel.app_.theme();
  const SidebarState& sb = panel.app_.sidebar;
  if (has_root) {
    std::string title = root_title(sb.root);
    float max_w = std::max(0.0f, title_rect.w - kHeaderPadLeft - 4.0f);
    std::string shown = ellipsize(title, max_w, FontFace::BodyBold, kTitlePx);
    if (!shown.empty()) {
      float baseline = line_baseline(kHeaderH * 0.5f, FontFace::BodyBold, kTitlePx);
      gfx::text(kHeaderPadLeft, baseline, shown, FontFace::BodyBold, kTitlePx, th.text);
    }
  }
  const Rgba hover_bg = blend(th.hover, bg, kHoverTint);
  // × closes the sidebar; it shows whether or not a folder is open.
  if (hover_button == 1) {
    gfx::fill_rounded(close_rect.x + 1.0f, close_rect.y + 4.0f, close_rect.w - 2.0f, close_rect.h - 8.0f,
                      3.0f, hover_bg);
  }
  {
    float xw = gfx::text_width(kTimes, FontFace::Body, kTimesPx);
    float bx = close_rect.x + (close_rect.w - xw) * 0.5f;
    float baseline = line_baseline(close_rect.y + close_rect.h * 0.5f, FontFace::Body, kTimesPx);
    gfx::text(bx, baseline, kTimes, FontFace::Body, kTimesPx, th.text);
  }
  // Refresh reads the folder again; only offered while a folder is shown.
  if (show_refresh) {
    if (hover_button == 2) {
      gfx::fill_rounded(refresh_rect.x + 1.0f, refresh_rect.y + 4.0f, refresh_rect.w - 2.0f,
                        refresh_rect.h - 8.0f, 3.0f, hover_bg);
    }
    draw_refresh_icon(refresh_rect.x + refresh_rect.w * 0.5f, refresh_rect.y + refresh_rect.h * 0.5f, th.text);
  }
}

void SidebarPanel::Impl::paint_open_button(SidebarPanel& panel, Rgba bg) {
  if (open_rect.w <= 0.0f || open_rect.h <= 0.0f) return;
  const Theme& th = panel.app_.theme();
  const Rgba fill = hover_button == 3 ? blend(th.hover, bg, kHoverTint) : blend(th.text, bg, kOpenFillTint);
  gfx::fill_rounded(open_rect, 4.0f, fill);
  gfx::stroke_rounded(open_rect.x, open_rect.y, open_rect.w, open_rect.h, 4.0f, th.border, 1.0f);
  std::string label = panel.app_.t(i18n::Msg::OpenFolder);
  const float max_w = std::max(0.0f, open_rect.w - 12.0f);
  label = ellipsize(label, max_w, FontFace::Body, kBodyPx);
  if (!label.empty()) {
    float tw = gfx::text_width(label, FontFace::Body, kBodyPx);
    float baseline = line_baseline(open_rect.y + open_rect.h * 0.5f, FontFace::Body, kBodyPx);
    gfx::text(open_rect.x + (open_rect.w - tw) * 0.5f, baseline, label, FontFace::Body, kBodyPx, th.text);
  }
}

void SidebarPanel::Impl::paint_content(SidebarPanel& panel, Rgba bg) {
  const SidebarState& sb = panel.app_.sidebar;
  if (!has_root) {
    paint_wrapped(panel, panel.app_.t(i18n::Msg::SidebarHint), panel.app_.theme().faint);
    return;
  }
  if (!sb.error.empty()) {
    paint_wrapped(panel, sb.error, panel.app_.theme().error);
    return;
  }
  paint_tree(panel, bg);
}

void SidebarPanel::Impl::paint_wrapped(SidebarPanel& panel, const std::string& text, Rgba color) {
  if (text.empty()) return;
  const float max_w = std::max(20.0f, w - 2.0f * kWrapPad - (show_scrollbar ? 8.0f : 0.0f));
  const std::vector<std::string> lines = wrap_text(text, max_w, FontFace::Body, kBodyPx);
  if (lines.empty()) return;
  const float asc = Fonts::inst().ascent(FontFace::Body, kBodyPx);
  gfx::push_clip(0.0f, content_top, w, std::max(0.0f, h - content_top));
  float top = content_top + kWrapPad;
  for (const std::string& line : lines) {
    if (top + asc >= h) break;
    gfx::text(kWrapPad, top + asc, line, FontFace::Body, kBodyPx, color);
    top += kWrapLineH;
  }
  gfx::pop_clip();
}

void SidebarPanel::Impl::paint_tree(SidebarPanel& panel, Rgba bg) {
  if (rows.empty()) return;
  const Theme& th = panel.app_.theme();
  const Rgba hover_bg = blend(th.hover, bg, kHoverTint);
  const float row_area_w = std::max(0.0f, w - 8.0f);
  gfx::push_clip(0.0f, content_top, w, std::max(0.0f, h - content_top));
  for (int i = 0; i < int(rows.size()); ++i) {
    const float top = content_top + float(i) * kRowH - scroll;
    if (top + kRowH <= content_top || top >= h) continue;
    const RowRef& row = rows[size_t(i)];
    const SidebarNode& node = *row.node;
    const float indent = float(row.depth) * kIndentStep + kPadLeft;
    if (i == hover_row && row_area_w > 0.0f) {
      gfx::fill_rounded(4.0f, top + 1.0f, row_area_w, kRowHoverH, 4.0f, hover_bg);
    }
    const float cy = top + kRowH * 0.5f;
    if (node.is_dir) draw_disclosure(indent, cy, row.open, th.faint);
    const float text_x = indent + kTextIndent;
    const float max_w = w - text_x - kRowRightPad;
    if (max_w <= 4.0f) continue;
    const std::string shown = ellipsize(node.name, max_w, FontFace::Body, kBodyPx);
    if (shown.empty()) continue;
    const float baseline = line_baseline(cy, FontFace::Body, kBodyPx);
    gfx::text(text_x, baseline, shown, FontFace::Body, kBodyPx, th.text);
  }
  gfx::pop_clip();
}

void SidebarPanel::Impl::paint_scrollbar(SidebarPanel& panel) {
  if (!show_scrollbar) return;
  const Theme& th = panel.app_.theme();
  const float sx = w - 8.0f;
  gfx::fill_rounded(sx, track_top, 4.0f, track_h, 2.0f, th.hover_overlay(0x12));
  gfx::fill_rounded(sx, thumb_top, 4.0f, thumb_h, 2.0f, th.scrollbar);
}

// ----- events ---------------------------------------------------------------

int SidebarPanel::Impl::on_move(SidebarPanel& panel, float lx, float ly) {
  const int old_button = hover_button;
  const int old_row = hover_row;
  update_hover(lx, ly);
  if (hover_button != old_button || hover_row != old_row) panel.redraw();

  // Tooltip: button hints, the full root path over the title, the node path
  // over a row (the path is the stable key as well as the shown text).
  std::string key, text;
  float ax = 0.0f, ay = 0.0f, aw = 0.0f, ah = 0.0f;
  if (hover_button == 1) {
    key = "close";
    text = panel.app_.t(i18n::Msg::Close);
    ax = close_rect.x; ay = close_rect.y; aw = close_rect.w; ah = close_rect.h;
  } else if (hover_button == 2) {
    key = "refresh";
    text = panel.app_.t(i18n::Msg::Refresh);
    ax = refresh_rect.x; ay = refresh_rect.y; aw = refresh_rect.w; ah = refresh_rect.h;
  } else if (hover_button == 0 && hover_row >= 0 && hover_row < int(rows.size())) {
    const SidebarNode& node = *rows[size_t(hover_row)].node;
    key = "row:";
    key += node.path;
    text = node.path;
    ax = 4.0f;
    ay = content_top + float(hover_row) * kRowH - scroll;
    aw = std::max(4.0f, w - 8.0f);
    ah = kRowH;
  } else if (hover_button == 0 && title_hovered(lx, ly)) {
    key = "title";
    text = panel.app_.sidebar.root;
    ax = 0.0f; ay = 0.0f; aw = title_rect.w; ah = kHeaderH;
  }
  enter_tip(panel, key, text, ax, ay, aw, ah);
  return 1;
}

int SidebarPanel::Impl::on_push(SidebarPanel& panel, float lx, float ly) {
  App& app = panel.app_;
  leave_tip(&panel);

  // The right edge is a resize handle.
  if (w > 0.0f && lx >= w - kResizeZone && lx <= w) {
    resizing = true;
    return 1;
  }
  const int b = button_at(lx, ly);
  hover_button = b;
  if (b == 3) {
    app.open_folder_dialog();
    return 1;
  }
  if (b == 1) {
    app.set_sidebar_open(false);
    return 1;
  }
  if (b == 2) {
    panel.refresh();
    return 1;
  }
  // Scrollbar: grab the thumb, or centre it on a click along the track.
  if (show_scrollbar && lx >= w - 12.0f && lx <= w && ly >= track_top && ly <= track_top + track_h) {
    const bool on_thumb = ly >= thumb_top && ly <= thumb_top + thumb_h;
    dragging_thumb = true;
    thumb_grab = on_thumb ? (ly - thumb_top) : (thumb_h * 0.5f);
    if (!on_thumb) {
      const float top = std::clamp(ly - thumb_grab, track_top, track_top + thumb_span);
      scroll = ((top - track_top) / thumb_span) * max_scroll;
      panel.redraw();
    }
    return 1;
  }
  const int row = row_at(lx, ly);
  hover_row = row;
  if (row < 0) return 0;
  const SidebarNode& node = *rows[size_t(row)].node;
  if (node.is_dir) {
    std::set<std::string>& expanded = app.sidebar.expanded;
    auto it = expanded.find(node.path);
    if (it == expanded.end()) expanded.insert(node.path);
    else expanded.erase(it);
    panel.redraw();
  } else {
    std::string path = node.path;  // open_path may rebuild the window
    app.open_path(path);
  }
  return 1;
}

int SidebarPanel::Impl::on_drag(SidebarPanel& panel, float lx, float ly) {
  App& app = panel.app_;
  if (resizing) {
    // lx is event_x() - x(): the width the panel would have if the edge followed the pointer.
    float limit = kSidebarMax;
    if (Fl_Window* win = panel.window()) limit = std::min(limit, float(win->w()) - kWindowReserve);
    if (limit < kSidebarMin) limit = kSidebarMin;
    float nw = std::clamp(lx, kSidebarMin, limit);
    nw = std::floor(nw + 0.5f);
    if (app.config.window.sidebar_width != nw) {
      app.config.window.sidebar_width = nw;
      app.layout_window();
    }
    return 1;
  }
  if (dragging_thumb && show_scrollbar) {
    const float top = std::clamp(ly - thumb_grab, track_top, track_top + thumb_span);
    scroll = ((top - track_top) / thumb_span) * max_scroll;
    panel.redraw();
    return 1;
  }
  return 0;
}

int SidebarPanel::Impl::on_release(SidebarPanel& panel) {
  (void)panel;
  if (resizing) {
    resizing = false;
    return 1;
  }
  if (dragging_thumb) {
    dragging_thumb = false;
    return 1;
  }
  return 0;
}

int SidebarPanel::Impl::handle(SidebarPanel& panel, int event) {
  const float lx = float(Fl::event_x() - panel.x());
  const float ly = float(Fl::event_y() - panel.y());
  switch (event) {
    case FL_ENTER:
      return 1;
    case FL_LEAVE:
      hover_row = -1;
      hover_button = 0;
      leave_tip(&panel);
      panel.redraw();
      return 1;
    case FL_HIDE:
      hover_row = -1;
      hover_button = 0;
      resizing = false;
      dragging_thumb = false;
      leave_tip(&panel);
      return panel.Fl_Widget::handle(event);
    case FL_MOVE:
      layout(panel.app_, float(panel.w()), float(panel.h()));
      return on_move(panel, lx, ly);
    case FL_PUSH:
      if (Fl::event_button() != FL_LEFT_MOUSE) return 0;
      layout(panel.app_, float(panel.w()), float(panel.h()));
      return on_push(panel, lx, ly);
    case FL_DRAG:
      layout(panel.app_, float(panel.w()), float(panel.h()));
      return on_drag(panel, lx, ly);
    case FL_RELEASE:
      return on_release(panel);
    case FL_MOUSEWHEEL: {
      layout(panel.app_, float(panel.w()), float(panel.h()));
      const int dy = Fl::event_dy();
      if (dy != 0 && max_scroll > 0.0f) {
        // Positive event_dy scrolls down, as in EditorCanvas.
        scroll = std::clamp(scroll + float(dy) * kRowH * kWheelRows, 0.0f, max_scroll);
        hover_row = -1;
        hover_button = 0;
        leave_tip(&panel);
        panel.redraw();
      }
      return 1;
    }
    default:
      break;
  }
  return panel.Fl_Widget::handle(event);
}

// ---------------------------------------------------------------------------
SidebarPanel::SidebarPanel(App& app)
    : Fl_Widget(0, 0,
                int(std::lround(std::clamp(app.config.window.sidebar_width, kSidebarMin, kSidebarMax))), 120),
      app_(app),
      impl_(std::make_unique<Impl>()) {
  box(FL_NO_BOX);
  clear_visible_focus();
}

SidebarPanel::~SidebarPanel() {
  if (Fl_Tooltip::exit) Fl_Tooltip::exit(this);
}

void SidebarPanel::set_root(const std::string& path) {
  app_.sidebar.root = path;
  app_.sidebar.expanded.clear();
  impl_->scroll = 0.0f;
  impl_->hover_row = -1;
  impl_->hover_button = 0;
  impl_->resizing = false;
  impl_->dragging_thumb = false;
  impl_->leave_tip(this);
  refresh();
}

void SidebarPanel::refresh() {
  SidebarState& sb = app_.sidebar;
  if (sb.root.empty()) {
    sb.tree.clear();
    sb.error.clear();
  } else {
    std::vector<SidebarNode> tree;
    std::string error;
    if (read_tree(sb.root, 0, tree, &error)) {
      sb.tree = std::move(tree);
      sb.error.clear();
    } else {
      sb.tree.clear();
      sb.error = error;
    }
  }
  impl_->rows.clear();
  impl_->hover_row = -1;
  impl_->hover_button = 0;
  impl_->resizing = false;
  impl_->dragging_thumb = false;
  impl_->leave_tip(this);
  redraw();
}

void SidebarPanel::draw() { impl_->paint(*this); }

int SidebarPanel::handle(int event) { return impl_->handle(*this, event); }

}  // namespace macabea::app
