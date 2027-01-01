// The self-drawn chrome around the page: the top bar (sidebar switch, File
// menu, toolbar, outline), the tab strip, the status bar and the floating
// notices.
#include "app/shell.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <FL/Enumerations.H>
#include <FL/Fl.H>
#include <FL/Fl_Tooltip.H>
#include <FL/Fl_Widget.H>

#include "app/doc.h"
#include "app/editor.h"
#include "app/editor_format.h"
#include "app/fonts.h"
#include "app/gfx.h"
#include "app/layout.h"
#include "app/theme.h"
#include "core/format.h"
#include "core/model.h"
#include "i18n/i18n.h"

namespace macabea::app {
namespace {

// The message naming a character style.
i18n::Msg format_msg(core::Format format) {
  switch (format) {
    case core::Format::Bold: return i18n::Msg::Bold;
    case core::Format::Italic: return i18n::Msg::Italic;
    case core::Format::Underline: return i18n::Msg::Underline;
    case core::Format::Strikethrough: return i18n::Msg::Strikethrough;
    case core::Format::Code: return i18n::Msg::Code;
    case core::Format::Subscript: return i18n::Msg::Subscript;
    case core::Format::Superscript: return i18n::Msg::Superscript;
    case core::Format::Link: return i18n::Msg::Link;
  }
  return i18n::Msg::Bold;
}

// The message naming a block.
i18n::Msg block_msg(const Block& block) {
  switch (block.kind) {
    case Block::Kind::Paragraph: return i18n::Msg::Paragraph;
    case Block::Kind::Heading:
      switch (block.level) {
        case 1: return i18n::Msg::Heading1;
        case 2: return i18n::Msg::Heading2;
        case 3: return i18n::Msg::Heading3;
        case 4: return i18n::Msg::Heading4;
        case 5: return i18n::Msg::Heading5;
        default: return i18n::Msg::Heading6;
      }
    case Block::Kind::Quote: return i18n::Msg::Quote;
    case Block::Kind::Bullet: return i18n::Msg::BulletList;
    case Block::Kind::Numbered: return i18n::Msg::NumberedList;
    case Block::Kind::Code: return i18n::Msg::CodeBlock;
  }
  return i18n::Msg::Paragraph;
}

// Baseline that vertically centres one line of px-sized text in r.
float centered_baseline(const RectF& r, FontFace face, float px) {
  Fonts& f = Fonts::inst();
  const float asc = f.ascent(face, px);
  const float desc = f.descent(face, px);
  return r.y + r.h * 0.5f + (asc - desc) * 0.5f;
}

// A hover fill over base: the theme's hover tint (black on light themes,
// white on dark ones) laid lightly over the surface underneath. Opaque, so
// it needs no backing colour.
Rgba hover_fill(const Theme& th, Rgba base) { return blend(th.hover, base, 0.08f); }


// Truncate text with an ellipsis so it fits in max_w.
std::string ellipsize_text(std::string_view s, FontFace face, float px, float max_w) {
  if (max_w <= 0.0f) return {};
  if (gfx::text_width(s, face, px) <= max_w) return std::string(s);
  std::string out(s);
  while (out.size() > 1) {
    size_t i = out.size() - 1;
    while (i > 0 && ((unsigned char)out[i] & 0xC0) == 0x80) --i;
    out.resize(i);
    if (gfx::text_width(out + "...", face, px) <= max_w) return out + "...";
  }
  return "...";
}

// Flat tinted fill used for toggled toolbar buttons.
Rgba selected_fill(const Theme& th) { return blend(th.link, th.chrome, 0.16f); }

// Dismiss the tooltip if the tooltip machinery has been installed (the exit
// hook is a function pointer that is null until the first enter_area).
void tooltip_hide(Fl_Widget* w) {
  if (Fl_Tooltip::exit) Fl_Tooltip::exit(w);
}

}  // namespace

// ===========================================================================
// TopBar
// ===========================================================================
struct TopBar::Impl {
  enum class Act {
    None,
    Sidebar,
    File,
    Format,
    Link,
    BlockMenu,
    BlockQuick,
    Rule,
    Table,
    Math,
    Image,
    Footnote,
    Admonitions,
    MarginNote,
    Outline,
  };
  enum class Glyph { None, Sidebar, Outline, Note, Link, Table, Image, Warning };

  struct Item {
    bool sep = false;
    Act act = Act::None;
    int sub = 0;
    RectF rect{};
    bool selected = false;
    bool has_tip = false;
    std::string tip;
    std::string label;
    float label_w = 0.0f;
    float px = 13.0f;
    FontFace face = FontFace::Body;
    bool underline = false;
    bool strike = false;
    Glyph glyph = Glyph::None;
    core::Format format = core::Format::Bold;
    Block block = Block::paragraph();
  };

  std::vector<Item> items;
  bool has_hover = false;
  Act hover_act = Act::None;
  int hover_sub = 0;
  std::string tip_buf;

  // Recompute every button rect from the current app state (document
  // language, block at the caret, open panels, label widths).
  void layout(TopBar& bar) {
    items.clear();
    App& app = bar.app();
    const float W = float(bar.w());
    const float H = float(bar.h());
    const float px = 13.0f;
    const float btn_h = 24.0f;
    const float btn_y = std::round((H - btn_h) * 0.5f);
    const float pad = 6.0f;
    const float gap = 2.0f;
    const float outline_w = 26.0f;
    // The toolbar stops before the outline button, which always sits at the
    // right edge.
    const float limit = W - pad - outline_w - 4.0f;
    float x = pad;
    bool overflow = false;

    auto place = [&](Item it, float bw) -> bool {
      if (overflow || x + bw > limit) {
        overflow = true;
        return false;
      }
      it.rect = RectF{x, btn_y, bw, btn_h};
      items.push_back(std::move(it));
      x += bw + gap;
      return true;
    };
    auto add_sep = [&]() {
      if (overflow) return;
      const float sx = x + 4.0f;
      if (sx + 1.0f > limit) {
        overflow = true;
        return;
      }
      Item it;
      it.sep = true;
      it.rect = RectF{sx, std::round((H - 16.0f) * 0.5f), 1.0f, 16.0f};
      items.push_back(std::move(it));
      x = sx + 1.0f + 4.0f;
    };
    auto label_button = [&](Act act, int sub, std::string label, FontFace face, float face_px,
                            float extra, float min_w, bool selected, bool has_tip,
                            std::string tip) -> bool {
      const float lw = gfx::text_width(label, face, face_px);
      Item it;
      it.act = act;
      it.sub = sub;
      it.label = std::move(label);
      it.label_w = lw;
      it.px = face_px;
      it.face = face;
      it.selected = selected;
      it.has_tip = has_tip;
      it.tip = std::move(tip);
      const float bw = std::max(min_w, std::round(lw + extra));
      return place(std::move(it), bw);
    };

    // a) Sidebar switch.
    {
      Item it;
      it.act = Act::Sidebar;
      it.selected = app.sidebar.open;
      it.has_tip = true;
      it.tip = app.t(i18n::Msg::ToggleSidebar);
      it.glyph = Glyph::Sidebar;
      place(std::move(it), 26.0f);
    }
    add_sep();
    // c) File menu.
    if (!overflow) {
      label_button(Act::File, 0, app.t(i18n::Msg::MenuFile), FontFace::Body, px, 14.0f, 24.0f,
                   false, false, std::string());
    }
    add_sep();

    // e) The toolbar: what the document's language writes.
    const core::DocLang lang = app.doc().lang;
    struct FmtSpec {
      core::Format format;
      const char* label;
      FontFace face;
      bool underline;
      bool strike;
    };
    const FmtSpec formats[] = {
        {core::Format::Bold, "B", FontFace::BodyBold, false, false},
        {core::Format::Italic, "I", FontFace::BodyItalic, false, false},
        {core::Format::Underline, "U", FontFace::Body, true, false},
        {core::Format::Strikethrough, "S", FontFace::Body, false, true},
        {core::Format::Code, "</>", FontFace::Code, false, false},
        {core::Format::Subscript, "x₂", FontFace::Body, false, false},
        {core::Format::Superscript, "x²", FontFace::Body, false, false},
    };
    for (const FmtSpec& s : formats) {
      if (!core::supported(s.format, lang)) continue;
      const bool on = format_is_set(app.editor(), app.doc(), s.format);
      const float lw = gfx::text_width(s.label, s.face, px);
      Item it;
      it.act = Act::Format;
      it.sub = int(s.format);
      it.format = s.format;
      it.label = s.label;
      it.label_w = lw;
      it.px = px;
      it.face = s.face;
      it.underline = s.underline;
      it.strike = s.strike;
      it.selected = on;
      it.has_tip = true;
      it.tip = app.t(format_msg(s.format));
      if (!place(std::move(it), std::max(24.0f, std::round(lw + 12.0f)))) break;
    }
    if (!overflow) {
      Item it;
      it.act = Act::Link;
      it.glyph = Glyph::Link;
      it.has_tip = true;
      it.tip = app.t(i18n::Msg::Link);
      place(std::move(it), 26.0f);
    }
    add_sep();

    const std::optional<Block> current = app.editor().block_at_caret(app.doc());
    // Block dropdown: names what the block at the caret is now.
    if (!overflow) {
      std::string shown;
      if (current) {
        switch (current->kind) {
          case Block::Kind::Heading: {
            const int level = std::clamp(int(current->level), 1, 6);
            shown = "H" + std::to_string(level);
            break;
          }
          case Block::Kind::Quote: shown = app.t(i18n::Msg::Quote); break;
          case Block::Kind::Bullet: shown = app.t(i18n::Msg::BulletList); break;
          case Block::Kind::Numbered: shown = app.t(i18n::Msg::NumberedList); break;
          case Block::Kind::Code: shown = app.t(i18n::Msg::CodeBlock); break;
          case Block::Kind::Paragraph:
          default: shown = app.t(i18n::Msg::Paragraph); break;
        }
      } else {
        shown = app.t(i18n::Msg::Paragraph);
      }
      const float name_w = gfx::text_width(shown, FontFace::Body, px);
      const std::string label = shown + " ▾";
      const float label_w = gfx::text_width(label, FontFace::Body, px);
      Item it;
      it.act = Act::BlockMenu;
      it.label = label;
      it.label_w = label_w;
      it.px = px;
      it.has_tip = true;
      it.tip = app.t(i18n::Msg::Paragraph);
      place(std::move(it), std::max(std::round(name_w + 26.0f), std::round(label_w + 8.0f)));
    }
    // Block quick buttons.
    struct QuickSpec {
      Block block;
      const char* label;
    };
    const QuickSpec quicks[] = {
        {Block::quote(), "”"},
        {Block::bullet(), "•"},
        {Block::numbered(), "1."},
        {Block::code(), "{ }"},
    };
    for (const QuickSpec& q : quicks) {
      if (overflow) break;
      if (!q.block.supported(lang)) continue;
      const float lw = gfx::text_width(q.label, FontFace::Body, px);
      Item it;
      it.act = Act::BlockQuick;
      it.sub = int(q.block.kind);
      it.block = q.block;
      it.label = q.label;
      it.label_w = lw;
      it.px = px;
      it.selected = current.has_value() && *current == q.block;
      it.has_tip = true;
      it.tip = app.t(block_msg(q.block));
      place(std::move(it), std::max(24.0f, std::round(lw + 12.0f)));
    }
    if (!overflow && lang != core::DocLang::Scribble) {
      label_button(Act::Rule, 0, "—", FontFace::Body, px, 12.0f, 24.0f, false, true,
                   app.t(i18n::Msg::Rule));
    }
    add_sep();

    // Insertions.
    auto glyph_button = [&](Act act, const char* label, i18n::Msg tip, bool selected) {
      if (overflow) return;
      label_button(act, 0, label, FontFace::Body, px, 12.0f, 24.0f, selected, true, app.t(tip));
    };
    auto icon_button = [&](Act act, Glyph glyph, i18n::Msg tip, bool selected) {
      if (overflow) return;
      Item it;
      it.act = act;
      it.glyph = glyph;
      it.selected = selected;
      it.has_tip = true;
      it.tip = app.t(tip);
      place(std::move(it), 26.0f);
    };
    icon_button(Act::Table, Glyph::Table, i18n::Msg::Table, app.table_picker_open());
    glyph_button(Act::Math, "ƒ", i18n::Msg::Math, false);
    icon_button(Act::Image, Glyph::Image, i18n::Msg::Image, false);
    // AsciiDoc has no footnotes of its own.
    if (lang != core::DocLang::AsciiDoc) glyph_button(Act::Footnote, "¹", i18n::Msg::Footnote, false);
    if (lang == core::DocLang::Rest || lang == core::DocLang::AsciiDoc) {
      icon_button(Act::Admonitions, Glyph::Warning, i18n::Msg::Admonitions, false);
    }
    if (lang == core::DocLang::Scribble && !overflow) {
      Item it;
      it.act = Act::MarginNote;
      it.glyph = Glyph::Note;
      it.has_tip = true;
      it.tip = app.t(i18n::Msg::MarginNote);
      place(std::move(it), 26.0f);
    }

    // Outline button at the far right.
    {
      Item it;
      it.act = Act::Outline;
      it.selected = app.outline_open();
      it.has_tip = true;
      it.tip = app.t(i18n::Msg::Navigate);
      it.glyph = Glyph::Outline;
      it.rect = RectF{W - pad - outline_w, btn_y, outline_w, btn_h};
      items.push_back(std::move(it));
    }
  }

  const Item* hit(float lx, float ly) const {
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
      if (it->sep) continue;
      if (it->rect.contains(lx, ly)) return &*it;
    }
    return nullptr;
  }

  void draw_glyph(const Item& it, Rgba color) const {
    const RectF& r = it.rect;
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    if (it.glyph == Glyph::Sidebar) {
      // A panel with a column of its own.
      const float iw = 16.0f, ih = 14.0f;
      const float x0 = std::round(cx - iw * 0.5f);
      const float y0 = std::round(cy - ih * 0.5f);
      gfx::stroke_rounded(x0, y0, iw, ih, 2.0f, color, 1.0f);
      const float dx = std::round(x0 + iw * 0.36f);
      gfx::line(dx, y0 + 2.0f, dx, y0 + ih - 2.0f, color, 1.0f);
    } else if (it.glyph == Glyph::Outline) {
      // Lines of descending weight, each with a dot.
      const float x0 = std::round(cx - 7.0f);
      const float y0 = std::round(cy - 6.0f);
      const float rows[3][2] = {{0.12f, 1.0f}, {0.5f, 0.72f}, {0.88f, 0.46f}};
      for (const auto& row : rows) {
        const float y = std::round(y0 + 12.0f * row[0]);
        gfx::circle_filled(x0 + 1.5f, y, 1.3f, color);
        gfx::line(x0 + 4.5f, y, x0 + 4.0f + 10.0f * row[1], y, color, 1.0f);
      }
    } else if (it.glyph == Glyph::Note) {
      // A page with two lines of text, the note over its corner.
      const float x0 = std::round(cx - 7.0f);
      const float y0 = std::round(cy - 7.0f);
      gfx::fill_rounded(x0 + 5.5f, y0 + 5.5f, 8.5f, 8.0f, 1.5f, color);
      gfx::stroke_rounded(x0, y0, 10.0f, 12.0f, 1.5f, color, 1.0f);
      gfx::line(x0 + 2.5f, y0 + 3.5f, x0 + 7.0f, y0 + 3.5f, color, 1.0f);
      gfx::line(x0 + 2.5f, y0 + 6.5f, x0 + 5.0f, y0 + 6.5f, color, 1.0f);
    } else if (it.glyph == Glyph::Link) {
      // Two interlocking links.
      const float x0 = std::round(cx - 8.0f);
      const float y0 = std::round(cy - 3.5f);
      gfx::stroke_rounded(x0, y0, 9.0f, 7.0f, 3.5f, color, 1.2f);
      gfx::stroke_rounded(x0 + 5.0f, y0, 9.0f, 7.0f, 3.5f, color, 1.2f);
    } else if (it.glyph == Glyph::Table) {
      const float x0 = std::round(cx - 7.0f);
      const float y0 = std::round(cy - 6.0f);
      gfx::stroke_rounded(x0, y0, 14.0f, 12.0f, 1.5f, color, 1.0f);
      gfx::line(x0 + 1.0f, y0 + 4.0f, x0 + 13.0f, y0 + 4.0f, color, 1.0f);
      gfx::line(x0 + 1.0f, y0 + 8.0f, x0 + 13.0f, y0 + 8.0f, color, 1.0f);
      gfx::line(x0 + 5.0f, y0 + 4.0f, x0 + 5.0f, y0 + 11.0f, color, 1.0f);
      gfx::line(x0 + 9.0f, y0 + 4.0f, x0 + 9.0f, y0 + 11.0f, color, 1.0f);
    } else if (it.glyph == Glyph::Image) {
      const float x0 = std::round(cx - 7.0f);
      const float y0 = std::round(cy - 6.0f);
      gfx::stroke_rounded(x0, y0, 14.0f, 12.0f, 1.5f, color, 1.0f);
      gfx::circle_filled(x0 + 4.0f, y0 + 3.5f, 1.2f, color);
      gfx::polyline({{x0 + 2.0f, y0 + 10.0f}, {x0 + 6.0f, y0 + 6.0f}, {x0 + 8.5f, y0 + 8.5f},
                     {x0 + 10.5f, y0 + 7.0f}, {x0 + 12.5f, y0 + 10.0f}},
                    color, 1.0f);
    } else if (it.glyph == Glyph::Warning) {
      const float x0 = std::round(cx);
      const float y0 = std::round(cy - 7.0f);
      gfx::polyline({{x0, y0}, {x0 + 7.0f, y0 + 12.0f}, {x0 - 7.0f, y0 + 12.0f}, {x0, y0}}, color, 1.0f);
      gfx::line(x0, y0 + 4.5f, x0, y0 + 8.0f, color, 1.2f);
      gfx::circle_filled(x0, y0 + 10.0f, 0.9f, color);
    }
  }

  void draw(TopBar& bar) {
    App& app = bar.app();
    const Theme& th = app.theme();
    gfx::set_origin(float(bar.x()), float(bar.y()));
    gfx::push_clip(0, 0, float(bar.w()), float(bar.h()));
    layout(bar);
    const float W = float(bar.w());
    const float H = float(bar.h());
    gfx::fill_rect(0, 0, W, H, th.chrome);
    gfx::fill_rect(0, H - 1.0f, W, 1.0f, th.border);
    for (const Item& it : items) {
      if (it.sep) {
        gfx::fill_rect(it.rect.x, it.rect.y, 1.0f, it.rect.h, th.border);
        continue;
      }
      const bool hovered = has_hover && it.act == hover_act && it.sub == hover_sub;
      if (hovered) {
        gfx::fill_rounded(it.rect, 2.0f, hover_fill(th, it.selected ? selected_fill(th) : th.chrome));
      } else if (it.selected) {
        gfx::fill_rounded(it.rect, 2.0f, selected_fill(th));
      }
      if (it.glyph != Glyph::None) {
        draw_glyph(it, th.text);
      } else if (!it.label.empty()) {
        const float tx = it.rect.x + std::round((it.rect.w - it.label_w) * 0.5f);
        const float base = centered_baseline(it.rect, it.face, it.px);
        gfx::text(tx, base, it.label, it.face, it.px, th.text);
        if (it.underline) {
          const float uy = std::round(base + std::max(1.5f, it.px * 0.16f));
          gfx::line(tx, uy, tx + it.label_w, uy, th.text, 1.0f);
        }
        if (it.strike) {
          const float sy = std::round(base - it.px * 0.3f);
          gfx::line(tx, sy, tx + it.label_w, sy, th.text, 1.0f);
        }
      }
    }
    gfx::pop_clip();
    gfx::set_origin(0.0f, 0.0f);
  }

  void activate(TopBar& bar, const Item& it) {
    App& app = bar.app();
    auto anchor = [&](const RectF& r) {
      return RectF{r.x + float(bar.x()), r.y + float(bar.y()), r.w, r.h};
    };
    switch (it.act) {
      case Act::Sidebar: app.toggle_sidebar(); break;
      case Act::File: app.show_file_menu(anchor(it.rect)); break;
      case Act::Format: app.apply_format(it.format); break;
      case Act::Link: app.open_insert_link(); break;
      case Act::BlockMenu: app.show_block_menu(anchor(it.rect)); break;
      case Act::BlockQuick: app.apply_block(it.block); break;
      case Act::Rule: app.insert_rule(); break;
      case Act::Table: app.toggle_table_picker(anchor(it.rect)); break;
      case Act::Math: app.show_math_menu(anchor(it.rect)); break;
      case Act::Image: app.open_insert_image(); break;
      case Act::Footnote: app.insert_footnote(); break;
      case Act::Admonitions: app.show_admonition_menu(anchor(it.rect)); break;
      case Act::MarginNote: app.insert_margin_note(); break;
      case Act::Outline: app.toggle_outline(anchor(it.rect)); break;
      case Act::None: break;
    }
  }

  int handle(TopBar& bar, int event) {
    if (event != FL_MOVE && event != FL_ENTER && event != FL_LEAVE && event != FL_PUSH) return 0;
    const int ex = Fl::event_x() - bar.x();
    const int ey = Fl::event_y() - bar.y();
    if (event == FL_LEAVE) {
      if (has_hover) {
        has_hover = false;
        hover_act = Act::None;
        hover_sub = 0;
        bar.redraw();
      }
      tooltip_hide(&bar);
      return 1;
    }
    layout(bar);
    if (event == FL_PUSH) {
      if (Fl::event_button() != FL_LEFT_MOUSE) return 0;
      const Item* it = hit(float(ex), float(ey));
      if (!it || it->act == Act::None) return 0;
      activate(bar, *it);
      bar.redraw();
      return 1;
    }
    const Item* it = hit(float(ex), float(ey));
    const bool nh = it != nullptr;
    const Act na = nh ? it->act : Act::None;
    const int ns = nh ? it->sub : 0;
    if (nh != has_hover || na != hover_act || ns != hover_sub) {
      has_hover = nh;
      hover_act = na;
      hover_sub = ns;
      if (nh && it->has_tip && !it->tip.empty()) {
        tip_buf = it->tip;
        Fl_Tooltip::enter_area(&bar, ex, ey, 0, 0, tip_buf.c_str());
      } else {
        tooltip_hide(&bar);
      }
      bar.redraw();
    }
    return 1;
  }
};

TopBar::TopBar(App& app)
    : Fl_Widget(0, 0, 100, kTopBarH, nullptr), app_(app), impl_(std::make_unique<Impl>()) {
  box(FL_NO_BOX);
  clear_visible_focus();
}

TopBar::~TopBar() = default;

void TopBar::draw() { impl_->draw(*this); }

int TopBar::handle(int event) { return impl_->handle(*this, event); }

// ===========================================================================
// TabBar
// ===========================================================================
struct TabBar::Impl {
  enum class Hover { None, Tab, Close, Plus };

  struct TabItem {
    size_t index = 0;
    RectF rect{};  // relative to the bar, full height minus the bottom border
    std::string label;
    bool dirty = false;
  };

  struct Hit {
    Hover kind = Hover::None;
    size_t index = 0;
  };

  static constexpr float kPlusW = 26.0f;
  static constexpr float kMinTabW = 92.0f;
  static constexpr float kMaxTabW = 236.0f;
  static constexpr float kPad = 6.0f;
  static constexpr float kPx = 13.0f;
  static constexpr float kCloseZone = 26.0f;

  std::vector<TabItem> tabs;
  RectF plus{};
  float scroll = 0.0f;
  size_t last_active = SIZE_MAX;
  float last_width = -1.0f;
  bool hover_valid = false;
  Hover hover = Hover::None;
  size_t hover_index = 0;
  std::string tip_buf;

  static float tab_width(App& app, size_t index) {
    // Selected tabs render in BodyBold, which is wider than Body for Latin
    // text; size the tab from the wider of the two so the title never has to
    // be ellipsized just because it became active.
    const std::string name = app.tab_name(index);
    const float tw =
        std::max(gfx::text_width(name, FontFace::Body, kPx),
                 gfx::text_width(name, FontFace::BodyBold, kPx)) + 48.0f;
    return std::clamp(std::round(tw), kMinTabW, kMaxTabW);
  }

  void clamp_scroll(TabBar& bar) {
    App& app = bar.app();
    float total = kPad;
    for (size_t i = 0; i < app.tab_count(); ++i) total += tab_width(app, i);
    const float max_scroll = std::max(0.0f, total + kPad + kPlusW - float(bar.w()));
    scroll = std::clamp(scroll, 0.0f, max_scroll);
  }

  void ensure_active_visible(TabBar& bar) {
    App& app = bar.app();
    if (app.tab_count() == 0) {
      scroll = 0.0f;
      return;
    }
    const size_t active = app.active_index();
    const float W = float(bar.w());
    float x = kPad, left = 0.0f, right = 0.0f;
    for (size_t i = 0; i < app.tab_count(); ++i) {
      const float tw = tab_width(app, i);
      if (i == active) {
        left = x;
        right = x + tw;
        break;
      }
      x += tw;
    }
    if (left - scroll < 4.0f) scroll = left - 4.0f;
    if (right - scroll > W - 6.0f) scroll = right - (W - 6.0f);
    clamp_scroll(bar);
  }

  void layout(TabBar& bar) {
    App& app = bar.app();
    const float W = float(bar.w());
    const float H = float(bar.h());
    const size_t active = app.active_index();
    if (active != last_active || std::fabs(W - last_width) > 0.5f) {
      ensure_active_visible(bar);
      last_active = active;
      last_width = W;
    }
    clamp_scroll(bar);
    tabs.clear();
    float x = kPad - scroll;
    for (size_t i = 0; i < app.tab_count(); ++i) {
      const float tw = tab_width(app, i);
      TabItem t;
      t.index = i;
      t.label = app.tab_name(i);
      t.dirty = app.tab_dirty(i);
      t.rect = RectF{std::round(x), 0.0f, std::round(tw), H - 1.0f};
      tabs.push_back(std::move(t));
      x += tw;
    }
    plus = RectF{std::round(x + kPad), 0.0f, kPlusW, H - 1.0f};
  }

  Hit hit(const TabBar& bar, float lx, float ly) const {
    if (ly < 0.0f || ly >= float(bar.h())) return Hit{};
    if (plus.x + plus.w <= float(bar.w()) && lx >= plus.x && lx < plus.x + plus.w) {
      return Hit{Hover::Plus, 0};
    }
    for (auto it = tabs.rbegin(); it != tabs.rend(); ++it) {
      if (lx >= it->rect.x && lx < it->rect.x + it->rect.w) {
        if (lx >= it->rect.x + it->rect.w - kCloseZone) return Hit{Hover::Close, it->index};
        return Hit{Hover::Tab, it->index};
      }
    }
    return Hit{};
  }

  void draw(TabBar& bar) {
    App& app = bar.app();
    const Theme& th = app.theme();
    gfx::set_origin(float(bar.x()), float(bar.y()));
    gfx::push_clip(0, 0, float(bar.w()), float(bar.h()));
    layout(bar);
    const float W = float(bar.w());
    const float H = float(bar.h());
    gfx::fill_rect(0, 0, W, H, th.chrome);
    gfx::fill_rect(0, H - 1.0f, W, 1.0f, th.border);
    const size_t active = app.active_index();
    const float cy = (H - 1.0f) * 0.5f;
    for (const TabItem& t : tabs) {
      if (t.rect.x + t.rect.w < 0.0f || t.rect.x > W) continue;
      const bool selected = t.index == active;
      const bool hover_tab =
          (hover == Hover::Tab || hover == Hover::Close) && hover_index == t.index;
      Rgba bg = th.chrome;
      if (selected) bg = th.active_tab;
      else if (hover_tab) bg = blend(th.active_tab, th.chrome, 0.55f);
      gfx::fill_rect(t.rect.x, 0.0f, t.rect.w, H - 1.0f, bg);
      if (selected) gfx::fill_rect(t.rect.x, 0.0f, t.rect.w, 2.0f, th.link);
      // Separator on the right edge.
      gfx::fill_rect(t.rect.x + t.rect.w - 1.0f, 7.0f, 1.0f, H - 16.0f, th.border);

      const float close_cx = t.rect.x + t.rect.w - 14.0f;
      const float title_max = std::max(12.0f, t.rect.w - 44.0f);
      const FontFace face = selected ? FontFace::BodyBold : FontFace::Body;
      const std::string label = ellipsize_text(t.label, face, kPx, title_max);
      const RectF title_box{t.rect.x + 12.0f, 0.0f, title_max, H - 1.0f};
      const float base = centered_baseline(title_box, face, kPx);
      gfx::text(t.rect.x + 12.0f, base, label, face, kPx, th.text);

      const bool hovering_close = (hover == Hover::Close && hover_index == t.index);
      if (t.dirty && !hovering_close) {
        gfx::circle_filled(close_cx, cy, 3.0f, selected ? th.link : th.faint);
      } else {
        if (hovering_close) {
          gfx::fill_rounded(close_cx - 9.0f, cy - 9.0f, 18.0f, 18.0f, 3.0f,
                            hover_fill(th, selected ? th.active_tab : th.chrome));
        }
        const Rgba ink = hovering_close ? th.text : th.faint;
        gfx::line(close_cx - 4.0f, cy - 4.0f, close_cx + 4.0f, cy + 4.0f, ink, 1.0f);
        gfx::line(close_cx - 4.0f, cy + 4.0f, close_cx + 4.0f, cy - 4.0f, ink, 1.0f);
      }
    }
    if (plus.x + plus.w <= W) {
      const bool hot = hover == Hover::Plus;
      if (hot) {
        gfx::fill_rounded(plus.x + 2.0f, 7.0f, plus.w - 4.0f, H - 15.0f, 3.0f, hover_fill(th, th.chrome));
      }
      const float cx = plus.x + plus.w * 0.5f;
      const Rgba ink = hot ? th.text : th.faint;
      gfx::line(cx - 5.0f, cy, cx + 5.0f, cy, ink, 1.0f);
      gfx::line(cx, cy - 5.0f, cx, cy + 5.0f, ink, 1.0f);
    }
    gfx::pop_clip();
    gfx::set_origin(0.0f, 0.0f);
  }

  int handle(TabBar& bar, int event) {
    const int ex = Fl::event_x() - bar.x();
    const int ey = Fl::event_y() - bar.y();
    if (event == FL_LEAVE) {
      if (hover != Hover::None || hover_valid) {
        hover = Hover::None;
        hover_valid = false;
        hover_index = 0;
        bar.redraw();
      }
      tooltip_hide(&bar);
      return 1;
    }
    if (event == FL_MOUSEWHEEL) {
      layout(bar);
      const int dy = Fl::event_dy();
      if (dy != 0) {
        scroll += float(dy) * 48.0f;
        clamp_scroll(bar);
        bar.redraw();
      }
      return 1;
    }
    if (event != FL_MOVE && event != FL_ENTER && event != FL_PUSH) return 0;
    layout(bar);
    if (event == FL_PUSH) {
      const Hit h = hit(bar, float(ex), float(ey));
      const int btn = Fl::event_button();
      if (btn == FL_LEFT_MOUSE) {
        if (h.kind == Hover::Close) {
          bar.app().request_close(h.index);
          bar.redraw();
          return 1;
        }
        if (h.kind == Hover::Tab) {
          bar.app().select_tab(h.index);
          bar.redraw();
          return 1;
        }
        if (h.kind == Hover::Plus) {
          bar.app().new_document(bar.app().default_language());
          bar.redraw();
          return 1;
        }
      } else if (btn == FL_MIDDLE_MOUSE) {
        if (h.kind == Hover::Close || h.kind == Hover::Tab) {
          bar.app().request_close(h.index);
          bar.redraw();
          return 1;
        }
      }
      return 0;
    }
    const Hit h = hit(bar, float(ex), float(ey));
    if (!hover_valid || h.kind != hover || (h.kind != Hover::None && h.index != hover_index)) {
      hover = h.kind;
      hover_index = h.index;
      hover_valid = true;
      std::string tip;
      if (h.kind == Hover::Tab) {
        tip = bar.app().tab_path(h.index);
      } else if (h.kind == Hover::Close) {
        tip = bar.app().t(i18n::Msg::CloseTab);
      } else if (h.kind == Hover::Plus) {
        tip = bar.app().t(i18n::Msg::New);
      }
      if (!tip.empty()) {
        tip_buf = std::move(tip);
        Fl_Tooltip::enter_area(&bar, ex, ey, 0, 0, tip_buf.c_str());
      } else {
        tooltip_hide(&bar);
      }
      bar.redraw();
    }
    return 1;
  }
};

TabBar::TabBar(App& app)
    : Fl_Widget(0, 0, 100, kTabBarH, nullptr), app_(app), impl_(std::make_unique<Impl>()) {
  box(FL_NO_BOX);
  clear_visible_focus();
}

TabBar::~TabBar() = default;

void TabBar::draw() { impl_->draw(*this); }

int TabBar::handle(int event) { return impl_->handle(*this, event); }


// ===========================================================================
// StatusBar
// ===========================================================================
struct StatusBar::Impl {
  Counts counts{};
  uint64_t counts_version = UINT64_MAX;
  bool pending = false;
  double due = 0.0;

  enum class Hover { None, Dot, Lang };
  Hover hover = Hover::None;
  std::string tip_buf;
  RectF dot_rect{};
  RectF lang_rect{};
  bool dirty = false;

  static constexpr float kPx = 13.0f;
  static constexpr float kPad = 8.0f;
  static constexpr float kGap = 6.0f;
  static constexpr float kSepMargin = 6.0f;
  static constexpr float kWordGap = 10.0f;

  static void advance_sep(float& x) { x += kSepMargin + 1.0f + kSepMargin; }

  // Recompute the clickable rects (the save dot and the language button)
  // with the same arithmetic draw() uses.
  void layout(StatusBar& bar) {
    App& app = bar.app();
    const float W = float(bar.w());
    const float H = float(bar.h());
    dirty = app.doc().is_dirty();
    float x = kPad;
    const auto lc = app.doc().line_col(app.editor().caret);
    const std::string caret_txt =
        app.tf(i18n::Msg::LnCol, {std::to_string(lc.first), std::to_string(lc.second)});
    x += gfx::text_width(caret_txt, FontFace::Body, kPx);
    advance_sep(x);
    const std::string words =
        app.tf(i18n::Msg::Words, {i18n::group_number(app.lang, counts.words)});
    x += gfx::text_width(words, FontFace::Body, kPx) + kWordGap;
    const std::string chars =
        app.tf(i18n::Msg::Chars, {i18n::group_number(app.lang, counts.chars)});
    x += gfx::text_width(chars, FontFace::Body, kPx);
    advance_sep(x);
    dot_rect = RectF{x - 4.0f, 2.0f, 18.0f, H - 4.0f};
    const std::string lang_txt = app.doc_language_name(app.doc().lang);
    const float lw = gfx::text_width(lang_txt, FontFace::Body, kPx);
    const float bw = std::round(lw + 16.0f);
    lang_rect = RectF{W - bw - kPad, 3.0f, bw, 20.0f};
  }

  void draw(StatusBar& bar) {
    App& app = bar.app();
    const Theme& th = app.theme();
    gfx::set_origin(float(bar.x()), float(bar.y()));
    gfx::push_clip(0, 0, float(bar.w()), float(bar.h()));
    layout(bar);
    const float W = float(bar.w());
    const float H = float(bar.h());
    gfx::fill_rect(0, 0, W, H, th.chrome);
    gfx::fill_rect(0, 0, W, 1.0f, th.border);
    const float base = centered_baseline(RectF{0.0f, 0.0f, W, H}, FontFace::Body, kPx);
    float x = kPad;

    const auto lc = app.doc().line_col(app.editor().caret);
    const std::string caret_txt =
        app.tf(i18n::Msg::LnCol, {std::to_string(lc.first), std::to_string(lc.second)});
    gfx::text(x, base, caret_txt, FontFace::Body, kPx, th.text);
    x += gfx::text_width(caret_txt, FontFace::Body, kPx);

    auto sep = [&]() {
      x += kSepMargin;
      gfx::fill_rect(std::round(x), std::round((H - 14.0f) * 0.5f), 1.0f, 14.0f, th.border);
      x += 1.0f + kSepMargin;
    };
    sep();

    const std::string words =
        app.tf(i18n::Msg::Words, {i18n::group_number(app.lang, counts.words)});
    gfx::text(x, base, words, FontFace::Body, kPx, th.text);
    x += gfx::text_width(words, FontFace::Body, kPx) + kWordGap;
    const std::string chars =
        app.tf(i18n::Msg::Chars, {i18n::group_number(app.lang, counts.chars)});
    gfx::text(x, base, chars, FontFace::Body, kPx, th.text);
    x += gfx::text_width(chars, FontFace::Body, kPx);

    sep();

    // Save state dot: filled when modified, hollow when saved.
    const float dot_cx = x + 5.0f;
    const float dot_cy = H * 0.5f;
    if (dirty && hover == Hover::Dot) {
      gfx::fill_rounded(dot_rect, 3.0f, hover_fill(th, th.chrome));
    }
    if (dirty) {
      gfx::circle_filled(dot_cx, dot_cy, 3.2f, th.error);
    } else {
      gfx::circle_stroke(dot_cx, dot_cy, 2.8f, th.faint, 1.0f);
    }
    x += 10.0f + kGap;
    gfx::text(x, base, app.t(dirty ? i18n::Msg::Modified : i18n::Msg::Saved), FontFace::Body, kPx,
              th.text);

    // Document language button at the right.
    if (hover == Hover::Lang) gfx::fill_rounded(lang_rect, 3.0f, hover_fill(th, th.chrome));
    const std::string lang_txt = app.doc_language_name(app.doc().lang);
    const float lw = gfx::text_width(lang_txt, FontFace::Body, kPx);
    const float lbase = centered_baseline(lang_rect, FontFace::Body, kPx);
    gfx::text(lang_rect.x + (lang_rect.w - lw) * 0.5f, lbase, lang_txt, FontFace::Body, kPx,
              th.text);

    gfx::pop_clip();
    gfx::set_origin(0.0f, 0.0f);
  }

  int handle(StatusBar& bar, int event) {
    if (event != FL_MOVE && event != FL_ENTER && event != FL_LEAVE && event != FL_PUSH) return 0;
    const int ex = Fl::event_x() - bar.x();
    const int ey = Fl::event_y() - bar.y();
    if (event == FL_LEAVE) {
      if (hover != Hover::None) {
        hover = Hover::None;
        bar.redraw();
      }
      tooltip_hide(&bar);
      return 1;
    }
    layout(bar);
    App& app = bar.app();
    if (event == FL_PUSH) {
      if (Fl::event_button() != FL_LEFT_MOUSE) return 0;
      if (dirty && dot_rect.contains(float(ex), float(ey))) {
        app.save_action();
        bar.redraw();
        return 1;
      }
      if (lang_rect.contains(float(ex), float(ey))) {
        app.show_document_language_menu(
            RectF{lang_rect.x + float(bar.x()), lang_rect.y + float(bar.y()), lang_rect.w, lang_rect.h});
        return 1;
      }
      return 0;
    }
    Hover nh = Hover::None;
    if (dot_rect.contains(float(ex), float(ey))) {
      nh = Hover::Dot;
    } else if (lang_rect.contains(float(ex), float(ey))) {
      nh = Hover::Lang;
    }
    if (nh != hover) {
      hover = nh;
      if (hover == Hover::Dot) {
        tip_buf = app.t(i18n::Msg::Save);
        Fl_Tooltip::enter_area(&bar, ex, ey, 0, 0, tip_buf.c_str());
      } else if (hover == Hover::Lang) {
        tip_buf = app.t(i18n::Msg::PrefDefaultLanguage);
        Fl_Tooltip::enter_area(&bar, ex, ey, 0, 0, tip_buf.c_str());
      } else {
        tooltip_hide(&bar);
      }
      bar.redraw();
    }
    return 1;
  }
};

StatusBar::StatusBar(App& app)
    : Fl_Widget(0, 0, 100, kStatusBarH, nullptr), app_(app), impl_(std::make_unique<Impl>()) {
  box(FL_NO_BOX);
  clear_visible_focus();
}

StatusBar::~StatusBar() = default;

void StatusBar::draw() { impl_->draw(*this); }

int StatusBar::handle(int event) { return impl_->handle(*this, event); }

void StatusBar::invalidate_counts() {
  impl_->counts_version = UINT64_MAX;
  impl_->pending = false;
  impl_->counts = Counts{};
  impl_->due = 0.0;
  redraw();
}

void StatusBar::tick(double now) {
  const uint64_t version = app_.doc().buffer.version();
  if (impl_->counts_version == version) return;
  if (!impl_->pending) {
    impl_->pending = true;
    // The first count runs at once; later ones wait for typing to pause.
    impl_->due = (impl_->counts_version == UINT64_MAX) ? now : now + 0.25;
  }
  if (impl_->pending && now >= impl_->due) {
    impl_->counts = app_.doc().counts();
    impl_->counts_version = version;
    impl_->pending = false;
    redraw();
  }
}

// ===========================================================================
// NoticesOverlay
// ===========================================================================
NoticesOverlay::NoticesOverlay(App& app) : Fl_Widget(0, 0, 10, 10, nullptr), app_(app) {
  box(FL_NO_BOX);
  clear_visible_focus();
}

NoticesOverlay::~NoticesOverlay() = default;

void NoticesOverlay::draw() {
  gfx::set_origin(float(x()), float(y()));
  gfx::push_clip(0, 0, float(w()), float(h()));
  App& app = app_;
  const Theme& th = app.theme();
  const float W = float(w());
  const float H = float(h());
  if (!app.notices.empty() && W > 0.0f && H > 0.0f) {
    const float px = 13.0f;
    const float pad_x = 10.0f, pad_y = 6.0f;
    const float bh = px * 1.5f + 2.0f * pad_y;
    const float gap = 6.0f;
    const float right = W - 12.0f;
    const float max_w = std::min(480.0f, W - 24.0f);
    if (max_w > 0.0f) {
      const size_t n = app.notices.size();
      const float total = float(n) * bh + float(n - 1) * gap;
      float y = H - 12.0f - total;
      const Rgba fill = blend(th.panel, th.page, 0.25f);
      for (const Notice& note : app.notices) {
        std::string text = note.text;
        for (char& c : text) {
          if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        }
        const float tw = gfx::text_width(text, FontFace::Body, px);
        const float bw = std::min(max_w, std::max(1.0f, tw + 2.0f * pad_x));
        const float bx = right - bw;
        gfx::fill_rounded(bx, y, bw, bh, 6.0f, fill);
        gfx::stroke_rounded(bx, y, bw, bh, 6.0f, th.border, 1.0f);
        gfx::push_clip(bx + pad_x - 1.0f, y, std::max(0.0f, bw - 2.0f * pad_x + 2.0f), bh);
        const float base = centered_baseline(RectF{bx, y, bw, bh}, FontFace::Body, px);
        gfx::text(bx + pad_x, base, text, FontFace::Body, px, note.error ? th.error : th.text);
        gfx::pop_clip();
        y += bh + gap;
      }
    }
  }
  gfx::pop_clip();
  gfx::set_origin(0.0f, 0.0f);
}

}  // namespace macabea::app
