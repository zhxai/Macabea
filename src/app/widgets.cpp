#include "app/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "app/gfx.h"
#include "core/textutil.h"
#include "highlight/highlight.h"
#include "highlight/pyg_engine.h"

namespace macabea::app {

namespace {

// Pixels per point images are assumed to be sized for (CSS convention).
constexpr float PX_PER_PT = 96.0f / 72.0f;
// Token spans kept for blocks that are not on screen.
constexpr size_t CODE_CACHE_BYTES = 6u << 20;
constexpr size_t CODE_CACHE_ENTRIES = 512;
constexpr size_t PREMUL_BUDGET = 64u << 20;

struct ImgSize {
  uint32_t w = 0, h = 0;
};

struct Placement {
  float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

// Size in points of an image of natural pixels with the source's width or
// scale, at most max points wide.
std::pair<float, float> display_size(ImgSize natural, const ImageSpec& spec, float max_w) {
  float w = float(std::max(1u, natural.w));
  float h = float(std::max(1u, natural.h));
  float scale = spec.scale.value_or(1.0f);
  if (scale < 0.01f) scale = 0.01f;
  float nw = w / PX_PER_PT * scale;
  float nh = h / PX_PER_PT * scale;
  float w_pt, h_pt;
  if (spec.width) {
    w_pt = float(std::max(1u, *spec.width)) / PX_PER_PT * scale;
    h_pt = nh * w_pt / std::max(nw, 0.01f);
  } else {
    w_pt = nw;
    h_pt = nh;
  }
  float fit = std::min(1.0f, max_w / std::max(w_pt, 1.0f));
  w_pt *= fit;
  h_pt *= fit;
  return {std::max(w_pt, 1.0f), std::max(h_pt, 1.0f)};
}

// Where each image of a paragraph goes, left to right and wrapped at width;
// and the size of the whole.
ObjectSize flow_images(const std::vector<ImageSpec>& items, const std::vector<ImgSize>& sizes, float width,
                       std::vector<Placement>* places) {
  const float gap = 8.0f;
  float x = 0.0f, y = 0.0f, line_h = 0.0f, widest = 0.0f;
  for (size_t i = 0; i < items.size() && i < sizes.size(); ++i) {
    auto [w, h] = display_size(sizes[i], items[i], width);
    if (x > 0.0f && x + w > width) {
      widest = std::max(widest, x - gap);
      y += line_h + gap;
      x = 0.0f;
      line_h = 0.0f;
    }
    if (places) places->push_back(Placement{x, y, w, h});
    x += w + gap;
    line_h = std::max(line_h, h);
  }
  widest = std::max(widest, x - gap);
  ObjectSize sz;
  sz.width = std::max(widest, 0.0f);
  sz.height = y + line_h;
  sz.ascent = sz.height;
  return sz;
}

// Why a source names no local file, if it does not.
std::optional<std::string> locate_reason(std::string_view raw_src) {
  std::string_view src = core::trim(raw_src);
  std::string lower = core::to_ascii_lower(src);
  if (lower.rfind("http:", 0) == 0 || lower.rfind("https:", 0) == 0) {
    return std::string("images on the web are not loaded");
  }
  if (lower.rfind("data:", 0) == 0) return std::string("embedded images are not supported");
  if (src.empty()) return std::string("no image path");
  return std::nullopt;
}

// The premultiplied BGRA copy of an image for AlphaBlend.
void premultiply(const ImageData& img, std::vector<uint8_t>& out) {
  const size_t n = size_t(img.width) * size_t(img.height);
  out.resize(n * 4);
  const uint8_t* src = img.rgba.data();
  uint8_t* dst = out.data();
  for (size_t i = 0; i < n; ++i) {
    const uint32_t a = src[i * 4 + 3];
    const uint32_t r = src[i * 4 + 0], g = src[i * 4 + 1], b = src[i * 4 + 2];
    dst[i * 4 + 0] = uint8_t((b * a + 127) / 255);
    dst[i * 4 + 1] = uint8_t((g * a + 127) / 255);
    dst[i * 4 + 2] = uint8_t((r * a + 127) / 255);
    dst[i * 4 + 3] = uint8_t(a);
  }
}

// Fingerprint of one code block's content and language.
uint64_t fingerprint(const std::string& lang, const std::vector<std::string>& lines) {
  uint64_t h = 1469598103934665603ull;
  auto mix = [&h](unsigned char c) {
    h ^= c;
    h *= 1099511628211ull;
  };
  for (char c : lang) mix((unsigned char)c);
  mix(0xFF);
  for (char c : std::to_string(lines.size())) mix((unsigned char)c);
  for (const auto& line : lines) {
    mix(1);
    for (char c : line) mix((unsigned char)c);
    mix(2);
  }
  return h ? h : 1;
}

}  // namespace

Widgets::Widgets() : engine_(2) {
  engine_.set_waker([this]() {
    generation_.fetch_add(1, std::memory_order_relaxed);
    auto cb = redraw_;
    if (cb) cb();
  });
}

Widgets::~Widgets() {
  engine_.set_waker({});
}

void Widgets::set_document(const std::string& doc_path) {
  doc_path_ = doc_path;
  images_.clear();
  premul_.clear();
  premul_bytes_ = 0;
}

void Widgets::clear_caches() {
  images_.clear();
  premul_.clear();
  premul_bytes_ = 0;
  engine_.clear_cache();
  renderer_.clear_cache();
  math::clear_glyph_cache();
  clear_code_cache();
  generation_.fetch_add(1, std::memory_order_relaxed);
}

void Widgets::set_redraw_callback(std::function<void()> cb) { redraw_ = std::move(cb); }

void Widgets::begin_frame() {}

uint64_t Widgets::generation() const {
  return std::max(generation_.load(std::memory_order_relaxed), images_.generation());
}

// ----- math ----------------------------------------------------------------

Fit Widgets::measure_math(std::string_view latex, bool display, float width, float scale, const Style& style) {
  float font = style.math_size * scale;
  math::Lookup lk = engine_.get(std::string(latex), display);
  if (lk.ready() && lk.formula) {
    math::Px px = math::formula_px(*lk.formula, font, 1.0f, width);
    return Fit::sized_box(px.width, px.height(), px.ascent);
  }
  if (lk.failed()) {
    std::string msg = lk.error ? math::error_text(*lk.error) : std::string("formula error");
    return Fit::failed(std::move(msg));
  }
  return Fit::source();
}

void Widgets::paint_math(PaintCtx& ctx, RectF rect, std::string_view latex, bool display, float scale,
                         const Style& style) {
  math::Lookup lk = engine_.get(std::string(latex), display);
  if (!lk.ready() || !lk.formula) return;
  const math::Formula& f = *lk.formula;
  float font = style.math_size * scale;
  float ppp = ctx.ppp > 0.0f ? ctx.ppp : 1.0f;
  std::optional<float> max_dev;
  if (f.width * font > rect.w) max_dev = rect.w * ppp;
  math::Px px = math::formula_px(f, font, ppp, max_dev);
  math::Color32 col{style.theme.text.r, style.theme.text.g, style.theme.text.b, 255};
  const math::RasterImage* img = renderer_.image(lk.formula, px.em, col, ppp);
  if (!img || img->bgra.empty()) return;
  gfx::blend_bgra_box(rect.x, rect.y, img->bgra.data(), img->width, img->height, img->origin_x,
                      img->origin_y);
}

// ----- images --------------------------------------------------------------

Fit Widgets::measure_images(const ObjKind& kind, float width) {
  if (kind.type == ObjKind::Type::Image) {
    if (auto reason = locate_reason(kind.src)) return Fit::failed(*reason);
    std::string path = resolve_image_path(doc_path_, kind.src);
    ImageStore::Result r = images_.get(path);
    if (r.state == ImageStore::Result::State::Ready) {
      ImageSpec spec;
      spec.src = kind.src;
      spec.alt = kind.alt;
      auto [w, h] = display_size(ImgSize{uint32_t(std::max(0, r.width)), uint32_t(std::max(0, r.height))}, spec,
                                 width);
      return Fit::sized_box(w, h, h);
    }
    return Fit::failed(r.error.empty() ? std::string("cannot decode image") : r.error);
  }
  if (kind.type == ObjKind::Type::Images) {
    std::vector<ImgSize> sizes;
    sizes.reserve(kind.items.size());
    for (const ImageSpec& item : kind.items) {
      if (auto reason = locate_reason(item.src)) return Fit::failed(*reason);
      std::string path = resolve_image_path(doc_path_, item.src);
      ImageStore::Result r = images_.get(path);
      if (r.state != ImageStore::Result::State::Ready) {
        return Fit::failed(r.error.empty() ? std::string("cannot decode image") : r.error);
      }
      sizes.push_back(ImgSize{uint32_t(std::max(0, r.width)), uint32_t(std::max(0, r.height))});
    }
    ObjectSize sz = flow_images(kind.items, sizes, width, nullptr);
    return Fit::sized_box(sz.width, sz.height, sz.ascent);
  }
  return Fit::source();
}

const Widgets::Premul* Widgets::premul_for(const std::string& key, const ImageData& image) {
  auto it = premul_.find(key);
  if (it != premul_.end() && it->second.ptr == &image && it->second.w == image.width &&
      it->second.h == image.height) {
    return &it->second;
  }
  if (it != premul_.end()) {
    premul_bytes_ -= it->second.bgra.size();
    premul_.erase(it);
  }
  if (premul_bytes_ > PREMUL_BUDGET) {
    premul_.clear();
    premul_bytes_ = 0;
  }
  Premul pm;
  pm.ptr = &image;
  pm.w = image.width;
  pm.h = image.height;
  premultiply(image, pm.bgra);
  premul_bytes_ += pm.bgra.size();
  auto [ins, _] = premul_.emplace(key, std::move(pm));
  return &ins->second;
}

void Widgets::blit(RectF rect, const std::string& src, const Style& style) {
  std::string path = resolve_image_path(doc_path_, src);
  ImageStore::Result r = images_.get(path);
  if (r.state == ImageStore::Result::State::Ready && r.image) {
    if (const Premul* pm = premul_for(path, *r.image)) {
      gfx::blend_bgra_rect(rect.x, rect.y, rect.w, rect.h, pm->bgra.data(), pm->w, pm->h);
      return;
    }
  }
  gfx::fill_rounded(rect, 2.0f, style.theme.hover_overlay(0x0d));
  if (r.error.empty()) {
    gfx::fill_rounded(rect, 2.0f, style.theme.hover_overlay(0x0d));
  }
}

void Widgets::paint_images(RectF rect, const ObjKind& kind, const Style& style) {
  if (kind.type == ObjKind::Type::Image) {
    blit(rect, kind.src, style);
    return;
  }
  if (kind.type == ObjKind::Type::Images) {
    std::vector<ImgSize> sizes;
    sizes.reserve(kind.items.size());
    for (const ImageSpec& item : kind.items) {
      if (locate_reason(item.src)) return;
      std::string path = resolve_image_path(doc_path_, item.src);
      ImageStore::Result r = images_.get(path);
      if (r.state != ImageStore::Result::State::Ready) return;
      sizes.push_back(ImgSize{uint32_t(std::max(0, r.width)), uint32_t(std::max(0, r.height))});
    }
    std::vector<Placement> places;
    flow_images(kind.items, sizes, rect.w, &places);
    for (size_t i = 0; i < places.size() && i < kind.items.size(); ++i) {
      const Placement& p = places[i];
      blit(RectF::xywh(rect.x + p.x, rect.y + p.y, p.w, p.h), kind.items[i].src, style);
    }
  }
}

// ----- Objects -------------------------------------------------------------

Fit Widgets::measure(const ObjKind& kind, std::string_view source, float width, float scale,
                     const Style& style) {
  if (kind.type == ObjKind::Type::Math) return measure_math(source, kind.display, width, scale, style);
  return measure_images(kind, width);
}

void Widgets::paint(PaintCtx& ctx, RectF rect, const ObjKind& kind, std::string_view source, float scale,
                    const Style& style) {
  if (kind.type == ObjKind::Type::Math) {
    paint_math(ctx, rect, source, kind.display, scale, style);
    return;
  }
  paint_images(rect, kind, style);
}

// ----- CodeHighlight -------------------------------------------------------

void Widgets::clear_code_cache() {
  code_list_.clear();
  code_index_.clear();
  code_bytes_ = 0;
}

std::shared_ptr<const std::vector<std::vector<highlight::Span>>> Widgets::block(
    const std::string& lang, const std::vector<std::string>& lines) {
  const uint64_t key = fingerprint(lang, lines);
  auto it = code_index_.find(key);
  if (it != code_index_.end()) {
    code_list_.splice(code_list_.begin(), code_list_, it->second);
    return it->second->spans;
  }
  auto out = std::make_shared<std::vector<std::vector<highlight::Span>>>(lines.size());
  const highlight::Registry& reg = highlight::Registry::global();
  int idx = reg.resolve(lang);
  if (idx < 0) idx = 0;
  highlight::Block blk(reg, idx);
  for (size_t i = 0; i < lines.size(); ++i) blk.line(reg, lines[i], (*out)[i]);
  size_t spans_n = 0;
  for (const auto& v : *out) spans_n += v.size();
  const size_t cost = spans_n * sizeof(highlight::Span) + lines.size() * 24;
  code_list_.push_front(CodeEntry{key, out, cost});
  code_index_.emplace(key, code_list_.begin());
  code_bytes_ += cost;
  while ((code_bytes_ > CODE_CACHE_BYTES || code_index_.size() > CODE_CACHE_ENTRIES) && !code_list_.empty()) {
    auto back = std::prev(code_list_.end());
    code_bytes_ -= back->cost;
    code_index_.erase(back->key);
    code_list_.pop_back();
  }
  return out;
}

}  // namespace macabea::app
