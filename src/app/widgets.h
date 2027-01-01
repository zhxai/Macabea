// Everything the editor needs to show formulas, images and highlighted code:
// one Widgets serves one window.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "app/images.h"
#include "app/layout.h"
#include "app/theme.h"
#include "highlight/highlight.h"
#include "math/math.h"
#include "math/render.h"

namespace macabea::app {

class Widgets : public Objects, public CodeHighlight {
 public:
  Widgets();
  ~Widgets() override;
  Widgets(const Widgets&) = delete;
  Widgets& operator=(const Widgets&) = delete;

  // Another document is shown: images of the old one are not needed.
  void set_document(const std::string& doc_path);
  // A document was closed: release the caches (formulas, rendered images,
  // glyph bitmaps, highlighted blocks, images) it left behind.
  void clear_caches();
  // Called (possibly from a worker thread) when formulas finished typesetting.
  void set_redraw_callback(std::function<void()> cb);
  // Take in whatever background work finished. Call once per frame.
  void begin_frame();

  math::MathEngine& engine() { return engine_; }

  // ----- Objects ---------------------------------------------------------
  Fit measure(const ObjKind& kind, std::string_view source, float width, float scale,
              const Style& style) override;
  void paint(PaintCtx& ctx, RectF rect, const ObjKind& kind, std::string_view source, float scale,
             const Style& style) override;
  uint64_t generation() const override;
  bool is_failure_script(std::string_view) const override { return false; }

  // ----- CodeHighlight ---------------------------------------------------
  std::shared_ptr<const std::vector<std::vector<highlight::Span>>> block(
      const std::string& lang, const std::vector<std::string>& lines) override;
  void clear_code_cache();
  size_t code_cache_bytes() const { return code_bytes_; }

 private:
  struct Premul {
    const ImageData* ptr = nullptr;
    int w = 0, h = 0;
    std::vector<uint8_t> bgra;
  };
  struct CodeEntry {
    uint64_t key = 0;
    std::shared_ptr<const std::vector<std::vector<highlight::Span>>> spans;
    size_t cost = 0;
  };

  Fit measure_math(std::string_view latex, bool display, float width, float scale, const Style& style);
  void paint_math(PaintCtx& ctx, RectF rect, std::string_view latex, bool display, float scale,
                  const Style& style);
  Fit measure_images(const ObjKind& kind, float width);
  void paint_images(RectF rect, const ObjKind& kind, const Style& style);
  void blit(RectF rect, const std::string& src, const Style& style);
  const Premul* premul_for(const std::string& key, const ImageData& image);

  math::MathEngine engine_;
  math::FormulaRenderer renderer_;
  std::atomic<uint64_t> generation_{0};
  std::function<void()> redraw_;

  std::string doc_path_;
  ImageStore images_;
  std::unordered_map<std::string, Premul> premul_;
  size_t premul_bytes_ = 0;

  std::list<CodeEntry> code_list_;
  std::unordered_map<uint64_t, std::list<CodeEntry>::iterator> code_index_;
  size_t code_bytes_ = 0;
};

}  // namespace macabea::app
