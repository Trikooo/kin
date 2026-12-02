#include "overlays.h"

#include <QFontMetrics>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <optional>

namespace kin_preview {

namespace {

struct SitePill {
  QString name;
  QColor color;
};

std::optional<SitePill> DetectSitePill(const QString& text) {
  QString t = text.trimmed().toLower();
  if (t.startsWith("@yt ") || t.startsWith("@youtube ")) return SitePill{"YouTube", QColor(239, 68, 68)};
  if (t.startsWith("@gh ") || t.startsWith("@github "))  return SitePill{"GitHub", QColor(148, 163, 184)};
  if (t.startsWith("@w "))                               return SitePill{"Wikipedia", QColor(203, 213, 225)};
  if (t.startsWith("@mdn "))                             return SitePill{"MDN", QColor(96, 165, 250)};
  if (t.startsWith("@arch "))                            return SitePill{"Arch Wiki", QColor(56, 189, 248)};
  if (t.startsWith("@ddg "))                             return SitePill{"DuckDuckGo", QColor(249, 115, 22)};
  return std::nullopt;
}

QPixmap LookupFavicon(const TabVisualMap* visuals, uint64_t tab_id) {
  if (!visuals) return {};
  auto it = visuals->find(tab_id);
  return it == visuals->end() ? QPixmap{} : it->second.favicon;
}

QPixmap LookupThumbnail(const TabVisualMap* visuals, uint64_t tab_id) {
  if (!visuals) return {};
  auto it = visuals->find(tab_id);
  return it == visuals->end() ? QPixmap{} : it->second.thumbnail;
}

}  // namespace

// ============================================================================
// HudLayer (auto-hiding scrollbar + toggleable top full-URL pill + micro-pills)
// ============================================================================

HudLayer::HudLayer(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_NoSystemBackground, true);
  setAttribute(Qt::WA_TranslucentBackground, true);

  toast_timer_.setSingleShot(true);
  connect(&toast_timer_, &QTimer::timeout, this, [this]() {
    toast_text_.clear();
    update();
  });

  origin_timer_.setSingleShot(true);
  connect(&origin_timer_, &QTimer::timeout, this, [this]() {
    origin_text_.clear();
    update();
  });

  connect(&load_fade_timer_, &QTimer::timeout, this, [this]() {
    load_opacity_ = std::max(0.0, load_opacity_ - 0.10);
    if (load_opacity_ <= 0.001) {
      load_opacity_ = 0.0;
      load_progress_ = 0;
      load_fade_timer_.stop();
    }
    update(0, 0, width(), 18);
  });

  scroll_hold_timer_.setSingleShot(true);
  connect(&scroll_hold_timer_, &QTimer::timeout, this, [this]() {
    scroll_fade_timer_.start(16);
  });

  connect(&scroll_fade_timer_, &QTimer::timeout, this, [this]() {
    scroll_opacity_ = std::max(0.0, scroll_opacity_ - 0.08);
    if (scroll_opacity_ <= 0.001) {
      scroll_opacity_ = 0.0;
      scroll_fade_timer_.stop();
    }
    update(std::max(0, width() - 18), 0, 18, height());
  });
}

void HudLayer::SetMode(kin::InputMode mode) {
  if (mode_ == mode) return;
  mode_ = mode;
  update();
}

void HudLayer::SetLoadProgress(int percent) {
  load_progress_ = std::clamp(percent, 0, 100);
  if (load_progress_ <= 0) {
    load_opacity_ = 0.0;
    load_fade_timer_.stop();
  } else if (load_progress_ >= 100) {
    load_opacity_ = 1.0;
    load_fade_timer_.start(18);
  } else {
    load_opacity_ = 1.0;
    load_fade_timer_.stop();
  }
  update(0, 0, width(), 18);
}

void HudLayer::SetHoverUrl(const QString& url) {
  if (hover_url_ == url) return;
  hover_url_ = url;
  update();
}

void HudLayer::OnPageScrolled(qreal scroll_y, qreal content_h, qreal viewport_h) {
  scroll_y_ = scroll_y;
  scroll_content_h_ = content_h;
  scroll_viewport_h_ = viewport_h;
  if (content_h <= viewport_h + 4.0) {
    if (scroll_opacity_ > 0.0) {
      scroll_opacity_ = 0.0;
      scroll_hold_timer_.stop();
      scroll_fade_timer_.stop();
      update(std::max(0, width() - 18), 0, 18, height());
    }
    return;
  }
  scroll_fade_timer_.stop();
  scroll_opacity_ = 1.0;
  scroll_hold_timer_.start(650);
  // Dirty-rect repaint ONLY the 18px right-edge scrollbar strip (90x less overdraw over GPU WebEngine!)
  update(std::max(0, width() - 18), 0, 18, height());
}

void HudLayer::SetPinnedUrlVisible(bool visible) {
  pinned_url_visible_ = visible;
  update();
}

void HudLayer::UpdateCurrentUrl(const QString& full_url, bool is_https) {
  pinned_full_url_ = full_url;
  pinned_url_https_ = is_https;
  if (pinned_url_visible_) update();
}

void HudLayer::ShowOriginToast(const QString& domain, bool is_https, uint64_t /*blocked_count*/) {
  if (domain.isEmpty()) return;
  origin_https_ = is_https;
  origin_text_ = domain;
  origin_timer_.start(1800);
  update();
}

void HudLayer::ShowToast(const QString& message, int duration_ms, bool show_check) {
  toast_text_ = message;
  toast_show_check_ = show_check;
  toast_timer_.start(duration_ms);
  update();
}

void HudLayer::ShowWhichKey(const QString& prefix,
                            const std::vector<std::pair<QString, QString>>& hints) {
  which_key_prefix_ = prefix;
  which_key_hints_ = hints;
  update();
}

void HudLayer::HideWhichKey() {
  if (which_key_prefix_.isEmpty() && which_key_hints_.empty()) return;
  which_key_prefix_.clear();
  which_key_hints_.clear();
  update();
}

void HudLayer::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  // Ardia-style luminous top loading bar (4px vibrant gradient + 12px bloom + leading flare)
  if (load_progress_ > 0 && load_opacity_ > 0.01) {
    p.save();
    p.setOpacity(load_opacity_);
    const qreal frac = std::clamp(load_progress_ / 100.0, 0.04, 1.0);
    const qreal bar_w = std::max<qreal>(36.0, width() * frac);

    // Subtle dark backing track so the bar pops even over bright white pages
    p.fillRect(QRectF(0, 0, width(), 3.5), QColor(0, 0, 0, 48));

    // Soft downward luminous glow beneath the active bar
    QLinearGradient glow(0, 3.5, 0, 16.0);
    glow.setColorAt(0.0, QColor(129, 152, 248, 105));
    glow.setColorAt(0.55, QColor(167, 139, 250, 36));
    glow.setColorAt(1.0, QColor(167, 139, 250, 0));
    p.fillRect(QRectF(0, 3.5, bar_w, 12.5), glow);

    // Main 4px rounded gradient bar
    QLinearGradient bar_grad(0, 0, bar_w, 0);
    bar_grad.setColorAt(0.0, QColor(96, 165, 250));
    bar_grad.setColorAt(0.55, th.accent);
    bar_grad.setColorAt(0.90, th.accent_violet);
    bar_grad.setColorAt(1.0, QColor(232, 240, 255));
    QPainterPath bar_path;
    bar_path.addRoundedRect(QRectF(-2.0, 0.0, bar_w + 2.0, 4.0), 2.0, 2.0);
    p.fillPath(bar_path, bar_grad);

    // Bright leading-edge flare
    if (load_progress_ < 100) {
      QRadialGradient flare(QPointF(bar_w, 2.0), 16.0);
      flare.setColorAt(0.0, QColor(255, 255, 255, 210));
      flare.setColorAt(0.4, QColor(167, 139, 250, 95));
      flare.setColorAt(1.0, QColor(167, 139, 250, 0));
      p.fillRect(QRectF(bar_w - 16.0, 0.0, 32.0, 14.0), flare);
    }
    p.restore();
  }

  // Auto-hiding macOS floating scrollbar pill
  if (scroll_opacity_ > 0.01 && scroll_content_h_ > scroll_viewport_h_ + 4.0 && height() > 40) {
    const qreal margin_y = 6.0;
    const qreal track_h = static_cast<qreal>(height()) - margin_y * 2.0;
    const qreal ratio = std::clamp(scroll_viewport_h_ / scroll_content_h_, 0.04, 1.0);
    const qreal thumb_h = std::max(34.0, track_h * ratio);
    const qreal max_scroll = std::max(1.0, scroll_content_h_ - scroll_viewport_h_);
    const qreal progress = std::clamp(scroll_y_ / max_scroll, 0.0, 1.0);
    const qreal thumb_y = margin_y + progress * (track_h - thumb_h);
    const qreal thumb_w = 5.5;
    QRectF pill(static_cast<qreal>(width()) - thumb_w - 4.0, thumb_y, thumb_w, thumb_h);

    QPainterPath path;
    path.addRoundedRect(pill, thumb_w / 2.0, thumb_w / 2.0);
    p.fillPath(path, QColor(148, 155, 172, static_cast<int>(138 * scroll_opacity_)));
    p.setPen(QPen(QColor(0, 0, 0, static_cast<int>(65 * scroll_opacity_)), 0.75));
    p.drawPath(path);
  }

  // 1. Toggleable COMPLETE Full URL pill up top (`u`) — NEVER truncated!
  QRect url_pill_rect;
  if (pinned_url_visible_ && !pinned_full_url_.isEmpty()) {
    p.setFont(MonoFont(9, QFont::Medium));
    QFontMetrics fm(p.font());
    const int pad_x = 14;
    const int pad_y = 7;
    const int dot_space = 14;
    const int max_w = std::max(240, width() - 40);
    const int max_text_w = max_w - pad_x * 2 - dot_space;
    QRect text_bounds = fm.boundingRect(QRect(0, 0, max_text_w, 160),
                                        Qt::AlignLeft | Qt::TextWrapAnywhere, pinned_full_url_);
    int w = std::min(max_w, text_bounds.width() + pad_x * 2 + dot_space + 6);
    int h = std::max(28, text_bounds.height() + pad_y * 2);
    QRect r((width() - w) / 2, 14, w, h);
    url_pill_rect = r;
    DrawKinPanel(p, r, 12);

    p.setBrush(pinned_url_https_ ? th.accent_green : th.accent_amber);
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(r.left() + 14, r.top() + 14), 3.5, 3.5);
    p.setBrush(Qt::NoBrush);

    p.setPen(th.text_primary);
    QRect tr = r.adjusted(pad_x + dot_space, pad_y, -pad_x, -pad_y);
    p.drawText(tr, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWrapAnywhere, pinned_full_url_);
  }

  // 2. Arc-style Top-Right Floating Popup / Toast (aligned on the same top line as URL pill!)
  const bool is_action_toast = !toast_text_.isEmpty();
  const QString popup_text = is_action_toast ? toast_text_ : origin_text_;
  if (!popup_text.isEmpty()) {
    p.setFont(UiFont(10, QFont::Medium));
    QFontMetrics fm(p.font());
    const bool show_icon = is_action_toast ? toast_show_check_ : true;
    const int pad_x = 14;
    const int icon_w = show_icon ? 20 : 0;
    const int max_w = std::min(380, width() - 36);
    int w = std::min(max_w, fm.horizontalAdvance(popup_text) + pad_x * 2 + icon_w + 10);
    int h = 34;
    int left_x = width() - w - 18;
    int top_y = 14;
    // Only drop below if a very long wrapped URL pill would physically overlap horizontally
    if (!url_pill_rect.isNull() && left_x < url_pill_rect.right() + 12) {
      top_y = url_pill_rect.bottom() + 10;
    }
    QRect r(left_x, top_y, w, h);
    DrawKinPanel(p, r, 11);

    if (show_icon) {
      if (is_action_toast) {
        DrawCheckIcon(p, QRectF(r.left() + 12, r.center().y() - 7, 14, 14), th.accent_green);
      } else {
        p.setBrush(origin_https_ ? th.accent_green : th.accent_amber);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(r.left() + 18, r.center().y()), 3.8, 3.8);
        p.setBrush(Qt::NoBrush);
      }
    }

    p.setPen(th.text_primary);
    QRect tr = r.adjusted(pad_x + (show_icon ? (icon_w - 2) : 0), 0, -pad_x, 0);
    p.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(popup_text, Qt::ElideRight, tr.width()));
  }

  // Ephemeral Mode Micro-Pill (silent in Normal mode)
  if (mode_ != kin::InputMode::kNormal) {
    bool is_raw = (mode_ == kin::InputMode::kPassthrough);
    QString label = is_raw ? "RAW  ·  Shift+Esc" : "INS  ·  Esc";
    QColor accent = is_raw ? th.accent_violet : th.accent_amber;
    p.setFont(MonoFont(9, QFont::Bold));
    QFontMetrics fm(p.font());
    int w = fm.horizontalAdvance(label) + 28;
    int h = 24;
    QRect r(width() - w - 14, height() - h - 14, w, h);
    QPainterPath path;
    path.addRoundedRect(r, 12, 12);
    p.fillPath(path, th.surface_bg);
    QColor border = accent;
    border.setAlpha(130);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(border, 1.0));
    p.drawPath(path);

    p.setBrush(accent);
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(r.left() + 12, r.center().y()), 3.2, 3.2);
    p.setBrush(Qt::NoBrush);
    p.setPen(accent);
    p.drawText(r.adjusted(20, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, label);
  }

  // Bottom-left hover link pill
  if (!hover_url_.isEmpty()) {
    p.setFont(MonoFont(9, QFont::Normal));
    QFontMetrics fm(p.font());
    int max_w = std::min(520, width() / 2);
    QString elided = fm.elidedText(hover_url_, Qt::ElideMiddle, max_w - 20);
    int w = fm.horizontalAdvance(elided) + 20;
    int h = 24;
    QRect r(12, height() - h - 12, w, h);
    QPainterPath path;
    path.addRoundedRect(r, 7, 7);
    p.fillPath(path, th.surface_bg);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(th.specular_mid, 1.0));
    p.drawPath(path);
    p.setPen(th.text_secondary);
    p.drawText(r.adjusted(10, 0, -10, 0), Qt::AlignVCenter | Qt::AlignLeft, elided);
  }

  // which-key Chord HUD
  if (!which_key_hints_.empty()) {
    int row_h = 24;
    int header_h = 28;
    int w = 256;
    int h = header_h + static_cast<int>(which_key_hints_.size()) * row_h + 14;
    int bottom_offset = (mode_ != kin::InputMode::kNormal) ? 48 : 14;
    QRect r(width() - w - 14, height() - h - bottom_offset, w, h);
    DrawKinPanel(p, r, 12);

    p.setFont(MonoFont(9, QFont::Bold));
    p.setPen(th.accent);
    p.drawText(r.adjusted(14, 8, -12, 0), Qt::AlignTop | Qt::AlignLeft, which_key_prefix_ + "  →");

    int y = r.top() + header_h + 4;
    for (const auto& [key, desc] : which_key_hints_) {
      p.setFont(MonoFont(9, QFont::Bold));
      p.setPen(th.accent_amber);
      p.drawText(QRect(r.left() + 14, y, 40, row_h), Qt::AlignVCenter | Qt::AlignLeft, key);
      p.setFont(UiFont(9, QFont::Normal));
      p.setPen(th.text_primary);
      p.drawText(QRect(r.left() + 56, y, w - 68, row_h), Qt::AlignVCenter | Qt::AlignLeft, desc);
      y += row_h;
    }
  }
}

// ============================================================================
// TabSwitcherOverlay (`b`) — Centered Tall Zen/Arc Floating Panel
// ============================================================================

TabSwitcherOverlay::TabSwitcherOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  setMouseTracking(true);

  search_input_ = new QLineEdit(this);
  search_input_->setFont(UiFont(10, QFont::Normal));
  search_input_->setPlaceholderText("Search tabs  (s)");
  search_input_->setStyleSheet(TransparentLineEditStylesheet());
  search_input_->setFocusPolicy(Qt::ClickFocus);

  connect(search_input_, &QLineEdit::textChanged, this, [this]() {
    scroll_offset_ = 0;
    if (on_search_changed) on_search_changed();
  });

  space_name_input_ = new QLineEdit(this);
  space_name_input_->setFont(UiFont(10, QFont::Normal));
  space_name_input_->setPlaceholderText("New space name…  (Enter)");
  space_name_input_->setStyleSheet(TransparentLineEditStylesheet());
  space_name_input_->hide();

  connect(space_name_input_, &QLineEdit::returnPressed, this, [this]() {
    QString name = space_name_input_->text().trimmed();
    creating_space_ = false;
    space_name_input_->hide();
    space_name_input_->clear();
    if (!name.isEmpty() && on_create_space) {
      on_create_space(name);
    }
    update(ComputeLayout().panel.adjusted(-8, -8, 8, 8));
  });
}

void TabSwitcherOverlay::CancelCreateSpace() {
  if (!creating_space_) return;
  creating_space_ = false;
  space_name_input_->hide();
  space_name_input_->clear();
  update(ComputeLayout().panel.adjusted(-8, -8, 8, 8));
}

const QPixmap& TabSwitcherOverlay::GetCachedPanelBackground(const QRect& panel) {
  const qint64 bkey = CurrentVibrancyBackdrop().cacheKey();
  const QString& tid = KinTheme::Current().id;
  const qreal dpr = std::max<qreal>(1.0, devicePixelRatioF());
  const QSize expected_px(static_cast<int>(std::ceil((panel.width() + 112) * dpr)),
                          static_cast<int>(std::ceil((panel.height() + 112) * dpr)));
  if (!panel_cache_.isNull() && panel_cache_.size() == expected_px &&
      panel_cache_size_ == panel.size() &&
      panel_cache_backdrop_key_ == bkey && panel_cache_theme_ == tid) {
    return panel_cache_;
  }
  const int pad = 56;
  QPixmap pm(expected_px);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  {
    QPainter cp(&pm);
    cp.setRenderHint(QPainter::Antialiasing, true);
    DrawKinPanel(cp, QRect(pad, pad, panel.width(), panel.height()),
                 KinTheme::Current().panel_radius, size(), panel.topLeft());
  }
  panel_cache_ = std::move(pm);
  panel_cache_size_ = panel.size();
  panel_cache_backdrop_key_ = bkey;
  panel_cache_theme_ = tid;
  return panel_cache_;
}

TabSwitcherOverlay::GeometryCache TabSwitcherOverlay::ComputeLayout() const {
  GeometryCache g;
  int w = std::min(352, width() - 48);
  int pad_v = 44;
  int h = std::max(420, height() - pad_v * 2);
  g.panel = QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);

  int x = g.panel.left() + 14;
  int inner_w = g.panel.width() - 28;
  int y = g.panel.top() + 12;

  // 1. Topmost: Workspace / Space Name + "Clear" button
  g.space_header = QRect(x, y, inner_w, 26);
  g.clear_btn = QRect(g.space_header.right() - 48, y + 1, 48, 24);
  y += 32;

  // 2. Search box + squared "+" New Tab button right next to it
  const int btn_sz = 34;
  const int gap_x = 8;
  g.search_box = QRect(x, y, inner_w - btn_sz - gap_x, btn_sz);
  g.new_tab_btn = QRect(g.search_box.right() + gap_x, y, btn_sz, btn_sz);
  y += btn_sz + 10;

  // 3. Essentials Grid (tightly above regular tabs)
  int ess_count = static_cast<int>(essentials_.size());
  int cols = (ess_count <= 2) ? 2 : 3;
  int rows = std::max(1, (ess_count + cols - 1) / cols);
  int tile_h = 44;
  int gap = 8;
  int ess_h = rows * tile_h + (rows - 1) * gap;
  g.essentials_area = QRect(x, y, inner_w, ess_h);

  if (ess_count > 0) {
    int tile_w = (inner_w - (cols - 1) * gap) / cols;
    for (int i = 0; i < ess_count; ++i) {
      int r = i / cols;
      int c = i % cols;
      g.essential_rects.push_back(QRect(x + c * (tile_w + gap), y + r * (tile_h + gap), tile_w, tile_h));
    }
  }
  y += ess_h + 10;

  // 4. Footer Spaces bar at bottom
  g.footer_area = QRect(g.panel.left(), g.panel.bottom() - 44, g.panel.width(), 44);
  g.new_space_btn = QRect(g.footer_area.right() - 40, g.footer_area.top() + 8, 28, 28);
  g.space_prompt_box = QRect(x, g.footer_area.top() - 42, inner_w, 34);

  // 5. Regular Tab List area (tightly below Essentials)
  int list_bottom = creating_space_ ? (g.space_prompt_box.top() - 8) : (g.footer_area.top() - 8);
  g.list_area = QRect(x - 4, y + 6, inner_w + 8, std::max(40, list_bottom - (y + 6)));
  const int row_h = 38;
  g.visible_rows = std::max(1, g.list_area.height() / row_h);
  int ty = g.list_area.top();
  for (int v = 0; v < g.visible_rows; ++v) {
    int idx = scroll_offset_ + v;
    if (idx < 0 || idx >= static_cast<int>(regular_tabs_.size())) break;
    QRect row(g.list_area.left(), ty, g.list_area.width(), row_h - 4);
    g.tab_rects.push_back(row);
    g.close_btn_rects.push_back(QRect(row.right() - 26, row.center().y() - 10, 20, 20));
    ty += row_h;
  }

  // Space indicator pills centered in footer
  int sp_n = static_cast<int>(spaces_.size());
  if (sp_n > 0) {
    int pill_w = std::min(68, std::max(44, (g.footer_area.width() - 72) / sp_n - 6));
    int sp_gap = 6;
    int total_w = sp_n * pill_w + (sp_n - 1) * sp_gap;
    int sx = g.footer_area.left() + 14 + std::max(0, (g.footer_area.width() - 62 - total_w) / 2);
    for (int i = 0; i < sp_n; ++i) {
      g.space_dot_rects.push_back(QRect(sx + i * (pill_w + sp_gap), g.footer_area.top() + 10, pill_w, 24));
    }
  }
  return g;
}

void TabSwitcherOverlay::LayoutInputs() {
  auto g = ComputeLayout();
  search_input_->setGeometry(g.search_box);
  space_name_input_->setGeometry(g.space_prompt_box);
}

void TabSwitcherOverlay::EnsureSelectionVisible() {
  auto g = ComputeLayout();
  int ess_n = static_cast<int>(essentials_.size());
  int reg_n = static_cast<int>(regular_tabs_.size());
  int max_off = std::max(0, reg_n - g.visible_rows);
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

void TabSwitcherOverlay::Open(const kin::TabSpaceModel& model, const TabVisualMap& visuals,
                              uint64_t blocked_total, bool focus_search) {
  search_input_->blockSignals(true);
  search_input_->clear();
  search_input_->blockSignals(false);
  creating_space_ = false;
  space_name_input_->hide();
  space_name_input_->clear();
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
  SetSearchActive(focus_search);
  Refresh(model, visuals, blocked_total);
  show();
  raise();
  LayoutInputs();
}

void TabSwitcherOverlay::Refresh(const kin::TabSpaceModel& model, const TabVisualMap& visuals,
                                 uint64_t blocked_total) {
  visuals_ = &visuals;
  blocked_total_ = blocked_total;
  spaces_ = model.spaces();
  groups_ = model.GroupsInActiveSpace();
  const auto* sp = model.ActiveSpace();
  space_name_ = sp ? QString::fromStdString(sp->name) : "Primary";
  active_space_id_ = sp ? sp->id : 0;
  active_tab_id_ = model.ActiveTab() ? model.ActiveTab()->id : 0;

  std::string q = search_input_->text().toStdString();
  essentials_ = model.EssentialTabs();
  if (q.empty()) {
    regular_tabs_ = model.RegularTabsInActiveSpace();
  } else {
    regular_tabs_.clear();
    for (const auto& t : model.FilterTabsInActiveSpace(q)) {
      if (!t.essential) regular_tabs_.push_back(t);
    }
  }

  int total = static_cast<int>(essentials_.size() + regular_tabs_.size());
  if (total == 0) {
    selected_index_ = 0;
  } else if (selected_index_ >= total) {
    selected_index_ = total - 1;
  } else if (q.empty()) {
    for (size_t i = 0; i < essentials_.size(); ++i) {
      if (essentials_[i].id == active_tab_id_) selected_index_ = static_cast<int>(i);
    }
    for (size_t i = 0; i < regular_tabs_.size(); ++i) {
      if (regular_tabs_[i].id == active_tab_id_) {
        selected_index_ = static_cast<int>(essentials_.size() + i);
      }
    }
  }
  EnsureSelectionVisible();
  LayoutInputs();
  update();
}

void TabSwitcherOverlay::SetSearchActive(bool active) {
  search_active_ = active;
  if (active) {
    search_input_->setFocusPolicy(Qt::StrongFocus);
    search_input_->setFocus();
  } else {
    search_input_->clearFocus();
    search_input_->setFocusPolicy(Qt::ClickFocus);
  }
  update(ComputeLayout().panel.adjusted(-8, -8, 8, 8));
}

void TabSwitcherOverlay::MoveSelection(int delta) {
  int total = static_cast<int>(essentials_.size() + regular_tabs_.size());
  if (total <= 0) return;
  selected_index_ = (selected_index_ + delta) % total;
  if (selected_index_ < 0) selected_index_ += total;
  EnsureSelectionVisible();
  update(ComputeLayout().panel.adjusted(-8, -8, 8, 8));
}

uint64_t TabSwitcherOverlay::SelectedTabId() const {
  int ess_n = static_cast<int>(essentials_.size());
  if (selected_index_ < 0) return 0;
  if (selected_index_ < ess_n) return essentials_[selected_index_].id;
  int reg_idx = selected_index_ - ess_n;
  if (reg_idx < static_cast<int>(regular_tabs_.size())) return regular_tabs_[reg_idx].id;
  return 0;
}

QString TabSwitcherOverlay::SearchQuery() const {
  return search_input_->text();
}

void TabSwitcherOverlay::resizeEvent(QResizeEvent*) {
  LayoutInputs();
}

void TabSwitcherOverlay::leaveEvent(QEvent*) {
  if (!dragging_) {
    hovered_tab_index_ = -1;
    hovered_close_index_ = -1;
    hovered_essential_index_ = -1;
    hovered_space_index_ = -1;
    hovered_new_tab_ = false;
    hovered_clear_ = false;
    hovered_new_space_ = false;
    update(ComputeLayout().panel.adjusted(-8, -8, 8, 8));
  }
}

void TabSwitcherOverlay::wheelEvent(QWheelEvent* event) {
  auto g = ComputeLayout();
  if (!g.panel.contains(event->position().toPoint())) {
    event->ignore();
    return;
  }
  int reg_n = static_cast<int>(regular_tabs_.size());
  int max_off = std::max(0, reg_n - g.visible_rows);
  if (max_off > 0) {
    int delta = event->angleDelta().y() > 0 ? -1 : +1;
    int next = std::clamp(scroll_offset_ + delta, 0, max_off);
    if (next != scroll_offset_) {
      scroll_offset_ = next;
      update(g.panel.adjusted(-8, -8, 8, 8));
    }
  }
  event->accept();
}

void TabSwitcherOverlay::mousePressEvent(QMouseEvent* event) {
  auto g = ComputeLayout();
  QPoint pt = event->pos();
  if (!g.panel.contains(pt)) {
    if (on_dismiss) on_dismiss();
    return;
  }

  if (creating_space_ && !g.space_prompt_box.contains(pt)) {
    CancelCreateSpace();
  }

  if (g.clear_btn.contains(pt)) {
    if (on_clear_tabs) on_clear_tabs();
    return;
  }
  if (g.new_tab_btn.contains(pt)) {
    if (on_new_tab) on_new_tab();
    return;
  }
  if (g.new_space_btn.contains(pt)) {
    creating_space_ = !creating_space_;
    if (creating_space_) {
      LayoutInputs();
      space_name_input_->clear();
      space_name_input_->show();
      space_name_input_->setFocus(Qt::ActiveWindowFocusReason);
    } else {
      space_name_input_->hide();
    }
    update(g.panel.adjusted(-8, -8, 8, 8));
    return;
  }
  for (size_t i = 0; i < g.space_dot_rects.size(); ++i) {
    if (g.space_dot_rects[i].contains(pt)) {
      if (on_switch_space) on_switch_space(i);
      return;
    }
  }

  // Inline hover close button (`×`) on regular tab rows
  for (size_t v = 0; v < g.close_btn_rects.size(); ++v) {
    int idx = scroll_offset_ + static_cast<int>(v);
    if (idx < static_cast<int>(regular_tabs_.size()) && g.close_btn_rects[v].contains(pt)) {
      if (on_close_tab) on_close_tab(regular_tabs_[idx].id);
      return;
    }
  }

  // Press on an Essential tile or regular tab row (enables drag-and-drop!)
  for (size_t i = 0; i < g.essential_rects.size() && i < essentials_.size(); ++i) {
    if (g.essential_rects[i].contains(pt)) {
      press_active_ = true;
      dragging_ = false;
      drag_tab_id_ = essentials_[i].id;
      drag_tab_title_ = QString::fromStdString(essentials_[i].title);
      press_pos_ = pt;
      drag_pos_ = pt;
      return;
    }
  }
  for (size_t v = 0; v < g.tab_rects.size(); ++v) {
    int idx = scroll_offset_ + static_cast<int>(v);
    if (idx < static_cast<int>(regular_tabs_.size()) && g.tab_rects[v].contains(pt)) {
      press_active_ = true;
      dragging_ = false;
      drag_tab_id_ = regular_tabs_[idx].id;
      drag_tab_title_ = QString::fromStdString(regular_tabs_[idx].title);
      press_pos_ = pt;
      drag_pos_ = pt;
      return;
    }
  }
}

void TabSwitcherOverlay::mouseMoveEvent(QMouseEvent* event) {
  auto g = ComputeLayout();
  QPoint pt = event->pos();

  if (!press_active_) {
    int new_tab = -1;
    int new_close = -1;
    int new_ess = -1;
    int new_space = -1;
    bool new_nt = g.new_tab_btn.contains(pt);
    bool new_clr = g.clear_btn.contains(pt);
    bool new_ns = g.new_space_btn.contains(pt);

    for (size_t i = 0; i < g.essential_rects.size() && i < essentials_.size(); ++i) {
      if (g.essential_rects[i].contains(pt)) {
        new_ess = static_cast<int>(i);
        break;
      }
    }
    for (size_t v = 0; v < g.tab_rects.size(); ++v) {
      int idx = scroll_offset_ + static_cast<int>(v);
      if (idx < static_cast<int>(regular_tabs_.size()) && g.tab_rects[v].contains(pt)) {
        new_tab = idx;
        if (g.close_btn_rects[v].contains(pt)) new_close = idx;
        break;
      }
    }
    for (size_t i = 0; i < g.space_dot_rects.size(); ++i) {
      if (g.space_dot_rects[i].contains(pt)) {
        new_space = static_cast<int>(i);
        break;
      }
    }

    if (new_tab != hovered_tab_index_ || new_close != hovered_close_index_ ||
        new_ess != hovered_essential_index_ || new_space != hovered_space_index_ ||
        new_nt != hovered_new_tab_ || new_clr != hovered_clear_ || new_ns != hovered_new_space_) {
      hovered_tab_index_ = new_tab;
      hovered_close_index_ = new_close;
      hovered_essential_index_ = new_ess;
      hovered_space_index_ = new_space;
      hovered_new_tab_ = new_nt;
      hovered_clear_ = new_clr;
      hovered_new_space_ = new_ns;
      const bool hand = (new_tab >= 0 || new_ess >= 0 || new_space >= 0 || new_nt || new_clr || new_ns);
      setCursor(hand ? Qt::PointingHandCursor : Qt::ArrowCursor);
      update(g.panel.adjusted(-4, -4, 4, 4));
    }
    return;
  }

  drag_pos_ = pt;
  if (!dragging_ && (drag_pos_ - press_pos_).manhattanLength() > 6) {
    dragging_ = true;
    setCursor(Qt::ClosedHandCursor);
  }
  if (!dragging_) return;

  drop_over_essentials_ = g.essentials_area.adjusted(-6, -6, 6, 8).contains(drag_pos_);
  drop_list_index_ = -1;
  if (!drop_over_essentials_ && g.list_area.adjusted(-6, -12, 6, 12).contains(drag_pos_)) {
    int rel_y = drag_pos_.y() - g.list_area.top();
    int vis_idx = std::clamp((rel_y + 19) / 38, 0, static_cast<int>(g.tab_rects.size()));
    drop_list_index_ = std::clamp(scroll_offset_ + vis_idx, 0, static_cast<int>(regular_tabs_.size()));
  }

  // Dirty-rect repaint ONLY the panel + old/new drag ghost bounds (60-120fps, zero full-window overdraw!)
  QRect ghost(drag_pos_.x() - 126, drag_pos_.y() - 22, 252, 44);
  QRect dirty = g.panel.adjusted(-8, -8, 8, 8).united(ghost.adjusted(-12, -12, 12, 12));
  if (!last_drag_ghost_rect_.isNull()) dirty = dirty.united(last_drag_ghost_rect_.adjusted(-12, -12, 12, 12));
  last_drag_ghost_rect_ = ghost;
  update(dirty);
}

void TabSwitcherOverlay::mouseReleaseEvent(QMouseEvent*) {
  if (!press_active_) return;
  bool was_dragging = dragging_;
  uint64_t tid = drag_tab_id_;
  bool to_ess = drop_over_essentials_;
  int to_idx = drop_list_index_;

  press_active_ = false;
  dragging_ = false;
  drop_over_essentials_ = false;
  drop_list_index_ = -1;
  setCursor(Qt::ArrowCursor);

  auto g = ComputeLayout();
  QRect dirty = g.panel.adjusted(-8, -8, 8, 8);
  if (!last_drag_ghost_rect_.isNull()) dirty = dirty.united(last_drag_ghost_rect_.adjusted(-12, -12, 12, 12));
  last_drag_ghost_rect_ = QRect();
  update(dirty);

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

void TabSwitcherOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  auto g = ComputeLayout();
  // Blit pre-rendered glass shell + 56px Gaussian shadow (1 blit instead of re-blurring on every drag pixel!)
  p.drawPixmap(g.panel.left() - 56, g.panel.top() - 56, GetCachedPanelBackground(g.panel));

  // 1. Topmost: Space Header + "Clear" (Ghost button)
  p.setBrush(th.accent);
  p.setPen(Qt::NoPen);
  p.drawEllipse(QPointF(g.space_header.left() + 6, g.space_header.center().y()), 4.2, 4.2);
  p.setBrush(Qt::NoBrush);
  p.setFont(UiFont(11, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(g.space_header.adjusted(18, 0, -54, 0), Qt::AlignVCenter | Qt::AlignLeft, space_name_);

  DrawKinButton(p, g.clear_btn, "Clear", KinButtonVariant::kGhost, {hovered_clear_, false, false}, 6);

  // 2. Crisp HiDPI Search Input Shell + Squared Outline "+" New Tab button (unified icon_sm)
  DrawKinInputShell(p, g.search_box, search_active_ || search_input_->hasFocus(), false, 9);
  {
    QColor fg;
    DrawKinButtonShell(p, g.new_tab_btn, KinButtonVariant::kOutline, {hovered_new_tab_, false, false}, 9, &fg);
    DrawPlusIcon(p, CenteredIconBox(g.new_tab_btn, th.icon_sm), fg);
  }

  // 3. Essentials Grid (Zen/Arc top rounded tiles)
  if (essentials_.empty()) {
    QPainterPath zone;
    zone.addRoundedRect(g.essentials_area, th.card_radius, th.card_radius);
    p.fillPath(zone, drop_over_essentials_
                         ? QColor(th.accent.red(), th.accent.green(), th.accent.blue(), 44)
                         : QColor(255, 255, 255, 10));
    QPen dash_pen(drop_over_essentials_ ? th.accent : QColor(255, 255, 255, 28),
                  drop_over_essentials_ ? 1.6 : 1.0, Qt::DashLine);
    p.setPen(dash_pen);
    p.drawPath(zone);
    p.setFont(UiFont(9, QFont::Normal));
    p.setPen(drop_over_essentials_ ? th.text_primary : th.text_muted);
    p.drawText(g.essentials_area, Qt::AlignCenter,
               drop_over_essentials_ ? "Drop to pin as Essential" : "Drag tabs here for Essentials  (e)");
  } else {
    if (drop_over_essentials_) {
      QPainterPath glow;
      glow.addRoundedRect(g.essentials_area.adjusted(-4, -4, 4, 4), th.card_radius + 3, th.card_radius + 3);
      p.setPen(QPen(th.accent, 1.8));
      p.setBrush(QColor(th.accent.red(), th.accent.green(), th.accent.blue(), 26));
      p.drawPath(glow);
    }
    for (size_t i = 0; i < g.essential_rects.size() && i < essentials_.size(); ++i) {
      const auto& tab = essentials_[i];
      const QRect& tr = g.essential_rects[i];
      bool sel = (static_cast<int>(i) == selected_index_);
      bool active = (tab.id == active_tab_id_);
      bool hov = (static_cast<int>(i) == hovered_essential_index_);
      QPainterPath tp;
      tp.addRoundedRect(tr, th.card_radius, th.card_radius);
      p.fillPath(tp, (sel || active) ? QColor(255, 255, 255, 36)
                                     : (hov ? QColor(255, 255, 255, 26) : th.surface_card));
      if (sel || active || hov) {
        p.setPen(QPen(sel ? th.accent : QColor(255, 255, 255, hov ? 54 : 42), sel ? 1.5 : 1.0));
        p.drawPath(tp);
      }
      QPixmap fav = LookupFavicon(visuals_, tab.id);
      DrawFaviconOrFallback(p, QRectF(tr.center().x() - 10, tr.center().y() - 10, 20, 20),
                            fav, th.text_primary);
    }
  }

  // Tight subtle divider between Essentials and Regular Tabs
  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(g.essentials_area.left(), g.essentials_area.bottom() + 9,
             g.essentials_area.right(), g.essentials_area.bottom() + 9);

  // 4. Regular Tabs List (close below Essentials, with hover highlight + hover `×` close button)
  int ess_n = static_cast<int>(essentials_.size());
  for (size_t v = 0; v < g.tab_rects.size(); ++v) {
    int idx = scroll_offset_ + static_cast<int>(v);
    if (idx < 0 || idx >= static_cast<int>(regular_tabs_.size())) break;
    const auto& tab = regular_tabs_[idx];
    const QRect& row = g.tab_rects[v];
    bool sel = (ess_n + idx == selected_index_);
    bool active = (tab.id == active_tab_id_);
    bool hov = (!dragging_ && idx == hovered_tab_index_);
    bool being_dragged = (dragging_ && drag_tab_id_ == tab.id);

    if (being_dragged) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, QColor(255, 255, 255, 8));
      p.setPen(QPen(QColor(th.accent.red(), th.accent.green(), th.accent.blue(), 110), 1.0, Qt::DashLine));
      p.drawPath(rp);
    } else if (sel || active || hov) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      QColor fill = sel ? th.selection_fill
                        : (hov ? QColor(255, 255, 255, 22) : QColor(255, 255, 255, 14));
      p.fillPath(rp, fill);
    }

    p.save();
    if (being_dragged) p.setOpacity(0.28);
    QPixmap fav = LookupFavicon(visuals_, tab.id);
    DrawFaviconOrFallback(p, QRectF(row.left() + 10, row.center().y() - 8, 16, 16),
                          fav, (sel || hov) ? th.text_primary : th.text_secondary);

    QString title = QString::fromStdString(tab.title.empty() ? tab.url : tab.title);
    int right_pad = hov ? 32 : 12;

    if (!hov && tab.group_id != 0) {
      for (const auto& grp : groups_) {
        if (grp.id == tab.group_id) {
          QColor gc(QString::fromStdString(grp.color));
          if (!gc.isValid()) gc = th.accent;
          QString gname = QString::fromStdString(grp.name);
          p.setFont(MonoFont(7, QFont::Medium));
          QFontMetrics gfm(p.font());
          int gw = gfm.horizontalAdvance(gname) + 12;
          QRect gr(row.right() - gw - 8, row.center().y() - 9, gw, 18);
          QPainterPath gp;
          gp.addRoundedRect(gr, 5, 5);
          QColor gfill = gc;
          gfill.setAlpha(38);
          p.fillPath(gp, gfill);
          p.setPen(gc);
          p.drawText(gr, Qt::AlignCenter, gname);
          right_pad = gw + 16;
          break;
        }
      }
    }

    p.setFont(UiFont(10, (sel || active) ? QFont::Medium : QFont::Normal));
    QFontMetrics fm(p.font());
    p.setPen((sel || active || hov) ? th.text_primary : QColor(208, 214, 226));
    p.drawText(row.adjusted(34, 0, -right_pad, 0), Qt::AlignVCenter | Qt::AlignLeft,
               fm.elidedText(title, Qt::ElideRight, row.width() - 34 - right_pad));
    p.restore();

    // Hover `×` close button (Danger variant, unified icon_xs)
    if (hov) {
      const QRect& cr = g.close_btn_rects[v];
      bool close_hov = (idx == hovered_close_index_);
      QColor fg;
      DrawKinButtonShell(p, cr, KinButtonVariant::kDanger, {close_hov, false, false}, 5, &fg);
      DrawCloseIcon(p, CenteredIconBox(cr, th.icon_xs), fg);
    }
  }

  // Horizontal drag insertion indicator bar with luminous glow
  if (dragging_ && drop_list_index_ >= 0) {
    int rel_row = drop_list_index_ - scroll_offset_;
    if (rel_row >= 0 && rel_row <= g.visible_rows) {
      int line_y = g.list_area.top() + rel_row * 38 - 2;
      p.setPen(QPen(QColor(th.accent.red(), th.accent.green(), th.accent.blue(), 80), 5.0, Qt::SolidLine, Qt::RoundCap));
      p.drawLine(g.list_area.left() + 8, line_y, g.list_area.right() - 8, line_y);
      p.setPen(QPen(th.accent, 2.2, Qt::SolidLine, Qt::RoundCap));
      p.drawLine(g.list_area.left() + 8, line_y, g.list_area.right() - 8, line_y);
      p.setBrush(QColor(235, 242, 255));
      p.setPen(Qt::NoPen);
      p.drawEllipse(QPointF(g.list_area.left() + 8, line_y), 3.2, 3.2);
      p.drawEllipse(QPointF(g.list_area.right() - 8, line_y), 3.2, 3.2);
    }
  }

  // Inline "New space name..." crisp input shell when creating a Space
  if (creating_space_) {
    DrawKinInputShell(p, g.space_prompt_box, true, false, 9);
  }

  // 5. Bottom Space Switcher Strip (unified Ghost pills + Outline `+` New Space button)
  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(g.footer_area.left() + 14, g.footer_area.top(),
             g.footer_area.right() - 14, g.footer_area.top());

  for (size_t i = 0; i < g.space_dot_rects.size() && i < spaces_.size(); ++i) {
    bool is_cur = (spaces_[i].id == active_space_id_);
    bool hov = (static_cast<int>(i) == hovered_space_index_);
    DrawKinButton(p, g.space_dot_rects[i], QString::fromStdString(spaces_[i].name),
                  KinButtonVariant::kGhost, {hov, is_cur, false}, 7);
  }

  // "+" New Space button on bottom right (Outline variant, unified icon_sm)
  {
    QColor fg;
    DrawKinButtonShell(p, g.new_space_btn, KinButtonVariant::kOutline,
                       {hovered_new_space_, creating_space_, false}, 7, &fg);
    DrawPlusIcon(p, CenteredIconBox(g.new_space_btn, th.icon_sm), fg);
  }

  // 6. Elevated floating drag ghost card tracking the cursor
  if (dragging_) {
    QRect ghost(drag_pos_.x() - 122, drag_pos_.y() - 19, 244, 38);
    // Soft shadow under ghost card
    QPainterPath sp;
    sp.addRoundedRect(ghost.translated(0, 4).adjusted(-2, -1, 2, 3), 11, 11);
    p.fillPath(sp, QColor(0, 0, 0, 95));

    QPainterPath gp;
    gp.addRoundedRect(ghost, 10, 10);
    p.fillPath(gp, QColor(28, 32, 42, 238));
    p.setPen(QPen(th.accent, 1.5));
    p.drawPath(gp);

    QPixmap fav = LookupFavicon(visuals_, drag_tab_id_);
    DrawFaviconOrFallback(p, QRectF(ghost.left() + 10, ghost.center().y() - 8, 16, 16),
                          fav, th.text_primary);
    p.setFont(UiFont(9, QFont::Medium));
    p.setPen(th.text_primary);
    QFontMetrics fm(p.font());
    p.drawText(ghost.adjusted(32, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft,
               fm.elidedText(drag_tab_title_, Qt::ElideRight, ghost.width() - 44));
  }
}

// ============================================================================
// CtrlTabSwitcherOverlay (`Ctrl+Tab` — Horizontal Live Thumbnails, Dead-Center)
// ============================================================================

CtrlTabSwitcherOverlay::CtrlTabSwitcherOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
}

int CtrlTabSwitcherOverlay::TotalItems() const {
  return static_cast<int>(tabs_.size()) + 1;
}

bool CtrlTabSwitcherOverlay::IsNewTabSelected() const {
  return selected_index_ == static_cast<int>(tabs_.size());
}

uint64_t CtrlTabSwitcherOverlay::SelectedTabId() const {
  if (IsNewTabSelected() || tabs_.empty() || selected_index_ < 0 ||
      selected_index_ >= static_cast<int>(tabs_.size())) {
    return 0;
  }
  return tabs_[selected_index_].id;
}

QRect CtrlTabSwitcherOverlay::PanelRect() const {
  int items = std::clamp(TotalItems(), 2, 6);
  const int card_w = 192;
  const int gap = 16;
  const int pad_x = 22;
  int desired_w = pad_x * 2 + items * card_w + (items - 1) * gap;
  int w = std::min(desired_w, width() - 64);
  int h = 178;
  return QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

void CtrlTabSwitcherOverlay::ShowCycle(std::vector<kin::TabInfo> mru_tabs,
                                       const TabVisualMap& visuals, int delta) {
  if (mru_tabs.size() > 5) mru_tabs.resize(5);
  tabs_ = std::move(mru_tabs);
  visuals_ = &visuals;
  selected_index_ = 0;
  Step(delta);
  show();
  raise();
  update();
}

void CtrlTabSwitcherOverlay::Step(int delta) {
  int n = TotalItems();
  if (n <= 0) return;
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  update();
}

void CtrlTabSwitcherOverlay::mousePressEvent(QMouseEvent* event) {
  QRect r = PanelRect();
  if (!r.contains(event->pos())) {
    if (on_cancel) on_cancel();
    return;
  }
  int total = TotalItems();
  int visible = std::min(total, 6);
  int pad_x = 22;
  int gap = 16;
  int card_w = (r.width() - pad_x * 2 - (visible - 1) * gap) / std::max(1, visible);
  int start = std::max(0, selected_index_ - visible + 1);
  int rel_x = event->pos().x() - (r.left() + pad_x);
  int slot = rel_x / (card_w + gap);
  int idx = start + slot;
  if (slot >= 0 && slot < visible && idx < total) {
    if (idx == static_cast<int>(tabs_.size())) {
      if (on_commit_new_tab) on_commit_new_tab();
    } else if (on_commit_tab) {
      on_commit_tab(tabs_[idx].id);
    }
  }
}

void CtrlTabSwitcherOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = PanelRect();
  DrawKinPanel(p, r, th.panel_radius);

  int total = TotalItems();
  int visible = std::min(total, 6);
  int start = std::max(0, selected_index_ - visible + 1);

  const int pad_x = 22;
  const int gap = 16;
  const int thumb_top = r.top() + 20;
  const int thumb_h = 112;
  const int card_w = (r.width() - pad_x * 2 - (visible - 1) * gap) / std::max(1, visible);

  for (int slot = 0; slot < visible && (start + slot) < total; ++slot) {
    int idx = start + slot;
    bool sel = (idx == selected_index_);
    bool is_new_tab = (idx == static_cast<int>(tabs_.size()));

    int x = r.left() + pad_x + slot * (card_w + gap);
    QRect thumb_rect(x, thumb_top, card_w, thumb_h);

    if (is_new_tab) {
      QPainterPath card_path;
      card_path.addRoundedRect(thumb_rect, th.card_radius, th.card_radius);
      p.fillPath(card_path, QColor(255, 255, 255, sel ? 34 : 22));
      if (sel) {
        QPainterPath ring;
        ring.addRoundedRect(QRectF(thumb_rect).adjusted(-2.5, -2.5, 2.5, 2.5),
                            th.card_radius + 2.5, th.card_radius + 2.5);
        p.setPen(QPen(th.accent, 2.8));
        p.drawPath(ring);
      }
      DrawNewTabIcon(p, QRectF(thumb_rect.center().x() - 22, thumb_rect.center().y() - 18, 44, 36),
                     QColor(255, 255, 255, 90));

      int label_y = thumb_rect.bottom() + 10;
      DrawGlobeIcon(p, QRectF(x + 4, label_y + 2, 15, 15), th.text_primary);
      p.setFont(UiFont(10, sel ? QFont::DemiBold : QFont::Medium));
      p.setPen(sel ? th.text_primary : th.text_secondary);
      p.drawText(QRect(x + 25, label_y, card_w - 28, 20), Qt::AlignVCenter | Qt::AlignLeft, "New tab");
      continue;
    }

    const auto& tab = tabs_[idx];
    QPixmap thumb = LookupThumbnail(visuals_, tab.id);
    QPixmap fav = LookupFavicon(visuals_, tab.id);

    if (sel) {
      QPainterPath ring;
      ring.addRoundedRect(QRectF(thumb_rect).adjusted(-2.5, -2.5, 2.5, 2.5),
                          th.card_radius + 2.5, th.card_radius + 2.5);
      p.setPen(QPen(th.accent, 2.8));
      p.setBrush(Qt::NoBrush);
      p.drawPath(ring);
    }

    p.save();
    QPainterPath clip;
    clip.addRoundedRect(thumb_rect, th.card_radius, th.card_radius);
    p.setClipPath(clip);
    if (!thumb.isNull()) {
      p.setRenderHint(QPainter::SmoothPixmapTransform, true);
      QPixmap scaled = thumb.scaled(thumb_rect.size(), Qt::KeepAspectRatioByExpanding,
                                    Qt::SmoothTransformation);
      int sx = std::max(0, (scaled.width() - thumb_rect.width()) / 2);
      p.drawPixmap(thumb_rect, scaled, QRect(sx, 0, thumb_rect.width(), thumb_rect.height()));
    } else {
      p.fillRect(thumb_rect, th.surface_card);
      DrawFaviconOrFallback(p, QRectF(thumb_rect.center().x() - 14, thumb_rect.center().y() - 14, 28, 28),
                            fav, th.text_muted);
    }
    if (!sel) {
      p.setPen(QPen(QColor(255, 255, 255, 24), 1.0));
      p.drawPath(clip);
    }
    p.restore();

    int label_y = thumb_rect.bottom() + 10;
    DrawFaviconOrFallback(p, QRectF(x + 2, label_y + 2, 16, 16), fav, th.text_secondary);

    QString title = QString::fromStdString(tab.title.empty() ? tab.url : tab.title);
    p.setFont(UiFont(10, sel ? QFont::DemiBold : QFont::Normal));
    QFontMetrics fm(p.font());
    p.setPen(sel ? th.text_primary : th.text_secondary);
    p.drawText(QRect(x + 24, label_y, card_w - 26, 20), Qt::AlignVCenter | Qt::AlignLeft,
               fm.elidedText(title, Qt::ElideRight, card_w - 26));
  }
}

// ============================================================================
// CommandPaletteOverlay (`t` = new tab, `l` = edit current URL pre-selected)
// Input starts dead-center vertically and extends downwards for results!
// ============================================================================

CommandPaletteOverlay::CommandPaletteOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  input_ = new QLineEdit(this);
  input_->setFont(UiFont(14, QFont::Normal));
  input_->setPlaceholderText("Search or Enter URL...");
  input_->setStyleSheet(
      "QLineEdit {"
      "  background: transparent;"
      "  color: #f2f4f8;"
      "  border: none;"
      "  padding: 2px 6px;"
      "  selection-background-color: rgba(129,152,248,0.45);"
      "  selection-color: #ffffff;"
      "}");

  connect(input_, &QLineEdit::textChanged, this, [this](const QString& text) {
    selected_index_ = 0;
    if (on_query_changed) on_query_changed(text);
  });
}

QRect CommandPaletteOverlay::PanelRect() const {
  int w = std::min(640, width() - 80);
  int visible = std::min<int>(static_cast<int>(results_.size()), 6);
  int h = (visible == 0) ? 58 : (62 + visible * 42 + 12);
  int top = CommandBarAnchorTopY(height());
  if (top + h > height() - 24) {
    top = std::max(24, height() - h - 24);
  }
  return QRect((width() - w) / 2, top, w, h);
}

void CommandPaletteOverlay::LayoutInput() {
  QRect r = PanelRect();
  int left_pad = DetectSitePill(input_->text()).has_value() ? 124 : 46;
  input_->setGeometry(r.left() + left_pad, r.top() + 10, r.width() - left_pad - 20, 38);
}

void CommandPaletteOverlay::Open(const QString& initial_query, bool edit_current_url_mode) {
  edit_url_mode_ = edit_current_url_mode;
  selected_index_ = 0;
  input_->setPlaceholderText(edit_url_mode_ ? "Edit current URL..." : "Search or Enter URL...");
  input_->blockSignals(true);
  input_->setText(initial_query);
  input_->blockSignals(false);
  input_->setFocus();
  if (edit_url_mode_ && !initial_query.isEmpty()) {
    input_->selectAll();
  }
  show();
  raise();
  LayoutInput();
  if (on_query_changed) on_query_changed(initial_query);
}

void CommandPaletteOverlay::SetResults(std::vector<kin::PaletteResult> results,
                                       const TabVisualMap& visuals) {
  results_ = std::move(results);
  visuals_ = &visuals;
  if (selected_index_ >= static_cast<int>(results_.size())) selected_index_ = 0;
  LayoutInput();
  update();
}

void CommandPaletteOverlay::MoveSelection(int delta) {
  if (results_.empty()) return;
  int n = std::min<int>(static_cast<int>(results_.size()), 6);
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  update();
}

const kin::PaletteResult* CommandPaletteOverlay::SelectedResult() const {
  if (results_.empty() || selected_index_ < 0 || selected_index_ >= static_cast<int>(results_.size())) {
    return nullptr;
  }
  return &results_[selected_index_];
}

QString CommandPaletteOverlay::Query() const {
  return input_->text();
}

void CommandPaletteOverlay::resizeEvent(QResizeEvent*) {
  LayoutInput();
}

void CommandPaletteOverlay::mousePressEvent(QMouseEvent* event) {
  QRect r = PanelRect();
  if (!r.contains(event->pos())) {
    if (on_dismiss) on_dismiss();
    return;
  }
  int list_top = r.top() + 62;
  int idx = (event->pos().y() - list_top) / 42;
  if (idx >= 0 && idx < std::min<int>(static_cast<int>(results_.size()), 6)) {
    bool default_new_tab = !edit_url_mode_;
    bool invert = (event->modifiers() & Qt::ControlModifier) != 0;
    if (on_execute) on_execute(results_[idx], invert ? !default_new_tab : default_new_tab);
  }
}

void CommandPaletteOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = PanelRect();
  DrawKinPanel(p, r, th.panel_radius);

  if (auto pill = DetectSitePill(input_->text())) {
    QRect pr(r.left() + 16, r.top() + 16, 98, 26);
    QPainterPath pp;
    pp.addRoundedRect(pr, 7, 7);
    QColor fill = pill->color;
    fill.setAlpha(46);
    p.fillPath(pp, fill);
    p.setPen(QPen(pill->color, 1.0));
    p.drawPath(pp);
    p.setFont(UiFont(9, QFont::DemiBold));
    p.setPen(th.text_primary);
    p.drawText(pr, Qt::AlignCenter, pill->name);
  } else {
    QRectF icon_box(r.left() + 18, r.top() + 20, 18, 18);
    if (edit_url_mode_) {
      DrawGlobeIcon(p, icon_box, th.accent);
    } else if (input_->text().trimmed().startsWith('>')) {
      DrawCommandIcon(p, icon_box, th.text_secondary);
    } else {
      DrawSearchIcon(p, icon_box, th.text_secondary);
    }
  }

  int visible = std::min<int>(static_cast<int>(results_.size()), 6);
  if (visible == 0) return;

  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(r.left() + 14, r.top() + 56, r.right() - 14, r.top() + 56);

  int y = r.top() + 62;
  int row_h = 42;
  for (int i = 0; i < visible; ++i) {
    const auto& item = results_[i];
    bool sel = (i == selected_index_);
    QRect row(r.left() + 8, y, r.width() - 16, row_h - 4);
    if (sel) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, th.selection_fill);
    }

    QRectF icon_box(row.left() + 12, row.center().y() - 8, 16, 16);
    QColor icon_col = sel ? th.text_primary : th.text_secondary;
    switch (item.kind) {
      case kin::PaletteResultKind::kOpenTab:
        DrawFaviconOrFallback(p, icon_box, LookupFavicon(visuals_, item.tab_id), icon_col);
        break;
      case kin::PaletteResultKind::kCommand:
        if (item.action_id == "settings.open") DrawSettingsIcon(p, icon_box, icon_col);
        else DrawCommandIcon(p, icon_box, icon_col);
        break;
      case kin::PaletteResultKind::kNavigateUrl:
        DrawGlobeIcon(p, icon_box, icon_col);
        break;
      default:
        DrawSearchIcon(p, icon_box, icon_col);
        break;
    }

    int right_reserve = 20;
    if (!item.shortcut.empty()) {
      right_reserve = 92;
      DrawKeycapBadge(p, row.right() - 10, row.center().y(), QString::fromStdString(item.shortcut));
    }

    QString title = QString::fromStdString(item.title);
    QString inline_sub;
    if (item.kind == kin::PaletteResultKind::kNavigateUrl && !item.subtitle.empty() &&
        item.subtitle != "Navigate directly") {
      inline_sub = FormatDomain(item.subtitle);
    } else if (item.kind == kin::PaletteResultKind::kCommand && !item.subtitle.empty()) {
      inline_sub = QString::fromStdString(item.subtitle);
    }

    int text_x = row.left() + 38;
    int avail_w = row.right() - right_reserve - text_x;

    p.setFont(UiFont(10, sel ? QFont::Medium : QFont::Normal));
    QFontMetrics tfm(p.font());
    int title_max = inline_sub.isEmpty() ? avail_w : std::min(avail_w, std::max(180, (avail_w * 2) / 3));
    QString elided_title = tfm.elidedText(title, Qt::ElideRight, title_max);
    int tw = tfm.horizontalAdvance(elided_title);

    p.setPen(sel ? th.text_primary : QColor(218, 222, 232));
    p.drawText(QRect(text_x, row.top(), tw + 4, row.height()),
               Qt::AlignVCenter | Qt::AlignLeft, elided_title);

    if (!inline_sub.isEmpty()) {
      int sub_x = text_x + tw + 8;
      int sub_w = row.right() - right_reserve - sub_x;
      if (sub_w > 48) {
        p.setFont(UiFont(9, QFont::Normal));
        QFontMetrics sfm(p.font());
        p.setPen(th.text_muted);
        p.drawText(QRect(sub_x, row.top(), sub_w, row.height()),
                   Qt::AlignVCenter | Qt::AlignLeft,
                   sfm.elidedText("— " + inline_sub, Qt::ElideRight, sub_w));
      }
    }

    y += row_h;
  }
}

// ============================================================================
// KeybindsOverlay (`?` / `space k`) — Categorized Cheat Sheet with Sticky Scroll
// ============================================================================

namespace {

int ShortcutCategoryOrder(const std::string& cmd_id) {
  if (cmd_id.rfind("page.", 0) == 0 || cmd_id.rfind("nav.", 0) == 0 || cmd_id.rfind("hints.", 0) == 0) return 0;
  if (cmd_id.rfind("tabs.", 0) == 0 || cmd_id.rfind("spaces.", 0) == 0) return 1;
  if (cmd_id.rfind("palette.", 0) == 0 || cmd_id.rfind("overlay.", 0) == 0 ||
      cmd_id.rfind("hud.", 0) == 0 || cmd_id.rfind("keybinds.", 0) == 0 ||
      cmd_id.rfind("settings.", 0) == 0 || cmd_id.rfind("history.", 0) == 0 ||
      cmd_id.rfind("downloads.", 0) == 0 || cmd_id.rfind("onboarding.", 0) == 0) return 2;
  if (cmd_id.rfind("mode.", 0) == 0) return 3;
  return 4;
}

QString ShortcutCategoryName(int order) {
  switch (order) {
    case 0: return "Navigation & Scrolling";
    case 1: return "Tabs & Spaces";
    case 2: return "Command Bar & Overlays";
    case 3: return "Modes & Input";
    default: return "Privacy & Adblock";
  }
}

}  // namespace

KeybindsOverlay::KeybindsOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  input_ = new QLineEdit(this);
  input_->setFont(UiFont(11, QFont::Normal));
  input_->setPlaceholderText("Search commands or shortcuts...");
  input_->setStyleSheet(TransparentLineEditStylesheet());

  connect(input_, &QLineEdit::textChanged, this, [this]() { UpdateFilter(); });
}

QRect KeybindsOverlay::PanelRect() const {
  int w = std::min(740, width() - 80);
  int h = std::min(580, height() - 84);
  return QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

int KeybindsOverlay::MaxVisibleRows() const {
  QRect r = PanelRect();
  return std::max(1, (r.height() - 108) / 36);
}

void KeybindsOverlay::EnsureSelectionVisible() {
  int visible = MaxVisibleRows();
  int total = static_cast<int>(rows_.size());
  int max_off = std::max(0, total - visible);
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
  if (selected_row_ < scroll_offset_) {
    scroll_offset_ = selected_row_;
    // If a category header sits right above this first item, reveal it too
    if (scroll_offset_ > 0 && rows_[scroll_offset_ - 1].is_header) {
      scroll_offset_ -= 1;
    }
  } else if (selected_row_ >= scroll_offset_ + visible) {
    scroll_offset_ = selected_row_ - visible + 1;
  }
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
}

void KeybindsOverlay::Open(const kin::KeymapEngine& keymap, const QString& config_path) {
  keymap_ = &keymap;
  config_path_ = config_path;
  input_->clear();
  selected_row_ = 0;
  scroll_offset_ = 0;
  UpdateFilter();
  show();
  raise();
  QRect r = PanelRect();
  input_->setGeometry(r.left() + 16, r.top() + 48, r.width() - 32, 34);
  input_->setFocus();
}

void KeybindsOverlay::UpdateFilter() {
  if (!keymap_) return;
  hits_ = keymap_->SearchCommands(input_->text().toStdString());
  rows_.clear();

  // Group hits by category order
  std::vector<int> buckets[5];
  for (int i = 0; i < static_cast<int>(hits_.size()); ++i) {
    int cat = ShortcutCategoryOrder(hits_[i].command.id);
    buckets[cat].push_back(i);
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
  update();
}

void KeybindsOverlay::MoveSelection(int delta) {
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
  update();
}

void KeybindsOverlay::resizeEvent(QResizeEvent*) {
  QRect r = PanelRect();
  input_->setGeometry(r.left() + 16, r.top() + 48, r.width() - 32, 34);
  EnsureSelectionVisible();
}

void KeybindsOverlay::mousePressEvent(QMouseEvent* event) {
  if (!PanelRect().contains(event->pos())) {
    if (on_dismiss) on_dismiss();
  }
}

void KeybindsOverlay::wheelEvent(QWheelEvent* event) {
  if (!PanelRect().contains(event->position().toPoint())) {
    event->ignore();
    return;
  }
  int visible = MaxVisibleRows();
  int max_off = std::max(0, static_cast<int>(rows_.size()) - visible);
  if (max_off > 0) {
    int delta = event->angleDelta().y() > 0 ? -1 : +1;
    int next = std::clamp(scroll_offset_ + delta, 0, max_off);
    if (next != scroll_offset_) {
      scroll_offset_ = next;
      update();
    }
  }
  event->accept();
}

void KeybindsOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = PanelRect();
  DrawKinPanel(p, r, th.panel_radius);

  p.setFont(UiFont(12, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(QRect(r.left() + 18, r.top() + 12, 260, 26), Qt::AlignVCenter | Qt::AlignLeft,
             QString("All Shortcuts  (%1)").arg(hits_.size()));

  p.setFont(MonoFont(8, QFont::Normal));
  p.setPen(th.text_muted);
  p.drawText(QRect(r.left() + 260, r.top() + 12, r.width() - 278, 26),
             Qt::AlignVCenter | Qt::AlignRight, "Rebind in Settings (Ctrl+,)  ·  " + config_path_);

  DrawKinInputShell(p, QRect(r.left() + 16, r.top() + 48, r.width() - 32, 34), input_->hasFocus(), false, 9);

  int y = r.top() + 92;
  const int row_h = 36;
  const int max_rows = MaxVisibleRows();

  for (int i = scroll_offset_; i < static_cast<int>(rows_.size()) && (i - scroll_offset_) < max_rows; ++i) {
    const auto& dr = rows_[i];
    if (dr.is_header) {
      p.setFont(UiFont(8, QFont::Bold));
      p.setPen(th.accent);
      p.drawText(QRect(r.left() + 18, y + 6, r.width() - 36, row_h - 8),
                 Qt::AlignVCenter | Qt::AlignLeft, dr.header_title.toUpper());
      p.setPen(QPen(th.divider, 1.0));
      p.drawLine(r.left() + 18, y + row_h - 2, r.right() - 18, y + row_h - 2);
      y += row_h;
      continue;
    }

    const auto& h = hits_[dr.hit_index];
    bool sel = (i == selected_row_);
    QRect row(r.left() + 8, y, r.width() - 16, row_h - 4);
    if (sel) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, th.selection_fill);
    }

    p.setFont(UiFont(10, sel ? QFont::Medium : QFont::Normal));
    p.setPen(th.text_primary);
    p.drawText(QRect(row.left() + 12, row.top(), 240, row.height()),
               Qt::AlignVCenter | Qt::AlignLeft, QString::fromStdString(h.command.title));

    p.setFont(MonoFont(8, QFont::Normal));
    p.setPen(th.text_muted);
    p.drawText(QRect(row.left() + 256, row.top(), 210, row.height()),
               Qt::AlignVCenter | Qt::AlignLeft, QString::fromStdString(h.command.id));

    if (!h.shortcuts.empty()) {
      QStringList all_keys;
      for (const auto& sc : h.shortcuts) all_keys << QString::fromStdString(sc);
      DrawKeycapBadge(p, row.right() - 10, row.center().y(), all_keys.join("  ·  "));
    }
    y += row_h;
  }
}

// ============================================================================
// SettingsOverlay (`Ctrl+,` / `space ,`) — Ardia-Style Categorized Settings
// ============================================================================

SettingsOverlay::SettingsOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  search_input_ = new QLineEdit(this);
  search_input_->setFont(UiFont(10, QFont::Normal));
  search_input_->setPlaceholderText("Search keybindings, commands, or spaces…");
  search_input_->setStyleSheet(TransparentLineEditStylesheet());
  search_input_->hide();

  connect(search_input_, &QLineEdit::textChanged, this, [this]() {
    selected_index_ = 0;
    scroll_offset_ = 0;
    update();
  });
}

QRect SettingsOverlay::PanelRect() const {
  int w = std::min(780, width() - 80);
  int h = std::min(500, height() - 96);
  return QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

bool SettingsOverlay::IsKeybindingsCategory() const {
  return active_category_ >= 0 && active_category_ < static_cast<int>(categories_.size()) &&
         categories_[active_category_] == "Keybindings";
}

bool SettingsOverlay::IsSearchFocused() const {
  return isVisible() && IsKeybindingsCategory() && search_input_->hasFocus();
}

QRect SettingsOverlay::SearchBoxRect() const {
  QRect r = PanelRect();
  const int sidebar_w = 166;
  return QRect(r.left() + sidebar_w + 14, r.top() + 62, r.width() - sidebar_w - 28, 34);
}

int SettingsOverlay::ListTopY() const {
  QRect r = PanelRect();
  return IsKeybindingsCategory() ? (r.top() + 106) : (r.top() + 62);
}

int SettingsOverlay::MaxVisibleRows() const {
  QRect r = PanelRect();
  int avail = r.bottom() - 12 - ListTopY();
  return std::max(1, avail / 52);
}

void SettingsOverlay::LayoutSearchInput() {
  if (IsKeybindingsCategory()) {
    search_input_->setGeometry(SearchBoxRect());
    search_input_->show();
  } else {
    search_input_->clearFocus();
    search_input_->hide();
  }
}

void SettingsOverlay::EnsureSelectionVisible() {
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

std::vector<const SettingRow*> SettingsOverlay::FilteredRows() const {
  std::vector<const SettingRow*> out;
  const QString& cat = categories_[active_category_];
  const QString q = IsKeybindingsCategory() ? search_input_->text().trimmed().toLower() : QString();
  for (const auto& r : rows_) {
    if (r.category != cat) continue;
    if (!q.isEmpty()) {
      if (!r.label.toLower().contains(q) &&
          !r.description.toLower().contains(q) &&
          !r.value.toLower().contains(q)) {
        continue;
      }
    }
    out.push_back(&r);
  }
  return out;
}

void SettingsOverlay::Open(std::vector<SettingRow> rows) {
  rows_ = std::move(rows);
  selected_index_ = 0;
  scroll_offset_ = 0;
  capturing_id_.clear();
  search_input_->blockSignals(true);
  search_input_->clear();
  search_input_->blockSignals(false);
  show();
  raise();
  LayoutSearchInput();
  update();
}

void SettingsOverlay::UpdateRows(std::vector<SettingRow> rows) {
  rows_ = std::move(rows);
  auto f = FilteredRows();
  if (selected_index_ >= static_cast<int>(f.size())) selected_index_ = std::max(0, static_cast<int>(f.size()) - 1);
  EnsureSelectionVisible();
  update();
}

void SettingsOverlay::SetCapturingSettingId(const QString& id) {
  capturing_id_ = id;
  if (!id.isEmpty()) search_input_->clearFocus();
  update();
}

void SettingsOverlay::MoveSelection(int delta) {
  auto f = FilteredRows();
  if (f.empty()) return;
  int n = static_cast<int>(f.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  EnsureSelectionVisible();
  update();
}

void SettingsOverlay::SwitchCategory(int delta) {
  int n = static_cast<int>(categories_.size());
  active_category_ = (active_category_ + delta) % n;
  if (active_category_ < 0) active_category_ += n;
  selected_index_ = 0;
  scroll_offset_ = 0;
  capturing_id_.clear();
  LayoutSearchInput();
  if (IsKeybindingsCategory()) search_input_->setFocus(Qt::ActiveWindowFocusReason);
  update();
}

void SettingsOverlay::ActivateSelected() {
  auto f = FilteredRows();
  if (f.empty() || selected_index_ < 0 || selected_index_ >= static_cast<int>(f.size())) return;
  if (on_activate_setting) on_activate_setting(f[selected_index_]->id);
}

void SettingsOverlay::resizeEvent(QResizeEvent*) {
  LayoutSearchInput();
}

void SettingsOverlay::wheelEvent(QWheelEvent* event) {
  if (!PanelRect().contains(event->position().toPoint())) {
    event->ignore();
    return;
  }
  auto f = FilteredRows();
  int visible = MaxVisibleRows();
  int max_off = std::max(0, static_cast<int>(f.size()) - visible);
  if (max_off > 0) {
    int delta = event->angleDelta().y() > 0 ? -1 : +1;
    int next = std::clamp(scroll_offset_ + delta, 0, max_off);
    if (next != scroll_offset_) {
      scroll_offset_ = next;
      update();
    }
  }
  event->accept();
}

void SettingsOverlay::mousePressEvent(QMouseEvent* event) {
  QRect r = PanelRect();
  if (!r.contains(event->pos())) {
    if (on_dismiss) on_dismiss();
    return;
  }
  const int sidebar_w = 166;
  if (event->pos().x() < r.left() + sidebar_w) {
    int cidx = (event->pos().y() - (r.top() + 62)) / 38;
    if (cidx >= 0 && cidx < static_cast<int>(categories_.size())) {
      active_category_ = cidx;
      selected_index_ = 0;
      scroll_offset_ = 0;
      capturing_id_.clear();
      LayoutSearchInput();
      if (IsKeybindingsCategory()) search_input_->setFocus(Qt::ActiveWindowFocusReason);
      update();
    }
    return;
  }
  if (IsKeybindingsCategory() && SearchBoxRect().contains(event->pos())) {
    search_input_->setFocus(Qt::ActiveWindowFocusReason);
    update();
    return;
  }
  auto f = FilteredRows();
  int vis_idx = (event->pos().y() - ListTopY()) / 52;
  int idx = scroll_offset_ + vis_idx;
  if (vis_idx >= 0 && vis_idx < MaxVisibleRows() && idx >= 0 && idx < static_cast<int>(f.size())) {
    selected_index_ = idx;
    ActivateSelected();
  }
}

void SettingsOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = PanelRect();
  DrawKinPanel(p, r, th.panel_radius);

  // Header
  DrawSettingsIcon(p, QRectF(r.left() + 18, r.top() + 18, 18, 18), th.text_secondary);
  p.setFont(UiFont(12, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(QRect(r.left() + 44, r.top() + 12, 220, 30), Qt::AlignVCenter | Qt::AlignLeft, "Settings");
  DrawKeycapBadge(p, r.right() - 16, r.top() + 27, "h/l category  ·  j/k select  ·  ↵ toggle / rebind");

  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(r.left() + 14, r.top() + 52, r.right() - 14, r.top() + 52);

  // Left Category Sidebar (unified Ghost buttons)
  const int sidebar_w = 166;
  p.drawLine(r.left() + sidebar_w, r.top() + 52, r.left() + sidebar_w, r.bottom() - 12);

  int cy = r.top() + 62;
  for (int c = 0; c < static_cast<int>(categories_.size()); ++c) {
    bool active = (c == active_category_);
    QRect cr(r.left() + 10, cy, sidebar_w - 20, 34);
    QColor fg;
    DrawKinButtonShell(p, cr, KinButtonVariant::kGhost, {false, active, false}, 8, &fg);
    p.setFont(UiFont(10, active ? QFont::DemiBold : QFont::Normal));
    p.setPen(active ? th.text_primary : th.text_secondary);
    p.drawText(cr.adjusted(12, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, categories_[c]);
    cy += 38;
  }

  // Search box shell when in Keybindings category
  if (IsKeybindingsCategory()) {
    DrawKinInputShell(p, SearchBoxRect(), search_input_->hasFocus(), false, 9);
  }

  // Right Pane Settings Rows (scrollable with sticky scroll_offset_)
  auto f = FilteredRows();
  int y = ListTopY();
  const int right_x = r.left() + sidebar_w + 12;
  const int right_w = r.width() - sidebar_w - 24;
  const int max_vis = MaxVisibleRows();

  for (int i = scroll_offset_; i < static_cast<int>(f.size()) && (i - scroll_offset_) < max_vis; ++i) {
    const auto* item = f[i];
    bool sel = (i == selected_index_);
    bool capturing = (!capturing_id_.isEmpty() && capturing_id_ == item->id);
    QRect row(right_x, y, right_w, 46);
    if (sel || capturing) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, capturing ? QColor(th.accent_amber.red(), th.accent_amber.green(), th.accent_amber.blue(), 34)
                               : th.selection_fill);
      if (capturing) {
        p.setPen(QPen(th.accent_amber, 1.2));
        p.drawPath(rp);
      }
    }

    QString pill_text = capturing ? "Press new key…  (Esc cancel)" : item->value;
    QFont pill_font = MonoFont(8, QFont::Medium);
    QFontMetrics vfm(pill_font);
    int vw = std::min(260, vfm.horizontalAdvance(pill_text) + 18);
    QRect vr(row.right() - vw - 10, row.center().y() - 12, vw, 24);
    int text_max_w = std::max(120, vr.left() - row.left() - 20);

    p.setFont(UiFont(10, sel ? QFont::Medium : QFont::Normal));
    p.setPen(th.text_primary);
    p.drawText(QRect(row.left() + 12, row.top() + 5, text_max_w, 18),
               Qt::AlignVCenter | Qt::AlignLeft, item->label);

    p.setFont(UiFont(8, QFont::Normal));
    p.setPen(th.text_muted);
    p.drawText(QRect(row.left() + 12, row.top() + 23, text_max_w, 16),
               Qt::AlignVCenter | Qt::AlignLeft, item->description);

    if (capturing) {
      QPainterPath vp;
      vp.addRoundedRect(vr, 6, 6);
      p.fillPath(vp, QColor(th.accent_amber.red(), th.accent_amber.green(), th.accent_amber.blue(), 64));
      p.setPen(QPen(th.accent_amber, 1.0));
      p.drawPath(vp);
      p.setFont(pill_font);
      p.setPen(th.accent_amber);
      p.drawText(vr, Qt::AlignCenter, vfm.elidedText(pill_text, Qt::ElideRight, vr.width() - 8));
    } else {
      DrawKinButton(p, vr, pill_text, KinButtonVariant::kSecondary, {false, sel, false}, 6, &pill_font);
    }

    y += 52;
  }
}

// ============================================================================
// SpaceTransitionOverlay — 120Hz Directional "Flash" Transition
// ============================================================================

SpaceTransitionOverlay::SpaceTransitionOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  frame_timer_.setInterval(8);  // 120Hz tick
  connect(&frame_timer_, &QTimer::timeout, this, [this]() {
    const qint64 now_ns = clock_.nsecsElapsed();
    double dt = std::clamp((now_ns - last_ns_) * 1e-9, 0.001, 0.033);
    last_ns_ = now_ns;

    if (warping_) {
      warp_phase_ += dt * 5.2;
      warp_fade_in_ = std::min(1.0, warp_fade_in_ + dt * 6.5);
      update();
      return;
    }

    // Critically-damped spring (~120ms silky settle, zero overshoot)
    constexpr double omega = 34.0;
    const double disp = s_ - 1.0;
    const double exp_term = std::exp(-omega * dt);
    const double next_disp = (disp + (s_vel_ + omega * disp) * dt) * exp_term;
    s_vel_ = (s_vel_ - omega * (s_vel_ + omega * disp) * dt) * exp_term;
    s_ = 1.0 + next_disp;

    if (std::abs(1.0 - s_) < 0.003 && std::abs(s_vel_) < 0.08) {
      Stop();
      return;
    }
    update();
  });
}

void SpaceTransitionOverlay::StartWarp(const QPixmap& backdrop_frame) {
  if (warping_) return;
  warping_ = true;
  warp_phase_ = 0.0;
  warp_fade_in_ = 0.0;
  if (!backdrop_frame.isNull()) {
    to_blur_ = CreateHorizontalMotionBlur(backdrop_frame, 28);
  }
  clock_.restart();
  last_ns_ = 0;
  show();
  frame_timer_.start();
  update();
}

void SpaceTransitionOverlay::Start(const QPixmap& /*from_frame*/, const QPixmap& to_frame, int direction) {
  warping_ = false;
  if (to_frame.isNull() || width() < 32 || height() < 32) {
    Stop();
    return;
  }
  const bool was_running = isVisible() && s_ < 0.95;
  const int prev_dir = direction_;
  const double prev_s = s_;

  direction_ = (direction >= 0) ? +1 : -1;
  travel_scale_ = (was_running && direction_ != prev_dir) ? std::clamp(prev_s, 0.35, 1.0) : 1.0;

  to_sharp_ = to_frame;
  to_blur_ = CreateHorizontalMotionBlur(to_frame, 16);

  s_ = 0.0;
  s_vel_ = 5.5;
  clock_.restart();
  last_ns_ = 0;
  show();
  frame_timer_.start();
  update();
}

void SpaceTransitionOverlay::Stop() {
  frame_timer_.stop();
  warping_ = false;
  warp_fade_in_ = 0.0;
  s_ = 1.0;
  s_vel_ = 0.0;
  travel_scale_ = 1.0;
  hide();
  to_sharp_ = {};
  to_blur_ = {};
}

void SpaceTransitionOverlay::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  p.setRenderHint(QPainter::Antialiasing, true);

  const qreal W = static_cast<qreal>(width());
  const qreal H = static_cast<qreal>(height());
  const auto& th = KinTheme::Current();

  if (warping_) {
    // Kinetic 120Hz Warp Tunnel: single steady panning dark blur (zero light/dark strobing!) + 3-layer streaks
    p.fillRect(rect(), QColor(9, 10, 14));

    if (!to_blur_.isNull()) {
      p.setOpacity(0.32 * warp_fade_in_);
      const qreal pan = std::fmod(warp_phase_ * W * 0.42, W);
      p.drawPixmap(QRectF(-pan, 0, W, H), to_blur_, QRectF(to_blur_.rect()));
      p.drawPixmap(QRectF(W - pan, 0, W, H), to_blur_, QRectF(to_blur_.rect()));
    }

    p.setOpacity(1.0);
    p.fillRect(rect(), QColor(9, 10, 14, static_cast<int>(150 * warp_fade_in_)));

    // 3-layer parallax horizontal cinema speed streaks
    const int streak_count = 24;
    for (int i = 0; i < streak_count; ++i) {
      const double seed = std::sin(i * 12.9898 + 1.37) * 43758.5453;
      const double frac_y = seed - std::floor(seed);
      const int layer = i % 3;
      const double speed = (layer == 0) ? 1.65 : (layer == 1 ? 1.10 : 0.65);
      const double t = std::fmod(warp_phase_ * speed + frac_y * 4.3, 1.35);
      const qreal len = (layer == 0) ? 260.0 : (layer == 1 ? 165.0 : 95.0);
      const qreal x = W + len - t * (W + len * 2.0);
      const qreal y = frac_y * H;
      const int base_a = (layer == 0) ? 105 : (layer == 1 ? 62 : 34);
      const int alpha = static_cast<int>(base_a * warp_fade_in_);
      const QColor col = (layer == 0) ? th.accent : QColor(232, 240, 255);
      QLinearGradient lg(x, y, x + len, y);
      lg.setColorAt(0.0, QColor(col.red(), col.green(), col.blue(), 0));
      lg.setColorAt(0.30, QColor(col.red(), col.green(), col.blue(), alpha));
      lg.setColorAt(1.0, QColor(col.red(), col.green(), col.blue(), 0));
      p.setPen(Qt::NoPen);
      p.setBrush(lg);
      const qreal thick = (layer == 0) ? 2.6 : (layer == 1 ? 1.7 : 1.1);
      p.drawRoundedRect(QRectF(x, y, len, thick), 1.0, 1.0);
    }
    return;
  }

  const qreal u = std::clamp(static_cast<qreal>(s_), 0.0, 1.0);
  const qreal inv_u = 1.0 - u;
  const qreal dir = static_cast<qreal>(direction_);

  // 1. Physical Space direction:
  //    dir = +1 (moving to RIGHT Space): new Space enters from RIGHT (+20px -> 0px) + right-edge glow
  //    dir = -1 (moving to LEFT  Space): new Space enters from LEFT  (-20px -> 0px) + left-edge glow
  const qreal pad_x = 11.0 * inv_u;
  const qreal pad_y = pad_x * (H / std::max<qreal>(1.0, W));
  const qreal kick_x = dir * 10.0 * travel_scale_ * std::pow(inv_u, 1.5);
  QRectF dst(-pad_x + kick_x, -pad_y, W + pad_x * 2.0, H + pad_y * 2.0);

  p.setOpacity(1.0);
  p.drawPixmap(dst, to_sharp_, QRectF(to_sharp_.rect()));

  // 2. Silky directional horizontal motion blur sharpening smoothly to 0.0
  const qreal blur_amt = std::clamp(std::pow(inv_u, 1.05) * 0.78, 0.0, 0.78);
  if (blur_amt > 0.015 && !to_blur_.isNull()) {
    p.setOpacity(blur_amt);
    p.drawPixmap(dst, to_blur_, QRectF(to_blur_.rect()));
  }

  // 3. Soft directional glow on the destination edge (right edge when moving right, left edge when moving left)
  p.setOpacity(1.0);
  const int edge_alpha = static_cast<int>(64 * std::pow(inv_u, 1.3));
  if (edge_alpha > 2) {
    const qreal bloom_w = 64.0;
    const QColor& acc = th.accent;
    if (dir > 0) {
      QLinearGradient lg(W - bloom_w, 0, W, 0);
      lg.setColorAt(0.0, QColor(acc.red(), acc.green(), acc.blue(), 0));
      lg.setColorAt(1.0, QColor(acc.red(), acc.green(), acc.blue(), edge_alpha));
      p.fillRect(QRectF(W - bloom_w, 0, bloom_w, H), lg);
    } else {
      QLinearGradient lg(0, 0, bloom_w, 0);
      lg.setColorAt(0.0, QColor(acc.red(), acc.green(), acc.blue(), edge_alpha));
      lg.setColorAt(1.0, QColor(acc.red(), acc.green(), acc.blue(), 0));
      p.fillRect(QRectF(0, 0, bloom_w, H), lg);
    }
  }
}

}  // namespace kin_preview
