#include "overlays.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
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

  load_fade_timer_.setSingleShot(true);
  connect(&load_fade_timer_, &QTimer::timeout, this, [this]() {
    load_progress_ = 0;
    update();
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
    update();
  });
}

void HudLayer::SetMode(kin::InputMode mode) {
  if (mode_ == mode) return;
  mode_ = mode;
  update();
}

void HudLayer::SetLoadProgress(int percent) {
  load_progress_ = std::clamp(percent, 0, 100);
  if (load_progress_ >= 100) load_fade_timer_.start(220);
  else load_fade_timer_.stop();
  update();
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
    scroll_opacity_ = 0.0;
    scroll_hold_timer_.stop();
    scroll_fade_timer_.stop();
    update();
    return;
  }
  scroll_fade_timer_.stop();
  scroll_opacity_ = 1.0;
  scroll_hold_timer_.start(650);
  update();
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

void HudLayer::ShowOriginToast(const QString& domain, bool is_https, uint64_t blocked_count) {
  if (domain.isEmpty()) return;
  origin_https_ = is_https;
  origin_text_ = domain;
  if (blocked_count > 0) origin_text_ += QString("  ·  %1 blocked").arg(blocked_count);
  origin_timer_.start(1800);
  update();
}

void HudLayer::ShowToast(const QString& message, int duration_ms) {
  toast_text_ = message;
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

  if (load_progress_ > 0) {
    int bar_w = std::max(24, (width() * load_progress_) / 100);
    p.fillRect(QRectF(0, 0, bar_w, 2.0), th.accent);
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
    DrawKinPanel(p, r, 12);

    p.setBrush(pinned_url_https_ ? th.accent_green : th.accent_amber);
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(r.left() + 14, r.top() + 14), 3.5, 3.5);

    p.setPen(th.text_primary);
    QRect tr = r.adjusted(pad_x + dot_space, pad_y, -pad_x, -pad_y);
    p.drawText(tr, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWrapAnywhere, pinned_full_url_);
  }

  // 2. Arc-style Top-Right Floating Popup / Toast (never collides with top-center URL pill!)
  const bool is_action_toast = !toast_text_.isEmpty();
  const QString popup_text = is_action_toast ? toast_text_ : origin_text_;
  if (!popup_text.isEmpty()) {
    p.setFont(UiFont(10, QFont::Medium));
    QFontMetrics fm(p.font());
    const int pad_x = 14;
    const int icon_w = 20;
    const int max_w = std::min(380, width() - 36);
    int w = std::min(max_w, fm.horizontalAdvance(popup_text) + pad_x * 2 + icon_w);
    int h = 36;
    int top_y = pinned_url_visible_ ? 56 : 16;
    QRect r(width() - w - 18, top_y, w, h);
    DrawKinPanel(p, r, 11);

    if (is_action_toast) {
      DrawCheckIcon(p, QRectF(r.left() + 12, r.center().y() - 7, 14, 14), th.accent_green);
    } else {
      p.setBrush(origin_https_ ? th.accent_green : th.accent_amber);
      p.setPen(Qt::NoPen);
      p.drawEllipse(QPointF(r.left() + 18, r.center().y()), 3.8, 3.8);
    }

    p.setPen(th.text_primary);
    QRect tr = r.adjusted(pad_x + icon_w - 2, 0, -pad_x, 0);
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
    p.setPen(QPen(border, 1.0));
    p.drawPath(path);

    p.setBrush(accent);
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(r.left() + 12, r.center().y()), 3.2, 3.2);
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
// TabSwitcherOverlay (`b`) — Centered Tall Zen/Arc Floating Sidebar (No URL bar!)
// ============================================================================

TabSwitcherOverlay::TabSwitcherOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  search_input_ = new QLineEdit(this);
  search_input_->setFont(UiFont(10, QFont::Normal));
  search_input_->setPlaceholderText("Search tabs  (s)");
  search_input_->setStyleSheet(CleanLineEditStylesheet(false));
  search_input_->setFocusPolicy(Qt::ClickFocus);

  connect(search_input_, &QLineEdit::textChanged, this, [this]() {
    if (on_search_changed) on_search_changed();
  });
}

TabSwitcherOverlay::GeometryCache TabSwitcherOverlay::ComputeLayout() const {
  GeometryCache g;
  int w = std::min(344, width() - 48);
  int pad_v = 44;
  int h = std::max(420, height() - pad_v * 2);
  g.panel = QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);

  int x = g.panel.left() + 14;
  int inner_w = g.panel.width() - 28;
  int y = g.panel.top() + 14;

  // 1. Search box at top (replaces Zen's URL bar)
  g.search_box = QRect(x, y, inner_w, 34);
  y += 44;

  // 2. Essentials Grid (Zen/Arc rounded icon tiles, supports drag-and-drop!)
  int ess_count = static_cast<int>(essentials_.size());
  int cols = (ess_count <= 2) ? 2 : 3;
  int rows = std::max(1, (ess_count + cols - 1) / cols);
  int tile_h = 46;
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
  y += ess_h + 14;

  // 3. Space Header + "Clear" button
  g.space_header = QRect(x, y, inner_w, 26);
  g.clear_btn = QRect(g.space_header.right() - 46, y, 46, 26);
  y += 34;

  // 4. "+ New Tab" row
  g.new_tab_row = QRect(x - 4, y, inner_w + 8, 36);
  y += 42;

  // 5. Footer Spaces bar at bottom
  g.footer_area = QRect(g.panel.left(), g.panel.bottom() - 44, g.panel.width(), 44);
  g.new_space_btn = QRect(g.footer_area.right() - 42, g.footer_area.top() + 8, 28, 28);

  // 6. Regular Tab List area
  g.list_area = QRect(x - 4, y, inner_w + 8, std::max(40, g.footer_area.top() - y - 8));
  int row_h = 40;
  int ty = g.list_area.top();
  for (size_t i = 0; i < regular_tabs_.size(); ++i) {
    if (ty + row_h > g.list_area.bottom() + 4) break;
    g.tab_rects.push_back(QRect(g.list_area.left(), ty, g.list_area.width(), row_h - 4));
    ty += row_h;
  }

  // Space indicator pills centered in footer
  int sp_n = static_cast<int>(spaces_.size());
  if (sp_n > 0) {
    int pill_w = 64;
    int sp_gap = 8;
    int total_w = sp_n * pill_w + (sp_n - 1) * sp_gap;
    int sx = g.footer_area.center().x() - total_w / 2;
    for (int i = 0; i < sp_n; ++i) {
      g.space_dot_rects.push_back(QRect(sx + i * (pill_w + sp_gap), g.footer_area.top() + 10, pill_w, 24));
    }
  }
  return g;
}

void TabSwitcherOverlay::LayoutSearchInput() {
  auto g = ComputeLayout();
  search_input_->setGeometry(g.search_box);
}

void TabSwitcherOverlay::Open(const kin::TabSpaceModel& model, const TabVisualMap& visuals,
                              uint64_t blocked_total, bool focus_search) {
  search_input_->blockSignals(true);
  search_input_->clear();
  search_input_->blockSignals(false);
  press_active_ = false;
  dragging_ = false;
  SetSearchActive(focus_search);
  Refresh(model, visuals, blocked_total);
  show();
  raise();
  LayoutSearchInput();
}

void TabSwitcherOverlay::Refresh(const kin::TabSpaceModel& model, const TabVisualMap& visuals,
                                 uint64_t blocked_total) {
  visuals_ = &visuals;
  blocked_total_ = blocked_total;
  spaces_ = model.spaces();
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
    // Sync selection to active tab
    for (size_t i = 0; i < essentials_.size(); ++i) {
      if (essentials_[i].id == active_tab_id_) selected_index_ = static_cast<int>(i);
    }
    for (size_t i = 0; i < regular_tabs_.size(); ++i) {
      if (regular_tabs_[i].id == active_tab_id_) {
        selected_index_ = static_cast<int>(essentials_.size() + i);
      }
    }
  }
  LayoutSearchInput();
  update();
}

void TabSwitcherOverlay::SetSearchActive(bool active) {
  search_active_ = active;
  search_input_->setStyleSheet(CleanLineEditStylesheet(active));
  if (active) {
    search_input_->setFocusPolicy(Qt::StrongFocus);
    search_input_->setFocus();
  } else {
    search_input_->clearFocus();
    search_input_->setFocusPolicy(Qt::ClickFocus);
  }
  update();
}

void TabSwitcherOverlay::MoveSelection(int delta) {
  int total = static_cast<int>(essentials_.size() + regular_tabs_.size());
  if (total <= 0) return;
  selected_index_ = (selected_index_ + delta) % total;
  if (selected_index_ < 0) selected_index_ += total;
  update();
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
  LayoutSearchInput();
}

void TabSwitcherOverlay::mousePressEvent(QMouseEvent* event) {
  auto g = ComputeLayout();
  QPoint pt = event->pos();
  if (!g.panel.contains(pt)) {
    if (on_dismiss) on_dismiss();
    return;
  }

  if (g.clear_btn.contains(pt)) {
    if (on_clear_tabs) on_clear_tabs();
    return;
  }
  if (g.new_tab_row.contains(pt)) {
    if (on_new_tab) on_new_tab();
    return;
  }
  if (g.new_space_btn.contains(pt)) {
    if (on_create_space) on_create_space();
    return;
  }
  for (size_t i = 0; i < g.space_dot_rects.size(); ++i) {
    if (g.space_dot_rects[i].contains(pt)) {
      if (on_switch_space) on_switch_space(i);
      return;
    }
  }

  // Check press on an Essential tile or regular tab row (enables drag-and-drop!)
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
  for (size_t i = 0; i < g.tab_rects.size() && i < regular_tabs_.size(); ++i) {
    if (g.tab_rects[i].contains(pt)) {
      press_active_ = true;
      dragging_ = false;
      drag_tab_id_ = regular_tabs_[i].id;
      drag_tab_title_ = QString::fromStdString(regular_tabs_[i].title);
      press_pos_ = pt;
      drag_pos_ = pt;
      return;
    }
  }
}

void TabSwitcherOverlay::mouseMoveEvent(QMouseEvent* event) {
  if (!press_active_) return;
  drag_pos_ = event->pos();
  if (!dragging_ && (drag_pos_ - press_pos_).manhattanLength() > 7) {
    dragging_ = true;
  }
  if (!dragging_) return;

  auto g = ComputeLayout();
  drop_over_essentials_ = g.essentials_area.adjusted(-6, -6, 6, 8).contains(drag_pos_);
  drop_list_index_ = -1;
  if (!drop_over_essentials_ && g.list_area.adjusted(-6, -12, 6, 12).contains(drag_pos_)) {
    int rel_y = drag_pos_.y() - g.list_area.top();
    int idx = std::clamp((rel_y + 20) / 40, 0, static_cast<int>(regular_tabs_.size()));
    drop_list_index_ = idx;
  }
  update();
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
  update();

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
  DrawKinPanel(p, g.panel, th.panel_radius);

  // 1. Essentials Grid (Zen/Arc top rounded tiles)
  if (essentials_.empty()) {
    QPainterPath zone;
    zone.addRoundedRect(g.essentials_area, th.card_radius, th.card_radius);
    p.fillPath(zone, drop_over_essentials_
                         ? QColor(th.accent.red(), th.accent.green(), th.accent.blue(), 40)
                         : QColor(255, 255, 255, 10));
    QPen dash_pen(drop_over_essentials_ ? th.accent : QColor(255, 255, 255, 28),
                  drop_over_essentials_ ? 1.5 : 1.0, Qt::DashLine);
    p.setPen(dash_pen);
    p.drawPath(zone);
    p.setFont(UiFont(9, QFont::Normal));
    p.setPen(drop_over_essentials_ ? th.text_primary : th.text_muted);
    p.drawText(g.essentials_area, Qt::AlignCenter,
               drop_over_essentials_ ? "Drop to pin as Essential" : "Drag tabs here for Essentials  (or press e)");
  } else {
    if (drop_over_essentials_) {
      QPainterPath glow;
      glow.addRoundedRect(g.essentials_area.adjusted(-4, -4, 4, 4), th.card_radius + 3, th.card_radius + 3);
      p.setPen(QPen(th.accent, 1.8));
      p.setBrush(QColor(th.accent.red(), th.accent.green(), th.accent.blue(), 22));
      p.drawPath(glow);
    }
    for (size_t i = 0; i < g.essential_rects.size() && i < essentials_.size(); ++i) {
      const auto& tab = essentials_[i];
      const QRect& tr = g.essential_rects[i];
      bool sel = (static_cast<int>(i) == selected_index_);
      bool active = (tab.id == active_tab_id_);
      QPainterPath tp;
      tp.addRoundedRect(tr, th.card_radius, th.card_radius);
      p.fillPath(tp, (sel || active) ? QColor(255, 255, 255, 34) : th.surface_card);
      if (sel || active) {
        p.setPen(QPen(sel ? th.accent : QColor(255, 255, 255, 45), sel ? 1.5 : 1.0));
        p.drawPath(tp);
      }
      QPixmap fav = LookupFavicon(visuals_, tab.id);
      DrawFaviconOrFallback(p, QRectF(tr.center().x() - 10, tr.center().y() - 10, 20, 20),
                            fav, th.text_primary);
    }
  }

  // 2. Space Header + "Clear"
  p.setBrush(th.accent);
  p.setPen(Qt::NoPen);
  p.drawEllipse(QPointF(g.space_header.left() + 6, g.space_header.center().y()), 4.0, 4.0);
  p.setFont(UiFont(10, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(g.space_header.adjusted(18, 0, -52, 0), Qt::AlignVCenter | Qt::AlignLeft, space_name_);

  p.setFont(UiFont(9, QFont::Normal));
  p.setPen(th.text_muted);
  p.drawText(g.clear_btn, Qt::AlignVCenter | Qt::AlignRight, "Clear");

  // Hairline divider
  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(g.space_header.left(), g.space_header.bottom() + 4,
             g.space_header.right(), g.space_header.bottom() + 4);

  // 3. "+ New Tab" row
  p.setFont(UiFont(12, QFont::Normal));
  p.setPen(th.text_secondary);
  p.drawText(QRect(g.new_tab_row.left() + 10, g.new_tab_row.top(), 18, g.new_tab_row.height()),
             Qt::AlignCenter, "+");
  p.setFont(UiFont(10, QFont::Normal));
  p.setPen(th.text_secondary);
  p.drawText(g.new_tab_row.adjusted(36, 0, -10, 0), Qt::AlignVCenter | Qt::AlignLeft, "New Tab");

  // 4. Regular Tabs List (Zen-style rounded pills + favicons)
  int ess_n = static_cast<int>(essentials_.size());
  for (size_t i = 0; i < g.tab_rects.size() && i < regular_tabs_.size(); ++i) {
    const auto& tab = regular_tabs_[i];
    const QRect& row = g.tab_rects[i];
    bool sel = (ess_n + static_cast<int>(i) == selected_index_);
    bool active = (tab.id == active_tab_id_);
    bool being_dragged = (dragging_ && drag_tab_id_ == tab.id);

    if (sel || active) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, sel ? th.selection_fill : QColor(255, 255, 255, 16));
    }

    p.save();
    if (being_dragged) p.setOpacity(0.35);
    QPixmap fav = LookupFavicon(visuals_, tab.id);
    DrawFaviconOrFallback(p, QRectF(row.left() + 10, row.center().y() - 8, 16, 16),
                          fav, sel ? th.text_primary : th.text_secondary);

    QString title = QString::fromStdString(tab.title.empty() ? tab.url : tab.title);
    p.setFont(UiFont(10, (sel || active) ? QFont::Medium : QFont::Normal));
    QFontMetrics fm(p.font());
    p.setPen((sel || active) ? th.text_primary : QColor(208, 214, 226));
    p.drawText(row.adjusted(36, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft,
               fm.elidedText(title, Qt::ElideRight, row.width() - 48));
    p.restore();
  }

  // Horizontal drag insertion indicator line
  if (dragging_ && drop_list_index_ >= 0) {
    int line_y = g.list_area.top() + drop_list_index_ * 40 - 2;
    p.setPen(QPen(th.accent, 2.0));
    p.drawLine(g.list_area.left() + 6, line_y, g.list_area.right() - 6, line_y);
    p.setBrush(th.accent);
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(g.list_area.left() + 6, line_y), 3.0, 3.0);
  }

  // 5. Bottom Space Switcher Strip (Zen style)
  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(g.footer_area.left() + 14, g.footer_area.top(),
             g.footer_area.right() - 14, g.footer_area.top());

  for (size_t i = 0; i < g.space_dot_rects.size() && i < spaces_.size(); ++i) {
    bool is_cur = (spaces_[i].id == active_space_id_);
    const QRect& sr = g.space_dot_rects[i];
    if (is_cur) {
      QPainterPath sp;
      sp.addRoundedRect(sr, 7, 7);
      p.fillPath(sp, th.selection_fill);
    }
    p.setFont(UiFont(9, is_cur ? QFont::DemiBold : QFont::Normal));
    p.setPen(is_cur ? th.text_primary : th.text_muted);
    p.drawText(sr, Qt::AlignCenter, QString::fromStdString(spaces_[i].name));
  }

  // "+" New Space button on bottom right
  p.setFont(UiFont(13, QFont::Normal));
  p.setPen(th.text_secondary);
  p.drawText(g.new_space_btn, Qt::AlignCenter, "+");

  // 6. Floating drag ghost pill tracking the cursor
  if (dragging_) {
    QRect ghost(drag_pos_.x() - 120, drag_pos_.y() - 18, 240, 34);
    QPainterPath gp;
    gp.addRoundedRect(ghost, 9, 9);
    p.fillPath(gp, th.surface_card);
    p.setPen(QPen(th.accent, 1.4));
    p.drawPath(gp);
    p.setFont(UiFont(9, QFont::Medium));
    p.setPen(th.text_primary);
    QFontMetrics fm(p.font());
    p.drawText(ghost.adjusted(12, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft,
               fm.elidedText(drag_tab_title_, Qt::ElideRight, ghost.width() - 24));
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
    if (item.kind == kin::PaletteResultKind::kOpenTab) {
      right_reserve = 112;
      p.setFont(UiFont(9, QFont::Normal));
      p.setPen(sel ? th.text_secondary : th.text_muted);
      p.drawText(QRect(row.right() - 108, row.top(), 96, row.height()),
                 Qt::AlignVCenter | Qt::AlignRight, "Switch to Tab  →");
    } else if (!item.shortcut.empty()) {
      right_reserve = 88;
      DrawKeycapBadge(p, row.right() - 10, row.center().y(), QString::fromStdString(item.shortcut));
    }

    QString title = QString::fromStdString(item.title);
    QString inline_sub;
    if (item.kind == kin::PaletteResultKind::kOpenTab) {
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
// KeybindsOverlay (`space k`) — Dead-Center
// ============================================================================

KeybindsOverlay::KeybindsOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  input_ = new QLineEdit(this);
  input_->setFont(UiFont(11, QFont::Normal));
  input_->setPlaceholderText("Search commands or shortcuts...");
  input_->setStyleSheet(CleanLineEditStylesheet(true));

  connect(input_, &QLineEdit::textChanged, this, [this]() { UpdateFilter(); });
}

QRect KeybindsOverlay::PanelRect() const {
  int w = std::min(640, width() - 80);
  int h = std::min(460, height() - 96);
  return QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

void KeybindsOverlay::Open(const kin::KeymapEngine& keymap, const QString& config_path) {
  keymap_ = &keymap;
  config_path_ = config_path;
  input_->clear();
  selected_index_ = 0;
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
  selected_index_ = 0;
  update();
}

void KeybindsOverlay::MoveSelection(int delta) {
  if (hits_.empty()) return;
  int n = static_cast<int>(hits_.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  update();
}

void KeybindsOverlay::resizeEvent(QResizeEvent*) {
  QRect r = PanelRect();
  input_->setGeometry(r.left() + 16, r.top() + 48, r.width() - 32, 34);
}

void KeybindsOverlay::mousePressEvent(QMouseEvent* event) {
  if (!PanelRect().contains(event->pos())) {
    if (on_dismiss) on_dismiss();
  }
}

void KeybindsOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = PanelRect();
  DrawKinPanel(p, r, th.panel_radius);

  p.setFont(UiFont(11, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(QRect(r.left() + 18, r.top() + 12, 220, 26), Qt::AlignVCenter | Qt::AlignLeft, "Keybindings");

  p.setFont(MonoFont(8, QFont::Normal));
  p.setPen(th.text_muted);
  p.drawText(QRect(r.left() + 200, r.top() + 12, r.width() - 218, 26),
             Qt::AlignVCenter | Qt::AlignRight, config_path_);

  int y = r.top() + 94;
  int row_h = 38;
  int max_rows = std::max(1, (r.height() - 106) / row_h);
  int start = std::max(0, selected_index_ - max_rows + 1);

  for (int i = start; i < static_cast<int>(hits_.size()) && (i - start) < max_rows; ++i) {
    const auto& h = hits_[i];
    bool sel = (i == selected_index_);
    QRect row(r.left() + 8, y, r.width() - 16, row_h - 4);
    if (sel) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, th.selection_fill);
    }

    p.setFont(UiFont(10, QFont::Normal));
    p.setPen(th.text_primary);
    p.drawText(QRect(row.left() + 12, row.top(), 240, row.height()),
               Qt::AlignVCenter | Qt::AlignLeft, QString::fromStdString(h.command.title));

    p.setFont(MonoFont(8, QFont::Normal));
    p.setPen(th.text_muted);
    p.drawText(QRect(row.left() + 260, row.top(), 190, row.height()),
               Qt::AlignVCenter | Qt::AlignLeft, QString::fromStdString(h.command.id));

    if (!h.shortcuts.empty()) {
      DrawKeycapBadge(p, row.right() - 10, row.center().y(), QString::fromStdString(h.shortcuts.front()));
    }
    y += row_h;
  }
}

// ============================================================================
// SettingsOverlay (`Ctrl+,` / `space ,`) — Dead-Center
// ============================================================================

SettingsOverlay::SettingsOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
}

QRect SettingsOverlay::PanelRect() const {
  int w = std::min(640, width() - 80);
  int h = 58 + static_cast<int>(rows_.size()) * 46 + 14;
  return QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

void SettingsOverlay::Open(std::vector<SettingRow> rows) {
  rows_ = std::move(rows);
  selected_index_ = 0;
  show();
  raise();
  update();
}

void SettingsOverlay::UpdateRows(std::vector<SettingRow> rows) {
  rows_ = std::move(rows);
  if (selected_index_ >= static_cast<int>(rows_.size())) selected_index_ = 0;
  update();
}

void SettingsOverlay::MoveSelection(int delta) {
  if (rows_.empty()) return;
  int n = static_cast<int>(rows_.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  update();
}

void SettingsOverlay::ActivateSelected() {
  if (rows_.empty() || selected_index_ < 0 || selected_index_ >= static_cast<int>(rows_.size())) return;
  if (on_activate_setting) on_activate_setting(rows_[selected_index_].id);
}

void SettingsOverlay::mousePressEvent(QMouseEvent* event) {
  QRect r = PanelRect();
  if (!r.contains(event->pos())) {
    if (on_dismiss) on_dismiss();
    return;
  }
  int idx = (event->pos().y() - (r.top() + 58)) / 46;
  if (idx >= 0 && idx < static_cast<int>(rows_.size())) {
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

  DrawSettingsIcon(p, QRectF(r.left() + 18, r.top() + 18, 18, 18), th.text_secondary);
  p.setFont(UiFont(12, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(QRect(r.left() + 44, r.top() + 12, 220, 30), Qt::AlignVCenter | Qt::AlignLeft, "Kin Settings");

  DrawKeycapBadge(p, r.right() - 16, r.top() + 27, "j/k  ·  ↵ toggle  ·  esc");

  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(r.left() + 14, r.top() + 52, r.right() - 14, r.top() + 52);

  int y = r.top() + 58;
  for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
    const auto& item = rows_[i];
    bool sel = (i == selected_index_);
    QRect row(r.left() + 8, y, r.width() - 16, 42);
    if (sel) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, th.selection_fill);
    }

    p.setFont(UiFont(10, sel ? QFont::Medium : QFont::Normal));
    p.setPen(th.text_primary);
    p.drawText(QRect(row.left() + 14, row.top(), 240, row.height()),
               Qt::AlignVCenter | Qt::AlignLeft, item.label);

    p.setFont(UiFont(9, QFont::Normal));
    p.setPen(th.text_muted);
    p.drawText(QRect(row.left() + 230, row.top(), 190, row.height()),
               Qt::AlignVCenter | Qt::AlignLeft, item.description);

    p.setFont(MonoFont(9, QFont::Medium));
    QFontMetrics vfm(p.font());
    int vw = vfm.horizontalAdvance(item.value) + 18;
    QRect vr(row.right() - vw - 10, row.center().y() - 12, vw, 24);
    QPainterPath vp;
    vp.addRoundedRect(vr, 6, 6);
    p.fillPath(vp, sel ? QColor(th.accent.red(), th.accent.green(), th.accent.blue(), 46)
                       : QColor(255, 255, 255, 14));
    p.setPen(sel ? th.text_primary : th.text_secondary);
    p.drawText(vr, Qt::AlignCenter, item.value);

    y += 46;
  }
}

}  // namespace kin_preview
