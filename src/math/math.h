#pragma once
// Formula typesetting for Macabea.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace macabea::math {

enum class MathError {
  Empty,
  TooLong,
  Unbalanced,
  TooDeep,
  TooComplex,
  Invalid,
  Parse,
  Limit,
  Timeout,
  Internal,
};

struct MathErrorInfo {
  MathError kind = MathError::Internal;
  std::string detail;  // Parse message

  bool operator==(const MathErrorInfo&) const = default;
};

const char* error_kind_text(MathError kind);
std::string error_text(const MathErrorInfo& e);
inline MathErrorInfo make_error(MathError kind) { return MathErrorInfo{kind, {}}; }

// The KaTeX fonts RaTeX addresses by name, in the order used by Item::Glyph.
inline constexpr std::array<std::string_view, 19> FONTS = {
    "AMS-Regular",        "Caligraphic-Regular", "Fraktur-Regular",
    "Fraktur-Bold",       "Main-Bold",           "Main-BoldItalic",
    "Main-Italic",        "Main-Regular",        "Math-BoldItalic",
    "Math-Italic",        "SansSerif-Bold",      "SansSerif-Italic",
    "SansSerif-Regular",  "Script-Regular",      "Size1-Regular",
    "Size2-Regular",      "Size3-Regular",       "Size4-Regular",
    "Typewriter-Regular",
};

inline constexpr std::array<std::string_view, 19> FONT_FILES = {
    "KaTeX_AMS-Regular.ttf",        "KaTeX_Caligraphic-Regular.ttf",
    "KaTeX_Fraktur-Regular.ttf",    "KaTeX_Fraktur-Bold.ttf",
    "KaTeX_Main-Bold.ttf",          "KaTeX_Main-BoldItalic.ttf",
    "KaTeX_Main-Italic.ttf",        "KaTeX_Main-Regular.ttf",
    "KaTeX_Math-BoldItalic.ttf",    "KaTeX_Math-Italic.ttf",
    "KaTeX_SansSerif-Bold.ttf",     "KaTeX_SansSerif-Italic.ttf",
    "KaTeX_SansSerif-Regular.ttf",  "KaTeX_Script-Regular.ttf",
    "KaTeX_Size1-Regular.ttf",      "KaTeX_Size2-Regular.ttf",
    "KaTeX_Size3-Regular.ttf",      "KaTeX_Size4-Regular.ttf",
    "KaTeX_Typewriter-Regular.ttf",
};

std::optional<uint8_t> font_index(std::string_view name);

// Straight or premultiplied 8-bit colour, matching epaint::Color32 field order.
struct Color32 {
  uint8_t r = 0, g = 0, b = 0, a = 255;
  bool operator==(const Color32&) const = default;
  uint32_t packed() const {
    return (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | uint32_t(a);
  }
  static Color32 opaque(uint8_t r, uint8_t g, uint8_t b) { return Color32{r, g, b, 255}; }
};

enum class PathCmdKind : uint8_t { Move, Line, Quad, Cubic, Close };

struct PathCmd {
  PathCmdKind kind = PathCmdKind::Close;
  float v[6] = {0, 0, 0, 0, 0, 0};
  bool operator==(const PathCmd&) const = default;
};

enum class ItemKind : uint8_t { Glyph, Line, Rect, Path, Text };

// A drawing item in em units; origin is the top-left of the formula box,
// y grows downwards and the baseline is at y = height.
struct Item {
  ItemKind kind = ItemKind::Rect;
  float x = 0, y = 0;
  float w = 0, h = 0;  // Line: w = width, h = thickness; Rect: w/h
  float scale = 1;     // Glyph / Text
  bool dashed = false;
  bool fill = true;
  uint8_t font = 0;
  uint32_t code = 0;   // Glyph / Text code point
  bool has_color = false;
  Color32 color{};     // premultiplied when has_color
  std::vector<PathCmd> cmds;
};

struct Formula {
  std::string latex;
  bool display = false;
  std::vector<Item> items;
  float width = 0;
  float height = 0;  // ascent
  float depth = 0;   // descent
  size_t bytes = 0;

  float box_height() const { return height + depth; }
};

using FormulaPtr = std::shared_ptr<const Formula>;

struct TypesetResult {
  FormulaPtr formula;
  std::optional<MathErrorInfo> error;
  bool ok() const { return formula != nullptr; }
  bool failed() const { return !formula && error.has_value(); }
};

constexpr size_t MAX_INLINE = 4096;
constexpr size_t MAX_DISPLAY = 16384;
constexpr size_t MAX_DEPTH = 32;
constexpr size_t MAX_COMMANDS = 2000;
constexpr float MIN_FIT = 0.4f;

// O(n) checks run on the UI thread before queuing a formula.
std::optional<MathError> precheck(std::string_view latex, bool display);

// Rewrites far-side labels of \overbrace / \underbrace for RaTeX 0.1.16.
std::optional<std::string> brace_labels(std::string_view latex, bool display);

// Parse and lay out LaTeX (calls the vendored ratex_ffi.dll). Thread safe.
TypesetResult typeset(std::string_view latex, bool display);

// Device-pixel geometry of a formula at a given em size.
struct Px {
  float width = 0;
  float ascent = 0;
  float descent = 0;
  float em = 0;  // device pixels per em after any fit-to-width shrink
  float height() const { return ascent + descent; }
};

Px formula_px(const Formula& formula, float font_px, float ppp, std::optional<float> max_width_px);

// ---------------------------------------------------------------------------
// Background typesetting pool + LRU cache.

enum class StatusKind { Ready, Failed, Pending };

struct Lookup {
  StatusKind kind = StatusKind::Pending;
  FormulaPtr formula;
  std::shared_ptr<MathErrorInfo> error;
  bool ready() const { return kind == StatusKind::Ready; }
  bool failed() const { return kind == StatusKind::Failed; }
  bool pending() const { return kind == StatusKind::Pending; }
};

struct EngineStats {
  size_t cached = 0;
  size_t bytes = 0;
  size_t queued = 0;
  size_t in_flight = 0;
  uint32_t workers = 0;
  uint32_t abandoned = 0;
  uint64_t timed_out = 0;
};

class MathEngine {
 public:
  explicit MathEngine(int workers = 2);
  ~MathEngine();
  MathEngine(const MathEngine&) = delete;
  MathEngine& operator=(const MathEngine&) = delete;

  void set_waker(std::function<void()> waker);
  // Look a formula up, queueing it for typesetting on a miss.
  Lookup get(const std::string& latex, bool display);
  // Look a formula up without queueing anything.
  std::optional<Lookup> peek(const std::string& latex, bool display);
  // Typeset in the calling thread (bypasses the queue).
  TypesetResult typeset_blocking(const std::string& latex, bool display);
  EngineStats stats() const;
  // Forget cached formulas and drop queued work (kept while open documents
  // may still need them; cleared when a document is closed).
  void clear_cache();
  // Drop queued work and wait for workers (destructor calls this).
  void shutdown();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace macabea::math
