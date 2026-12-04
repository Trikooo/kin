#ifndef KIN_UI_KIN_THEME_H_
#define KIN_UI_KIN_THEME_H_

#include <cstdint>
#include <string>
#include <unordered_map>

#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/image/image_skia.h"

namespace gfx {
class Canvas;
}

namespace views {
class View;
}

namespace kin_ui {

// Centralized visual tokens for ALL Kin Chromium Views overlays.
// Mirrors preview/theme.h strictly with neutral functional copy.
struct KinTheme {
  std::string id;
  std::string name;  // "Dark" | "Slate" | "Graphite"

  // Vibrancy Material Tokens
  SkColor glass_tint = SkColorSetARGB(208, 18, 20, 26);
  SkColor surface_bg = SkColorSetARGB(236, 22, 24, 30);
  SkColor surface_card = SkColorSetARGB(18, 255, 255, 255);
  SkColor selection_fill = SkColorSetARGB(28, 255, 255, 255);
  SkColor divider = SkColorSetARGB(20, 255, 255, 255);
  float blur_sigma = 24.0f;
  float noise_opacity = 0.030f;

  // Borders & Specular Rim
  SkColor outer_stroke = SkColorSetARGB(145, 0, 0, 0);
  SkColor specular_top = SkColorSetARGB(58, 255, 255, 255);
  SkColor specular_mid = SkColorSetARGB(24, 255, 255, 255);
  SkColor specular_bottom = SkColorSetARGB(14, 255, 255, 255);

  // Typography colors
  SkColor text_primary = SkColorSetRGB(244, 246, 250);
  SkColor text_secondary = SkColorSetRGB(168, 175, 190);
  SkColor text_muted = SkColorSetRGB(120, 127, 144);

  // Semantic accents
  SkColor accent = SkColorSetRGB(129, 152, 248);
  SkColor accent_amber = SkColorSetRGB(245, 158, 11);
  SkColor accent_violet = SkColorSetRGB(167, 139, 250);
  SkColor accent_green = SkColorSetRGB(74, 222, 128);

  // Geometry, Icon & Shadow tokens (consistent across EVERY overlay)
  int panel_radius = 16;
  int card_radius = 10;
  int row_radius = 9;
  int icon_xs = 12;  // Close `×` and micro-badges
  int icon_sm = 14;  // Compact button icons (`+` add tab, `+` add space, check)
  int icon_md = 16;  // Standard UI icons (favicons, search, globe, command, settings)
  int icon_lg = 20;  // Essentials grid tiles
  int shadow_ambient_blur = 44;
  int shadow_ambient_offset_y = 18;
  float shadow_ambient_opacity = 0.40f;
  int shadow_key_blur = 14;
  int shadow_key_offset_y = 5;
  float shadow_key_opacity = 0.28f;

  static const KinTheme& Current();
  static void SetPreset(const std::string& preset_id);
  static std::string CyclePreset();
};

// Shared cached visual metadata (favicons + live page preview thumbnails) per tab ID.
struct TabVisuals {
  gfx::ImageSkia favicon;
  gfx::ImageSkia thumbnail;
};
using TabVisualMap = std::unordered_map<uint64_t, TabVisuals>;

// Unified typography helpers (pixel sizes tuned to match preview/theme.cpp at 96dpi)
gfx::FontList UiFont(int px,
                     gfx::Font::Weight weight = gfx::Font::Weight::NORMAL);
gfx::FontList MonoFont(int px,
                       gfx::Font::Weight weight = gfx::Font::Weight::MEDIUM);

// Placement helpers
int CenteredTopY(int viewport_height, int panel_height);
int CommandBarAnchorTopY(int viewport_height);

// Configures a child views::View as a GPU-accelerated live backdrop blur layer.
void ConfigureBackdropBlurView(views::View* backdrop_view,
                               const gfx::Rect& panel_rect,
                               int radius = -1);

// Shared frosted vibrancy panel shell:
// Dual Gaussian shadow + 1px dark contact stroke + tinted glass + micro-grain + specular rim.
void DrawKinPanel(gfx::Canvas* canvas,
                  const gfx::Rect& rect,
                  int radius = -1,
                  bool has_live_blur_layer = false);

// Full-viewport themed empty-state canvas matching KinTheme::Current()
void DrawKinEmptyBackdrop(gfx::Canvas* canvas, const gfx::Rect& bounds);

// ============================================================================
// Unified Kin Views UI Component Library (Buttons, Inputs, Badges, Icons)
// ============================================================================

enum class KinButtonVariant {
  kPrimary,    // Solid accent CTA with high-contrast dark ink
  kSecondary,  // Elevated translucent glass card with crisp border
  kOutline,    // Transparent surface with crisp 1px border (e.g. `+` add button)
  kGhost,      // Borderless at rest, soft glass pill on hover/select
  kDanger,     // Subtle at rest, soft red wash + coral foreground on hover
};

struct KinButtonState {
  bool hovered = false;
  bool selected = false;
  bool disabled = false;
};

void DrawKinButtonShell(gfx::Canvas* canvas,
                        const gfx::Rect& rect,
                        KinButtonVariant variant,
                        const KinButtonState& state = {},
                        int radius = 8,
                        SkColor* out_fg = nullptr);

void DrawKinButton(gfx::Canvas* canvas,
                   const gfx::Rect& rect,
                   const std::u16string& label,
                   KinButtonVariant variant,
                   const KinButtonState& state = {},
                   int radius = 8,
                   const gfx::FontList* font_override = nullptr);

// Crisp HiDPI-antialiased input field shell.
void DrawKinInputShell(gfx::Canvas* canvas,
                       const gfx::Rect& rect,
                       bool focused,
                       bool hovered = false,
                       int radius = 9);

// Returns a centered square box of exact DIP size `icon_px` inside `container`.
inline gfx::RectF CenteredIconBox(const gfx::Rect& container, int icon_px) {
  const float sz = static_cast<float>(icon_px);
  const gfx::PointF c = gfx::RectF(container).CenterPoint();
  return gfx::RectF(c.x() - sz * 0.5f, c.y() - sz * 0.5f, sz, sz);
}

// Fast 0.5x 1D horizontal directional motion-blur generator for Flash/Warp Space transitions.
SkBitmap CreateHorizontalMotionBlur(const SkBitmap& src, int radius_px = 16);

// Shared crisp vector UI icons (zero brush/paint state leaks).
void DrawSearchIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawGlobeIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawCommandIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawTabIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawNewTabIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawSettingsIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawCheckIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawPlusIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawCloseIcon(gfx::Canvas* canvas, const gfx::RectF& box, SkColor col);
void DrawFaviconOrFallback(gfx::Canvas* canvas,
                           const gfx::RectF& box,
                           const gfx::ImageSkia& favicon,
                           SkColor fallback_col);
void DrawKeycapBadge(gfx::Canvas* canvas,
                     int right_x,
                     int center_y,
                     const std::u16string& text);

// Utility helpers
std::string FormatDomain(const std::string& url);
SkColor ParseHexColor(const std::string& hex, SkColor fallback);

}  // namespace kin_ui

#endif  // KIN_UI_KIN_THEME_H_
