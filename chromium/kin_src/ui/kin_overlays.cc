#include "kin/ui/kin_overlays.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "base/functional/bind.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "ui/gfx/render_text.h"
#include "ui/gfx/text_elider.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/border.h"
#include "ui/views/controls/focus_ring.h"

namespace kin_ui {

namespace {

struct SitePill {
  std::u16string name;
  SkColor color;
};

std::optional<SitePill> DetectSitePill(const std::u16string& text) {
  std::string t =
      base::ToLowerASCII(base::UTF16ToUTF8(base::TrimWhitespace(text, base::TRIM_ALL)));
  if (t.rfind("@yt ", 0) == 0 || t.rfind("@youtube ", 0) == 0)
    return SitePill{u"YouTube", SkColorSetRGB(239, 68, 68)};
  if (t.rfind("@gh ", 0) == 0 || t.rfind("@github ", 0) == 0)
    return SitePill{u"GitHub", SkColorSetRGB(148, 163, 184)};
  if (t.rfind("@w ", 0) == 0)
    return SitePill{u"Wikipedia", SkColorSetRGB(203, 213, 225)};
  if (t.rfind("@mdn ", 0) == 0)
    return SitePill{u"MDN", SkColorSetRGB(96, 165, 250)};
  if (t.rfind("@arch ", 0) == 0)
    return SitePill{u"Arch Wiki", SkColorSetRGB(56, 189, 248)};
  if (t.rfind("@ddg ", 0) == 0)
    return SitePill{u"DuckDuckGo", SkColorSetRGB(249, 115, 22)};
  return std::nullopt;
}

gfx::ImageSkia LookupFavicon(const TabVisualMap* visuals, uint64_t tab_id) {
  if (!visuals) return {};
  auto it = visuals->find(tab_id);
  return it == visuals->end() ? gfx::ImageSkia{} : it->second.favicon;
}

gfx::ImageSkia LookupThumbnail(const TabVisualMap* visuals, uint64_t tab_id) {
  if (!visuals) return {};
  auto it = visuals->find(tab_id);
  return it == visuals->end() ? gfx::ImageSkia{} : it->second.thumbnail;
}

int ShortcutCategoryOrder(const std::string& cmd_id) {
  if (cmd_id.rfind("page.", 0) == 0 || cmd_id.rfind("nav.", 0) == 0 ||
      cmd_id.rfind("hints.", 0) == 0) {
    return 0;
  }
  if (cmd_id.rfind("tabs.", 0) == 0 || cmd_id.rfind("spaces.", 0) == 0) {
    return 1;
  }
  if (cmd_id.rfind("palette.", 0) == 0 || cmd_id.rfind("overlay.", 0) == 0 ||
      cmd_id.rfind("hud.", 0) == 0 || cmd_id.rfind("keybinds.", 0) == 0 ||
      cmd_id.rfind("settings.", 0) == 0 || cmd_id.rfind("history.", 0) == 0 ||
      cmd_id.rfind("downloads.", 0) == 0 || cmd_id.rfind("onboarding.", 0) == 0) {
    return 2;
  }
  if (cmd_id.rfind("mode.", 0) == 0) return 3;
  return 4;
}

std::u16string ShortcutCategoryName(int order) {
  switch (order) {
    case 0:
      return u"NAVIGATION & SCROLLING";
    case 1:
      return u"TABS & SPACES";
    case 2:
      return u"COMMAND BAR & OVERLAYS";
    case 3:
      return u"MODES & INPUT";
    default:
      return u"PRIVACY & ADBLOCK";
  }
}

void DrawElidedLeft(gfx::Canvas* canvas,
                    const std::u16string& text,
                    const gfx::FontList& font,
                    SkColor color,
                    const gfx::Rect& bounds) {
  if (bounds.width() <= 4 || text.empty()) return;
  std::u16string elided =
      gfx::ElideText(text, font, bounds.width(), gfx::ELIDE_TAIL);
  canvas->DrawStringRectWithFlags(
      elided, font, color, bounds,
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

}  // namespace

// ============================================================================
// KinTextfield
// ============================================================================

KinTextfield::KinTextfield(int font_px) {
  SetFontList(UiFont(font_px));
  SetBackgroundEnabled(false);
  SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(4, 10)));
  views::FocusRing::Remove(this);
  SetFocusBehavior(FocusBehavior::ALWAYS);
}

KinTextfield::~KinTextfield() = default;

void KinTextfield::ApplyKinColors() {
  const auto& th = KinTheme::Current();
  SetColor(th.text_primary);
  if (auto* rt = GetRenderText()) {
    rt->SetColor(th.text_primary);
    rt->set_selection_color(SK_ColorWHITE);
    rt->set_selection_background_focused_color(SkColorSetA(th.accent, 115));
  }
  SetBackgroundEnabled(false);
}

void KinTextfield::FocusWithoutLeakingChar() {
  suppress_opening_char_ = true;
  suppress_deadline_ = base::TimeTicks::Now() + base::Milliseconds(90);
  RequestFocus();
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&KinTextfield::ClearOpeningCharSuppression,
                     weak_factory_.GetWeakPtr()));
}

void KinTextfield::ClearOpeningCharSuppression() {
  suppress_opening_char_ = false;
}

void KinTextfield::OnKeyEvent(ui::KeyEvent* event) {
  if (suppress_opening_char_ && event &&
      base::TimeTicks::Now() <= suppress_deadline_ &&
      event->type() == ui::EventType::kKeyPressed &&
      !event->IsControlDown() && !event->IsAltDown() &&
      !event->IsCommandDown() && event->GetCharacter() >= 0x20) {
    suppress_opening_char_ = false;
    event->StopPropagation();
    event->SetHandled();
    return;
  }
  views::Textfield::OnKeyEvent(event);
}

void KinTextfield::InsertChar(const ui::KeyEvent& event) {
  if (suppress_opening_char_ && base::TimeTicks::Now() <= suppress_deadline_) {
    suppress_opening_char_ = false;
    return;
  }
  views::Textfield::InsertChar(event);
}

void KinTextfield::OnThemeChanged() {
  views::Textfield::OnThemeChanged();
  ApplyKinColors();
}

void KinTextfield::OnPaint(gfx::Canvas* canvas) {
  ApplyKinColors();
  views::Textfield::OnPaint(canvas);
}

BEGIN_METADATA(KinTextfield)
END_METADATA

// ============================================================================
// KinEmptyBackdropView
// ============================================================================

KinEmptyBackdropView::KinEmptyBackdropView() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(true);
  SetCanProcessEventsWithinSubtree(false);
  SetVisible(false);
}

KinEmptyBackdropView::~KinEmptyBackdropView() = default;

void KinEmptyBackdropView::OnPaint(gfx::Canvas* canvas) {
  DrawKinEmptyBackdrop(canvas, GetLocalBounds());
}

BEGIN_METADATA(KinEmptyBackdropView)
END_METADATA

// ============================================================================
// KinHudLayer
// ============================================================================

KinHudLayer::KinHudLayer() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetCanProcessEventsWithinSubtree(false);
}

KinHudLayer::~KinHudLayer() = default;

void KinHudLayer::SetMode(kin::InputMode mode) {
  if (mode_ == mode) return;
  mode_ = mode;
  SchedulePaint();
}

void KinHudLayer::SetLoadProgress(int percent) {
  load_progress_ = std::clamp(percent, 0, 100);
  if (load_progress_ <= 0) {
    load_opacity_ = 0.0f;
    load_fade_timer_.Stop();
  } else if (load_progress_ >= 100) {
    load_opacity_ = 1.0f;
    load_fade_timer_.Start(
        FROM_HERE, base::Milliseconds(18),
        base::BindRepeating(
            [](KinHudLayer* self) {
              self->load_opacity_ = std::max(0.0f, self->load_opacity_ - 0.10f);
              if (self->load_opacity_ <= 0.001f) {
                self->load_opacity_ = 0.0f;
                self->load_progress_ = 0;
                self->load_fade_timer_.Stop();
              }
              self->SchedulePaintInRect(gfx::Rect(0, 0, self->width(), 20));
            },
            base::Unretained(this)));
  } else {
    load_opacity_ = 1.0f;
    load_fade_timer_.Stop();
  }
  SchedulePaintInRect(gfx::Rect(0, 0, width(), 20));
}

void KinHudLayer::SetHoverUrl(const std::u16string& url) {
  if (hover_url_ == url) return;
  hover_url_ = url;
  SchedulePaint();
}

void KinHudLayer::OnPageScrolled(double scroll_y,
                                 double content_h,
                                 double viewport_h) {
  scroll_y_ = scroll_y;
  scroll_content_h_ = content_h;
  scroll_viewport_h_ = viewport_h;
  if (content_h <= viewport_h + 4.0) {
    if (scroll_opacity_ > 0.0f) {
      scroll_opacity_ = 0.0f;
      scroll_hold_timer_.Stop();
      scroll_fade_timer_.Stop();
      SchedulePaintInRect(gfx::Rect(std::max(0, width() - 18), 0, 18, height()));
    }
    return;
  }
  scroll_fade_timer_.Stop();
  scroll_opacity_ = 1.0f;
  scroll_hold_timer_.Start(
      FROM_HERE, base::Milliseconds(650),
      base::BindOnce(
          [](KinHudLayer* self) {
            self->scroll_fade_timer_.Start(
                FROM_HERE, base::Milliseconds(16),
                base::BindRepeating(
                    [](KinHudLayer* s) {
                      s->scroll_opacity_ =
                          std::max(0.0f, s->scroll_opacity_ - 0.08f);
                      if (s->scroll_opacity_ <= 0.001f) {
                        s->scroll_opacity_ = 0.0f;
                        s->scroll_fade_timer_.Stop();
                      }
                      s->SchedulePaintInRect(gfx::Rect(
                          std::max(0, s->width() - 18), 0, 18, s->height()));
                    },
                    base::Unretained(self)));
          },
          base::Unretained(this)));
  SchedulePaintInRect(gfx::Rect(std::max(0, width() - 18), 0, 18, height()));
}

void KinHudLayer::SetPinnedUrlVisible(bool visible) {
  pinned_url_visible_ = visible;
  SchedulePaint();
}

void KinHudLayer::UpdateCurrentUrl(const std::u16string& full_url,
                                   bool is_https) {
  pinned_full_url_ = full_url;
  pinned_url_https_ = is_https;
  if (pinned_url_visible_) SchedulePaint();
}

void KinHudLayer::ShowOriginToast(const std::u16string& domain, bool is_https) {
  if (domain.empty()) return;
  origin_https_ = is_https;
  origin_text_ = domain;
  origin_timer_.Start(
      FROM_HERE, base::Milliseconds(1800),
      base::BindOnce(
          [](KinHudLayer* self) {
            self->origin_text_.clear();
            self->SchedulePaint();
          },
          base::Unretained(this)));
  SchedulePaint();
}

void KinHudLayer::ShowToast(const std::u16string& message,
                            int duration_ms,
                            bool show_check) {
  toast_text_ = message;
  toast_show_check_ = show_check;
  toast_timer_.Start(
      FROM_HERE, base::Milliseconds(duration_ms),
      base::BindOnce(
          [](KinHudLayer* self) {
            self->toast_text_.clear();
            self->SchedulePaint();
          },
          base::Unretained(this)));
  SchedulePaint();
}

void KinHudLayer::ShowWhichKey(
    const std::u16string& prefix,
    const std::vector<std::pair<std::u16string, std::u16string>>& hints) {
  which_key_prefix_ = prefix;
  which_key_hints_ = hints;
  SchedulePaint();
}

void KinHudLayer::HideWhichKey() {
  if (which_key_prefix_.empty() && which_key_hints_.empty()) return;
  which_key_prefix_.clear();
  which_key_hints_.clear();
  SchedulePaint();
}

void KinHudLayer::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  const int W = width();
  const int H = height();

  // Ardia-style 4px luminous top loading bar + downward bloom + leading flare
  if (load_progress_ > 0 && load_opacity_ > 0.01f) {
    canvas->SaveLayerAlpha(static_cast<uint8_t>(255 * load_opacity_));
    const float frac = std::clamp(load_progress_ / 100.0f, 0.04f, 1.0f);
    const float bar_w = std::max(36.0f, W * frac);

    cc::PaintFlags track;
    track.setStyle(cc::PaintFlags::kFill_Style);
    track.setColor(SkColorSetARGB(48, 0, 0, 0));
    canvas->DrawRect(gfx::RectF(0, 0, static_cast<float>(W), 3.5f), track);

    // Downward glow
    {
      SkPoint pts[2] = {SkPoint::Make(0, 3.5f), SkPoint::Make(0, 16.0f)};
      SkColor4f cols[3] = {
          SkColor4f::FromColor(SkColorSetARGB(105, 129, 152, 248)),
          SkColor4f::FromColor(SkColorSetARGB(36, 167, 139, 250)),
          SkColor4f::FromColor(SkColorSetARGB(0, 167, 139, 250)),
      };
      SkScalar pos[3] = {0.0f, 0.55f, 1.0f};
      cc::PaintFlags glow;
      glow.setStyle(cc::PaintFlags::kFill_Style);
      glow.setShader(cc::PaintShader::MakeLinearGradient(
          pts, cols, pos, 3, SkTileMode::kClamp));
      canvas->DrawRect(gfx::RectF(0, 3.5f, bar_w, 12.5f), glow);
    }

    // 4px gradient bar
    {
      SkPoint pts[2] = {SkPoint::Make(0, 0), SkPoint::Make(bar_w, 0)};
      SkColor4f cols[4] = {
          SkColor4f::FromColor(SkColorSetRGB(96, 165, 250)),
          SkColor4f::FromColor(th.accent),
          SkColor4f::FromColor(th.accent_violet),
          SkColor4f::FromColor(SkColorSetRGB(232, 240, 255)),
      };
      SkScalar pos[4] = {0.0f, 0.55f, 0.90f, 1.0f};
      cc::PaintFlags bar;
      bar.setAntiAlias(true);
      bar.setStyle(cc::PaintFlags::kFill_Style);
      bar.setShader(cc::PaintShader::MakeLinearGradient(
          pts, cols, pos, 4, SkTileMode::kClamp));
      canvas->DrawRoundRect(gfx::RectF(-2.0f, 0.0f, bar_w + 2.0f, 4.0f), 2.0f,
                            bar);
    }

    // Leading-edge flare
    if (load_progress_ < 100) {
      SkColor4f cols[3] = {
          SkColor4f::FromColor(SkColorSetARGB(210, 255, 255, 255)),
          SkColor4f::FromColor(SkColorSetARGB(95, 167, 139, 250)),
          SkColor4f::FromColor(SkColorSetARGB(0, 167, 139, 250)),
      };
      SkScalar pos[3] = {0.0f, 0.4f, 1.0f};
      cc::PaintFlags flare;
      flare.setStyle(cc::PaintFlags::kFill_Style);
      flare.setShader(cc::PaintShader::MakeRadialGradient(
          SkPoint::Make(bar_w, 2.0f), 16.0f, cols, pos, 3, SkTileMode::kClamp));
      canvas->DrawRect(gfx::RectF(bar_w - 16.0f, 0.0f, 32.0f, 14.0f), flare);
    }
    canvas->Restore();
  }

  // Auto-hiding floating right-edge scrollbar pill
  if (scroll_opacity_ > 0.01f && scroll_content_h_ > scroll_viewport_h_ + 4.0 &&
      H > 40) {
    const double margin_y = 6.0;
    const double track_h = static_cast<double>(H) - margin_y * 2.0;
    const double ratio = std::clamp(scroll_viewport_h_ / scroll_content_h_, 0.04, 1.0);
    const double thumb_h = std::max(34.0, track_h * ratio);
    const double max_scroll = std::max(1.0, scroll_content_h_ - scroll_viewport_h_);
    const double progress = std::clamp(scroll_y_ / max_scroll, 0.0, 1.0);
    const double thumb_y = margin_y + progress * (track_h - thumb_h);
    const float thumb_w = 5.5f;
    gfx::RectF pill(static_cast<float>(W) - thumb_w - 4.0f,
                    static_cast<float>(thumb_y), thumb_w,
                    static_cast<float>(thumb_h));
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setStyle(cc::PaintFlags::kFill_Style);
    fill.setColor(SkColorSetARGB(static_cast<uint8_t>(138 * scroll_opacity_),
                                 148, 155, 172));
    canvas->DrawRoundRect(pill, thumb_w * 0.5f, fill);

    cc::PaintFlags stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(cc::PaintFlags::kStroke_Style);
    stroke.setStrokeWidth(0.75f);
    stroke.setColor(
        SkColorSetARGB(static_cast<uint8_t>(65 * scroll_opacity_), 0, 0, 0));
    canvas->DrawRoundRect(pill, thumb_w * 0.5f, stroke);
  }

  // 1. Toggleable COMPLETE Full URL pill up top (`u`) — never truncated
  gfx::Rect url_pill_rect;
  if (pinned_url_visible_ && !pinned_full_url_.empty()) {
    const gfx::FontList font = MonoFont(12, gfx::Font::Weight::MEDIUM);
    const int pad_x = 14;
    const int pad_y = 7;
    const int dot_space = 14;
    const int max_w = std::max(240, W - 40);
    const int max_text_w = max_w - pad_x * 2 - dot_space;
    int text_w = max_text_w;
    int text_h = 0;
    gfx::Canvas::SizeStringInt(
        pinned_full_url_, font, &text_w, &text_h, 0,
        gfx::Canvas::MULTI_LINE | gfx::Canvas::CHARACTER_BREAKABLE);
    const int w = std::min(max_w, text_w + pad_x * 2 + dot_space + 8);
    const int h = std::max(30, text_h + pad_y * 2);
    gfx::Rect r((W - w) / 2, 14, w, h);
    url_pill_rect = r;
    DrawKinPanel(canvas, r, 12, false);

    cc::PaintFlags dot;
    dot.setAntiAlias(true);
    dot.setStyle(cc::PaintFlags::kFill_Style);
    dot.setColor(pinned_url_https_ ? th.accent_green : th.accent_amber);
    canvas->DrawCircle(gfx::PointF(r.x() + 14.0f, r.y() + 15.0f), 3.5f, dot);

    gfx::Rect tr(r.x() + pad_x + dot_space, r.y() + pad_y,
                 r.width() - pad_x * 2 - dot_space, r.height() - pad_y * 2);
    canvas->DrawStringRectWithFlags(
        pinned_full_url_, font, th.text_primary, tr,
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::MULTI_LINE |
            gfx::Canvas::CHARACTER_BREAKABLE | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }

  // 2. Top-Right Floating Toast / Origin Pill (aligned on same y=14 top line)
  const bool is_action_toast = !toast_text_.empty();
  const std::u16string& popup_text = is_action_toast ? toast_text_ : origin_text_;
  if (!popup_text.empty()) {
    const gfx::FontList font = UiFont(13, gfx::Font::Weight::MEDIUM);
    const bool show_icon = is_action_toast ? toast_show_check_ : true;
    const int pad_x = 14;
    const int icon_w = show_icon ? 20 : 0;
    const int max_w = std::min(380, W - 36);
    const int w =
        std::min(max_w, gfx::GetStringWidth(popup_text, font) + pad_x * 2 + icon_w + 10);
    const int h = 34;
    const int left_x = W - w - 18;
    int top_y = 14;
    if (!url_pill_rect.IsEmpty() && left_x < url_pill_rect.right() + 12) {
      top_y = url_pill_rect.bottom() + 10;
    }
    gfx::Rect r(left_x, top_y, w, h);
    DrawKinPanel(canvas, r, 11, false);

    if (show_icon) {
      if (is_action_toast) {
        DrawCheckIcon(canvas,
                      gfx::RectF(r.x() + 12.0f, r.CenterPoint().y() - 7.0f,
                                 static_cast<float>(th.icon_sm),
                                 static_cast<float>(th.icon_sm)),
                      th.accent_green);
      } else {
        cc::PaintFlags dot;
        dot.setAntiAlias(true);
        dot.setStyle(cc::PaintFlags::kFill_Style);
        dot.setColor(origin_https_ ? th.accent_green : th.accent_amber);
        canvas->DrawCircle(gfx::PointF(r.x() + 18.0f, r.CenterPoint().y()), 3.8f,
                           dot);
      }
    }

    gfx::Rect tr(r.x() + pad_x + (show_icon ? (icon_w - 2) : 0), r.y(),
                 r.width() - pad_x * 2 - (show_icon ? (icon_w - 2) : 0),
                 r.height());
    DrawElidedLeft(canvas, popup_text, font, th.text_primary, tr);
  }

  // 3. Ephemeral Mode Micro-Pill (silent in Normal mode)
  if (mode_ != kin::InputMode::kNormal) {
    const bool is_raw = (mode_ == kin::InputMode::kPassthrough);
    const std::u16string label = is_raw ? u"RAW  ·  Shift+Esc" : u"INS  ·  Esc";
    const SkColor accent = is_raw ? th.accent_violet : th.accent_amber;
    const gfx::FontList font = MonoFont(12, gfx::Font::Weight::BOLD);
    const int w = gfx::GetStringWidth(label, font) + 28;
    const int h = 24;
    gfx::Rect r(W - w - 14, H - h - 14, w, h);

    cc::PaintFlags bg;
    bg.setAntiAlias(true);
    bg.setStyle(cc::PaintFlags::kFill_Style);
    bg.setColor(th.surface_bg);
    canvas->DrawRoundRect(gfx::RectF(r), 12.0f, bg);

    cc::PaintFlags border;
    border.setAntiAlias(true);
    border.setStyle(cc::PaintFlags::kStroke_Style);
    border.setStrokeWidth(1.0f);
    border.setColor(SkColorSetA(accent, 130));
    gfx::RectF bf(r);
    bf.Inset(0.5f);
    canvas->DrawRoundRect(bf, 11.5f, border);

    cc::PaintFlags dot;
    dot.setAntiAlias(true);
    dot.setStyle(cc::PaintFlags::kFill_Style);
    dot.setColor(accent);
    canvas->DrawCircle(gfx::PointF(r.x() + 12.0f, r.CenterPoint().y()), 3.2f,
                       dot);

    canvas->DrawStringRectWithFlags(
        label, font, accent, gfx::Rect(r.x() + 20, r.y(), r.width() - 28, r.height()),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }

  // 4. Bottom-left hover link pill
  if (!hover_url_.empty()) {
    const gfx::FontList font = MonoFont(11, gfx::Font::Weight::NORMAL);
    const int max_w = std::min(520, W / 2);
    const std::u16string elided =
        gfx::ElideText(hover_url_, font, max_w - 20, gfx::ELIDE_MIDDLE);
    const int w = gfx::GetStringWidth(elided, font) + 20;
    const int h = 24;
    gfx::Rect r(12, H - h - 12, w, h);

    cc::PaintFlags bg;
    bg.setAntiAlias(true);
    bg.setStyle(cc::PaintFlags::kFill_Style);
    bg.setColor(th.surface_bg);
    canvas->DrawRoundRect(gfx::RectF(r), 7.0f, bg);

    cc::PaintFlags border;
    border.setAntiAlias(true);
    border.setStyle(cc::PaintFlags::kStroke_Style);
    border.setStrokeWidth(1.0f);
    border.setColor(th.specular_mid);
    gfx::RectF bf(r);
    bf.Inset(0.5f);
    canvas->DrawRoundRect(bf, 6.5f, border);

    canvas->DrawStringRectWithFlags(
        elided, font, th.text_secondary,
        gfx::Rect(r.x() + 10, r.y(), r.width() - 20, r.height()),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }

  // 5. which-key Chord HUD
  if (!which_key_hints_.empty()) {
    const int row_h = 24;
    const int header_h = 28;
    const int w = 256;
    const int h = header_h + static_cast<int>(which_key_hints_.size()) * row_h + 14;
    const int bottom_offset = (mode_ != kin::InputMode::kNormal) ? 48 : 14;
    gfx::Rect r(W - w - 14, H - h - bottom_offset, w, h);
    DrawKinPanel(canvas, r, 12, false);

    canvas->DrawStringRectWithFlags(
        which_key_prefix_ + u"  →", MonoFont(12, gfx::Font::Weight::BOLD),
        th.accent, gfx::Rect(r.x() + 14, r.y() + 6, w - 26, header_h),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

    int y = r.y() + header_h + 4;
    const gfx::FontList kf = MonoFont(12, gfx::Font::Weight::BOLD);
    const gfx::FontList df = UiFont(12, gfx::Font::Weight::NORMAL);
    for (const auto& [key, desc] : which_key_hints_) {
      canvas->DrawStringRectWithFlags(
          key, kf, th.accent_amber, gfx::Rect(r.x() + 14, y, 40, row_h),
          gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
      DrawElidedLeft(canvas, desc, df, th.text_primary,
                     gfx::Rect(r.x() + 56, y, w - 68, row_h));
      y += row_h;
    }
  }
}

BEGIN_METADATA(KinHudLayer)
END_METADATA

// ============================================================================
// KinTabSwitcherOverlay (`b`)
// ============================================================================

KinTabSwitcherOverlay::KinTabSwitcherOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);

  backdrop_ = AddChildView(std::make_unique<views::View>());

  search_input_ = AddChildView(std::make_unique<KinTextfield>(13));
  search_input_->SetPlaceholderText(u"Search tabs");
  search_input_->set_controller(this);

  space_name_input_ = AddChildView(std::make_unique<KinTextfield>(13));
  space_name_input_->SetPlaceholderText(u"New space name…");
  space_name_input_->set_controller(this);
  space_name_input_->SetVisible(false);
}

KinTabSwitcherOverlay::~KinTabSwitcherOverlay() = default;

void KinTabSwitcherOverlay::AnimateSpaceSlide(int direction) {
  slide_dir_ = (direction >= 0) ? +1 : -1;
  slide_start_ = base::TimeTicks::Now();
  // Studied Quintic ease-out directional glide (220ms, 64px travel, zero overshoot)
  slide_offset_x_ = static_cast<float>(slide_dir_) * 64.0f;
  LayoutInputs();
  SchedulePaint();
  slide_timer_.Start(FROM_HERE, base::Milliseconds(8),
                     base::BindRepeating(&KinTabSwitcherOverlay::OnSlideTick,
                                         base::Unretained(this)));
}

void KinTabSwitcherOverlay::OnSlideTick() {
  constexpr double kSlideDurationSec = 0.220;
  const double elapsed = (base::TimeTicks::Now() - slide_start_).InSecondsF();
  const double u = std::clamp(elapsed / kSlideDurationSec, 0.0, 1.0);
  const double eased = 1.0 - std::pow(1.0 - u, 5.0);
  slide_offset_x_ =
      static_cast<float>(slide_dir_) * 64.0f * static_cast<float>(1.0 - eased);
  if (u >= 1.0) {
    slide_offset_x_ = 0.0f;
    slide_timer_.Stop();
  }
  LayoutInputs();
  SchedulePaint();
}

void KinTabSwitcherOverlay::CancelCreateSpace() {
  if (!creating_space_) return;
  creating_space_ = false;
  space_name_input_->SetVisible(false);
  space_name_input_->SetText(u"");
  SchedulePaint();
}

KinTabSwitcherOverlay::GeometryCache KinTabSwitcherOverlay::ComputeLayout()
    const {
  GeometryCache g;
  const int w = std::min(352, std::max(260, width() - 48));
  const int pad_v = 44;
  const int h = std::max(420, height() - pad_v * 2);
  const int base_x = (width() - w) / 2;
  g.panel = gfx::Rect(base_x + static_cast<int>(std::round(slide_offset_x_)),
                      CenteredTopY(height(), h), w, h);

  const int x = g.panel.x() + 14;
  const int inner_w = g.panel.width() - 28;
  int y = g.panel.y() + 12;

  // 1. Topmost: Space Name + "Clear" ghost button
  g.space_header = gfx::Rect(x, y, inner_w, 26);
  g.clear_btn = gfx::Rect(g.space_header.right() - 48, y + 1, 48, 24);
  y += 32;

  // 2. Search box + squared "+" Outline New Tab button
  const int btn_sz = 34;
  const int gap_x = 8;
  g.search_box = gfx::Rect(x, y, inner_w - btn_sz - gap_x, btn_sz);
  g.new_tab_btn = gfx::Rect(g.search_box.right() + gap_x, y, btn_sz, btn_sz);
  y += btn_sz + 10;

  // 3. Essentials Grid
  const int ess_count = static_cast<int>(essentials_.size());
  const int cols = (ess_count <= 2) ? 2 : 3;
  const int rows = std::max(1, (ess_count + cols - 1) / cols);
  const int tile_h = 44;
  const int gap = 8;
  const int ess_h = rows * tile_h + (rows - 1) * gap;
  g.essentials_area = gfx::Rect(x, y, inner_w, ess_h);

  if (ess_count > 0) {
    const int tile_w = (inner_w - (cols - 1) * gap) / cols;
    for (int i = 0; i < ess_count; ++i) {
      int r = i / cols;
      int c = i % cols;
      g.essential_rects.emplace_back(x + c * (tile_w + gap),
                                     y + r * (tile_h + gap), tile_w, tile_h);
    }
  }
  y += ess_h + 10;

  // 4. Footer Spaces bar at bottom
  g.footer_area =
      gfx::Rect(g.panel.x(), g.panel.bottom() - 44, g.panel.width(), 44);
  g.new_space_btn =
      gfx::Rect(g.footer_area.right() - 40, g.footer_area.y() + 8, 28, 28);
  g.space_prompt_box = gfx::Rect(x, g.footer_area.y() - 42, inner_w, 34);

  // 5. Regular Tab List
  const int list_bottom = creating_space_ ? (g.space_prompt_box.y() - 8)
                                          : (g.footer_area.y() - 8);
  g.list_area = gfx::Rect(x - 4, y + 6, inner_w + 8,
                          std::max(40, list_bottom - (y + 6)));
  const int row_h = 38;
  g.visible_rows = std::max(1, g.list_area.height() / row_h);
  int ty = g.list_area.y();
  for (int v = 0; v < g.visible_rows; ++v) {
    int idx = scroll_offset_ + v;
    if (idx < 0 || idx >= static_cast<int>(regular_tabs_.size())) break;
    gfx::Rect row(g.list_area.x(), ty, g.list_area.width(), row_h - 4);
    g.tab_rects.push_back(row);
    g.close_btn_rects.emplace_back(row.right() - 26, row.CenterPoint().y() - 10,
                                   20, 20);
    ty += row_h;
  }

  // Space pills in footer
  const int sp_n = static_cast<int>(spaces_.size());
  if (sp_n > 0) {
    const int pill_w =
        std::min(68, std::max(44, (g.footer_area.width() - 72) / sp_n - 6));
    const int sp_gap = 6;
    const int total_w = sp_n * pill_w + (sp_n - 1) * sp_gap;
    const int sx = g.footer_area.x() + 14 +
                   std::max(0, (g.footer_area.width() - 62 - total_w) / 2);
    for (int i = 0; i < sp_n; ++i) {
      g.space_dot_rects.emplace_back(sx + i * (pill_w + sp_gap),
                                     g.footer_area.y() + 10, pill_w, 24);
    }
  }
  return g;
}

void KinTabSwitcherOverlay::LayoutInputs() {
  auto g = ComputeLayout();
  ConfigureBackdropBlurView(backdrop_, g.panel);
  search_input_->SetBoundsRect(g.search_box);
  space_name_input_->SetBoundsRect(g.space_prompt_box);
}

void KinTabSwitcherOverlay::EnsureSelectionVisible() {
  auto g = ComputeLayout();
  const int ess_n = static_cast<int>(essentials_.size());
  const int reg_n = static_cast<int>(regular_tabs_.size());
  const int max_off = std::max(0, reg_n - g.visible_rows);
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
  if (selected_index_ >= ess_n) {
    int reg_idx = selected_index_ - ess_n;
    if (reg_idx < scroll_offset_) {
      scroll_offset_ = reg_idx;
    } else if (reg_idx >= scroll_offset_ + g.visible_rows) {
      scroll_offset_ = reg_idx - g.visible_rows + 1;
    }
    scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
  }
}

void KinTabSwitcherOverlay::Open(const kin::TabSpaceModel& model,
                                 const TabVisualMap& visuals,
                                 bool focus_search) {
  search_input_->SetText(u"");
  creating_space_ = false;
  space_name_input_->SetVisible(false);
  space_name_input_->SetText(u"");
  press_active_ = false;
  dragging_ = false;
  hovered_tab_index_ = -1;
  hovered_close_index_ = -1;
  hovered_essential_index_ = -1;
  hovered_space_index_ = -1;
  hovered_new_tab_ = false;
  hovered_clear_ = false;
  hovered_new_space_ = false;
  scroll_offset_ = 0;
  SetVisible(true);
  SetSearchActive(focus_search);
  Refresh(model, visuals);
  LayoutInputs();
}

void KinTabSwitcherOverlay::Refresh(const kin::TabSpaceModel& model,
                                    const TabVisualMap& visuals) {
  visuals_ = &visuals;
  spaces_ = model.spaces();
  groups_ = model.GroupsInActiveSpace();
  const auto* sp = model.ActiveSpace();
  space_name_ = sp ? base::UTF8ToUTF16(sp->name) : u"Primary";
  active_space_id_ = sp ? sp->id : 0;
  active_tab_id_ = model.ActiveTab() ? model.ActiveTab()->id : 0;

  std::string q = base::UTF16ToUTF8(search_input_->GetText());
  essentials_ = model.EssentialTabs();
  if (q.empty()) {
    regular_tabs_ = model.RegularTabsInActiveSpace();
  } else {
    regular_tabs_.clear();
    for (const auto& t : model.FilterTabsInActiveSpace(q)) {
      if (!t.essential) regular_tabs_.push_back(t);
    }
  }

  const int total = static_cast<int>(essentials_.size() + regular_tabs_.size());
  if (total == 0) {
    selected_index_ = 0;
  } else if (selected_index_ >= total) {
    selected_index_ = total - 1;
  } else if (q.empty()) {
    for (size_t i = 0; i < essentials_.size(); ++i) {
      if (essentials_[i].id == active_tab_id_)
        selected_index_ = static_cast<int>(i);
    }
    for (size_t i = 0; i < regular_tabs_.size(); ++i) {
      if (regular_tabs_[i].id == active_tab_id_) {
        selected_index_ = static_cast<int>(essentials_.size() + i);
      }
    }
  }
  EnsureSelectionVisible();
  LayoutInputs();
  SchedulePaint();
}

void KinTabSwitcherOverlay::SetSearchActive(bool active) {
  search_active_ = active;
  if (active && GetVisible()) {
    search_input_->FocusWithoutLeakingChar();
  }
  SchedulePaint();
}

void KinTabSwitcherOverlay::MoveSelection(int delta) {
  const int total = static_cast<int>(essentials_.size() + regular_tabs_.size());
  if (total <= 0) return;
  selected_index_ = (selected_index_ + delta) % total;
  if (selected_index_ < 0) selected_index_ += total;
  EnsureSelectionVisible();
  SchedulePaint();
}

uint64_t KinTabSwitcherOverlay::SelectedTabId() const {
  const int ess_n = static_cast<int>(essentials_.size());
  if (selected_index_ < 0) return 0;
  if (selected_index_ < ess_n) return essentials_[selected_index_].id;
  int reg_idx = selected_index_ - ess_n;
  if (reg_idx < static_cast<int>(regular_tabs_.size())) {
    return regular_tabs_[reg_idx].id;
  }
  return 0;
}

std::u16string KinTabSwitcherOverlay::SearchQuery() const {
  return std::u16string(search_input_->GetText());
}

void KinTabSwitcherOverlay::Layout(PassKey) {
  LayoutInputs();
}

void KinTabSwitcherOverlay::ContentsChanged(views::Textfield* sender,
                                            const std::u16string&) {
  if (sender == search_input_) {
    scroll_offset_ = 0;
    if (on_search_changed) on_search_changed();
  }
}

bool KinTabSwitcherOverlay::HandleKeyEvent(views::Textfield* sender,
                                           const ui::KeyEvent& key_event) {
  if (key_event.type() != ui::EventType::kKeyPressed) return false;
  if (sender == space_name_input_) {
    if (key_event.key_code() == ui::VKEY_RETURN) {
      std::u16string name(
          base::TrimWhitespace(space_name_input_->GetText(), base::TRIM_ALL));
      creating_space_ = false;
      space_name_input_->SetVisible(false);
      space_name_input_->SetText(u"");
      if (!name.empty() && on_create_space) on_create_space(name);
      SchedulePaint();
      return true;
    }
    if (key_event.key_code() == ui::VKEY_ESCAPE) {
      CancelCreateSpace();
      return true;
    }
    return false;
  }
  if (sender == search_input_) {
    if (key_event.key_code() == ui::VKEY_DOWN) {
      MoveSelection(+1);
      return true;
    }
    if (key_event.key_code() == ui::VKEY_UP) {
      MoveSelection(-1);
      return true;
    }
    if (key_event.key_code() == ui::VKEY_RETURN) {
      if (uint64_t tid = SelectedTabId(); tid != 0 && on_activate_tab) {
        on_activate_tab(tid);
      }
      return true;
    }
    if (key_event.key_code() == ui::VKEY_ESCAPE) {
      if (on_dismiss) on_dismiss();
      return true;
    }
  }
  return false;
}

void KinTabSwitcherOverlay::OnMouseExited(const ui::MouseEvent&) {
  if (!dragging_) {
    hovered_tab_index_ = -1;
    hovered_close_index_ = -1;
    hovered_essential_index_ = -1;
    hovered_space_index_ = -1;
    hovered_new_tab_ = false;
    hovered_clear_ = false;
    hovered_new_space_ = false;
    SchedulePaint();
  }
}

bool KinTabSwitcherOverlay::OnMouseWheel(const ui::MouseWheelEvent& event) {
  auto g = ComputeLayout();
  if (!g.panel.Contains(event.location())) return false;
  const int reg_n = static_cast<int>(regular_tabs_.size());
  const int max_off = std::max(0, reg_n - g.visible_rows);
  if (max_off > 0) {
    int delta = event.y_offset() > 0 ? -1 : +1;
    int next = std::clamp(scroll_offset_ + delta, 0, max_off);
    if (next != scroll_offset_) {
      scroll_offset_ = next;
      SchedulePaint();
    }
  }
  return true;
}

bool KinTabSwitcherOverlay::OnMousePressed(const ui::MouseEvent& event) {
  auto g = ComputeLayout();
  const gfx::Point pt = event.location();
  if (!g.panel.Contains(pt)) {
    if (on_dismiss) on_dismiss();
    return true;
  }

  if (creating_space_ && !g.space_prompt_box.Contains(pt)) {
    CancelCreateSpace();
  }
  if (g.clear_btn.Contains(pt)) {
    if (on_clear_tabs) on_clear_tabs();
    return true;
  }
  if (g.new_tab_btn.Contains(pt)) {
    if (on_new_tab) on_new_tab();
    return true;
  }
  if (g.new_space_btn.Contains(pt)) {
    creating_space_ = !creating_space_;
    if (creating_space_) {
      LayoutInputs();
      space_name_input_->SetText(u"");
      space_name_input_->SetVisible(true);
      space_name_input_->RequestFocus();
    } else {
      space_name_input_->SetVisible(false);
    }
    SchedulePaint();
    return true;
  }
  for (size_t i = 0; i < g.space_dot_rects.size(); ++i) {
    if (g.space_dot_rects[i].Contains(pt)) {
      if (on_switch_space) on_switch_space(i);
      return true;
    }
  }
  for (size_t v = 0; v < g.close_btn_rects.size(); ++v) {
    int idx = scroll_offset_ + static_cast<int>(v);
    if (idx < static_cast<int>(regular_tabs_.size()) &&
        g.close_btn_rects[v].Contains(pt)) {
      if (on_close_tab) on_close_tab(regular_tabs_[idx].id);
      return true;
    }
  }
  for (size_t i = 0; i < g.essential_rects.size() && i < essentials_.size(); ++i) {
    if (g.essential_rects[i].Contains(pt)) {
      press_active_ = true;
      dragging_ = false;
      drag_tab_id_ = essentials_[i].id;
      drag_tab_title_ = base::UTF8ToUTF16(essentials_[i].title);
      press_pos_ = pt;
      drag_pos_ = pt;
      return true;
    }
  }
  for (size_t v = 0; v < g.tab_rects.size(); ++v) {
    int idx = scroll_offset_ + static_cast<int>(v);
    if (idx < static_cast<int>(regular_tabs_.size()) &&
        g.tab_rects[v].Contains(pt)) {
      press_active_ = true;
      dragging_ = false;
      drag_tab_id_ = regular_tabs_[idx].id;
      drag_tab_title_ = base::UTF8ToUTF16(regular_tabs_[idx].title);
      press_pos_ = pt;
      drag_pos_ = pt;
      return true;
    }
  }
  return true;
}

void KinTabSwitcherOverlay::OnMouseMoved(const ui::MouseEvent& event) {
  if (press_active_) return;
  auto g = ComputeLayout();
  const gfx::Point pt = event.location();

  int new_tab = -1, new_close = -1, new_ess = -1, new_space = -1;
  bool new_nt = g.new_tab_btn.Contains(pt);
  bool new_clr = g.clear_btn.Contains(pt);
  bool new_ns = g.new_space_btn.Contains(pt);

  for (size_t i = 0; i < g.essential_rects.size() && i < essentials_.size(); ++i) {
    if (g.essential_rects[i].Contains(pt)) {
      new_ess = static_cast<int>(i);
      break;
    }
  }
  for (size_t v = 0; v < g.tab_rects.size(); ++v) {
    int idx = scroll_offset_ + static_cast<int>(v);
    if (idx < static_cast<int>(regular_tabs_.size()) &&
        g.tab_rects[v].Contains(pt)) {
      new_tab = idx;
      if (g.close_btn_rects[v].Contains(pt)) new_close = idx;
      break;
    }
  }
  for (size_t i = 0; i < g.space_dot_rects.size(); ++i) {
    if (g.space_dot_rects[i].Contains(pt)) {
      new_space = static_cast<int>(i);
      break;
    }
  }

  if (new_tab != hovered_tab_index_ || new_close != hovered_close_index_ ||
      new_ess != hovered_essential_index_ || new_space != hovered_space_index_ ||
      new_nt != hovered_new_tab_ || new_clr != hovered_clear_ ||
      new_ns != hovered_new_space_) {
    hovered_tab_index_ = new_tab;
    hovered_close_index_ = new_close;
    hovered_essential_index_ = new_ess;
    hovered_space_index_ = new_space;
    hovered_new_tab_ = new_nt;
    hovered_clear_ = new_clr;
    hovered_new_space_ = new_ns;
    SchedulePaint();
  }
}

bool KinTabSwitcherOverlay::OnMouseDragged(const ui::MouseEvent& event) {
  if (!press_active_) return false;
  drag_pos_ = event.location();
  int manhattan = std::abs(drag_pos_.x() - press_pos_.x()) +
                  std::abs(drag_pos_.y() - press_pos_.y());
  if (!dragging_ && manhattan > 6) {
    dragging_ = true;
  }
  if (!dragging_) return true;

  auto g = ComputeLayout();
  gfx::Rect ess_zone = g.essentials_area;
  ess_zone.Inset(gfx::Insets::TLBR(-6, -6, -8, -6));
  drop_over_essentials_ = ess_zone.Contains(drag_pos_);
  drop_list_index_ = -1;
  gfx::Rect list_zone = g.list_area;
  list_zone.Inset(gfx::Insets::TLBR(-12, -6, -12, -6));
  if (!drop_over_essentials_ && list_zone.Contains(drag_pos_)) {
    int rel_y = drag_pos_.y() - g.list_area.y();
    int vis_idx =
        std::clamp((rel_y + 19) / 38, 0, static_cast<int>(g.tab_rects.size()));
    drop_list_index_ = std::clamp(scroll_offset_ + vis_idx, 0,
                                  static_cast<int>(regular_tabs_.size()));
  }
  SchedulePaint();
  return true;
}

void KinTabSwitcherOverlay::OnMouseReleased(const ui::MouseEvent&) {
  if (!press_active_) return;
  bool was_dragging = dragging_;
  uint64_t tid = drag_tab_id_;
  bool to_ess = drop_over_essentials_;
  int to_idx = drop_list_index_;

  press_active_ = false;
  dragging_ = false;
  drop_over_essentials_ = false;
  drop_list_index_ = -1;
  SchedulePaint();

  if (!was_dragging) {
    if (on_activate_tab && tid != 0) on_activate_tab(tid);
    return;
  }
  if (to_ess) {
    if (on_set_essential) on_set_essential(tid, true);
  } else if (to_idx >= 0) {
    if (on_reorder_tab) on_reorder_tab(tid, static_cast<size_t>(to_idx));
  }
}

void KinTabSwitcherOverlay::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  auto g = ComputeLayout();

  DrawKinPanel(canvas, g.panel, th.panel_radius, /*has_live_blur_layer=*/true);

  // 1. Topmost: Space Header + "Clear" Ghost button
  {
    cc::PaintFlags dot;
    dot.setAntiAlias(true);
    dot.setStyle(cc::PaintFlags::kFill_Style);
    dot.setColor(th.accent);
    canvas->DrawCircle(
        gfx::PointF(g.space_header.x() + 6.0f, g.space_header.CenterPoint().y()),
        4.2f, dot);
  }
  DrawElidedLeft(
      canvas, space_name_, UiFont(14, gfx::Font::Weight::SEMIBOLD),
      th.text_primary,
      gfx::Rect(g.space_header.x() + 18, g.space_header.y(),
                g.space_header.width() - 72, g.space_header.height()));
  DrawKinButton(canvas, g.clear_btn, u"Clear", KinButtonVariant::kGhost,
                {hovered_clear_, false, false}, 6);

  // 2. Search Input Shell + Squared Outline "+" New Tab button (icon_sm=14)
  DrawKinInputShell(canvas, g.search_box,
                    search_active_ || search_input_->HasFocus(), false, 9);
  if (!search_active_ && !search_input_->HasFocus() &&
      search_input_->GetText().empty()) {
    DrawKeycapBadge(canvas, g.search_box.right() - 8,
                    g.search_box.CenterPoint().y(), u"s");
  }
  {
    SkColor fg = th.text_secondary;
    DrawKinButtonShell(canvas, g.new_tab_btn, KinButtonVariant::kOutline,
                       {hovered_new_tab_, false, false}, 9, &fg);
    DrawPlusIcon(canvas, CenteredIconBox(g.new_tab_btn, th.icon_sm), fg);
  }

  // 3. Essentials Grid
  if (essentials_.empty()) {
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setStyle(cc::PaintFlags::kFill_Style);
    fill.setColor(drop_over_essentials_ ? SkColorSetA(th.accent, 44)
                                        : SkColorSetARGB(10, 255, 255, 255));
    canvas->DrawRoundRect(gfx::RectF(g.essentials_area),
                          static_cast<float>(th.card_radius), fill);

    cc::PaintFlags stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(cc::PaintFlags::kStroke_Style);
    stroke.setStrokeWidth(drop_over_essentials_ ? 1.6f : 1.0f);
    stroke.setColor(drop_over_essentials_ ? th.accent
                                          : SkColorSetARGB(28, 255, 255, 255));
    gfx::RectF ef(g.essentials_area);
    ef.Inset(0.5f);
    canvas->DrawRoundRect(ef, static_cast<float>(th.card_radius), stroke);

    if (drop_over_essentials_) {
      canvas->DrawStringRectWithFlags(
          u"Drop to pin as Essential", UiFont(12), th.text_primary,
          g.essentials_area,
          gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    } else {
      gfx::Rect text_r(g.essentials_area.x() + 12, g.essentials_area.y(),
                       g.essentials_area.width() - 44,
                       g.essentials_area.height());
      DrawElidedLeft(canvas, u"Drag tabs here for Essentials", UiFont(12),
                     th.text_muted, text_r);
      DrawKeycapBadge(canvas, g.essentials_area.right() - 10,
                      g.essentials_area.CenterPoint().y(), u"e");
    }
  } else {
    if (drop_over_essentials_) {
      gfx::RectF glow_r(g.essentials_area);
      glow_r.Inset(-4.0f);
      cc::PaintFlags gf;
      gf.setAntiAlias(true);
      gf.setStyle(cc::PaintFlags::kFill_Style);
      gf.setColor(SkColorSetA(th.accent, 26));
      canvas->DrawRoundRect(glow_r, static_cast<float>(th.card_radius + 3), gf);

      cc::PaintFlags gs;
      gs.setAntiAlias(true);
      gs.setStyle(cc::PaintFlags::kStroke_Style);
      gs.setStrokeWidth(1.8f);
      gs.setColor(th.accent);
      canvas->DrawRoundRect(glow_r, static_cast<float>(th.card_radius + 3), gs);
    }
    for (size_t i = 0; i < g.essential_rects.size() && i < essentials_.size();
         ++i) {
      const auto& tab = essentials_[i];
      const gfx::Rect& tr = g.essential_rects[i];
      bool sel = (static_cast<int>(i) == selected_index_);
      bool active = (tab.id == active_tab_id_);
      bool hov = (static_cast<int>(i) == hovered_essential_index_);

      cc::PaintFlags fill;
      fill.setAntiAlias(true);
      fill.setStyle(cc::PaintFlags::kFill_Style);
      fill.setColor((sel || active) ? SkColorSetARGB(36, 255, 255, 255)
                                    : (hov ? SkColorSetARGB(26, 255, 255, 255)
                                           : th.surface_card));
      canvas->DrawRoundRect(gfx::RectF(tr), static_cast<float>(th.card_radius),
                            fill);

      if (sel || active || hov) {
        cc::PaintFlags st;
        st.setAntiAlias(true);
        st.setStyle(cc::PaintFlags::kStroke_Style);
        st.setStrokeWidth(sel ? 1.5f : 1.0f);
        st.setColor(sel ? th.accent
                        : SkColorSetARGB(hov ? 54 : 42, 255, 255, 255));
        gfx::RectF tf(tr);
        tf.Inset(0.5f);
        canvas->DrawRoundRect(tf, static_cast<float>(th.card_radius), st);
      }

      DrawFaviconOrFallback(canvas, CenteredIconBox(tr, th.icon_lg),
                            LookupFavicon(visuals_, tab.id), th.text_primary);
    }
  }

  // Divider between Essentials and Regular Tabs
  canvas->DrawLine(
      gfx::PointF(g.essentials_area.x(), g.essentials_area.bottom() + 9.0f),
      gfx::PointF(g.essentials_area.right(), g.essentials_area.bottom() + 9.0f),
      th.divider);

  // 4. Regular Tabs List
  const int ess_n = static_cast<int>(essentials_.size());
  for (size_t v = 0; v < g.tab_rects.size(); ++v) {
    int idx = scroll_offset_ + static_cast<int>(v);
    if (idx < 0 || idx >= static_cast<int>(regular_tabs_.size())) break;
    const auto& tab = regular_tabs_[idx];
    const gfx::Rect& row = g.tab_rects[v];
    bool sel = (ess_n + idx == selected_index_);
    bool active = (tab.id == active_tab_id_);
    bool hov = (!dragging_ && idx == hovered_tab_index_);
    bool being_dragged = (dragging_ && drag_tab_id_ == tab.id);

    if (being_dragged) {
      cc::PaintFlags fill;
      fill.setAntiAlias(true);
      fill.setStyle(cc::PaintFlags::kFill_Style);
      fill.setColor(SkColorSetARGB(8, 255, 255, 255));
      canvas->DrawRoundRect(gfx::RectF(row), static_cast<float>(th.row_radius),
                            fill);

      cc::PaintFlags st;
      st.setAntiAlias(true);
      st.setStyle(cc::PaintFlags::kStroke_Style);
      st.setStrokeWidth(1.0f);
      st.setColor(SkColorSetA(th.accent, 110));
      gfx::RectF rf(row);
      rf.Inset(0.5f);
      canvas->DrawRoundRect(rf, static_cast<float>(th.row_radius), st);
    } else if (sel || active || hov) {
      cc::PaintFlags fill;
      fill.setAntiAlias(true);
      fill.setStyle(cc::PaintFlags::kFill_Style);
      fill.setColor(sel ? th.selection_fill
                        : (hov ? SkColorSetARGB(22, 255, 255, 255)
                               : SkColorSetARGB(14, 255, 255, 255)));
      canvas->DrawRoundRect(gfx::RectF(row), static_cast<float>(th.row_radius),
                            fill);
    }

    if (being_dragged) canvas->SaveLayerAlpha(72);
    DrawFaviconOrFallback(
        canvas,
        gfx::RectF(row.x() + 10.0f, row.CenterPoint().y() - th.icon_md * 0.5f,
                   static_cast<float>(th.icon_md),
                   static_cast<float>(th.icon_md)),
        LookupFavicon(visuals_, tab.id),
        (sel || hov) ? th.text_primary : th.text_secondary);

    std::u16string title =
        base::UTF8ToUTF16(tab.title.empty() ? tab.url : tab.title);
    int right_pad = hov ? 32 : 12;

    if (!hov && tab.group_id != 0) {
      for (const auto& grp : groups_) {
        if (grp.id == tab.group_id) {
          SkColor gc = ParseHexColor(grp.color, th.accent);
          std::u16string gname = base::UTF8ToUTF16(grp.name);
          gfx::FontList gf = MonoFont(10, gfx::Font::Weight::MEDIUM);
          int gw = gfx::GetStringWidth(gname, gf) + 12;
          gfx::Rect gr(row.right() - gw - 8, row.CenterPoint().y() - 9, gw, 18);
          cc::PaintFlags gfill;
          gfill.setAntiAlias(true);
          gfill.setStyle(cc::PaintFlags::kFill_Style);
          gfill.setColor(SkColorSetA(gc, 38));
          canvas->DrawRoundRect(gfx::RectF(gr), 5.0f, gfill);
          canvas->DrawStringRectWithFlags(
              gname, gf, gc, gr,
              gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
          right_pad = gw + 16;
          break;
        }
      }
    }

    DrawElidedLeft(
        canvas, title,
        UiFont(13, (sel || active) ? gfx::Font::Weight::MEDIUM
                                   : gfx::Font::Weight::NORMAL),
        (sel || active || hov) ? th.text_primary : SkColorSetRGB(208, 214, 226),
        gfx::Rect(row.x() + 34, row.y(), row.width() - 34 - right_pad,
                  row.height()));
    if (being_dragged) canvas->Restore();

    // Hover inline `×` close button (Danger variant, icon_xs=12)
    if (hov) {
      const gfx::Rect& cr = g.close_btn_rects[v];
      bool close_hov = (idx == hovered_close_index_);
      SkColor fg = th.text_secondary;
      DrawKinButtonShell(canvas, cr, KinButtonVariant::kDanger,
                         {close_hov, false, false}, 5, &fg);
      DrawCloseIcon(canvas, CenteredIconBox(cr, th.icon_xs), fg);
    }
  }

  // Luminous drag insertion indicator
  if (dragging_ && drop_list_index_ >= 0) {
    int rel_row = drop_list_index_ - scroll_offset_;
    if (rel_row >= 0 && rel_row <= g.visible_rows) {
      float line_y = static_cast<float>(g.list_area.y() + rel_row * 38 - 2);
      float lx = static_cast<float>(g.list_area.x() + 8);
      float rx = static_cast<float>(g.list_area.right() - 8);
      cc::PaintFlags glow;
      glow.setAntiAlias(true);
      glow.setStrokeWidth(5.0f);
      glow.setStrokeCap(cc::PaintFlags::kRound_Cap);
      glow.setColor(SkColorSetA(th.accent, 80));
      canvas->DrawLine(gfx::PointF(lx, line_y), gfx::PointF(rx, line_y), glow);

      cc::PaintFlags core;
      core.setAntiAlias(true);
      core.setStrokeWidth(2.2f);
      core.setStrokeCap(cc::PaintFlags::kRound_Cap);
      core.setColor(th.accent);
      canvas->DrawLine(gfx::PointF(lx, line_y), gfx::PointF(rx, line_y), core);

      cc::PaintFlags dot;
      dot.setAntiAlias(true);
      dot.setStyle(cc::PaintFlags::kFill_Style);
      dot.setColor(SkColorSetRGB(235, 242, 255));
      canvas->DrawCircle(gfx::PointF(lx, line_y), 3.2f, dot);
      canvas->DrawCircle(gfx::PointF(rx, line_y), 3.2f, dot);
    }
  }

  // Inline "New space name..." input shell
  if (creating_space_) {
    DrawKinInputShell(canvas, g.space_prompt_box, true, false, 9);
    if (space_name_input_->GetText().empty()) {
      DrawKeycapBadge(canvas, g.space_prompt_box.right() - 8,
                      g.space_prompt_box.CenterPoint().y(), u"↵");
    }
  }

  // 5. Bottom Space Switcher Strip + Outline "+" button (icon_sm=14)
  canvas->DrawLine(
      gfx::PointF(g.footer_area.x() + 14.0f, g.footer_area.y()),
      gfx::PointF(g.footer_area.right() - 14.0f, g.footer_area.y()),
      th.divider);

  for (size_t i = 0; i < g.space_dot_rects.size() && i < spaces_.size(); ++i) {
    bool is_cur = (spaces_[i].id == active_space_id_);
    bool hov = (static_cast<int>(i) == hovered_space_index_);
    DrawKinButton(canvas, g.space_dot_rects[i],
                  base::UTF8ToUTF16(spaces_[i].name), KinButtonVariant::kGhost,
                  {hov, is_cur, false}, 7);
  }

  {
    SkColor fg = th.text_secondary;
    DrawKinButtonShell(canvas, g.new_space_btn, KinButtonVariant::kOutline,
                       {hovered_new_space_, creating_space_, false}, 7, &fg);
    DrawPlusIcon(canvas, CenteredIconBox(g.new_space_btn, th.icon_sm), fg);
  }

  // 6. Floating drag ghost card
  if (dragging_) {
    gfx::Rect ghost(drag_pos_.x() - 122, drag_pos_.y() - 19, 244, 38);
    gfx::Rect shadow_r = ghost;
    shadow_r.Offset(0, 4);
    shadow_r.Inset(gfx::Insets::TLBR(-1, -2, -3, -2));
    cc::PaintFlags sh;
    sh.setAntiAlias(true);
    sh.setStyle(cc::PaintFlags::kFill_Style);
    sh.setColor(SkColorSetARGB(95, 0, 0, 0));
    canvas->DrawRoundRect(gfx::RectF(shadow_r), 11.0f, sh);

    cc::PaintFlags gbg;
    gbg.setAntiAlias(true);
    gbg.setStyle(cc::PaintFlags::kFill_Style);
    gbg.setColor(SkColorSetARGB(238, 28, 32, 42));
    canvas->DrawRoundRect(gfx::RectF(ghost), 10.0f, gbg);

    cc::PaintFlags gst;
    gst.setAntiAlias(true);
    gst.setStyle(cc::PaintFlags::kStroke_Style);
    gst.setStrokeWidth(1.5f);
    gst.setColor(th.accent);
    canvas->DrawRoundRect(gfx::RectF(ghost), 10.0f, gst);

    DrawFaviconOrFallback(
        canvas,
        gfx::RectF(ghost.x() + 10.0f, ghost.CenterPoint().y() - 8.0f, 16.0f, 16.0f),
        LookupFavicon(visuals_, drag_tab_id_), th.text_primary);
    DrawElidedLeft(canvas, drag_tab_title_,
                   UiFont(12, gfx::Font::Weight::MEDIUM), th.text_primary,
                   gfx::Rect(ghost.x() + 32, ghost.y(), ghost.width() - 44,
                             ghost.height()));
  }
}

BEGIN_METADATA(KinTabSwitcherOverlay)
END_METADATA

// ============================================================================
// KinCtrlTabSwitcherOverlay (`Ctrl+Tab`) — Capped to 5 Recent Tabs
// ============================================================================

KinCtrlTabSwitcherOverlay::KinCtrlTabSwitcherOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);
  backdrop_ = AddChildView(std::make_unique<views::View>());
}

KinCtrlTabSwitcherOverlay::~KinCtrlTabSwitcherOverlay() = default;

int KinCtrlTabSwitcherOverlay::TotalItems() const {
  return static_cast<int>(tabs_.size());
}

uint64_t KinCtrlTabSwitcherOverlay::SelectedTabId() const {
  if (tabs_.empty() || selected_index_ < 0 ||
      selected_index_ >= static_cast<int>(tabs_.size())) {
    return 0;
  }
  return tabs_[selected_index_].id;
}

gfx::Rect KinCtrlTabSwitcherOverlay::PanelRect() const {
  int items = std::clamp(TotalItems(), 1, 5);
  const int card_w = 192;
  const int gap = 16;
  const int pad_x = 22;
  int desired_w = pad_x * 2 + items * card_w + (items - 1) * gap;
  int w = std::min(desired_w, std::max(240, width() - 64));
  int h = 178;
  return gfx::Rect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

void KinCtrlTabSwitcherOverlay::ShowCycle(std::vector<kin::TabInfo> mru_tabs,
                                          const TabVisualMap& visuals,
                                          int delta) {
  if (mru_tabs.size() > 5) mru_tabs.resize(5);
  tabs_ = std::move(mru_tabs);
  if (tabs_.empty()) {
    SetVisible(false);
    return;
  }
  visuals_ = &visuals;
  selected_index_ = 0;
  Step(delta);
  SetVisible(true);
  ConfigureBackdropBlurView(backdrop_, PanelRect());
  SchedulePaint();
}

void KinCtrlTabSwitcherOverlay::Step(int delta) {
  int n = TotalItems();
  if (n <= 0) return;
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  SchedulePaint();
}

void KinCtrlTabSwitcherOverlay::Layout(PassKey) {
  ConfigureBackdropBlurView(backdrop_, PanelRect());
}

bool KinCtrlTabSwitcherOverlay::OnMousePressed(const ui::MouseEvent& event) {
  gfx::Rect r = PanelRect();
  if (!r.Contains(event.location())) {
    if (on_cancel) on_cancel();
    return true;
  }
  int total = TotalItems();
  if (total <= 0) return true;
  int visible = std::min(total, 5);
  const int pad_x = 22;
  const int gap = 16;
  int card_w = (r.width() - pad_x * 2 - (visible - 1) * gap) / std::max(1, visible);
  int start = std::max(0, selected_index_ - visible + 1);
  int rel_x = event.location().x() - (r.x() + pad_x);
  int slot = rel_x / std::max(1, card_w + gap);
  int idx = start + slot;
  if (slot >= 0 && slot < visible && idx < total) {
    if (on_commit_tab) {
      on_commit_tab(tabs_[idx].id);
    }
  }
  return true;
}

void KinCtrlTabSwitcherOverlay::OnPaint(gfx::Canvas* canvas) {
  int total = TotalItems();
  if (total <= 0) return;
  const auto& th = KinTheme::Current();
  gfx::Rect r = PanelRect();
  DrawKinPanel(canvas, r, th.panel_radius, /*has_live_blur_layer=*/true);

  int visible = std::min(total, 5);
  int start = std::max(0, selected_index_ - visible + 1);
  const int pad_x = 22;
  const int gap = 16;
  const int thumb_top = r.y() + 20;
  const int thumb_h = 112;
  const int card_w =
      (r.width() - pad_x * 2 - (visible - 1) * gap) / std::max(1, visible);

  for (int slot = 0; slot < visible && (start + slot) < total; ++slot) {
    int idx = start + slot;
    bool sel = (idx == selected_index_);
    int x = r.x() + pad_x + slot * (card_w + gap);
    gfx::Rect thumb_rect(x, thumb_top, card_w, thumb_h);

    if (sel) {
      gfx::RectF ring(thumb_rect);
      ring.Inset(-2.5f);
      cc::PaintFlags rf;
      rf.setAntiAlias(true);
      rf.setStyle(cc::PaintFlags::kStroke_Style);
      rf.setStrokeWidth(2.8f);
      rf.setColor(th.accent);
      canvas->DrawRoundRect(ring, static_cast<float>(th.card_radius) + 2.5f, rf);
    }

    const auto& tab = tabs_[idx];
    gfx::ImageSkia thumb = LookupThumbnail(visuals_, tab.id);
    gfx::ImageSkia fav = LookupFavicon(visuals_, tab.id);

    canvas->Save();
    SkPath clip = SkPath::RRect(SkRRect::MakeRectXY(
        gfx::RectToSkRect(thumb_rect), static_cast<float>(th.card_radius),
        static_cast<float>(th.card_radius)));
    canvas->ClipPath(clip, /*do_anti_alias=*/true);
    if (!thumb.isNull() && thumb.width() > 0 && thumb.height() > 0) {
      cc::PaintFlags pf;
      pf.setAntiAlias(true);
      canvas->DrawImageInt(thumb, 0, 0, thumb.width(), thumb.height(),
                           thumb_rect.x(), thumb_rect.y(), thumb_rect.width(),
                           thumb_rect.height(), /*filter=*/true, pf);
    } else {
      cc::PaintFlags bg;
      bg.setStyle(cc::PaintFlags::kFill_Style);
      bg.setColor(th.surface_card);
      canvas->DrawRect(gfx::RectF(thumb_rect), bg);
      DrawFaviconOrFallback(
          canvas, CenteredIconBox(thumb_rect, 28), fav, th.text_muted);
    }
    if (!sel) {
      cc::PaintFlags st;
      st.setAntiAlias(true);
      st.setStyle(cc::PaintFlags::kStroke_Style);
      st.setStrokeWidth(1.0f);
      st.setColor(SkColorSetARGB(24, 255, 255, 255));
      canvas->DrawRoundRect(gfx::RectF(thumb_rect),
                            static_cast<float>(th.card_radius), st);
    }
    canvas->Restore();

    int label_y = thumb_rect.bottom() + 10;
    DrawFaviconOrFallback(
        canvas, gfx::RectF(x + 2.0f, label_y + 2.0f, 16.0f, 16.0f), fav,
        th.text_secondary);
    std::u16string title =
        base::UTF8ToUTF16(tab.title.empty() ? tab.url : tab.title);
    DrawElidedLeft(
        canvas, title,
        UiFont(13, sel ? gfx::Font::Weight::SEMIBOLD : gfx::Font::Weight::NORMAL),
        sel ? th.text_primary : th.text_secondary,
        gfx::Rect(x + 24, label_y, card_w - 26, 20));
  }
}

BEGIN_METADATA(KinCtrlTabSwitcherOverlay)
END_METADATA

// ============================================================================
// KinCommandPaletteOverlay (`t` / `l`)
// ============================================================================

KinCommandPaletteOverlay::KinCommandPaletteOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);

  backdrop_ = AddChildView(std::make_unique<views::View>());
  input_ = AddChildView(std::make_unique<KinTextfield>(16));
  input_->SetPlaceholderText(u"Search or Enter URL...");
  input_->set_controller(this);
}

KinCommandPaletteOverlay::~KinCommandPaletteOverlay() = default;

gfx::Rect KinCommandPaletteOverlay::PanelRect() const {
  int w = std::min(640, std::max(320, width() - 80));
  int visible = std::min<int>(static_cast<int>(results_.size()), 6);
  int h = (visible == 0) ? 58 : (62 + visible * 42 + 12);
  int top = CommandBarAnchorTopY(height());
  if (top + h > height() - 24) {
    top = std::max(24, height() - h - 24);
  }
  return gfx::Rect((width() - w) / 2, top, w, h);
}

void KinCommandPaletteOverlay::LayoutInput() {
  gfx::Rect r = PanelRect();
  ConfigureBackdropBlurView(backdrop_, r);
  int left_pad = DetectSitePill(std::u16string(input_->GetText())).has_value()
                     ? 124
                     : 46;
  input_->SetBoundsRect(
      gfx::Rect(r.x() + left_pad, r.y() + 10, r.width() - left_pad - 20, 38));
}

void KinCommandPaletteOverlay::Open(const std::u16string& initial_query,
                                    bool edit_current_url_mode) {
  edit_url_mode_ = edit_current_url_mode;
  selected_index_ = 0;
  input_->SetPlaceholderText(edit_url_mode_ ? u"Edit current URL..."
                                            : u"Search or Enter URL...");
  input_->SetText(initial_query);
  SetVisible(true);
  LayoutInput();
  input_->FocusWithoutLeakingChar();
  if (edit_url_mode_ && !initial_query.empty()) {
    input_->SelectAll(false);
  }
  if (on_query_changed) on_query_changed(initial_query);
}

void KinCommandPaletteOverlay::SetResults(
    std::vector<kin::PaletteResult> results,
    const TabVisualMap& visuals) {
  results_ = std::move(results);
  visuals_ = &visuals;
  if (selected_index_ >= static_cast<int>(results_.size())) selected_index_ = 0;
  LayoutInput();
  SchedulePaint();
}

void KinCommandPaletteOverlay::MoveSelection(int delta) {
  if (results_.empty()) return;
  int n = std::min<int>(static_cast<int>(results_.size()), 6);
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  SchedulePaint();
}

const kin::PaletteResult* KinCommandPaletteOverlay::SelectedResult() const {
  if (results_.empty() || selected_index_ < 0 ||
      selected_index_ >= static_cast<int>(results_.size())) {
    return nullptr;
  }
  return &results_[selected_index_];
}

std::u16string KinCommandPaletteOverlay::Query() const {
  return std::u16string(input_->GetText());
}

void KinCommandPaletteOverlay::Layout(PassKey) {
  LayoutInput();
}

void KinCommandPaletteOverlay::ContentsChanged(
    views::Textfield* sender,
    const std::u16string& new_contents) {
  if (sender == input_) {
    selected_index_ = 0;
    if (on_query_changed) on_query_changed(new_contents);
  }
}

bool KinCommandPaletteOverlay::HandleKeyEvent(views::Textfield*,
                                              const ui::KeyEvent& key_event) {
  if (key_event.type() != ui::EventType::kKeyPressed) return false;
  if (key_event.key_code() == ui::VKEY_DOWN) {
    MoveSelection(+1);
    return true;
  }
  if (key_event.key_code() == ui::VKEY_UP) {
    MoveSelection(-1);
    return true;
  }
  if (key_event.key_code() == ui::VKEY_RETURN) {
    if (const auto* sel = SelectedResult(); sel && on_execute) {
      bool default_new = !edit_url_mode_;
      bool open_new =
          key_event.IsControlDown() ? !default_new : default_new;
      kin::PaletteResult copy = *sel;
      on_execute(copy, open_new);
    }
    return true;
  }
  if (key_event.key_code() == ui::VKEY_ESCAPE) {
    if (on_dismiss) on_dismiss();
    return true;
  }
  return false;
}

bool KinCommandPaletteOverlay::OnMousePressed(const ui::MouseEvent& event) {
  gfx::Rect r = PanelRect();
  if (!r.Contains(event.location())) {
    if (on_dismiss) on_dismiss();
    return true;
  }
  int list_top = r.y() + 62;
  int idx = (event.location().y() - list_top) / 42;
  if (idx >= 0 && idx < std::min<int>(static_cast<int>(results_.size()), 6)) {
    bool default_new = !edit_url_mode_;
    bool invert = event.IsControlDown();
    if (on_execute) on_execute(results_[idx], invert ? !default_new : default_new);
  }
  return true;
}

void KinCommandPaletteOverlay::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  gfx::Rect r = PanelRect();
  DrawKinPanel(canvas, r, th.panel_radius, /*has_live_blur_layer=*/true);

  std::u16string text(input_->GetText());
  if (auto pill = DetectSitePill(text)) {
    gfx::Rect pr(r.x() + 16, r.y() + 16, 98, 26);
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setStyle(cc::PaintFlags::kFill_Style);
    fill.setColor(SkColorSetA(pill->color, 46));
    canvas->DrawRoundRect(gfx::RectF(pr), 7.0f, fill);

    cc::PaintFlags st;
    st.setAntiAlias(true);
    st.setStyle(cc::PaintFlags::kStroke_Style);
    st.setStrokeWidth(1.0f);
    st.setColor(pill->color);
    gfx::RectF pf(pr);
    pf.Inset(0.5f);
    canvas->DrawRoundRect(pf, 7.0f, st);

    canvas->DrawStringRectWithFlags(
        pill->name, UiFont(12, gfx::Font::Weight::SEMIBOLD), th.text_primary, pr,
        gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  } else {
    gfx::RectF icon_box(r.x() + 18.0f, r.y() + 21.0f,
                        static_cast<float>(th.icon_md),
                        static_cast<float>(th.icon_md));
    std::u16string trimmed(base::TrimWhitespace(text, base::TRIM_ALL));
    if (edit_url_mode_) {
      DrawGlobeIcon(canvas, icon_box, th.accent);
    } else if (!trimmed.empty() && trimmed[0] == u'>') {
      DrawCommandIcon(canvas, icon_box, th.text_secondary);
    } else {
      DrawSearchIcon(canvas, icon_box, th.text_secondary);
    }
  }

  int visible = std::min<int>(static_cast<int>(results_.size()), 6);
  if (visible == 0) return;

  canvas->DrawLine(gfx::PointF(r.x() + 14.0f, r.y() + 56.0f),
                   gfx::PointF(r.right() - 14.0f, r.y() + 56.0f), th.divider);

  int y = r.y() + 62;
  const int row_h = 42;
  for (int i = 0; i < visible; ++i) {
    const auto& item = results_[i];
    bool sel = (i == selected_index_);
    gfx::Rect row(r.x() + 8, y, r.width() - 16, row_h - 4);
    if (sel) {
      cc::PaintFlags rf;
      rf.setAntiAlias(true);
      rf.setStyle(cc::PaintFlags::kFill_Style);
      rf.setColor(th.selection_fill);
      canvas->DrawRoundRect(gfx::RectF(row), static_cast<float>(th.row_radius),
                            rf);
    }

    gfx::RectF icon_box(row.x() + 12.0f, row.CenterPoint().y() - 8.0f,
                        static_cast<float>(th.icon_md),
                        static_cast<float>(th.icon_md));
    SkColor icon_col = sel ? th.text_primary : th.text_secondary;
    switch (item.kind) {
      case kin::PaletteResultKind::kOpenTab:
        DrawFaviconOrFallback(canvas, icon_box,
                              LookupFavicon(visuals_, item.tab_id), icon_col);
        break;
      case kin::PaletteResultKind::kCommand:
        if (item.action_id == "settings.open" ||
            item.action_id == "settings.more") {
          DrawSettingsIcon(canvas, icon_box, icon_col);
        } else {
          DrawCommandIcon(canvas, icon_box, icon_col);
        }
        break;
      case kin::PaletteResultKind::kNavigateUrl:
        DrawGlobeIcon(canvas, icon_box, icon_col);
        break;
      default:
        DrawSearchIcon(canvas, icon_box, icon_col);
        break;
    }

    int right_reserve = 20;
    if (!item.shortcut.empty()) {
      right_reserve = 92;
      DrawKeycapBadge(canvas, row.right() - 10, row.CenterPoint().y(),
                      base::UTF8ToUTF16(item.shortcut));
    }

    std::u16string title = base::UTF8ToUTF16(item.title);
    std::u16string inline_sub;
    if (item.kind == kin::PaletteResultKind::kNavigateUrl &&
        !item.subtitle.empty() && item.subtitle != "Navigate directly") {
      inline_sub = base::UTF8ToUTF16(FormatDomain(item.subtitle));
    } else if (item.kind == kin::PaletteResultKind::kCommand &&
               !item.subtitle.empty()) {
      inline_sub = base::UTF8ToUTF16(item.subtitle);
    }

    const int text_x = row.x() + 38;
    const int avail_w = row.right() - right_reserve - text_x;
    const gfx::FontList tf =
        UiFont(13, sel ? gfx::Font::Weight::MEDIUM : gfx::Font::Weight::NORMAL);
    const int title_max =
        inline_sub.empty() ? avail_w : std::min(avail_w, std::max(180, (avail_w * 2) / 3));
    const std::u16string elided_title =
        gfx::ElideText(title, tf, std::max(16, title_max), gfx::ELIDE_TAIL);
    const int tw = gfx::GetStringWidth(elided_title, tf);

    canvas->DrawStringRectWithFlags(
        elided_title, tf, sel ? th.text_primary : SkColorSetRGB(218, 222, 232),
        gfx::Rect(text_x, row.y(), tw + 4, row.height()),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

    if (!inline_sub.empty()) {
      int sub_x = text_x + tw + 8;
      int sub_w = row.right() - right_reserve - sub_x;
      if (sub_w > 48) {
        DrawElidedLeft(canvas, u"— " + inline_sub, UiFont(12), th.text_muted,
                       gfx::Rect(sub_x, row.y(), sub_w, row.height()));
      }
    }
    y += row_h;
  }
}

BEGIN_METADATA(KinCommandPaletteOverlay)
END_METADATA

// ============================================================================
// KinKeybindsOverlay (`?` / `space k`)
// ============================================================================

KinKeybindsOverlay::KinKeybindsOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);

  backdrop_ = AddChildView(std::make_unique<views::View>());
  input_ = AddChildView(std::make_unique<KinTextfield>(14));
  input_->SetPlaceholderText(u"Search commands or shortcuts...");
  input_->set_controller(this);
}

KinKeybindsOverlay::~KinKeybindsOverlay() = default;

gfx::Rect KinKeybindsOverlay::PanelRect() const {
  int w = std::min(740, std::max(360, width() - 80));
  int h = std::min(580, std::max(320, height() - 84));
  return gfx::Rect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

int KinKeybindsOverlay::MaxVisibleRows() const {
  return std::max(1, (PanelRect().height() - 108) / 36);
}

void KinKeybindsOverlay::EnsureSelectionVisible() {
  int visible = MaxVisibleRows();
  int total = static_cast<int>(rows_.size());
  int max_off = std::max(0, total - visible);
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
  if (selected_row_ < scroll_offset_) {
    scroll_offset_ = selected_row_;
    if (scroll_offset_ > 0 && rows_[scroll_offset_ - 1].is_header) {
      scroll_offset_ -= 1;
    }
  } else if (selected_row_ >= scroll_offset_ + visible) {
    scroll_offset_ = selected_row_ - visible + 1;
  }
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
}

void KinKeybindsOverlay::Open(const kin::KeymapEngine& keymap,
                              const std::u16string& config_path) {
  keymap_ = &keymap;
  config_path_ = config_path;
  input_->SetText(u"");
  selected_row_ = 0;
  scroll_offset_ = 0;
  SetVisible(true);
  UpdateFilter();
  gfx::Rect r = PanelRect();
  ConfigureBackdropBlurView(backdrop_, r);
  input_->SetBoundsRect(gfx::Rect(r.x() + 16, r.y() + 48, r.width() - 32, 34));
  input_->FocusWithoutLeakingChar();
}

void KinKeybindsOverlay::UpdateFilter() {
  if (!keymap_) return;
  hits_ = keymap_->SearchCommands(base::UTF16ToUTF8(input_->GetText()));
  rows_.clear();

  std::vector<int> buckets[5];
  for (int i = 0; i < static_cast<int>(hits_.size()); ++i) {
    buckets[ShortcutCategoryOrder(hits_[i].command.id)].push_back(i);
  }
  for (int c = 0; c < 5; ++c) {
    if (buckets[c].empty()) continue;
    rows_.push_back({true, ShortcutCategoryName(c), -1});
    for (int hi : buckets[c]) {
      rows_.push_back({false, {}, hi});
    }
  }

  selected_row_ = 0;
  scroll_offset_ = 0;
  for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
    if (!rows_[i].is_header) {
      selected_row_ = i;
      break;
    }
  }
  SchedulePaint();
}

void KinKeybindsOverlay::MoveSelection(int delta) {
  int n = static_cast<int>(rows_.size());
  if (n <= 0) return;
  int step = (delta >= 0) ? 1 : -1;
  int next = selected_row_;
  for (int tries = 0; tries < n; ++tries) {
    next = (next + step + n) % n;
    if (!rows_[next].is_header) {
      selected_row_ = next;
      break;
    }
  }
  EnsureSelectionVisible();
  SchedulePaint();
}

void KinKeybindsOverlay::Layout(PassKey) {
  gfx::Rect r = PanelRect();
  ConfigureBackdropBlurView(backdrop_, r);
  input_->SetBoundsRect(gfx::Rect(r.x() + 16, r.y() + 48, r.width() - 32, 34));
  EnsureSelectionVisible();
}

void KinKeybindsOverlay::ContentsChanged(views::Textfield*,
                                         const std::u16string&) {
  UpdateFilter();
}

bool KinKeybindsOverlay::HandleKeyEvent(views::Textfield*,
                                        const ui::KeyEvent& key_event) {
  if (key_event.type() != ui::EventType::kKeyPressed) return false;
  if (key_event.key_code() == ui::VKEY_DOWN) {
    MoveSelection(+1);
    return true;
  }
  if (key_event.key_code() == ui::VKEY_UP) {
    MoveSelection(-1);
    return true;
  }
  if (key_event.key_code() == ui::VKEY_ESCAPE) {
    if (on_dismiss) on_dismiss();
    return true;
  }
  return false;
}

bool KinKeybindsOverlay::OnMousePressed(const ui::MouseEvent& event) {
  if (!PanelRect().Contains(event.location())) {
    if (on_dismiss) on_dismiss();
  }
  return true;
}

bool KinKeybindsOverlay::OnMouseWheel(const ui::MouseWheelEvent& event) {
  if (!PanelRect().Contains(event.location())) return false;
  int visible = MaxVisibleRows();
  int max_off = std::max(0, static_cast<int>(rows_.size()) - visible);
  if (max_off > 0) {
    int delta = event.y_offset() > 0 ? -1 : +1;
    int next = std::clamp(scroll_offset_ + delta, 0, max_off);
    if (next != scroll_offset_) {
      scroll_offset_ = next;
      SchedulePaint();
    }
  }
  return true;
}

void KinKeybindsOverlay::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  gfx::Rect r = PanelRect();
  DrawKinPanel(canvas, r, th.panel_radius, /*has_live_blur_layer=*/true);

  std::u16string header =
      u"All Shortcuts  (" + base::UTF8ToUTF16(std::to_string(hits_.size())) + u")";
  canvas->DrawStringRectWithFlags(
      header, UiFont(15, gfx::Font::Weight::SEMIBOLD), th.text_primary,
      gfx::Rect(r.x() + 18, r.y() + 12, 260, 26),
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

  std::u16string right_hdr = config_path_;
  canvas->DrawStringRectWithFlags(
      right_hdr, MonoFont(11, gfx::Font::Weight::NORMAL), th.text_muted,
      gfx::Rect(r.x() + 260, r.y() + 12, r.width() - 278, 26),
      gfx::Canvas::TEXT_ALIGN_RIGHT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

  DrawKinInputShell(canvas,
                    gfx::Rect(r.x() + 16, r.y() + 48, r.width() - 32, 34),
                    input_->HasFocus(), false, 9);

  int y = r.y() + 92;
  const int row_h = 36;
  const int max_rows = MaxVisibleRows();

  for (int i = scroll_offset_;
       i < static_cast<int>(rows_.size()) && (i - scroll_offset_) < max_rows;
       ++i) {
    const auto& dr = rows_[i];
    if (dr.is_header) {
      canvas->DrawStringRectWithFlags(
          dr.header_title, UiFont(11, gfx::Font::Weight::BOLD), th.accent,
          gfx::Rect(r.x() + 18, y + 6, r.width() - 36, row_h - 8),
          gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
      canvas->DrawLine(gfx::PointF(r.x() + 18.0f, y + row_h - 2.0f),
                       gfx::PointF(r.right() - 18.0f, y + row_h - 2.0f),
                       th.divider);
      y += row_h;
      continue;
    }

    const auto& h = hits_[dr.hit_index];
    bool sel = (i == selected_row_);
    gfx::Rect row(r.x() + 8, y, r.width() - 16, row_h - 4);
    if (sel) {
      cc::PaintFlags rf;
      rf.setAntiAlias(true);
      rf.setStyle(cc::PaintFlags::kFill_Style);
      rf.setColor(th.selection_fill);
      canvas->DrawRoundRect(gfx::RectF(row), static_cast<float>(th.row_radius),
                            rf);
    }

    DrawElidedLeft(
        canvas, base::UTF8ToUTF16(h.command.title),
        UiFont(13, sel ? gfx::Font::Weight::MEDIUM : gfx::Font::Weight::NORMAL),
        th.text_primary, gfx::Rect(row.x() + 12, row.y(), 240, row.height()));
    DrawElidedLeft(canvas, base::UTF8ToUTF16(h.command.id),
                   MonoFont(11, gfx::Font::Weight::NORMAL), th.text_muted,
                   gfx::Rect(row.x() + 256, row.y(), 210, row.height()));

    if (!h.shortcuts.empty()) {
      std::u16string joined;
      for (size_t k = 0; k < h.shortcuts.size(); ++k) {
        if (k > 0) joined += u"  ·  ";
        joined += base::UTF8ToUTF16(h.shortcuts[k]);
      }
      DrawKeycapBadge(canvas, row.right() - 10, row.CenterPoint().y(), joined);
    }
    y += row_h;
  }
}

BEGIN_METADATA(KinKeybindsOverlay)
END_METADATA

// ============================================================================
// KinSettingsOverlay (`Ctrl+,` / `space ,`) — Arc-Style Settings Split
// ============================================================================

KinSettingsOverlay::KinSettingsOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);

  backdrop_ = AddChildView(std::make_unique<views::View>());
  search_input_ = AddChildView(std::make_unique<KinTextfield>(13));
  search_input_->SetPlaceholderText(
      u"Search keybindings, commands, or spaces…");
  search_input_->set_controller(this);
  search_input_->SetVisible(false);
}

KinSettingsOverlay::~KinSettingsOverlay() = default;

gfx::Rect KinSettingsOverlay::PanelRect() const {
  int w = std::min(780, std::max(420, width() - 80));
  int h = std::min(500, std::max(340, height() - 96));
  return gfx::Rect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

bool KinSettingsOverlay::IsKeybindingsCategory() const {
  return active_category_ >= 0 &&
         active_category_ < static_cast<int>(categories_.size()) &&
         categories_[active_category_] == "Keybindings";
}

bool KinSettingsOverlay::IsSearchFocused() const {
  return GetVisible() && IsKeybindingsCategory() && search_input_->HasFocus();
}

gfx::Rect KinSettingsOverlay::SearchBoxRect() const {
  gfx::Rect r = PanelRect();
  const int sidebar_w = 166;
  return gfx::Rect(r.x() + sidebar_w + 14, r.y() + 62,
                   r.width() - sidebar_w - 28, 34);
}

int KinSettingsOverlay::ListTopY() const {
  gfx::Rect r = PanelRect();
  return IsKeybindingsCategory() ? (r.y() + 106) : (r.y() + 62);
}

int KinSettingsOverlay::MaxVisibleRows() const {
  gfx::Rect r = PanelRect();
  int avail = r.bottom() - 12 - ListTopY();
  return std::max(1, avail / 52);
}

void KinSettingsOverlay::LayoutSearchInput() {
  ConfigureBackdropBlurView(backdrop_, PanelRect());
  if (IsKeybindingsCategory()) {
    search_input_->SetBoundsRect(SearchBoxRect());
    search_input_->SetVisible(true);
  } else {
    search_input_->SetVisible(false);
  }
}

void KinSettingsOverlay::EnsureSelectionVisible() {
  auto f = FilteredRows();
  int visible = MaxVisibleRows();
  int max_off = std::max(0, static_cast<int>(f.size()) - visible);
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
  if (selected_index_ < scroll_offset_) {
    scroll_offset_ = selected_index_;
  } else if (selected_index_ >= scroll_offset_ + visible) {
    scroll_offset_ = selected_index_ - visible + 1;
  }
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
}

std::vector<const SettingRow*> KinSettingsOverlay::FilteredRows() const {
  std::vector<const SettingRow*> out;
  const std::string& cat = categories_[active_category_];
  const std::string q = IsKeybindingsCategory()
                            ? base::ToLowerASCII(base::UTF16ToUTF8(
                                  base::TrimWhitespace(search_input_->GetText(),
                                                       base::TRIM_ALL)))
                            : std::string();
  for (const auto& r : rows_) {
    if (r.category != cat) continue;
    if (!q.empty()) {
      std::string lbl = base::ToLowerASCII(base::UTF16ToUTF8(r.label));
      std::string desc = base::ToLowerASCII(base::UTF16ToUTF8(r.description));
      std::string val = base::ToLowerASCII(base::UTF16ToUTF8(r.value));
      if (lbl.find(q) == std::string::npos &&
          desc.find(q) == std::string::npos &&
          val.find(q) == std::string::npos) {
        continue;
      }
    }
    out.push_back(&r);
  }
  return out;
}

void KinSettingsOverlay::Open(std::vector<SettingRow> rows) {
  rows_ = std::move(rows);
  selected_index_ = 0;
  scroll_offset_ = 0;
  capturing_id_.clear();
  search_input_->SetText(u"");
  SetVisible(true);
  LayoutSearchInput();
  SchedulePaint();
}

void KinSettingsOverlay::UpdateRows(std::vector<SettingRow> rows) {
  rows_ = std::move(rows);
  auto f = FilteredRows();
  if (selected_index_ >= static_cast<int>(f.size())) {
    selected_index_ = std::max(0, static_cast<int>(f.size()) - 1);
  }
  EnsureSelectionVisible();
  SchedulePaint();
}

void KinSettingsOverlay::SetCapturingSettingId(const std::string& id) {
  capturing_id_ = id;
  SchedulePaint();
}

void KinSettingsOverlay::MoveSelection(int delta) {
  auto f = FilteredRows();
  if (f.empty()) return;
  int n = static_cast<int>(f.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  EnsureSelectionVisible();
  SchedulePaint();
}

void KinSettingsOverlay::SwitchCategory(int delta) {
  int n = static_cast<int>(categories_.size());
  int next = (active_category_ + delta) % n;
  if (next < 0) next += n;
  SetActiveCategory(next);
}

void KinSettingsOverlay::SetActiveCategory(int idx) {
  if (idx < 0 || idx >= static_cast<int>(categories_.size())) return;
  active_category_ = idx;
  selected_index_ = 0;
  scroll_offset_ = 0;
  capturing_id_.clear();
  LayoutSearchInput();
  if (IsKeybindingsCategory() && GetVisible()) search_input_->FocusWithoutLeakingChar();
  SchedulePaint();
}

void KinSettingsOverlay::ActivateSelected() {
  auto f = FilteredRows();
  if (f.empty() || selected_index_ < 0 ||
      selected_index_ >= static_cast<int>(f.size())) {
    return;
  }
  if (on_activate_setting) on_activate_setting(f[selected_index_]->id);
}

void KinSettingsOverlay::Layout(PassKey) {
  LayoutSearchInput();
}

void KinSettingsOverlay::ContentsChanged(views::Textfield*,
                                         const std::u16string&) {
  selected_index_ = 0;
  scroll_offset_ = 0;
  SchedulePaint();
}

bool KinSettingsOverlay::HandleKeyEvent(views::Textfield*,
                                        const ui::KeyEvent& key_event) {
  if (key_event.type() != ui::EventType::kKeyPressed) return false;
  if (key_event.key_code() == ui::VKEY_DOWN) {
    MoveSelection(+1);
    return true;
  }
  if (key_event.key_code() == ui::VKEY_UP) {
    MoveSelection(-1);
    return true;
  }
  if (key_event.key_code() == ui::VKEY_RETURN) {
    ActivateSelected();
    return true;
  }
  if (key_event.key_code() == ui::VKEY_ESCAPE) {
    if (!search_input_->GetText().empty()) {
      search_input_->SetText(u"");
      selected_index_ = 0;
      scroll_offset_ = 0;
      SchedulePaint();
    } else if (on_dismiss) {
      on_dismiss();
    }
    return true;
  }
  return false;
}

bool KinSettingsOverlay::OnMouseWheel(const ui::MouseWheelEvent& event) {
  if (!PanelRect().Contains(event.location())) return false;
  auto f = FilteredRows();
  int visible = MaxVisibleRows();
  int max_off = std::max(0, static_cast<int>(f.size()) - visible);
  if (max_off > 0) {
    int delta = event.y_offset() > 0 ? -1 : +1;
    int next = std::clamp(scroll_offset_ + delta, 0, max_off);
    if (next != scroll_offset_) {
      scroll_offset_ = next;
      SchedulePaint();
    }
  }
  return true;
}

bool KinSettingsOverlay::OnMousePressed(const ui::MouseEvent& event) {
  gfx::Rect r = PanelRect();
  const gfx::Point pt = event.location();
  if (!r.Contains(pt)) {
    if (on_dismiss) on_dismiss();
    return true;
  }
  const int sidebar_w = 166;
  if (pt.x() < r.x() + sidebar_w) {
    int cidx = (pt.y() - (r.y() + 62)) / 38;
    if (cidx >= 0 && cidx < static_cast<int>(categories_.size())) {
      SetActiveCategory(cidx);
    }
    return true;
  }
  if (IsKeybindingsCategory() && SearchBoxRect().Contains(pt)) {
    search_input_->RequestFocus();
    SchedulePaint();
    return true;
  }
  auto f = FilteredRows();
  int vis_idx = (pt.y() - ListTopY()) / 52;
  int idx = scroll_offset_ + vis_idx;
  if (vis_idx >= 0 && vis_idx < MaxVisibleRows() && idx >= 0 &&
      idx < static_cast<int>(f.size())) {
    selected_index_ = idx;
    ActivateSelected();
  }
  return true;
}

void KinSettingsOverlay::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  gfx::Rect r = PanelRect();
  DrawKinPanel(canvas, r, th.panel_radius, /*has_live_blur_layer=*/true);

  // Header
  DrawSettingsIcon(canvas,
                   gfx::RectF(r.x() + 18.0f, r.y() + 19.0f,
                              static_cast<float>(th.icon_md),
                              static_cast<float>(th.icon_md)),
                   th.text_secondary);
  canvas->DrawStringRectWithFlags(
      u"Settings", UiFont(15, gfx::Font::Weight::SEMIBOLD), th.text_primary,
      gfx::Rect(r.x() + 44, r.y() + 12, 220, 30),
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  DrawKeycapBadge(canvas, r.right() - 16, r.y() + 27,
                  u"h/l category  ·  j/k select  ·  ↵ toggle / rebind");

  canvas->DrawLine(gfx::PointF(r.x() + 14.0f, r.y() + 52.0f),
                   gfx::PointF(r.right() - 14.0f, r.y() + 52.0f), th.divider);

  // Left Category Sidebar
  const int sidebar_w = 166;
  canvas->DrawLine(gfx::PointF(r.x() + sidebar_w, r.y() + 52.0f),
                   gfx::PointF(r.x() + sidebar_w, r.bottom() - 12.0f),
                   th.divider);

  int cy = r.y() + 62;
  for (int c = 0; c < static_cast<int>(categories_.size()); ++c) {
    bool active = (c == active_category_);
    gfx::Rect cr(r.x() + 10, cy, sidebar_w - 20, 34);
    SkColor fg = th.text_secondary;
    DrawKinButtonShell(canvas, cr, KinButtonVariant::kGhost,
                       {false, active, false}, 8, &fg);
    canvas->DrawStringRectWithFlags(
        base::UTF8ToUTF16(categories_[c]),
        UiFont(13, active ? gfx::Font::Weight::SEMIBOLD : gfx::Font::Weight::NORMAL),
        active ? th.text_primary : th.text_secondary,
        gfx::Rect(cr.x() + 12, cr.y(), cr.width() - 20, cr.height()),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    cy += 38;
  }

  if (IsKeybindingsCategory()) {
    DrawKinInputShell(canvas, SearchBoxRect(), search_input_->HasFocus(), false,
                      9);
  }

  // Right Pane Settings Rows
  auto f = FilteredRows();
  int y = ListTopY();
  const int right_x = r.x() + sidebar_w + 12;
  const int right_w = r.width() - sidebar_w - 24;
  const int max_vis = MaxVisibleRows();

  for (int i = scroll_offset_;
       i < static_cast<int>(f.size()) && (i - scroll_offset_) < max_vis; ++i) {
    const auto* item = f[i];
    bool sel = (i == selected_index_);
    bool capturing = (!capturing_id_.empty() && capturing_id_ == item->id);
    gfx::Rect row(right_x, y, right_w, 46);
    if (sel || capturing) {
      cc::PaintFlags rf;
      rf.setAntiAlias(true);
      rf.setStyle(cc::PaintFlags::kFill_Style);
      rf.setColor(capturing ? SkColorSetA(th.accent_amber, 34)
                            : th.selection_fill);
      canvas->DrawRoundRect(gfx::RectF(row), static_cast<float>(th.row_radius),
                            rf);
      if (capturing) {
        cc::PaintFlags st;
        st.setAntiAlias(true);
        st.setStyle(cc::PaintFlags::kStroke_Style);
        st.setStrokeWidth(1.2f);
        st.setColor(th.accent_amber);
        gfx::RectF sf(row);
        sf.Inset(0.5f);
        canvas->DrawRoundRect(sf, static_cast<float>(th.row_radius), st);
      }
    }

    const std::u16string pill_text =
        capturing ? u"Press new key…  (Esc cancel)" : item->value;
    const gfx::FontList pill_font = MonoFont(11, gfx::Font::Weight::MEDIUM);
    const int vw =
        std::min(260, gfx::GetStringWidth(pill_text, pill_font) + 18);
    gfx::Rect vr(row.right() - vw - 10, row.CenterPoint().y() - 12, vw, 24);
    const int text_max_w = std::max(120, vr.x() - row.x() - 20);

    DrawElidedLeft(
        canvas, item->label,
        UiFont(13, sel ? gfx::Font::Weight::MEDIUM : gfx::Font::Weight::NORMAL),
        th.text_primary, gfx::Rect(row.x() + 12, row.y() + 5, text_max_w, 18));
    DrawElidedLeft(canvas, item->description, UiFont(11), th.text_muted,
                   gfx::Rect(row.x() + 12, row.y() + 24, text_max_w, 16));

    if (capturing) {
      cc::PaintFlags vf;
      vf.setAntiAlias(true);
      vf.setStyle(cc::PaintFlags::kFill_Style);
      vf.setColor(SkColorSetA(th.accent_amber, 64));
      canvas->DrawRoundRect(gfx::RectF(vr), 6.0f, vf);
      cc::PaintFlags vs;
      vs.setAntiAlias(true);
      vs.setStyle(cc::PaintFlags::kStroke_Style);
      vs.setStrokeWidth(1.0f);
      vs.setColor(th.accent_amber);
      gfx::RectF vrf(vr);
      vrf.Inset(0.5f);
      canvas->DrawRoundRect(vrf, 6.0f, vs);
      canvas->DrawStringRectWithFlags(
          gfx::ElideText(pill_text, pill_font, vr.width() - 8, gfx::ELIDE_TAIL),
          pill_font, th.accent_amber, vr,
          gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    } else {
      DrawKinButton(canvas, vr, pill_text, KinButtonVariant::kSecondary,
                    {false, sel, false}, 6, &pill_font);
    }

    y += 52;
  }
}

BEGIN_METADATA(KinSettingsOverlay)
END_METADATA

// ============================================================================
// KinSpaceTransitionOverlay — Quintic Ease-Out 100% Directional Slide (150ms)
// + 0.5s Hold `Space + s` Hyperdrive Warp
// ============================================================================

KinSpaceTransitionOverlay::KinSpaceTransitionOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(true);
  SetCanProcessEventsWithinSubtree(false);
  SetVisible(false);
}

KinSpaceTransitionOverlay::~KinSpaceTransitionOverlay() = default;

void KinSpaceTransitionOverlay::StartWarp(const SkBitmap& backdrop_frame) {
  if (warping_) return;
  warping_ = true;
  warp_phase_ = 0.0;
  warp_fade_in_ = 0.0;
  if (!backdrop_frame.drawsNothing()) {
    to_blur_ = gfx::ImageSkia::CreateFrom1xBitmap(
        CreateHorizontalMotionBlur(backdrop_frame, 24));
  }
  anim_start_ = base::TimeTicks::Now();
  last_tick_ = anim_start_;
  SetVisible(true);
  frame_timer_.Start(FROM_HERE, base::Milliseconds(8),
                     base::BindRepeating(&KinSpaceTransitionOverlay::OnFrameTick,
                                         base::Unretained(this)));
  SchedulePaint();
}

void KinSpaceTransitionOverlay::Start(const SkBitmap& from_frame,
                                      const SkBitmap& to_frame,
                                      int direction) {
  warping_ = false;
  if (to_frame.drawsNothing() || width() < 32 || height() < 32) {
    Stop();
    return;
  }

  direction_ = (direction >= 0) ? +1 : -1;

  to_sharp_ = gfx::ImageSkia::CreateFrom1xBitmap(to_frame);
  const SkBitmap& src_from = from_frame.drawsNothing() ? to_frame : from_frame;
  from_sharp_ = gfx::ImageSkia::CreateFrom1xBitmap(src_from);
  to_blur_ = gfx::ImageSkia();

  s_ = 0.0;
  anim_start_ = base::TimeTicks::Now();
  last_tick_ = anim_start_;
  SetVisible(true);
  frame_timer_.Start(FROM_HERE, base::Milliseconds(8),
                     base::BindRepeating(&KinSpaceTransitionOverlay::OnFrameTick,
                                         base::Unretained(this)));
  SchedulePaint();
}

void KinSpaceTransitionOverlay::Stop() {
  frame_timer_.Stop();
  warping_ = false;
  warp_fade_in_ = 0.0;
  s_ = 1.0;
  SetVisible(false);
  from_sharp_ = gfx::ImageSkia();
  to_sharp_ = gfx::ImageSkia();
  to_blur_ = gfx::ImageSkia();
}

void KinSpaceTransitionOverlay::OnFrameTick() {
  const base::TimeTicks now = base::TimeTicks::Now();
  const double elapsed = (now - anim_start_).InSecondsF();
  const double dt = std::clamp((now - last_tick_).InSecondsF(), 0.001, 0.05);
  last_tick_ = now;

  if (warping_) {
    warp_phase_ += dt * 5.2;
    warp_fade_in_ = std::min(1.0, warp_fade_in_ + dt * 6.5);
    SchedulePaint();
    return;
  }

  const double u = std::clamp(elapsed / kDurationSec, 0.0, 1.0);
  // Quintic ease-out: 1 - (1 - u)^5 — 80% across in ~50ms, velvety settle
  s_ = 1.0 - std::pow(1.0 - u, 5.0);
  if (u >= 1.0) {
    Stop();
    return;
  }
  SchedulePaint();
}

void KinSpaceTransitionOverlay::OnPaint(gfx::Canvas* canvas) {
  const float W = static_cast<float>(width());
  const float H = static_cast<float>(height());
  const auto& th = KinTheme::Current();

  if (warping_) {
    // Steady panning dark blur (zero light/dark strobing) + 3-layer parallax streaks
    canvas->FillRect(GetLocalBounds(), SkColorSetRGB(9, 10, 14));

    if (!to_blur_.isNull() && to_blur_.width() > 0 && to_blur_.height() > 0) {
      cc::PaintFlags bf;
      bf.setAntiAlias(true);
      bf.setAlphaf(static_cast<float>(0.32 * warp_fade_in_));
      const int pan =
          static_cast<int>(std::fmod(warp_phase_ * W * 0.42, static_cast<double>(W)));
      canvas->DrawImageInt(to_blur_, 0, 0, to_blur_.width(), to_blur_.height(),
                           -pan, 0, width(), height(), true, bf);
      canvas->DrawImageInt(to_blur_, 0, 0, to_blur_.width(), to_blur_.height(),
                           width() - pan, 0, width(), height(), true, bf);
    }

    canvas->FillRect(
        GetLocalBounds(),
        SkColorSetARGB(static_cast<uint8_t>(150 * warp_fade_in_), 9, 10, 14));

    constexpr int kStreakCount = 24;
    for (int i = 0; i < kStreakCount; ++i) {
      const double seed = std::sin(i * 12.9898 + 1.37) * 43758.5453;
      const double frac_y = seed - std::floor(seed);
      const int layer = i % 3;
      const double speed = (layer == 0) ? 1.65 : (layer == 1 ? 1.10 : 0.65);
      const double t = std::fmod(warp_phase_ * speed + frac_y * 4.3, 1.35);
      const float len = (layer == 0) ? 260.0f : (layer == 1 ? 165.0f : 95.0f);
      const float x = W + len - static_cast<float>(t) * (W + len * 2.0f);
      const float y = static_cast<float>(frac_y) * H;
      const int base_a = (layer == 0) ? 105 : (layer == 1 ? 62 : 34);
      const uint8_t alpha = static_cast<uint8_t>(base_a * warp_fade_in_);
      const SkColor col = (layer == 0) ? th.accent : SkColorSetRGB(232, 240, 255);
      SkPoint pts[2] = {SkPoint::Make(x, y), SkPoint::Make(x + len, y)};
      SkColor4f cols[3] = {
          SkColor4f::FromColor(SkColorSetA(col, 0)),
          SkColor4f::FromColor(SkColorSetA(col, alpha)),
          SkColor4f::FromColor(SkColorSetA(col, 0)),
      };
      SkScalar pos[3] = {0.0f, 0.30f, 1.0f};
      cc::PaintFlags sf;
      sf.setAntiAlias(true);
      sf.setStyle(cc::PaintFlags::kFill_Style);
      sf.setShader(cc::PaintShader::MakeLinearGradient(
          pts, cols, pos, 3, SkTileMode::kClamp));
      const float thick = (layer == 0) ? 2.6f : (layer == 1 ? 1.7f : 1.1f);
      canvas->DrawRoundRect(gfx::RectF(x, y, len, thick), 1.0f, sf);
    }
    return;
  }

  // Pure full-width (100%) tack-sharp directional Quintic slide (zero blur, zero alpha fade)
  const float u = std::clamp(static_cast<float>(s_), 0.0f, 1.0f);
  const float shift = u * W;
  const int from_x =
      static_cast<int>(std::round((direction_ > 0) ? -shift : shift));
  const int to_x =
      static_cast<int>(std::round((direction_ > 0) ? (W - shift) : (-W + shift)));

  cc::PaintFlags opaque;
  opaque.setAntiAlias(false);
  if (!from_sharp_.isNull() && from_sharp_.width() > 0) {
    canvas->DrawImageInt(from_sharp_, 0, 0, from_sharp_.width(),
                         from_sharp_.height(), from_x, 0, width(), height(),
                         /*filter=*/false, opaque);
  }
  if (!to_sharp_.isNull() && to_sharp_.width() > 0) {
    canvas->DrawImageInt(to_sharp_, 0, 0, to_sharp_.width(),
                         to_sharp_.height(), to_x, 0, width(), height(),
                         /*filter=*/false, opaque);
  }

  // 3px vertical seam shadow separating outgoing & incoming Spaces
  const int seam_x = static_cast<int>(
      std::round(static_cast<float>((direction_ > 0) ? to_x : from_x) - 1.5f));
  canvas->FillRect(gfx::Rect(seam_x, 0, 3, height()),
                   SkColorSetARGB(140, 0, 0, 0));
}

BEGIN_METADATA(KinSpaceTransitionOverlay)
END_METADATA

}  // namespace kin_ui
