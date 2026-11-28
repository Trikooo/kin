#pragma once

#include <QColor>
#include <QFont>
#include <QPainter>
#include <QPixmap>
#include <QRect>
#include <QString>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace kin_preview {

// Centralized visual tokens for ALL Kin overlays (single source of truth).
struct KinTheme {
  QString id;
  QString name;

  // Vibrancy Material Tokens (Apple NSVisualEffectView / Zen acrylic recipe)
  QColor glass_tint;        // Semi-translucent tint over the saturated blurred backdrop
  QColor surface_bg;        // Fallback solid/opaque surface when no backdrop is present
  QColor surface_card;      // Elevated inner card fill
  QColor selection_fill;    // Clean soft highlight row fill
  QColor divider;           // 1px internal separator
  double blur_saturation = 1.75;   // Counteracts blur desaturation (Apple kCAFilterColorSaturate)
  double blur_luminance = 0.72;    // Clamps bright pages so white text stays crisp
  double noise_opacity = 0.028;    // Tactile monochrome micro-grain (eliminates banding)

  // Borders & Specular Rim
  QColor outer_stroke;
  QColor specular_top;
  QColor specular_mid;
  QColor specular_bottom;

  // Typography colors
  QColor text_primary;
  QColor text_secondary;
  QColor text_muted;

  // Semantic accents
  QColor accent;
  QColor accent_amber;
  QColor accent_violet;
  QColor accent_green;

  // Geometry & Shadow tokens (consistent across EVERY overlay)
  int panel_radius = 16;
  int card_radius = 10;
  int row_radius = 9;
  int shadow_ambient_blur = 44;
  int shadow_ambient_offset_y = 18;
  double shadow_ambient_opacity = 0.40;
  int shadow_key_blur = 14;
  int shadow_key_offset_y = 5;
  double shadow_key_opacity = 0.28;

  static const KinTheme& Current();
  static void SetPreset(const QString& preset_id);
  static QString CyclePreset();
};

// Shared cached visual metadata (favicons + live page preview thumbnails) per tab ID.
struct TabVisuals {
  QPixmap favicon;
  QPixmap thumbnail;
};
using TabVisualMap = std::unordered_map<uint64_t, TabVisuals>;

// Live frosted vibrancy backdrop buffer (Apple CABackdropLayer-inspired 0.25x downsampled
// Gaussian blur + 1.75x saturation boost + luminance clamp).
void SetVibrancyBackdropSource(const QPixmap& viewport_snapshot);
const QPixmap& CurrentVibrancyBackdrop();

// Unified typography & layout metrics
QFont UiFont(int pt, QFont::Weight weight = QFont::Normal);
QFont MonoFont(int pt, QFont::Weight weight = QFont::Medium);

// Placement helpers
int CenteredTopY(int viewport_height, int panel_height);
int CommandBarAnchorTopY(int viewport_height);

// Shared Apple/Zen frosted vibrancy panel shell:
// Dual Gaussian shadow + real blurred/saturated backdrop + micro-grain noise + specular rim.
void DrawKinPanel(QPainter& p, const QRect& rect, int radius = -1);

// Shared UI primitives
void DrawSearchIcon(QPainter& p, const QRectF& box, const QColor& col);
void DrawGlobeIcon(QPainter& p, const QRectF& box, const QColor& col);
void DrawCommandIcon(QPainter& p, const QRectF& box, const QColor& col);
void DrawTabIcon(QPainter& p, const QRectF& box, const QColor& col);
void DrawNewTabIcon(QPainter& p, const QRectF& box, const QColor& col);
void DrawSettingsIcon(QPainter& p, const QRectF& box, const QColor& col);
void DrawCheckIcon(QPainter& p, const QRectF& box, const QColor& col);
void DrawFaviconOrFallback(QPainter& p, const QRectF& box, const QPixmap& favicon, const QColor& fallback_col);
void DrawKeycapBadge(QPainter& p, int right_x, int center_y, const QString& text);
QString CleanLineEditStylesheet(bool focused);
QString FormatDomain(const std::string& url);

}  // namespace kin_preview
