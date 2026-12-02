#include "daily_overlays.h"

#include <QDateTime>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>

namespace kin_preview {

namespace {

QString FormatRelativeTime(int64_t epoch_sec) {
  if (epoch_sec <= 0) return "";
  int64_t now = QDateTime::currentSecsSinceEpoch();
  int64_t diff = std::max<int64_t>(0, now - epoch_sec);
  if (diff < 60) return "just now";
  if (diff < 3600) return QString("%1m ago").arg(diff / 60);
  if (diff < 86400) return QString("%1h ago").arg(diff / 3600);
  if (diff < 86400 * 7) return QString("%1d ago").arg(diff / 86400);
  return QDateTime::fromSecsSinceEpoch(epoch_sec).toString("MMM d");
}

QString FormatBytes(int64_t b) {
  if (b < 0) return "?";
  if (b < 1024) return QString("%1 B").arg(b);
  if (b < 1024 * 1024) return QString("%1 KB").arg(b / 1024.0, 0, 'f', 1);
  if (b < 1024LL * 1024 * 1024) return QString("%1 MB").arg(b / (1024.0 * 1024.0), 0, 'f', 1);
  return QString("%1 GB").arg(b / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

}  // namespace

// ============================================================================
// HistoryOverlay (`Ctrl+H` / `space h`)
// ============================================================================

HistoryOverlay::HistoryOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  input_ = new QLineEdit(this);
  input_->setFont(UiFont(11, QFont::Normal));
  input_->setPlaceholderText("Search browsing history...");
  input_->setStyleSheet(CleanLineEditStylesheet(true));

  connect(input_, &QLineEdit::textChanged, this, [this]() { UpdateResults(); });
}

QRect HistoryOverlay::PanelRect() const {
  int w = std::min(700, width() - 80);
  int h = std::min(520, height() - 96);
  return QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

QRect HistoryOverlay::ClearButtonRect() const {
  QRect r = PanelRect();
  return QRect(r.right() - 88, r.top() + 14, 72, 24);
}

void HistoryOverlay::Open(const kin::BrowserDataStore& store) {
  store_ = &store;
  input_->clear();
  selected_index_ = 0;
  UpdateResults();
  show();
  raise();
  QRect r = PanelRect();
  input_->setGeometry(r.left() + 16, r.top() + 48, r.width() - 32, 34);
  input_->setFocus();
}

void HistoryOverlay::Refresh(const kin::BrowserDataStore& store) {
  store_ = &store;
  UpdateResults();
}

void HistoryOverlay::UpdateResults() {
  if (!store_) return;
  entries_ = store_->SearchHistory(input_->text().toStdString(), 100);
  if (selected_index_ >= static_cast<int>(entries_.size())) {
    selected_index_ = std::max(0, static_cast<int>(entries_.size()) - 1);
  }
  update();
}

void HistoryOverlay::MoveSelection(int delta) {
  if (entries_.empty()) return;
  int n = static_cast<int>(entries_.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  update();
}

void HistoryOverlay::OpenSelected() {
  if (entries_.empty() || selected_index_ < 0 || selected_index_ >= static_cast<int>(entries_.size())) return;
  if (on_open_url) on_open_url(QString::fromStdString(entries_[selected_index_].url));
}

void HistoryOverlay::DeleteSelected() {
  if (entries_.empty() || selected_index_ < 0 || selected_index_ >= static_cast<int>(entries_.size())) return;
  if (on_delete_url) on_delete_url(QString::fromStdString(entries_[selected_index_].url));
}

void HistoryOverlay::resizeEvent(QResizeEvent*) {
  QRect r = PanelRect();
  input_->setGeometry(r.left() + 16, r.top() + 48, r.width() - 32, 34);
}

void HistoryOverlay::mousePressEvent(QMouseEvent* event) {
  QRect r = PanelRect();
  if (!r.contains(event->pos())) {
    if (on_dismiss) on_dismiss();
    return;
  }
  if (ClearButtonRect().contains(event->pos())) {
    if (on_clear_all) on_clear_all();
    return;
  }
  int list_top = r.top() + 94;
  int row_h = 42;
  int max_rows = std::max(1, (r.height() - 108) / row_h);
  int start = std::max(0, selected_index_ - max_rows + 1);
  int slot = (event->pos().y() - list_top) / row_h;
  int idx = start + slot;
  if (slot >= 0 && idx >= 0 && idx < static_cast<int>(entries_.size())) {
    selected_index_ = idx;
    OpenSelected();
  }
}

void HistoryOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = PanelRect();
  DrawKinPanel(p, r, th.panel_radius);

  p.setFont(UiFont(12, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(QRect(r.left() + 18, r.top() + 12, 220, 28), Qt::AlignVCenter | Qt::AlignLeft,
             QString("History  (%1)").arg(entries_.size()));

  QRect cb = ClearButtonRect();
  QPainterPath cbp;
  cbp.addRoundedRect(cb, 6, 6);
  p.fillPath(cbp, QColor(255, 255, 255, 14));
  p.setFont(UiFont(9, QFont::Medium));
  p.setPen(th.text_secondary);
  p.drawText(cb, Qt::AlignCenter, "Clear All");

  if (entries_.empty()) {
    p.setFont(UiFont(10, QFont::Normal));
    p.setPen(th.text_muted);
    p.drawText(r.adjusted(20, 96, -20, -20), Qt::AlignCenter,
               "No matching browsing history yet");
    return;
  }

  int y = r.top() + 94;
  int row_h = 42;
  int max_rows = std::max(1, (r.height() - 108) / row_h);
  int start = std::max(0, selected_index_ - max_rows + 1);

  for (int i = start; i < static_cast<int>(entries_.size()) && (i - start) < max_rows; ++i) {
    const auto& h = entries_[i];
    bool sel = (i == selected_index_);
    QRect row(r.left() + 8, y, r.width() - 16, row_h - 4);
    if (sel) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, th.selection_fill);
    }

    DrawGlobeIcon(p, QRectF(row.left() + 12, row.center().y() - 8, 16, 16),
                  sel ? th.text_primary : th.text_secondary);

    QString title = QString::fromStdString(h.title.empty() ? h.url : h.title);
    QString dom = FormatDomain(h.url);
    QString when = FormatRelativeTime(h.last_visit_sec);

    int right_reserve = 82;
    int text_x = row.left() + 38;
    int avail_w = row.right() - right_reserve - text_x;

    p.setFont(UiFont(10, sel ? QFont::Medium : QFont::Normal));
    QFontMetrics tfm(p.font());
    int title_max = std::min(avail_w, std::max(200, (avail_w * 2) / 3));
    QString elided_t = tfm.elidedText(title, Qt::ElideRight, title_max);
    int tw = tfm.horizontalAdvance(elided_t);
    p.setPen(sel ? th.text_primary : QColor(216, 221, 232));
    p.drawText(QRect(text_x, row.top(), tw + 4, row.height()), Qt::AlignVCenter | Qt::AlignLeft, elided_t);

    int dom_x = text_x + tw + 8;
    int dom_w = row.right() - right_reserve - dom_x;
    if (dom_w > 48) {
      p.setFont(UiFont(9, QFont::Normal));
      QFontMetrics dfm(p.font());
      p.setPen(th.text_muted);
      p.drawText(QRect(dom_x, row.top(), dom_w, row.height()), Qt::AlignVCenter | Qt::AlignLeft,
                 dfm.elidedText("— " + dom, Qt::ElideRight, dom_w));
    }

    p.setFont(MonoFont(8, QFont::Normal));
    p.setPen(th.text_muted);
    p.drawText(QRect(row.right() - 76, row.top(), 66, row.height()), Qt::AlignVCenter | Qt::AlignRight, when);

    y += row_h;
  }
}

// ============================================================================
// DownloadsOverlay (`Ctrl+J` / `space d`)
// ============================================================================

DownloadsOverlay::DownloadsOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
}

QRect DownloadsOverlay::PanelRect() const {
  int w = std::min(680, width() - 80);
  int h = std::min(460, height() - 96);
  return QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

QRect DownloadsOverlay::ClearButtonRect() const {
  QRect r = PanelRect();
  return QRect(r.right() - 108, r.top() + 14, 92, 24);
}

void DownloadsOverlay::Open(const kin::BrowserDataStore& store) {
  Refresh(store);
  selected_index_ = 0;
  show();
  raise();
}

void DownloadsOverlay::Refresh(const kin::BrowserDataStore& store) {
  downloads_ = store.downloads();
  if (selected_index_ >= static_cast<int>(downloads_.size())) {
    selected_index_ = std::max(0, static_cast<int>(downloads_.size()) - 1);
  }
  update();
}

void DownloadsOverlay::MoveSelection(int delta) {
  if (downloads_.empty()) return;
  int n = static_cast<int>(downloads_.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  update();
}

void DownloadsOverlay::ActivateSelected() {
  if (downloads_.empty() || selected_index_ < 0 || selected_index_ >= static_cast<int>(downloads_.size())) return;
  const auto& d = downloads_[selected_index_];
  if (d.state == "in_progress") {
    if (on_cancel_download) on_cancel_download(d.id);
  } else if (d.state == "completed" && !d.save_path.empty()) {
    if (on_open_file) on_open_file(QString::fromStdString(d.save_path));
  }
}

void DownloadsOverlay::mousePressEvent(QMouseEvent* event) {
  QRect r = PanelRect();
  if (!r.contains(event->pos())) {
    if (on_dismiss) on_dismiss();
    return;
  }
  if (ClearButtonRect().contains(event->pos())) {
    if (on_clear_finished) on_clear_finished();
    return;
  }
  int idx = (event->pos().y() - (r.top() + 60)) / 56;
  if (idx >= 0 && idx < static_cast<int>(downloads_.size())) {
    selected_index_ = idx;
    ActivateSelected();
  }
}

void DownloadsOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = PanelRect();
  DrawKinPanel(p, r, th.panel_radius);

  p.setFont(UiFont(12, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(QRect(r.left() + 18, r.top() + 12, 220, 28), Qt::AlignVCenter | Qt::AlignLeft, "Downloads");

  QRect cb = ClearButtonRect();
  QPainterPath cbp;
  cbp.addRoundedRect(cb, 6, 6);
  p.fillPath(cbp, QColor(255, 255, 255, 14));
  p.setFont(UiFont(9, QFont::Medium));
  p.setPen(th.text_secondary);
  p.drawText(cb, Qt::AlignCenter, "Clear Finished");

  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(r.left() + 14, r.top() + 50, r.right() - 14, r.top() + 50);

  if (downloads_.empty()) {
    p.setFont(UiFont(10, QFont::Normal));
    p.setPen(th.text_muted);
    p.drawText(r.adjusted(20, 56, -20, -20), Qt::AlignCenter,
               "No downloads yet — files save to ~/Downloads");
    return;
  }

  int y = r.top() + 58;
  int row_h = 56;
  int max_rows = std::max(1, (r.height() - 72) / row_h);
  int start = std::max(0, selected_index_ - max_rows + 1);

  for (int i = start; i < static_cast<int>(downloads_.size()) && (i - start) < max_rows; ++i) {
    const auto& d = downloads_[i];
    bool sel = (i == selected_index_);
    QRect row(r.left() + 10, y, r.width() - 20, row_h - 6);
    if (sel) {
      QPainterPath rp;
      rp.addRoundedRect(row, th.row_radius, th.row_radius);
      p.fillPath(rp, th.selection_fill);
    }

    p.setFont(UiFont(10, QFont::Medium));
    p.setPen(th.text_primary);
    QFontMetrics fm(p.font());
    QString fname = QString::fromStdString(d.filename.empty() ? d.url : d.filename);
    p.drawText(QRect(row.left() + 14, row.top() + 6, row.width() - 140, 20),
               Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(fname, Qt::ElideMiddle, row.width() - 140));

    QString sub = FormatBytes(d.bytes_received);
    if (d.bytes_total > 0) sub += " / " + FormatBytes(d.bytes_total);
    sub += "  ·  " + QString::fromStdString(d.state);
    p.setFont(MonoFont(8, QFont::Normal));
    p.setPen(d.state == "completed" ? th.accent_green
                                    : (d.state == "in_progress" ? th.accent : th.text_muted));
    p.drawText(QRect(row.left() + 14, row.top() + 26, row.width() - 140, 18),
               Qt::AlignVCenter | Qt::AlignLeft, sub);

    if (d.state == "in_progress" && d.bytes_total > 0) {
      double pct = std::clamp(static_cast<double>(d.bytes_received) / static_cast<double>(d.bytes_total), 0.0, 1.0);
      QRect bar(row.left() + 14, row.bottom() - 4, row.width() - 28, 3);
      p.fillRect(bar, QColor(255, 255, 255, 22));
      p.fillRect(QRect(bar.left(), bar.top(), static_cast<int>(bar.width() * pct), 3), th.accent);
    }

    DrawKeycapBadge(p, row.right() - 12, row.center().y(),
                    d.state == "in_progress" ? "↵ cancel" : "↵ open");
    y += row_h;
  }
}

// ============================================================================
// OnboardingOverlay (`space o` + first-run browser importer)
// ============================================================================

OnboardingOverlay::OnboardingOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
}

QRect OnboardingOverlay::PanelRect() const {
  int w = std::min(660, width() - 80);
  int h = std::min(490, height() - 96);
  return QRect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

QRect OnboardingOverlay::ImportBtnRect() const {
  QRect r = PanelRect();
  return QRect(r.right() - 296, r.bottom() - 52, 168, 34);
}

QRect OnboardingOverlay::DoneBtnRect() const {
  QRect r = PanelRect();
  return QRect(r.right() - 116, r.bottom() - 52, 96, 34);
}

void OnboardingOverlay::Open(std::vector<kin::DetectedBrowserProfile> profiles) {
  profiles_ = std::move(profiles);
  selected_index_ = 0;
  status_message_.clear();
  show();
  raise();
  update();
}

void OnboardingOverlay::MoveSelection(int delta) {
  if (profiles_.empty()) return;
  int n = static_cast<int>(profiles_.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  update();
}

void OnboardingOverlay::TriggerImportSelected() {
  if (profiles_.empty()) {
    if (on_finish) on_finish();
    return;
  }
  if (selected_index_ >= 0 && selected_index_ < static_cast<int>(profiles_.size())) {
    if (on_import_profile) on_import_profile(profiles_[selected_index_]);
  }
}

void OnboardingOverlay::SetStatusMessage(const QString& msg) {
  status_message_ = msg;
  update();
}

void OnboardingOverlay::mousePressEvent(QMouseEvent* event) {
  QRect r = PanelRect();
  if (!r.contains(event->pos())) {
    if (on_finish) on_finish();
    return;
  }
  if (DoneBtnRect().contains(event->pos())) {
    if (on_finish) on_finish();
    return;
  }
  if (!profiles_.empty() && ImportBtnRect().contains(event->pos())) {
    TriggerImportSelected();
    return;
  }
  int idx = (event->pos().y() - (r.top() + 106)) / 54;
  if (idx >= 0 && idx < static_cast<int>(profiles_.size())) {
    selected_index_ = idx;
    update();
  }
}

void OnboardingOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = PanelRect();
  DrawKinPanel(p, r, th.panel_radius);

  p.setFont(UiFont(15, QFont::DemiBold));
  p.setPen(th.text_primary);
  p.drawText(QRect(r.left() + 24, r.top() + 20, r.width() - 48, 28), Qt::AlignLeft | Qt::AlignVCenter,
             "Import Browser Data");

  p.setFont(UiFont(10, QFont::Normal));
  p.setPen(th.text_secondary);
  p.drawText(QRect(r.left() + 24, r.top() + 50, r.width() - 48, 36),
             Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
             "Select a profile to import history, bookmarks, cookies, and extensions.");

  p.setPen(QPen(th.divider, 1.0));
  p.drawLine(r.left() + 20, r.top() + 94, r.right() - 20, r.top() + 94);

  if (profiles_.empty()) {
    p.setFont(UiFont(10, QFont::Normal));
    p.setPen(th.text_muted);
    p.drawText(r.adjusted(24, 108, -24, -84), Qt::AlignCenter,
               "No browser profiles detected.");
  } else {
    int y = r.top() + 106;
    int max_rows = std::max(1, (r.height() - 196) / 54);
    for (int i = 0; i < static_cast<int>(profiles_.size()) && i < max_rows; ++i) {
      const auto& pr = profiles_[i];
      bool sel = (i == selected_index_);
      QRect row(r.left() + 16, y, r.width() - 32, 48);
      if (sel) {
        QPainterPath rp;
        rp.addRoundedRect(row, th.row_radius, th.row_radius);
        p.fillPath(rp, th.selection_fill);
        p.setPen(QPen(th.accent, 1.2));
        p.drawPath(rp);
      }

      p.setFont(UiFont(10, QFont::DemiBold));
      p.setPen(th.text_primary);
      p.drawText(QRect(row.left() + 14, row.top() + 6, row.width() - 28, 18),
                 Qt::AlignVCenter | Qt::AlignLeft,
                 QString::fromStdString(pr.browser_name + "  —  " + pr.profile_name));

      QStringList avail;
      if (pr.has_history) avail << "History";
      if (pr.has_bookmarks) avail << "Bookmarks";
      if (pr.has_cookies) avail << "Cookies";
      if (pr.has_extensions) avail << "Extensions";
      p.setFont(MonoFont(8, QFont::Normal));
      p.setPen(th.text_muted);
      p.drawText(QRect(row.left() + 14, row.top() + 25, row.width() - 28, 16),
                 Qt::AlignVCenter | Qt::AlignLeft, avail.join("  ·  "));
      y += 54;
    }
  }

  if (!status_message_.isEmpty()) {
    p.setFont(UiFont(9, QFont::Medium));
    p.setPen(th.accent_green);
    p.drawText(QRect(r.left() + 24, r.bottom() - 82, r.width() - 48, 22),
               Qt::AlignVCenter | Qt::AlignLeft, status_message_);
  }

  // Bottom action buttons (unified outline/ghost component library)
  QFont btn_font = UiFont(10, QFont::Medium);
  if (!profiles_.empty()) {
    DrawKinButton(p, ImportBtnRect(), "Import Selected  ↵", KinButtonVariant::kOutline, {false, true, false}, 8, &btn_font);
  }
  DrawKinButton(p, DoneBtnRect(), status_message_.isEmpty() ? "Skip" : "Done",
                KinButtonVariant::kOutline, {false, false, false}, 8, &btn_font);
}

// ============================================================================
// ContextMenuOverlay — Native Kin Vibrancy Right-Click Menu
// ============================================================================

ContextMenuOverlay::ContextMenuOverlay(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  setMouseTracking(true);
}

QRect ContextMenuOverlay::MenuRect() const {
  const int w = 248;
  int h = 12;
  for (const auto& it : items_) {
    h += it.is_separator ? 9 : 32;
  }
  int x = anchor_.x();
  int y = anchor_.y();
  if (x + w > width() - 12) x = std::max(12, anchor_.x() - w);
  if (y + h > height() - 12) y = std::max(12, height() - h - 12);
  return QRect(x, y, w, h);
}

int ContextMenuOverlay::RowAtY(int y) const {
  QRect r = MenuRect();
  int cy = r.top() + 6;
  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    int rh = items_[i].is_separator ? 9 : 32;
    if (!items_[i].is_separator && items_[i].enabled && y >= cy && y < cy + rh) {
      return i;
    }
    cy += rh;
  }
  return -1;
}

void ContextMenuOverlay::OpenAt(const QPoint& pos, std::vector<ContextMenuItem> items) {
  anchor_ = pos;
  items_ = std::move(items);
  hovered_index_ = -1;
  show();
  raise();
  update();
}

void ContextMenuOverlay::MoveSelection(int delta) {
  if (items_.empty()) return;
  int n = static_cast<int>(items_.size());
  int cur = (hovered_index_ < 0) ? (delta > 0 ? -1 : n) : hovered_index_;
  for (int step = 0; step < n; ++step) {
    cur = (cur + delta + n) % n;
    if (!items_[cur].is_separator && items_[cur].enabled) {
      hovered_index_ = cur;
      update();
      return;
    }
  }
}

void ContextMenuOverlay::TriggerSelected() {
  if (hovered_index_ >= 0 && hovered_index_ < static_cast<int>(items_.size())) {
    const auto& it = items_[hovered_index_];
    if (!it.is_separator && it.enabled && it.action) {
      auto fn = it.action;
      hide();
      fn();
      return;
    }
  }
  if (on_dismiss) on_dismiss();
}

void ContextMenuOverlay::mouseMoveEvent(QMouseEvent* event) {
  QRect r = MenuRect();
  int next = r.contains(event->pos()) ? RowAtY(event->pos().y()) : -1;
  if (next != hovered_index_) {
    hovered_index_ = next;
    update();
  }
}

void ContextMenuOverlay::mousePressEvent(QMouseEvent* event) {
  QRect r = MenuRect();
  if (!r.contains(event->pos())) {
    if (on_dismiss) on_dismiss();
    return;
  }
  int idx = RowAtY(event->pos().y());
  if (idx >= 0) {
    hovered_index_ = idx;
    TriggerSelected();
  }
}

void ContextMenuOverlay::paintEvent(QPaintEvent*) {
  const auto& th = KinTheme::Current();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  QRect r = MenuRect();
  DrawKinPanel(p, r, 12);

  int y = r.top() + 6;
  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    const auto& it = items_[i];
    if (it.is_separator) {
      p.setPen(QPen(th.divider, 1.0));
      p.drawLine(r.left() + 10, y + 4, r.right() - 10, y + 4);
      y += 9;
      continue;
    }

    QRect row(r.left() + 6, y, r.width() - 12, 30);
    bool sel = (i == hovered_index_) && it.enabled;
    if (sel) {
      QPainterPath rp;
      rp.addRoundedRect(row, 7, 7);
      p.fillPath(rp, th.selection_fill);
    }

    p.setFont(UiFont(9, sel ? QFont::Medium : QFont::Normal));
    p.setPen(!it.enabled ? th.text_muted : (sel ? th.text_primary : QColor(220, 224, 234)));
    int right_pad = it.shortcut.isEmpty() ? 10 : 72;
    p.drawText(row.adjusted(10, 0, -right_pad, 0), Qt::AlignVCenter | Qt::AlignLeft, it.label);

    if (!it.shortcut.isEmpty()) {
      DrawKeycapBadge(p, row.right() - 8, row.center().y(), it.shortcut);
    }
    y += 32;
  }
}

}  // namespace kin_preview
