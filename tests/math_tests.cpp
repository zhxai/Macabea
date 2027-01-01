#include "math/math.h"
#include "math/render.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "test_util.h"

using namespace macabea::math;

static void test_precheck() {
  T_EQ(bool(precheck("x", false).has_value()), false);
  T_EQ(bool(precheck("  \n\t ", false).has_value()), true);
  T_EQ(int(precheck("  \n\t ", false).value()), int(MathError::Empty));
  T_TRUE(precheck("\\frac{a}{b}", false) == std::nullopt);
  T_TRUE(precheck("\\left(\\frac{1}{2}\\middle|y\\right.", false) == std::nullopt);
  T_TRUE(precheck("\\begin{aligned}a &= b \\\\ \\end{aligned}", false) == std::nullopt);
  T_TRUE(precheck("\\text{50\\% of \\{x\\}} % comment { not counted", false) == std::nullopt);
  T_TRUE(precheck("\\verb|% { \\| \\verb*!{x}!", false) == std::nullopt);
  T_TRUE(precheck("a}b", false) != std::nullopt);
  T_EQ(int(precheck("a}b", false).value()), int(MathError::Unbalanced));
  T_EQ(int(precheck("\\frac{a}{b", false).value()), int(MathError::Unbalanced));
  T_EQ(int(precheck("\\begin{matrix}a\\end{pmatrix}", false).value()), int(MathError::Unbalanced));
  T_EQ(int(precheck("\\left(a", false).value()), int(MathError::Unbalanced));
  T_EQ(int(precheck("{\\left(a}\\right)", false).value()), int(MathError::Unbalanced));
  T_EQ(int(precheck("a\x01b", false).value()), int(MathError::Invalid));
  T_EQ(int(precheck(std::string(MAX_INLINE + 1, 'x'), false).value()), int(MathError::TooLong));
  T_TRUE(precheck(std::string(MAX_INLINE + 1, 'x'), true) == std::nullopt);
  std::string deep(MAX_DEPTH + 1, '{');
  deep += std::string(MAX_DEPTH + 1, '}');
  T_EQ(int(precheck(deep, false).value()), int(MathError::TooDeep));
  std::string many;
  for (size_t i = 0; i < MAX_COMMANDS + 1; ++i) many += "\\,";
  T_EQ(int(precheck(many, false).value()), int(MathError::TooComplex));
  T_TRUE(precheck("\\{ \\} % {", false) == std::nullopt);
}

static void test_compat() {
  T_TRUE(brace_labels("\\overbrace{abc}^{n}", true) == std::nullopt);
  T_TRUE(brace_labels("\\underbrace{abc}_{n}", false) == std::nullopt);
  T_TRUE(brace_labels("\\overbrace{abc}", true) == std::nullopt);
  T_TRUE(brace_labels("\\text{an overbrace, not a command}", true) == std::nullopt);
  auto a = brace_labels("\\overbrace{abc}_{n}", true);
  T_TRUE(a.has_value());
  T_EQ(*a, "\\overset{\\displaystyle \\overbrace{\\phantom{\\smash{abc}}}}{\\overset{n}{abc}}");
  auto b = brace_labels("\\underbrace{a+b}^{\\text{sum}}", false);
  T_TRUE(b.has_value());
  T_EQ(*b, "\\underset{\\textstyle \\underbrace{\\phantom{\\smash{a+b}}}}{\\underset{\\text{sum}}{a+b}}");
}

static void test_typeset() {
  auto r = typeset("\\frac{a}{b} + \\sqrt{x^2 + y^2} = \\sum_{i=0}^{n} \\binom{n}{i}", true);
  T_TRUE(r.ok());
  if (!r.ok()) { printf("typeset error: %s\n", error_text(r.error.value()).c_str()); return; }
  const Formula& f = *r.formula;
  T_TRUE(f.width > 1.0f && f.width < 20.0f);
  T_TRUE(f.height > 0.3f && f.depth > 0.1f);
  T_TRUE(f.items.size() > 3);
  T_TRUE(!f.latex.empty());
  bool has_glyph = false, has_line = false;
  for (const auto& it : f.items) {
    if (it.kind == ItemKind::Glyph) has_glyph = true;
    if (it.kind == ItemKind::Line) has_line = true;
    if (it.has_color) { T_TRUE(false); }
  }
  T_TRUE(has_glyph);
  T_TRUE(has_line);

  auto g = typeset("x", false);
  T_TRUE(g.ok());
  T_TRUE(!g.formula->items.empty());

  auto red = typeset("\\color{red}{x}", false);
  T_TRUE(red.ok());
  bool red_seen = false;
  for (const auto& it : red.formula->items) if (it.has_color) { red_seen = true; }
  T_TRUE(red_seen);

  int paths = 0;
  for (const char* latex : {"\\overbrace{a+b+c}^{n}", "\\underbrace{a+b}_{n}", "\\cancel{x^2}",
                            "\\xrightarrow{f}", "\\left\\langle\\frac{a}{b}\\right\\rangle",
                            "\\sqrt{\\frac{a}{b}}"}) {
    auto p = typeset(latex, true);
    T_TRUE(p.ok());
    if (p.ok()) for (const auto& it : p.formula->items) if (it.kind == ItemKind::Path) paths++;
  }
  T_TRUE(paths >= 1);

  auto cjk = typeset("\\text{中}", false);
  T_TRUE(cjk.ok());
  bool text_seen = false;
  if (cjk.ok()) for (const auto& it : cjk.formula->items) if (it.kind == ItemKind::Text && it.code == 0x4E2D) text_seen = true;
  T_TRUE(text_seen);

  auto bad = typeset("a}b", false);
  T_TRUE(bad.failed());
  T_EQ(int(bad.error->kind), int(MathError::Unbalanced));
}

static void test_formula_px() {
  auto r = typeset("\\frac{a}{b}+\\frac{c}{d}", true);
  T_TRUE(r.ok());
  if (!r.ok()) return;
  const Formula& f = *r.formula;
  Px natural = formula_px(f, 16.0f, 1.0f, std::nullopt);
  T_TRUE(std::fabs(natural.width - f.width * 16.0f) < 0.01f);
  Px fit = formula_px(f, 16.0f, 1.0f, natural.width / 2.0f);
  T_TRUE(std::fabs(fit.width - natural.width / 2.0f) < 0.01f);
  T_TRUE(std::fabs(fit.em - 8.0f) < 0.01f);
  Px floor_px = formula_px(f, 16.0f, 1.0f, 1.0f);
  T_TRUE(std::fabs(floor_px.em - 16.0f * MIN_FIT) < 0.01f);
  Px hidpi = formula_px(f, 16.0f, 2.0f, std::nullopt);
  T_TRUE(std::fabs(hidpi.width - natural.width * 2.0f) < 0.05f);
}

static void test_engine() {
  MathEngine engine(2);
  std::atomic<int> wakes{0};
  engine.set_waker([&] { wakes.fetch_add(1); });
  Lookup l = engine.get("\\frac{1}{2}", true);
  T_TRUE(l.pending());  // first lookup queues the job
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    l = engine.get("\\frac{1}{2}", true);
    if (!l.pending()) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  T_TRUE(l.ready());
  if (!l.ready()) { printf("engine failed: %s\n", l.error ? error_text(*l.error).c_str() : "pending"); return; }
  T_TRUE(l.formula->items.size() > 0);
  Lookup bad = engine.get("a}b", false);
  T_TRUE(bad.failed());
  T_EQ(int(bad.error->kind), int(MathError::Unbalanced));
  TypesetResult blocking = engine.typeset_blocking("x^2", false);
  T_TRUE(blocking.ok());
  EngineStats st = engine.stats();
  T_TRUE(st.cached >= 3);
  T_TRUE(st.bytes > 0);
  T_TRUE(st.workers >= 1);
  T_TRUE(wakes.load() >= 1);
}

static void test_raster() {
  auto r = typeset("x^2 + \\frac{1}{2} + \\sqrt{y}", true);
  T_TRUE(r.ok());
  if (!r.ok()) return;
  auto img = rasterize_formula(*r.formula, 48.0f, Color32::opaque(255, 255, 255), 1.0f);
  T_TRUE(img != nullptr);
  if (!img) return;
  T_TRUE(img->width > 100 && img->height > 60);
  size_t opaque = 0;
  for (size_t i = 0; i < img->bgra.size(); i += 4) {
    if (img->bgra[i + 3] > 0) opaque++;
    T_TRUE(img->bgra[i] <= img->bgra[i + 3] + 1);
  }
  T_TRUE(opaque > 500);
  printf("raster %dx%d origin=(%d,%d) opaque=%zu\n", img->width, img->height, img->origin_x, img->origin_y, opaque);

  auto red = typeset("\\color{red}{x}", false);
  T_TRUE(red.ok());
  if (red.ok()) {
    auto ri = rasterize_formula(*red.formula, 64.0f, Color32::opaque(0, 0, 255), 1.0f);
    T_TRUE(ri != nullptr);
    size_t reds = 0, blues = 0;
    if (ri) {
      for (size_t i = 0; i < ri->bgra.size(); i += 4) {
        if (ri->bgra[i + 2] > 100 && ri->bgra[i] < 50) reds++;
        if (ri->bgra[i] > 100 && ri->bgra[i + 2] < 50) blues++;
      }
    }
    T_TRUE(reds > 20);
    T_EQ(blues, size_t(0));
  }

  FormulaRenderer renderer;
  const RasterImage* c1 = renderer.image(r.formula, 48.0f, Color32::opaque(255, 255, 255), 1.0f);
  T_TRUE(c1 != nullptr);
  const RasterImage* c2 = renderer.image(r.formula, 48.0f, Color32::opaque(255, 255, 255), 1.0f);
  T_TRUE(c1 == c2);
  T_EQ(renderer.cache_entries(), size_t(1));
  const RasterImage* other = renderer.image(r.formula, 48.0f, Color32::opaque(255, 0, 0), 1.0f);
  T_TRUE(other != nullptr && other != c1);
  T_EQ(renderer.cache_entries(), size_t(2));
}

int main() {
  test_precheck();
  test_compat();
  test_typeset();
  test_formula_px();
  test_engine();
  test_raster();
  std::printf("math tests: %d checks, %d failures\n", testutil::g_checks, testutil::g_failures);
  return testutil::g_failures ? 1 : 0;
}
