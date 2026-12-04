#include "kin/ui/kin_theme.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_image.h"
#include "cc/paint/paint_image_builder.h"
#include "cc/paint/paint_shader.h"
#include "kin/adblock_engine.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/base/class_property.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_solid_color.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "ui/gfx/shadow_value.h"
#include "ui/gfx/skia_paint_util.h"
#include "ui/gfx/text_elider.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"

namespace kin_ui {

namespace {

KinTheme MakeObsidianTheme() {
  KinTheme t;
  t.id = "obsidian";
  t.name = "Dark";
  t.glass_tint = SkColorSetARGB(196, 18, 20, 26);
  t.surface_bg = SkColorSetARGB(238, 22, 24, 30);
  t.surface_card = SkColorSetARGB(18, 255, 255, 255);
  t.selection_fill = SkColorSetARGB(28, 255, 255, 255);
  t.divider = SkColorSetARGB(20, 255, 255, 255);
  t.blur_sigma = 24.0f;
  t.noise_opacity = 0.030f;
  t.outer_stroke = SkColorSetARGB(145, 0, 0, 0);
  t.specular_top = SkColorSetARGB(58, 255, 255, 255);
  t.specular_mid = SkColorSetARGB(24, 255, 255, 255);
  t.specular_bottom = SkColorSetARGB(14, 255, 255, 255);
  t.text_primary = SkColorSetRGB(244, 246, 250);
  t.text_secondary = SkColorSetRGB(168, 175, 190);
  t.text_muted = SkColorSetRGB(120, 127, 144);
  t.accent = SkColorSetRGB(129, 152, 248);
  t.accent_amber = SkColorSetRGB(245, 158, 11);
  t.accent_violet = SkColorSetRGB(167, 139, 250);
  t.accent_green = SkColorSetRGB(74, 222, 128);
  return t;
}

KinTheme MakeSlateTheme() {
  KinTheme t = MakeObsidianTheme();
  t.id = "slate";
  t.name = "Slate";
  t.glass_tint = SkColorSetARGB(188, 26, 36, 52);
  t.surface_bg = SkColorSetARGB(232, 30, 40, 56);
  t.accent = SkColorSetRGB(138, 162, 252);
  return t;
}

KinTheme MakeGraphiteTheme() {
  KinTheme t = MakeObsidianTheme();
  t.id = "graphite";
  t.name = "Graphite";
  t.glass_tint = SkColorSetARGB(204, 24, 24, 27);
  t.surface_bg = SkColorSetARGB(240, 26, 26, 29);
  t.accent = SkColorSetRGB(160, 168, 255);
  return t;
}

KinTheme& MutableTheme() {
  static base::NoDestructor<KinTheme> current(MakeObsidianTheme());
  return *current;
}

SkColor WithAlpha(SkColor c, uint8_t a) {
  return SkColorSetA(c, a);
}

SkColor LightenColor(SkColor c, float factor) {
  int r = std::clamp(static_cast<int>(SkColorGetR(c) * factor), 0, 255);
  int g = std::clamp(static_cast<int>(SkColorGetG(c) * factor), 0, 255);
  int b = std::clamp(static_cast<int>(SkColorGetB(c) * factor), 0, 255);
  return SkColorSetARGB(SkColorGetA(c), r, g, b);
}

const sk_sp<cc::PaintShader>& GetNoiseShader() {
  static base::NoDestructor<sk_sp<cc::PaintShader>> shader([]() {
    constexpr int kSz = 128;
    SkBitmap bmp;
    bmp.allocN32Pixels(kSz, kSz);
    uint32_t rng = 0x9E3779B9u;
    for (int y = 0; y < kSz; ++y) {
      uint32_t* row = bmp.getAddr32(0, y);
      for (int x = 0; x < kSz; ++x) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        uint8_t v = static_cast<uint8_t>(rng & 0xFF);
        row[x] = SkPreMultiplyARGB(255, v, v, v);
      }
    }
    bmp.setImmutable();
    cc::PaintImage image = cc::PaintImageBuilder::WithDefault()
                               .set_id(cc::PaintImage::GetNextId())
                               .set_image(bmp.asImage(),
                                          cc::PaintImage::GetNextContentId())
                               .TakePaintImage();
    return cc::PaintShader::MakeImage(image, SkTileMode::kRepeat,
                                      SkTileMode::kRepeat, nullptr);
  }());
  return *shader;
}

void BoxBlurRgbH(const uint8_t* src, uint8_t* dst, int w, int h, int r) {
  const int diam = r * 2 + 1;
  for (int y = 0; y < h; ++y) {
    const uint8_t* row = src + y * w * 3;
    uint8_t* out = dst + y * w * 3;
    int sr = 0, sg = 0, sb = 0;
    for (int x = -r; x <= r; ++x) {
      int cx = std::clamp(x, 0, w - 1) * 3;
      sr += row[cx];
      sg += row[cx + 1];
      sb += row[cx + 2];
    }
    for (int x = 0; x < w; ++x) {
      int o = x * 3;
      out[o] = static_cast<uint8_t>(sr / diam);
      out[o + 1] = static_cast<uint8_t>(sg / diam);
      out[o + 2] = static_cast<uint8_t>(sb / diam);
      int lx = std::clamp(x - r, 0, w - 1) * 3;
      int rx = std::clamp(x + r + 1, 0, w - 1) * 3;
      sr += row[rx] - row[lx];
      sg += row[rx + 1] - row[lx + 1];
      sb += row[rx + 2] - row[lx + 2];
    }
  }
}

}  // namespace

const KinTheme& KinTheme::Current() {
  return MutableTheme();
}

void KinTheme::SetPreset(const std::string& preset_id) {
  if (preset_id == "slate") {
    MutableTheme() = MakeSlateTheme();
  } else if (preset_id == "graphite") {
    MutableTheme() = MakeGraphiteTheme();
  } else {
    MutableTheme() = MakeObsidianTheme();
  }
}

std::string KinTheme::CyclePreset() {
  const std::string cur = MutableTheme().id;
  if (cur == "obsidian") {
    SetPreset("slate");
  } else if (cur == "slate") {
    SetPreset("graphite");
  } else {
    SetPreset("obsidian");
  }
  return MutableTheme().name;
}

gfx::FontList UiFont(int px, gfx::Font::Weight weight) {
  return gfx::FontList(
      {"Inter", "Noto Sans", "DejaVu Sans", "Sans"},
      gfx::Font::NORMAL, px, weight);
}

gfx::FontList MonoFont(int px, gfx::Font::Weight weight) {
  return gfx::FontList(
      {"JetBrains Mono", "DejaVu Sans Mono", "Monospace"},
      gfx::Font::NORMAL, px, weight);
}

int CenteredTopY(int viewport_height, int panel_height) {
  return std::max(28, (viewport_height - panel_height) / 2);
}

int CommandBarAnchorTopY(int viewport_height) {
  return std::max(64, static_cast<int>(viewport_height * 0.32));
}

struct BackdropBlurAttachment : public views::ViewObserver {
  std::unique_ptr<ui::LayerSolidColor> blur_layer;
  raw_ptr<views::View> owner = nullptr;

  BackdropBlurAttachment() {
    blur_layer = std::make_unique<ui::LayerSolidColor>();
    blur_layer->SetColor(SkColors::kTransparent);
    blur_layer->SetFillsBoundsOpaquely(false);
  }
  ~BackdropBlurAttachment() override { Detach(); }

  void AttachTo(views::View* parent) {
    if (owner == parent) return;
    Detach();
    if (parent && parent->layer()) {
      owner = parent;
      owner->AddObserver(this);
      owner->AddLayerToRegion(blur_layer.get(), views::LayerRegion::kBelow);
    }
  }

  void Detach() {
    if (owner) {
      owner->RemoveObserver(this);
      owner->RemoveLayerFromRegions(blur_layer.get());
      owner = nullptr;
    }
  }

  void OnViewIsDeleting(views::View* observed_view) override {
    if (observed_view == owner) {
      Detach();
    }
  }
};

}  // namespace kin_ui

DEFINE_UI_CLASS_PROPERTY_TYPE(kin_ui::BackdropBlurAttachment*)

namespace kin_ui {

DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(BackdropBlurAttachment, kKinBackdropBlurKey)

void ConfigureBackdropBlurView(views::View* backdrop_view,
                               const gfx::Rect& panel_rect,
                               int radius) {
  if (!backdrop_view) return;
  views::View* parent = backdrop_view->parent();
  if (!parent || !parent->layer()) return;
  const auto& th = KinTheme::Current();
  const float r = static_cast<float>(radius < 0 ? th.panel_radius : radius);

  backdrop_view->SetBoundsRect(gfx::Rect());
  backdrop_view->SetCanProcessEventsWithinSubtree(false);

  BackdropBlurAttachment* att = backdrop_view->GetProperty(kKinBackdropBlurKey);
  if (!att) {
    att = backdrop_view->SetProperty(
        kKinBackdropBlurKey, std::make_unique<BackdropBlurAttachment>());
  }
  att->AttachTo(parent);
  gfx::Rect layer_bounds = panel_rect;
  layer_bounds.Offset(parent->bounds().OffsetFromOrigin());
  att->blur_layer->SetBounds(layer_bounds);
  att->blur_layer->SetBackgroundBlur(th.blur_sigma);
  att->blur_layer->SetBackdropFilterQuality(0.33f);
  att->blur_layer->SetRoundedCornerRadius(gfx::RoundedCornersF(r));
  att->blur_layer->SetVisible(parent->GetVisible());
}

void DrawKinPanel(gfx::Canvas* canvas,
                  const gfx::Rect& rect,
                  int radius,
                  bool has_live_blur_layer) {
  if (!canvas || rect.IsEmpty()) return;
  const auto& th = KinTheme::Current();
  const float r = static_cast<float>(radius < 0 ? th.panel_radius : radius);
  const gfx::RectF rf(rect);

  // 1. Dual-stage GPU Gaussian shadow (ambient + key)
  {
    gfx::ShadowValues shadows;
    shadows.emplace_back(
        gfx::Vector2d(0, th.shadow_ambient_offset_y), th.shadow_ambient_blur,
        SkColorSetA(SK_ColorBLACK,
                    static_cast<uint8_t>(255 * th.shadow_ambient_opacity)));
    shadows.emplace_back(
        gfx::Vector2d(0, th.shadow_key_offset_y), th.shadow_key_blur,
        SkColorSetA(SK_ColorBLACK,
                    static_cast<uint8_t>(255 * th.shadow_key_opacity)));
    cc::PaintFlags shadow_flags;
    shadow_flags.setAntiAlias(true);
    shadow_flags.setStyle(cc::PaintFlags::kFill_Style);
    shadow_flags.setColor(has_live_blur_layer ? th.glass_tint : th.surface_bg);
    shadow_flags.setLooper(gfx::CreateShadowDrawLooper(shadows));
    canvas->DrawRoundRect(rf, r, shadow_flags);
  }

  // 2. Outer 1px dark contact stroke (separates cleanly over bright & dark pages)
  {
    gfx::RectF outer = rf;
    outer.Inset(-0.5f);
    cc::PaintFlags stroke_flags;
    stroke_flags.setAntiAlias(true);
    stroke_flags.setStyle(cc::PaintFlags::kStroke_Style);
    stroke_flags.setStrokeWidth(1.0f);
    stroke_flags.setColor(th.outer_stroke);
    canvas->DrawRoundRect(outer, r + 0.5f, stroke_flags);
  }

  // 3. Clipped interior: tactile micro-grain overlay
  {
    canvas->Save();
    SkPath clip = SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(rf), r, r));
    canvas->ClipPath(clip, /*do_anti_alias=*/true);
    cc::PaintFlags noise_flags;
    noise_flags.setAntiAlias(false);
    noise_flags.setStyle(cc::PaintFlags::kFill_Style);
    noise_flags.setAlphaf(th.noise_opacity);
    noise_flags.setShader(GetNoiseShader());
    canvas->DrawRect(rf, noise_flags);
    canvas->Restore();
  }

  // 4. Top-to-bottom specular catch-light rim (0.5px inset for crisp HiDPI)
  {
    gfx::RectF rim_rect = rf;
    rim_rect.Inset(0.5f);
    SkPoint pts[2] = {SkPoint::Make(rim_rect.x(), rim_rect.y()),
                      SkPoint::Make(rim_rect.x(), rim_rect.bottom())};
    SkColor4f colors[3] = {
        SkColor4f::FromColor(th.specular_top),
        SkColor4f::FromColor(th.specular_mid),
        SkColor4f::FromColor(th.specular_bottom),
    };
    SkScalar pos[3] = {0.0f, 0.25f, 1.0f};
    cc::PaintFlags rim_flags;
    rim_flags.setAntiAlias(true);
    rim_flags.setStyle(cc::PaintFlags::kStroke_Style);
    rim_flags.setStrokeWidth(1.0f);
    rim_flags.setShader(cc::PaintShader::MakeLinearGradient(
        pts, colors, pos, 3, SkTileMode::kClamp));
    canvas->DrawRoundRect(rim_rect, std::max(0.0f, r - 0.5f), rim_flags);
  }
}

void DrawKinEmptyBackdrop(gfx::Canvas* canvas, const gfx::Rect& bounds) {
  if (!canvas || bounds.IsEmpty()) return;
  const auto& th = KinTheme::Current();
  const gfx::RectF rf(bounds);

  // 1. Opaque themed base matching KinTheme::Current() (Dark / Slate / Graphite)
  const SkColor base = SkColorSetRGB(
      static_cast<uint8_t>(std::max(0, static_cast<int>(SkColorGetR(th.surface_bg)) - 5)),
      static_cast<uint8_t>(std::max(0, static_cast<int>(SkColorGetG(th.surface_bg)) - 5)),
      static_cast<uint8_t>(std::max(0, static_cast<int>(SkColorGetB(th.surface_bg)) - 5)));
  canvas->FillRect(bounds, base);

  // 2. Subtle atmospheric radial vignette behind Command Bar anchor
  {
    const float cx = rf.x() + rf.width() * 0.5f;
    const float cy = rf.y() + rf.height() * 0.36f;
    const float rad = std::max(rf.width(), rf.height()) * 0.65f;
    SkColor4f colors[2] = {
        SkColor4f::FromColor(SkColorSetA(th.accent, 14)),
        SkColor4f::FromColor(SkColorSetA(th.accent, 0)),
    };
    cc::PaintFlags glow;
    glow.setStyle(cc::PaintFlags::kFill_Style);
    glow.setShader(cc::PaintShader::MakeRadialGradient(
        SkPoint::Make(cx, cy), rad, colors, nullptr, 2, SkTileMode::kClamp));
    canvas->DrawRect(rf, glow);
  }

  // 3. Matching tactile micro-grain texture
  {
    cc::PaintFlags noise;
    noise.setAntiAlias(false);
    noise.setStyle(cc::PaintFlags::kFill_Style);
    noise.setAlphaf(th.noise_opacity * 0.85f);
    noise.setShader(GetNoiseShader());
    canvas->DrawRect(rf, noise);
  }
}

void DrawKinButtonShell(gfx::Canvas* canvas,
                        const gfx::Rect& rect,
                        KinButtonVariant variant,
                        const KinButtonState& state,
                        int radius,
                        SkColor* out_fg) {
  const auto& th = KinTheme::Current();
  SkColor fill = SK_ColorTRANSPARENT;
  SkColor border = SK_ColorTRANSPARENT;
  SkColor fg = th.text_primary;

  switch (variant) {
    case KinButtonVariant::kPrimary:
      if (state.disabled) {
        fill = WithAlpha(th.accent, 70);
        fg = SkColorSetARGB(150, 20, 24, 34);
      } else if (state.hovered) {
        fill = LightenColor(th.accent, 1.08f);
        border = SkColorSetARGB(70, 255, 255, 255);
        fg = SkColorSetRGB(11, 14, 20);
      } else if (state.selected) {
        fill = th.accent;
        border = SkColorSetARGB(95, 255, 255, 255);
        fg = SkColorSetRGB(11, 14, 20);
      } else {
        fill = th.accent;
        fg = SkColorSetRGB(11, 14, 20);
      }
      break;

    case KinButtonVariant::kSecondary:
      if (state.disabled) {
        fill = SkColorSetARGB(8, 255, 255, 255);
        border = SkColorSetARGB(12, 255, 255, 255);
        fg = th.text_muted;
      } else if (state.selected) {
        fill = WithAlpha(th.accent, 44);
        border = WithAlpha(th.accent, 170);
        fg = th.text_primary;
      } else if (state.hovered) {
        fill = SkColorSetARGB(28, 255, 255, 255);
        border = SkColorSetARGB(42, 255, 255, 255);
        fg = th.text_primary;
      } else {
        fill = SkColorSetARGB(16, 255, 255, 255);
        border = SkColorSetARGB(24, 255, 255, 255);
        fg = th.text_secondary;
      }
      break;

    case KinButtonVariant::kOutline:
      if (state.disabled) {
        border = SkColorSetARGB(16, 255, 255, 255);
        fg = th.text_muted;
      } else if (state.selected) {
        fill = WithAlpha(th.accent, 34);
        border = WithAlpha(th.accent, 190);
        fg = th.text_primary;
      } else if (state.hovered) {
        fill = SkColorSetARGB(22, 255, 255, 255);
        border = SkColorSetARGB(76, 255, 255, 255);
        fg = th.text_primary;
      } else {
        fill = SkColorSetARGB(7, 255, 255, 255);
        border = SkColorSetARGB(38, 255, 255, 255);
        fg = th.text_secondary;
      }
      break;

    case KinButtonVariant::kGhost:
      if (state.disabled) {
        fg = th.text_muted;
      } else if (state.selected) {
        fill = th.selection_fill;
        fg = th.text_primary;
      } else if (state.hovered) {
        fill = SkColorSetARGB(18, 255, 255, 255);
        fg = th.text_primary;
      } else {
        fg = th.text_muted;
      }
      break;

    case KinButtonVariant::kDanger:
      if (state.disabled) {
        fg = th.text_muted;
      } else if (state.hovered || state.selected) {
        fill = SkColorSetARGB(64, 239, 68, 68);
        border = SkColorSetARGB(120, 239, 68, 68);
        fg = SkColorSetRGB(255, 148, 148);
      } else {
        fg = th.text_secondary;
      }
      break;
  }

  gfx::RectF rf(rect);
  rf.Inset(0.5f);
  const float r = static_cast<float>(radius);

  if (SkColorGetA(fill) > 0) {
    cc::PaintFlags fill_flags;
    fill_flags.setAntiAlias(true);
    fill_flags.setStyle(cc::PaintFlags::kFill_Style);
    fill_flags.setColor(fill);
    canvas->DrawRoundRect(rf, r, fill_flags);
  }
  if (SkColorGetA(border) > 0) {
    cc::PaintFlags border_flags;
    border_flags.setAntiAlias(true);
    border_flags.setStyle(cc::PaintFlags::kStroke_Style);
    border_flags.setStrokeWidth(1.0f);
    border_flags.setColor(border);
    canvas->DrawRoundRect(rf, r, border_flags);
  }
  if (out_fg) *out_fg = fg;
}

void DrawKinButton(gfx::Canvas* canvas,
                   const gfx::Rect& rect,
                   const std::u16string& label,
                   KinButtonVariant variant,
                   const KinButtonState& state,
                   int radius,
                   const gfx::FontList* font_override) {
  SkColor fg = KinTheme::Current().text_primary;
  DrawKinButtonShell(canvas, rect, variant, state, radius, &fg);
  const gfx::FontList font =
      font_override
          ? *font_override
          : UiFont(12, (state.selected || variant == KinButtonVariant::kPrimary)
                           ? gfx::Font::Weight::SEMIBOLD
                           : gfx::Font::Weight::MEDIUM);
  gfx::Rect text_rect = rect;
  text_rect.Inset(gfx::Insets::VH(0, 6));
  const std::u16string elided = gfx::ElideText(
      label, font, std::max(8, text_rect.width()), gfx::ELIDE_TAIL);
  canvas->DrawStringRectWithFlags(
      elided, font, fg, text_rect,
      gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

void DrawKinInputShell(gfx::Canvas* canvas,
                       const gfx::Rect& rect,
                       bool focused,
                       bool hovered,
                       int radius) {
  const auto& th = KinTheme::Current();
  gfx::RectF rf(rect);
  rf.Inset(0.5f);
  const float r = static_cast<float>(radius);

  SkColor fill = focused ? SkColorSetARGB(22, 255, 255, 255)
                         : (hovered ? SkColorSetARGB(16, 255, 255, 255)
                                    : SkColorSetARGB(11, 255, 255, 255));
  SkColor border = focused ? WithAlpha(th.accent, 165)
                           : (hovered ? SkColorSetARGB(48, 255, 255, 255)
                                      : SkColorSetARGB(28, 255, 255, 255));

  cc::PaintFlags fill_flags;
  fill_flags.setAntiAlias(true);
  fill_flags.setStyle(cc::PaintFlags::kFill_Style);
  fill_flags.setColor(fill);
  canvas->DrawRoundRect(rf, r, fill_flags);

  cc::PaintFlags border_flags;
  border_flags.setAntiAlias(true);
  border_flags.setStyle(cc::PaintFlags::kStroke_Style);
  border_flags.setStrokeWidth(1.0f);
  border_flags.setColor(border);
  canvas->DrawRoundRect(rf, r, border_flags);
}

SkBitmap CreateHorizontalMotionBlur(const SkBitmap& src, int radius_px) {
  if (src.drawsNothing() || src.width() < 16 || src.height() < 16) return src;
  // 0.25x downsample (4x fewer pixels than 0.5x -> ~1ms on CPU, silky horizontal streak)
  const int sw = std::max(16, src.width() / 4);
  const int sh = std::max(16, src.height() / 4);

  std::vector<uint8_t> buf_a(static_cast<size_t>(sw) * sh * 3);
  std::vector<uint8_t> buf_b(static_cast<size_t>(sw) * sh * 3);

  for (int y = 0; y < sh; ++y) {
    const int sy = std::min(src.height() - 1, y * 4);
    for (int x = 0; x < sw; ++x) {
      const int sx = std::min(src.width() - 1, x * 4);
      const SkColor c = src.getColor(sx, sy);
      const size_t idx = (static_cast<size_t>(y) * sw + x) * 3;
      buf_a[idx] = SkColorGetR(c);
      buf_a[idx + 1] = SkColorGetG(c);
      buf_a[idx + 2] = SkColorGetB(c);
    }
  }

  const int r = std::clamp(radius_px / 3, 2, 16);
  BoxBlurRgbH(buf_a.data(), buf_b.data(), sw, sh, r);
  BoxBlurRgbH(buf_b.data(), buf_a.data(), sw, sh, r);

  SkBitmap out;
  out.allocN32Pixels(sw, sh);
  for (int y = 0; y < sh; ++y) {
    uint32_t* dst = out.getAddr32(0, y);
    const uint8_t* row = buf_a.data() + static_cast<size_t>(y) * sw * 3;
    for (int x = 0; x < sw; ++x) {
      dst[x] = SkPreMultiplyARGB(255, row[x * 3], row[x * 3 + 1], row[x * 3 + 2]);
    }
  }
  out.setImmutable();
  return out;
}

void DrawSearchIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.5f);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  flags.setStrokeJoin(cc::PaintFlags::kRound_Join);
  flags.setColor(col);

  const float r = box.width() * 0.30f;
  const gfx::PointF c(box.CenterPoint().x() - 1.5f, box.CenterPoint().y() - 1.5f);
  canvas->DrawCircle(c, r, flags);
  canvas->DrawLine(gfx::PointF(c.x() + r * 0.72f, c.y() + r * 0.72f),
                   gfx::PointF(box.right() - 2.0f, box.bottom() - 2.0f), flags);
}

void DrawGlobeIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.3f);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  flags.setStrokeJoin(cc::PaintFlags::kRound_Join);
  flags.setColor(col);

  const float r = box.width() * 0.38f;
  const gfx::PointF c = box.CenterPoint();
  canvas->DrawCircle(c, r, flags);
  SkPath meridian = SkPath::Oval(
      SkRect::MakeLTRB(c.x() - r * 0.45f, c.y() - r, c.x() + r * 0.45f, c.y() + r));
  canvas->DrawPath(meridian, flags);
  canvas->DrawLine(gfx::PointF(c.x() - r, c.y()),
                   gfx::PointF(c.x() + r, c.y()), flags);
}

void DrawCommandIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.4f);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  flags.setStrokeJoin(cc::PaintFlags::kRound_Join);
  flags.setColor(col);

  const gfx::PointF c = box.CenterPoint();
  canvas->DrawLine(gfx::PointF(c.x() - 4.5f, c.y() - 3.5f),
                   gfx::PointF(c.x() - 0.5f, c.y()), flags);
  canvas->DrawLine(gfx::PointF(c.x() - 4.5f, c.y() + 3.5f),
                   gfx::PointF(c.x() - 0.5f, c.y()), flags);
  canvas->DrawLine(gfx::PointF(c.x() + 1.0f, c.y() + 3.5f),
                   gfx::PointF(c.x() + 5.0f, c.y() + 3.5f), flags);
}

void DrawTabIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.3f);
  flags.setColor(col);

  const gfx::PointF c = box.CenterPoint();
  canvas->DrawRoundRect(gfx::RectF(c.x() - 6.0f, c.y() - 5.0f, 12.0f, 10.0f),
                        2.5f, flags);
  canvas->DrawLine(gfx::PointF(c.x() - 6.0f, c.y() - 1.5f),
                   gfx::PointF(c.x() + 6.0f, c.y() - 1.5f), flags);
}

void DrawNewTabIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.8f);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  flags.setStrokeJoin(cc::PaintFlags::kRound_Join);
  flags.setColor(col);

  const gfx::PointF c = box.CenterPoint();
  const float w = box.width() * 0.62f;
  const float h = box.height() * 0.52f;
  gfx::RectF r(c.x() - w * 0.5f, c.y() - h * 0.5f, w, h);
  canvas->DrawRoundRect(r, 4.0f, flags);
  canvas->DrawLine(gfx::PointF(r.x() + 1.0f, r.y() + h * 0.34f),
                   gfx::PointF(r.right() - 1.0f, r.y() + h * 0.34f), flags);
}

void DrawSettingsIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags stroke;
  stroke.setAntiAlias(true);
  stroke.setStyle(cc::PaintFlags::kStroke_Style);
  stroke.setStrokeWidth(1.4f);
  stroke.setStrokeCap(cc::PaintFlags::kRound_Cap);
  stroke.setColor(col);

  const float y1 = box.y() + box.height() * 0.32f;
  const float y2 = box.y() + box.height() * 0.68f;
  canvas->DrawLine(gfx::PointF(box.x() + 2.0f, y1),
                   gfx::PointF(box.right() - 2.0f, y1), stroke);
  canvas->DrawLine(gfx::PointF(box.x() + 2.0f, y2),
                   gfx::PointF(box.right() - 2.0f, y2), stroke);

  cc::PaintFlags fill;
  fill.setAntiAlias(true);
  fill.setStyle(cc::PaintFlags::kFill_Style);
  fill.setColor(col);
  canvas->DrawCircle(gfx::PointF(box.x() + box.width() * 0.35f, y1), 2.2f, fill);
  canvas->DrawCircle(gfx::PointF(box.x() + box.width() * 0.68f, y2), 2.2f, fill);
}

void DrawCheckIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.7f);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  flags.setStrokeJoin(cc::PaintFlags::kRound_Join);
  flags.setColor(col);

  const gfx::PointF c = box.CenterPoint();
  canvas->DrawLine(gfx::PointF(c.x() - 4.5f, c.y() + 0.5f),
                   gfx::PointF(c.x() - 1.2f, c.y() + 3.8f), flags);
  canvas->DrawLine(gfx::PointF(c.x() - 1.2f, c.y() + 3.8f),
                   gfx::PointF(c.x() + 5.0f, c.y() - 3.4f), flags);
}

void DrawPlusIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.5f);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  flags.setColor(col);

  const gfx::PointF c = box.CenterPoint();
  const float r = std::min(box.width(), box.height()) * 0.38f;
  canvas->DrawLine(gfx::PointF(c.x() - r, c.y()),
                   gfx::PointF(c.x() + r, c.y()), flags);
  canvas->DrawLine(gfx::PointF(c.x(), c.y() - r),
                   gfx::PointF(c.x(), c.y() + r), flags);
}

void DrawCloseIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.4f);
  flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
  flags.setColor(col);

  const gfx::PointF c = box.CenterPoint();
  const float r = std::min(box.width(), box.height()) * 0.34f;
  canvas->DrawLine(gfx::PointF(c.x() - r, c.y() - r),
                   gfx::PointF(c.x() + r, c.y() + r), flags);
  canvas->DrawLine(gfx::PointF(c.x() + r, c.y() - r),
                   gfx::PointF(c.x() - r, c.y() + r), flags);
}

void DrawFaviconOrFallback(gfx::Canvas* canvas,
                           const gfx::RectF& box,
                           const gfx::ImageSkia& favicon,
                           SkColor fallback_col) {
  if (!favicon.isNull() && favicon.width() > 0 && favicon.height() > 0) {
    canvas->Save();
    SkPath clip =
        SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(box), 3.5f, 3.5f));
    canvas->ClipPath(clip, /*do_anti_alias=*/true);
    cc::PaintFlags img_flags;
    img_flags.setAntiAlias(true);
    canvas->DrawImageInt(favicon, 0, 0, favicon.width(), favicon.height(),
                         static_cast<int>(std::round(box.x())),
                         static_cast<int>(std::round(box.y())),
                         static_cast<int>(std::round(box.width())),
                         static_cast<int>(std::round(box.height())),
                         /*filter=*/true, img_flags);
    canvas->Restore();
  } else {
    DrawGlobeIcon(canvas, box, fallback_col);
  }
}

void DrawKeycapBadge(gfx::Canvas* canvas,
                     int right_x,
                     int center_y,
                     const std::u16string& text) {
  if (text.empty()) return;
  const auto& th = KinTheme::Current();
  const gfx::FontList font = MonoFont(11, gfx::Font::Weight::MEDIUM);
  const int w = gfx::GetStringWidth(text, font) + 12;
  const int h = 19;
  const gfx::Rect r(right_x - w, center_y - h / 2, w, h);

  cc::PaintFlags fill;
  fill.setAntiAlias(true);
  fill.setStyle(cc::PaintFlags::kFill_Style);
  fill.setColor(SkColorSetARGB(14, 255, 255, 255));
  canvas->DrawRoundRect(gfx::RectF(r), 5.0f, fill);

  canvas->DrawStringRectWithFlags(
      text, font, th.text_muted, r,
      gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

std::string FormatDomain(const std::string& url) {
  if (url.empty()) return {};
  if (url.rfind("chrome://", 0) == 0) return url;
  std::string h = kin::AdblockEngine::ExtractHost(url);
  if (h.rfind("www.", 0) == 0) h.erase(0, 4);
  return h.empty() ? url : h;
}

SkColor ParseHexColor(const std::string& hex, SkColor fallback) {
  if (hex.size() != 7 || hex[0] != '#') return fallback;
  char* end = nullptr;
  unsigned long rgb = std::strtoul(hex.c_str() + 1, &end, 16);
  if (end != hex.c_str() + 7) return fallback;
  return SkColorSetRGB(static_cast<uint8_t>((rgb >> 16) & 0xFF),
                       static_cast<uint8_t>((rgb >> 8) & 0xFF),
                       static_cast<uint8_t>(rgb & 0xFF));
}

}  // namespace kin_ui
