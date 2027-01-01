// Tests for the line breaker in src/app/layout.cpp, in particular the fix for
// Chinese punctuation sitting between two inline math objects ("文字 $a$，$b$ 文字").
#include "test_util.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "app/config.h"
#include "app/doc.h"
#include "app/fonts.h"
#include "app/layout.h"
#include "app/style.h"
#include "app/theme.h"
#include "core/inline.h"
#include "core/model.h"

using namespace macabea;
using namespace macabea::app;

namespace {

struct MockObjects : Objects {
  float w = 20.0f, h = 18.0f;
  int measured = 0;
  Fit measure(const ObjKind&, std::string_view, float, float, const Style&) override {
    ++measured;
    return Fit::sized_box(w, h, h * 0.75f);
  }
  void paint(PaintCtx&, RectF, const ObjKind&, std::string_view, float, const Style&) override {}
};

void punctuation_sets() {
  T_TRUE(is_no_line_start(U'，'));
  T_TRUE(is_no_line_start(U'。'));
  T_TRUE(is_no_line_start(U'、'));
  T_TRUE(is_no_line_start(U'；'));
  T_TRUE(is_no_line_start(U'：'));
  T_TRUE(is_no_line_start(U'！'));
  T_TRUE(is_no_line_start(U'？'));
  T_TRUE(is_no_line_start(U'）'));
  T_TRUE(is_no_line_start(U'》'));
  T_TRUE(is_no_line_start(U'”'));
  T_FALSE(is_no_line_start(U'（'));
  T_FALSE(is_no_line_start(U'中'));

  // Fullwidth Chinese marks are not in AFTER_SPACE (only marks written after a
  // space, e.g. French ? ; : »). They are handled by the object/atomic break
  // rules instead.
  T_FALSE(is_after_space(U'，'));
  T_FALSE(is_after_space(U'。'));
  T_TRUE(is_after_space(U')'));
  T_TRUE(is_after_space(U'.'));
  T_FALSE(is_after_space(U'（'));
  T_FALSE(is_after_space(U'中'));

  T_TRUE(is_no_line_end(U'（'));
  T_TRUE(is_no_line_end(U'《'));
  T_TRUE(is_no_line_end(U'“'));
  T_FALSE(is_no_line_end(U'，'));
  T_FALSE(is_no_line_end(U'中'));

  T_TRUE(is_before_space(U'（'));
  T_TRUE(is_before_space(U'《'));
  T_FALSE(is_before_space(U'，'));
}

struct LaidRow {
  Document doc;
  RowLayout row;
  std::shared_ptr<MockObjects> objects;
  std::shared_ptr<const core::InlineDoc> inline_doc;
};

// Lays the first text element of a freshly parsed Markdown document out at the
// given width.
LaidRow layout_first_row(const std::string& text, core::DocLang lang, float width, Style& style,
                         std::shared_ptr<MockObjects> objects) {
  LaidRow out;
  out.doc = Document::from_text("", lang, text);
  out.objects = std::move(objects);
  core::Structure& st = out.doc.structure;
  size_t top = SIZE_MAX, el = SIZE_MAX;
  for (size_t t = 0; t < st.tops.size() && top == SIZE_MAX; ++t) {
    for (size_t e = 0; e < st.tops[t].elements.size(); ++e) {
      if (st.tops[t].elements[e].text_el()) {
        top = t;
        el = e;
        break;
      }
    }
  }
  T_TRUE(top != SIZE_MAX);
  if (top == SIZE_MAX) return out;
  LayoutCtx ctx(&style, width, 0, 0, {}, out.objects.get());
  out.row = ctx.text_row(out.doc.buffer, st, out.doc.inline_cache, top, el, false);
  return out;
}

void math_punctuation_break() {
  Style style = Style::create(Config::Editor{}, Theme::preset(ThemeKind::Light));
  auto objects = std::make_shared<MockObjects>();
  const std::string text = "文字 $a$，$b$ 文字";
  const float body_px = float(std::max(1, (int)std::lround(style.body_size)));
  const float prefix = Fonts::inst().width("文字 ", FontFace::Body, body_px);
  const float punct = Fonts::inst().width("，", FontFace::Body, body_px);
  T_TRUE(prefix > 0.0f);

  // Wide enough for "文字 $a$，" but not for the following $b$.
  const float width = prefix + objects->w + punct + 4.0f;
  LaidRow laid = layout_first_row(text, core::DocLang::Markdown, width, style, objects);
  const RowLayout& row = laid.row;
  T_EQ(objects->measured, 2);
  T_EQ(row.objects.size(), size_t(2));
  if (row.objects.size() != 2 || row.lines.size() < 2) {
    std::printf("  debug: lines=%zu objects=%zu width=%.1f prefix=%.1f punct=%.1f\n", row.lines.size(),
                row.objects.size(), width, prefix, punct);
    return;
  }
  const ObjectRun& a = row.objects[0];
  const ObjectRun& b = row.objects[1];
  // $a$ and its trailing full-width comma stay together on the first line; $b$
  // moves to the second line; the comma is never left at the start of a line.
  T_EQ(row.char_pos(a.job_char).line, size_t(0));
  T_EQ(row.char_pos(b.job_char).line, size_t(1));
  T_EQ(b.job_char, a.job_char + 3);
  T_EQ(row.lines[0].char_end, b.job_char);
  T_EQ(row.lines[1].char_start, b.job_char);
  // The byte offsets of "，" (3 bytes) map to its one char slot after the two
  // chars the object placeholder occupies.
  T_EQ(row.doc_to_char(a.doc_start + 3), a.job_char + 2);
  T_EQ(row.doc_to_char(a.doc_start + 6), a.job_char + 3);

  // Sweep widths: a full-width comma must never begin a visual line and must
  // stay on the same line as the formula before it.
  for (float w = 45.0f; w <= 400.0f; w += 3.0f) {
    LaidRow sweep = layout_first_row(text, core::DocLang::Markdown, w, style, objects);
    const RowLayout& r = sweep.row;
    if (r.objects.size() != 2) continue;
    const size_t comma_char = r.objects[1].job_char - 1;
    for (size_t li = 0; li < r.lines.size(); ++li) {
      if (r.lines[li].char_start == comma_char) {
        std::printf("  debug: comma starts a line at width=%.1f line=%zu\n", w, li);
        T_TRUE(false);
      }
    }
    const size_t line_a = r.char_pos(r.objects[0].job_char).line;
    const size_t line_comma = r.char_pos(comma_char).line;
    if (line_a != line_comma) {
      std::printf("  debug: comma split from $a$ at width=%.1f\n", w);
      T_TRUE(false);
    }
  }
}

void cjk_punctuation_never_starts_a_line() {
  Style style = Style::create(Config::Editor{}, Theme::preset(ThemeKind::Light));
  auto objects = std::make_shared<MockObjects>();
  const std::string text = "中文中文，中文。中文中文、中文；中文：中文中文";
  Document probe = Document::from_text("", core::DocLang::Markdown, text);
  // Just make sure the document parses into at least one text element.
  bool found = false;
  for (auto& top : probe.structure.tops) {
    for (auto& el : top.elements) {
      if (el.text_el()) found = true;
    }
  }
  T_TRUE(found);
  for (float w = 50.0f; w <= 360.0f; w += 2.0f) {
    LaidRow laid = layout_first_row(text, core::DocLang::Markdown, w, style, objects);
    const RowLayout& r = laid.row;
    T_TRUE(r.lines.size() >= 2);
    for (size_t li = 0; li < r.lines.size(); ++li) {
      const LaidLine& L = r.lines[li];
      if (L.runs.empty()) continue;
      const std::string& first = L.runs.front().text;
      if (first.empty()) continue;
      size_t pos = 0;
      char32_t cp = 0;
      core::utf8_decode(first, pos, cp);
      bool bad = is_no_line_start(cp);
      if (bad) {
        std::printf("  debug: line %zu starts with U+%04X at width=%.1f\n", li, (unsigned)cp, w);
      }
      T_FALSE(bad);
    }
  }
}

void ordinary_latin_wraps_at_spaces() {
  Style style = Style::create(Config::Editor{}, Theme::preset(ThemeKind::Light));
  auto objects = std::make_shared<MockObjects>();
  const std::string text = "alpha beta gamma delta epsilon zeta eta theta iota kappa";
  const float word_w = Fonts::inst().width("alpha beta ", FontFace::Body, float(style.body_size));
  LaidRow laid = layout_first_row(text, core::DocLang::Markdown, word_w * 1.4f, style, objects);
  const RowLayout& r = laid.row;
  T_TRUE(r.lines.size() >= 2);
  for (size_t li = 0; li < r.lines.size(); ++li) {
    if (r.lines[li].runs.empty()) continue;
    const std::string& first = r.lines[li].runs.front().text;
    T_TRUE(!first.empty());
    if (!first.empty()) T_TRUE(first[0] != ' ');
  }
}

void run_layout_tests() {
  Fonts::inst().configure("", "", "");
  punctuation_sets();
  math_punctuation_break();
  cjk_punctuation_never_starts_a_line();
  ordinary_latin_wraps_at_spaces();
}

}  // namespace

int main() {
  run_layout_tests();
  std::printf("layout tests: %d checks, %d failures\n", testutil::g_checks, testutil::g_failures);
  return testutil::g_failures == 0 ? 0 : 1;
}
