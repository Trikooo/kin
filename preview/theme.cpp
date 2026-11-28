#include "theme.h"

#include <QFontMetrics>
#include <QImage>
#include <QLinearGradient>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <vector>

#include "kin/adblock_engine.h"

namespace kin_preview {

namespace {

KinTheme MakeObsidianTheme() {
  KinTheme t;
  t.id = "obsidian";
  t.name = "Obsidian Glass";
  t.glass_tint = QColor(18, 20, 26, 178);      // Rich translucent frost (~70% tint over saturated blur)
  t.surface_bg = QColor(22, 24, 30, 232);
  t.surface_card = QColor(255, 255, 255, 18);
  t.selection_fill = QColor(255, 255, 255, 28);
  t.divider = QColor(255, 255, 255, 20);
  t.blur_saturation = 1.80;
  t.blur_luminance = 0.72;
  t.noise_opacity = 0.030;
  t.outer_stroke = QColor(0, 0, 0, 145);
  t.specular_top = QColor(255, 255, 255, 58);
  t.specular_mid = QColor(255, 255, 255, 24);
  t.specular_bottom = QColor(255, 255, 255, 14);
  t.text_primary = QColor(244, 246, 250);
  t.text_secondary = QColor(168, 175, 190);
  t.text_muted = QColor(120, 127, 144);
  t.accent = QColor(129, 152, 248);
  t.accent_amber = QColor(245, 158, 11);
  t.accent_violet = QColor(167, 139, 250);
  t.accent_green = QColor(74, 222, 128);
  return t;
}

KinTheme MakeSlateGlassTheme() {
  KinTheme t = MakeObsidianTheme();
  t.id = "slate";
  t.name = "Midnight Acrylic";
  t.glass_tint = QColor(26, 36, 52, 168);      // Cooler translucent acrylic like Zen
  t.surface_bg = QColor(30, 40, 56, 224);
  t.blur_saturation = 1.95;
  t.blur_luminance = 0.78;
  t.accent = QColor(138, 162, 252);
  return t;
}

KinTheme MakeGraphiteTheme() {
  KinTheme t = MakeObsidianTheme();
  t.id = "graphite";
  t.name = "Pure Graphite";
  t.glass_tint = QColor(24, 24, 27, 188);
  t.surface_bg = QColor(26, 26, 29, 236);
  t.blur_saturation = 1.55;
  t.accent = QColor(160, 168, 255);
  return t;
}

KinTheme& MutableTheme() {
  static KinTheme current = MakeObsidianTheme();
  return current;
}

QPixmap& MutableBackdrop() {
  static QPixmap backdrop;
  return backdrop;
}

// Fast 3-pass separable box blur on 1-channel buffer (for shadow alpha)
void BoxBlur1H(const uint8_t* src, uint8_t* dst, int w, int h, int radius) {
  if (radius <= 0) {
    std::copy(src, src + w * h, dst);
    return;
  }
  const int diam = radius * 2 + 1;
  for (int y = 0; y < h; ++y) {
    const uint8_t* row = src + y * w;
    uint8_t* out = dst + y * w;
    int sum = 0;
    for (int x = -radius; x <= radius; ++x) sum += row[std::clamp(x, 0, w - 1)];
    for (int x = 0; x < w; ++x) {
      out[x] = static_cast<uint8_t>(sum / diam);
      sum += row[std::clamp(x + radius + 1, 0, w - 1)] - row[std::clamp(x - radius, 0, w - 1)];
    }
  }
}

void BoxBlur1V(const uint8_t* src, uint8_t* dst, int w, int h, int radius) {
  if (radius <= 0) {
    std::copy(src, src + w * h, dst);
    return;
  }
  const int diam = radius * 2 + 1;
  for (int x = 0; x < w; ++x) {
    int sum = 0;
    for (int y = -radius; y <= radius; ++y) sum += src[std::clamp(y, 0, h - 1) * w + x];
    for (int y = 0; y < h; ++y) {
      dst[y * w + x] = static_cast<uint8_t>(sum / diam);
      sum += src[std::clamp(y + radius + 1, 0, h - 1) * w + x] -
             src[std::clamp(y - radius, 0, h - 1) * w + x];
    }
  }
}

// Fast 3-pass separable RGB Gaussian blur (operates on 0.25x downsampled backdrop like Apple CABackdropLayer)
void BoxBlurRgbH(const uint8_t* src, uint8_t* dst, int w, int h, int r) {
  const int diam = r * 2 + 1;
  for (int y = 0; y < h; ++y) {
    const uint8_t* row = src + y * w * 3;
    uint8_t* out = dst + y * w * 3;
    int sr = 0, sg = 0, sb = 0;
    for (int x = -r; x <= r; ++x) {
      int cx = std::clamp(x, 0, w - 1) * 3;
      sr += row[cx]; sg += row[cx + 1]; sb += row[cx + 2];
    }
    for (int x = 0; x < w; ++x) {
      int o = x * 3;
      out[o]     = static_cast<uint8_t>(sr / diam);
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

void BoxBlurRgbV(const uint8_t* src, uint8_t* dst, int w, int h, int r) {
  const int diam = r * 2 + 1;
  for (int x = 0; x < w; ++x) {
    int sr = 0, sg = 0, sb = 0;
    for (int y = -r; y <= r; ++y) {
      int idx = (std::clamp(y, 0, h - 1) * w + x) * 3;
      sr += src[idx]; sg += src[idx + 1]; sb += src[idx + 2];
    }
    for (int y = 0; y < h; ++y) {
      int o = (y * w + x) * 3;
      dst[o]     = static_cast<uint8_t>(sr / diam);
      dst[o + 1] = static_cast<uint8_t>(sg / diam);
      dst[o + 2] = static_cast<uint8_t>(sb / diam);
      int ty = (std::clamp(y - r, 0, h - 1) * w + x) * 3;
      int by = (std::clamp(y + r + 1, 0, h - 1) * w + x) * 3;
      sr += src[by] - src[ty];
      sg += src[by + 1] - src[ty + 1];
      sb += src[by + 2] - src[ty + 2];
    }
  }
}

// Precomputed 128x128 high-frequency monochrome film-grain texture (Apple/Windows Acrylic micro-noise)
const QPixmap& GetNoiseTile() {
  static QPixmap tile;
  if (!tile.isNull()) return tile;
  const int sz = 128;
  QImage img(sz, sz, QImage::Format_ARGB32_Premultiplied);
  uint32_t rng = 0x9E3779B9u;
  for (int y = 0; y < sz; ++y) {
    QRgb* row = reinterpret_cast<QRgb*>(img.scanLine(y));
    for (int x = 0; x < sz; ++x) {
      rng ^= rng << 13;
      rng ^= rng >> 17;
      rng ^= rng << 5;
      int v = static_cast<int>(rng & 0xFF);
      row[x] = qRgba(v, v, v, 255);
    }
  }
  tile = QPixmap::fromImage(img);
  return tile;
}

QImage RenderGaussianShadowLayer(int w, int h, int radius, int blur_r, int pad, int offset_y, double opacity) {
  const int iw = w + pad * 2;
  const int ih = h + pad * 2;
  QImage mask(iw, ih, QImage::Format_Grayscale8);
  mask.fill(0);
  {
    QPainter mp(&mask);
    mp.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    path.addRoundedRect(QRectF(pad, pad + offset_y, w, h), radius, radius);
    mp.fillPath(path, Qt::white);
  }

  std::vector<uint8_t> buf_a(static_cast<size_t>(iw * ih));
  std::vector<uint8_t> buf_b(static_cast<size_t>(iw * ih));
  for (int y = 0; y < ih; ++y) {
    const uint8_t* line = mask.constScanLine(y);
    std::copy(line, line + iw, buf_a.data() + y * iw);
  }

  int pass_r = std::max(1, blur_r / 3);
  for (int pass = 0; pass < 3; ++pass) {
    BoxBlur1H(buf_a.data(), buf_b.data(), iw, ih, pass_r);
    BoxBlur1V(buf_b.data(), buf_a.data(), iw, ih, pass_r);
  }

  QImage out(iw, ih, QImage::Format_ARGB32_Premultiplied);
  out.fill(Qt::transparent);
  for (int y = 0; y < ih; ++y) {
    QRgb* dst = reinterpret_cast<QRgb*>(out.scanLine(y));
    const uint8_t* src = buf_a.data() + y * iw;
    for (int x = 0; x < iw; ++x) {
      int a = static_cast<int>(src[x] * opacity);
      dst[x] = qRgba(0, 0, 0, std::clamp(a, 0, 255));
    }
  }
  return out;
}

const QPixmap& GetCachedShadow(int w, int h, int radius, int pad, const KinTheme& theme) {
  static std::unordered_map<uint64_t, QPixmap> cache;
  uint64_t key = (static_cast<uint64_t>(w) << 32) | (static_cast<uint64_t>(h) << 12) |
                 static_cast<uint64_t>(radius & 0xFFF);
  auto it = cache.find(key);
  if (it != cache.end()) return it->second;
  if (cache.size() > 36) cache.clear();

  QImage ambient = RenderGaussianShadowLayer(w, h, radius, theme.shadow_ambient_blur, pad,
                                             theme.shadow_ambient_offset_y, theme.shadow_ambient_opacity);
  QImage key_sh = RenderGaussianShadowLayer(w, h, radius, theme.shadow_key_blur, pad,
                                            theme.shadow_key_offset_y, theme.shadow_key_opacity);

  QPixmap composed(ambient.size());
  composed.fill(Qt::transparent);
  {
    QPainter cp(&composed);
    cp.drawImage(0, 0, ambient);
    cp.drawImage(0, 0, key_sh);
  }
  return cache.emplace(key, std::move(composed)).first->second;
}

}  // namespace

const KinTheme& KinTheme::Current() {
  return MutableTheme();
}

void KinTheme::SetPreset(const QString& preset_id) {
  if (preset_id == "slate") MutableTheme() = MakeSlateGlassTheme();
  else if (preset_id == "graphite") MutableTheme() = MakeGraphiteTheme();
  else MutableTheme() = MakeObsidianTheme();
}

QString KinTheme::CyclePreset() {
  const QString& cur = MutableTheme().id;
  if (cur == "obsidian") SetPreset("slate");
  else if (cur == "slate") SetPreset("graphite");
  else SetPreset("obsidian");
  return MutableTheme().name;
}

// Apple NSVisualEffectView / Zen acrylic vibrancy pipeline:
// 1) 0.25x downsample (CABackdropLayer trick)
// 2) 3-pass separable RGB Gaussian blur (~28px effective radius)
// 3) Rec.709 saturation boost (1.8x) + soft luminance compression so white text pops cleanly
void SetVibrancyBackdropSource(const QPixmap& viewport_snapshot) {
  if (viewport_snapshot.isNull() || viewport_snapshot.width() < 32 || viewport_snapshot.height() < 32) {
    MutableBackdrop() = {};
    return;
  }
  const auto& th = KinTheme::Current();
  const int sw = std::max(16, viewport_snapshot.width() / 4);
  const int sh = std::max(16, viewport_snapshot.height() / 4);
  QImage small = viewport_snapshot.toImage()
                     .scaled(sw, sh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_RGB888);

  std::vector<uint8_t> buf_a(static_cast<size_t>(sw * sh * 3));
  std::vector<uint8_t> buf_b(static_cast<size_t>(sw * sh * 3));
  for (int y = 0; y < sh; ++y) {
    const uint8_t* line = small.constScanLine(y);
    std::copy(line, line + sw * 3, buf_a.data() + y * sw * 3);
  }

  // 3-pass box blur with r=7 at 0.25x scale == smooth ~28px Gaussian blur at full res!
  for (int pass = 0; pass < 3; ++pass) {
    BoxBlurRgbH(buf_a.data(), buf_b.data(), sw, sh, 7);
    BoxBlurRgbV(buf_b.data(), buf_a.data(), sw, sh, 7);
  }

  // Apply Apple vibrancy saturation boost + luminance compression
  const double sat = th.blur_saturation;
  const double lum_scale = th.blur_luminance;
  QImage processed(sw, sh, QImage::Format_RGB32);
  for (int y = 0; y < sh; ++y) {
    QRgb* dst = reinterpret_cast<QRgb*>(processed.scanLine(y));
    const uint8_t* src = buf_a.data() + y * sw * 3;
    for (int x = 0; x < sw; ++x) {
      double r = src[x * 3];
      double g = src[x * 3 + 1];
      double b = src[x * 3 + 2];
      // Rec.709 luminance
      double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
      r = (luma + (r - luma) * sat) * lum_scale;
      g = (luma + (g - luma) * sat) * lum_scale;
      b = (luma + (b - luma) * sat) * lum_scale;
      dst[x] = qRgb(std::clamp(static_cast<int>(r), 0, 255),
                    std::clamp(static_cast<int>(g), 0, 255),
                    std::clamp(static_cast<int>(b), 0, 255));
    }
  }

  MutableBackdrop() = QPixmap::fromImage(processed);
}

const QPixmap& CurrentVibrancyBackdrop() {
  return MutableBackdrop();
}

QFont UiFont(int pt, QFont::Weight weight) {
  QFont f("Inter");
  f.setStyleHint(QFont::SansSerif);
  f.setPointSize(pt);
  f.setWeight(weight);
  return f;
}

QFont MonoFont(int pt, QFont::Weight weight) {
  QFont f("JetBrains Mono");
  f.setStyleHint(QFont::Monospace);
  f.setPointSize(pt);
  f.setWeight(weight);
  return f;
}

int CenteredTopY(int viewport_height, int panel_height) {
  return std::max(28, (viewport_height - panel_height) / 2);
}

int CommandBarAnchorTopY(int viewport_height) {
  // Matches Zen's exact golden vertical anchor (~32% from top) so the bar + expanded
  // results sit naturally centered across the viewport without feeling sunk too low!
  return std::max(64, static_cast<int>(viewport_height * 0.32));
}

void DrawKinPanel(QPainter& p, const QRect& rect, int radius) {
  const auto& th = KinTheme::Current();
  const int r = (radius < 0) ? th.panel_radius : radius;
  const int pad = 56;
  const QPixmap& shadow = GetCachedShadow(rect.width(), rect.height(), r, pad, th);
  p.drawPixmap(rect.left() - pad, rect.top() - pad, shadow);

  // Outer 1px dark contact stroke (separates cleanly over bright white & dark pages)
  QPainterPath outer;
  outer.addRoundedRect(QRectF(rect).adjusted(-0.5, -0.5, 0.5, 0.5), r + 0.5, r + 0.5);
  p.setPen(QPen(th.outer_stroke, 1.0));
  p.setBrush(Qt::NoBrush);
  p.drawPath(outer);

  // Clipped interior: Real Vibrancy Blurred Backdrop + Tinted Material + Micro-Grain Noise
  QPainterPath bg;
  bg.addRoundedRect(QRectF(rect), r, r);
  p.save();
  p.setClipPath(bg);

  const QPixmap& backdrop = CurrentVibrancyBackdrop();
  if (!backdrop.isNull() && p.device() && p.device()->width() > 0 && p.device()->height() > 0) {
    // Map `rect` in widget coordinates to the 0.25x downsampled vibrancy backdrop smoothly
    const qreal sx = static_cast<qreal>(backdrop.width()) / static_cast<qreal>(p.device()->width());
    const qreal sy = static_cast<qreal>(backdrop.height()) / static_cast<qreal>(p.device()->height());
    QRectF src_rect(rect.left() * sx, rect.top() * sy, rect.width() * sx, rect.height() * sy);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawPixmap(QRectF(rect), backdrop, src_rect);
    p.fillRect(rect, th.glass_tint);
  } else {
    p.fillRect(rect, th.surface_bg);
  }

  // Tactile monochrome micro-grain overlay (prevents banding, mimics etched glass)
  p.setOpacity(th.noise_opacity);
  p.drawTiledPixmap(rect, GetNoiseTile());
  p.restore();

  // Top-to-bottom macOS specular catch-light rim
  QLinearGradient rim(rect.topLeft(), rect.bottomLeft());
  rim.setColorAt(0.0, th.specular_top);
  rim.setColorAt(0.25, th.specular_mid);
  rim.setColorAt(1.0, th.specular_bottom);
  p.setPen(QPen(QBrush(rim), 1.0));
  p.drawPath(bg);
}

void DrawSearchIcon(QPainter& p, const QRectF& box, const QColor& col) {
  p.save();
  p.setPen(QPen(col, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  qreal r = box.width() * 0.30;
  QPointF c(box.center().x() - 1.5, box.center().y() - 1.5);
  p.drawEllipse(c, r, r);
  p.drawLine(QPointF(c.x() + r * 0.72, c.y() + r * 0.72),
             QPointF(box.right() - 2.0, box.bottom() - 2.0));
  p.restore();
}

void DrawGlobeIcon(QPainter& p, const QRectF& box, const QColor& col) {
  p.save();
  p.setPen(QPen(col, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  qreal r = box.width() * 0.38;
  QPointF c = box.center();
  p.drawEllipse(c, r, r);
  p.drawEllipse(c, r * 0.45, r);
  p.drawLine(QPointF(c.x() - r, c.y()), QPointF(c.x() + r, c.y()));
  p.restore();
}

void DrawCommandIcon(QPainter& p, const QRectF& box, const QColor& col) {
  p.save();
  p.setPen(QPen(col, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  QPointF c = box.center();
  p.drawLine(QPointF(c.x() - 4.5, c.y() - 3.5), QPointF(c.x() - 0.5, c.y()));
  p.drawLine(QPointF(c.x() - 4.5, c.y() + 3.5), QPointF(c.x() - 0.5, c.y()));
  p.drawLine(QPointF(c.x() + 1.0, c.y() + 3.5), QPointF(c.x() + 5.0, c.y() + 3.5));
  p.restore();
}

void DrawTabIcon(QPainter& p, const QRectF& box, const QColor& col) {
  p.save();
  QPointF c = box.center();
  p.setPen(QPen(col, 1.3));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(QRectF(c.x() - 6.0, c.y() - 5.0, 12.0, 10.0), 2.5, 2.5);
  p.drawLine(QPointF(c.x() - 6.0, c.y() - 1.5), QPointF(c.x() + 6.0, c.y() - 1.5));
  p.restore();
}

void DrawNewTabIcon(QPainter& p, const QRectF& box, const QColor& col) {
  p.save();
  QPointF c = box.center();
  p.setPen(QPen(col, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  qreal w = box.width() * 0.62;
  qreal h = box.height() * 0.52;
  QRectF r(c.x() - w / 2.0, c.y() - h / 2.0, w, h);
  p.drawRoundedRect(r, 4.0, 4.0);
  p.drawLine(QPointF(r.left() + 1.0, r.top() + h * 0.34), QPointF(r.right() - 1.0, r.top() + h * 0.34));
  p.restore();
}

void DrawSettingsIcon(QPainter& p, const QRectF& box, const QColor& col) {
  p.save();
  p.setPen(QPen(col, 1.4, Qt::SolidLine, Qt::RoundCap));
  qreal y1 = box.top() + box.height() * 0.32;
  qreal y2 = box.top() + box.height() * 0.68;
  p.drawLine(QPointF(box.left() + 2, y1), QPointF(box.right() - 2, y1));
  p.drawLine(QPointF(box.left() + 2, y2), QPointF(box.right() - 2, y2));
  p.setBrush(col);
  p.drawEllipse(QPointF(box.left() + box.width() * 0.35, y1), 2.2, 2.2);
  p.drawEllipse(QPointF(box.left() + box.width() * 0.68, y2), 2.2, 2.2);
  p.restore();
}

void DrawCheckIcon(QPainter& p, const QRectF& box, const QColor& col) {
  p.save();
  p.setPen(QPen(col, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  QPointF c = box.center();
  p.drawLine(QPointF(c.x() - 4.5, c.y() + 0.5), QPointF(c.x() - 1.2, c.y() + 3.8));
  p.drawLine(QPointF(c.x() - 1.2, c.y() + 3.8), QPointF(c.x() + 5.0, c.y() - 3.4));
  p.restore();
}

void DrawFaviconOrFallback(QPainter& p, const QRectF& box, const QPixmap& favicon, const QColor& fallback_col) {
  if (!favicon.isNull()) {
    p.save();
    QPainterPath clip;
    clip.addRoundedRect(box, 3.5, 3.5);
    p.setClipPath(clip);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawPixmap(box.toRect(), favicon);
    p.restore();
  } else {
    DrawGlobeIcon(p, box, fallback_col);
  }
}

void DrawKeycapBadge(QPainter& p, int right_x, int center_y, const QString& text) {
  if (text.isEmpty()) return;
  const auto& th = KinTheme::Current();
  p.setFont(MonoFont(8, QFont::Medium));
  QFontMetrics fm(p.font());
  int w = fm.horizontalAdvance(text) + 12;
  int h = 19;
  QRect r(right_x - w, center_y - h / 2, w, h);
  QPainterPath path;
  path.addRoundedRect(r, 5, 5);
  p.fillPath(path, QColor(255, 255, 255, 14));
  p.setPen(th.text_muted);
  p.drawText(r, Qt::AlignCenter, text);
}

QString CleanLineEditStylesheet(bool focused) {
  return QString(
      "QLineEdit {"
      "  background: %1;"
      "  color: #f4f6fa;"
      "  border: 1px solid %2;"
      "  border-radius: 9px;"
      "  padding: 5px 12px;"
      "  selection-background-color: rgba(129,152,248,0.45);"
      "  selection-color: #ffffff;"
      "}")
      .arg(focused ? "rgba(255,255,255,0.09)" : "rgba(255,255,255,0.05)")
      .arg(focused ? "rgba(255,255,255,0.24)" : "rgba(255,255,255,0.10)");
}

QString FormatDomain(const std::string& url) {
  if (url.rfind("data:", 0) == 0 || url.rfind("kin://", 0) == 0 || url.rfind("https://kin.local", 0) == 0) {
    return "kin://start";
  }
  auto h = kin::AdblockEngine::ExtractHost(url);
  if (h.rfind("www.", 0) == 0) h.erase(0, 4);
  return QString::fromStdString(h.empty() ? url : h);
}

}  // namespace kin_preview
