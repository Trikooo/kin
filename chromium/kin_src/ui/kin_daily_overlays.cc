#include "kin/ui/kin_daily_overlays.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string_view>

#include "base/strings/utf_string_conversions.h"
#include "cc/paint/paint_flags.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/text_elider.h"
#include "ui/gfx/text_utils.h"

namespace kin_ui {

namespace {

std::u16string FormatRelativeTime(int64_t epoch_sec) {
  if (epoch_sec <= 0) return {};
  int64_t now = static_cast<int64_t>(std::time(nullptr));
  int64_t diff = std::max<int64_t>(0, now - epoch_sec);
  if (diff < 60) return u"just now";
  if (diff < 3600) {
    return base::UTF8ToUTF16(std::to_string(diff / 60) + "m ago");
  }
  if (diff < 86400) {
    return base::UTF8ToUTF16(std::to_string(diff / 3600) + "h ago");
  }
  if (diff < 86400 * 7) {
    return base::UTF8ToUTF16(std::to_string(diff / 86400) + "d ago");
  }
  std::time_t tt = static_cast<std::time_t>(epoch_sec);
  struct tm tm_buf {};
  localtime_r(&tt, &tm_buf);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%b %e", &tm_buf);
  return base::UTF8ToUTF16(std::string_view(buf));
}

std::u16string FormatBytes(int64_t b) {
  if (b < 0) return u"?";
  char buf[48];
  if (b < 1024) {
    std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(b));
  } else if (b < 1024 * 1024) {
    std::snprintf(buf, sizeof(buf), "%.1f KB", b / 1024.0);
  } else if (b < 1024LL * 1024 * 1024) {
    std::snprintf(buf, sizeof(buf), "%.1f MB", b / (1024.0 * 1024.0));
  } else {
    std::snprintf(buf, sizeof(buf), "%.2f GB", b / (1024.0 * 1024.0 * 1024.0));
  }
  return base::UTF8ToUTF16(std::string_view(buf));
}

void DrawElidedLeft(gfx::Canvas* canvas,
                    const std::u16string& text,
                    const gfx::FontList& font,
                    SkColor color,
                    const gfx::Rect& bounds) {
  if (bounds.width() <= 4 || text.empty()) return;
  canvas->DrawStringRectWithFlags(
      gfx::ElideText(text, font, bounds.width(), gfx::ELIDE_TAIL), font, color,
      bounds,
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

}  // namespace

// ============================================================================
// KinHistoryOverlay
// ============================================================================

KinHistoryOverlay::KinHistoryOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);

  backdrop_ = AddChildView(std::make_unique<views::View>());
  input_ = AddChildView(std::make_unique<KinTextfield>(14));
  input_->SetPlaceholderText(u"Search browsing history...");
  input_->set_controller(this);
}

KinHistoryOverlay::~KinHistoryOverlay() = default;

gfx::Rect KinHistoryOverlay::PanelRect() const {
  int w = std::min(700, std::max(380, width() - 80));
  int h = std::min(520, std::max(320, height() - 96));
  return gfx::Rect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

gfx::Rect KinHistoryOverlay::ChromeHistoryBtnRect() const {
  gfx::Rect r = PanelRect();
  return gfx::Rect(r.right() - 134, r.y() + 14, 118, 24);
}

int KinHistoryOverlay::MaxVisibleRows() const {
  return std::max(1, (PanelRect().height() - 108) / 42);
}

void KinHistoryOverlay::EnsureSelectionVisible() {
  int visible = MaxVisibleRows();
  int max_off = std::max(0, static_cast<int>(entries_.size()) - visible);
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
  if (selected_index_ < scroll_offset_) {
    scroll_offset_ = selected_index_;
  } else if (selected_index_ >= scroll_offset_ + visible) {
    scroll_offset_ = selected_index_ - visible + 1;
  }
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
}

void KinHistoryOverlay::Open(std::vector<kin::HistoryEntry> entries) {
  entries_ = std::move(entries);
  input_->SetText(u"");
  selected_index_ = 0;
  scroll_offset_ = 0;
  SetVisible(true);
  gfx::Rect r = PanelRect();
  ConfigureBackdropBlurView(backdrop_, r);
  input_->SetBoundsRect(gfx::Rect(r.x() + 16, r.y() + 48, r.width() - 32, 34));
  input_->FocusWithoutLeakingChar();
  SchedulePaint();
}

void KinHistoryOverlay::SetEntries(std::vector<kin::HistoryEntry> entries) {
  entries_ = std::move(entries);
  if (selected_index_ >= static_cast<int>(entries_.size())) {
    selected_index_ = std::max(0, static_cast<int>(entries_.size()) - 1);
  }
  EnsureSelectionVisible();
  SchedulePaint();
}

void KinHistoryOverlay::MoveSelection(int delta) {
  if (entries_.empty()) return;
  int n = static_cast<int>(entries_.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  EnsureSelectionVisible();
  SchedulePaint();
}

void KinHistoryOverlay::OpenSelected() {
  if (entries_.empty() || selected_index_ < 0 ||
      selected_index_ >= static_cast<int>(entries_.size())) {
    return;
  }
  if (on_open_url) on_open_url(entries_[selected_index_].url);
}

void KinHistoryOverlay::DeleteSelected() {
  if (entries_.empty() || selected_index_ < 0 ||
      selected_index_ >= static_cast<int>(entries_.size())) {
    return;
  }
  if (on_delete_url) on_delete_url(entries_[selected_index_].url);
}

void KinHistoryOverlay::Layout(PassKey) {
  gfx::Rect r = PanelRect();
  ConfigureBackdropBlurView(backdrop_, r);
  input_->SetBoundsRect(gfx::Rect(r.x() + 16, r.y() + 48, r.width() - 32, 34));
  EnsureSelectionVisible();
}

void KinHistoryOverlay::ContentsChanged(views::Textfield*,
                                        const std::u16string& text) {
  selected_index_ = 0;
  scroll_offset_ = 0;
  if (on_query_changed) on_query_changed(text);
}

bool KinHistoryOverlay::HandleKeyEvent(views::Textfield*,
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
    OpenSelected();
    return true;
  }
  if (key_event.key_code() == ui::VKEY_ESCAPE) {
    if (on_dismiss) on_dismiss();
    return true;
  }
  return false;
}

bool KinHistoryOverlay::OnMouseWheel(const ui::MouseWheelEvent& event) {
  if (!PanelRect().Contains(event.location())) return false;
  int max_off = std::max(0, static_cast<int>(entries_.size()) - MaxVisibleRows());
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

bool KinHistoryOverlay::OnMousePressed(const ui::MouseEvent& event) {
  gfx::Rect r = PanelRect();
  const gfx::Point pt = event.location();
  if (!r.Contains(pt)) {
    if (on_dismiss) on_dismiss();
    return true;
  }
  if (ChromeHistoryBtnRect().Contains(pt)) {
    if (on_open_chrome_history) on_open_chrome_history();
    return true;
  }
  int list_top = r.y() + 94;
  int slot = (pt.y() - list_top) / 42;
  int idx = scroll_offset_ + slot;
  if (slot >= 0 && slot < MaxVisibleRows() && idx >= 0 &&
      idx < static_cast<int>(entries_.size())) {
    selected_index_ = idx;
    OpenSelected();
  }
  return true;
}

void KinHistoryOverlay::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  gfx::Rect r = PanelRect();
  DrawKinPanel(canvas, r, th.panel_radius, /*has_live_blur_layer=*/true);

  std::u16string hdr =
      u"History  (" + base::UTF8ToUTF16(std::to_string(entries_.size())) + u")";
  canvas->DrawStringRectWithFlags(
      hdr, UiFont(15, gfx::Font::Weight::SEMIBOLD), th.text_primary,
      gfx::Rect(r.x() + 18, r.y() + 12, 220, 28),
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

  DrawKinButton(canvas, ChromeHistoryBtnRect(), u"chrome://history",
                KinButtonVariant::kOutline, {}, 6);

  DrawKinInputShell(canvas,
                    gfx::Rect(r.x() + 16, r.y() + 48, r.width() - 32, 34),
                    input_->HasFocus(), false, 9);

  if (entries_.empty()) {
    canvas->DrawStringRectWithFlags(
        u"No matching browsing history", UiFont(13), th.text_muted,
        gfx::Rect(r.x() + 20, r.y() + 96, r.width() - 40, r.height() - 116),
        gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    return;
  }

  int y = r.y() + 94;
  const int row_h = 42;
  const int max_rows = MaxVisibleRows();

  for (int i = scroll_offset_;
       i < static_cast<int>(entries_.size()) && (i - scroll_offset_) < max_rows;
       ++i) {
    const auto& h = entries_[i];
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

    DrawGlobeIcon(canvas,
                  gfx::RectF(row.x() + 12.0f, row.CenterPoint().y() - 8.0f,
                             static_cast<float>(th.icon_md),
                             static_cast<float>(th.icon_md)),
                  sel ? th.text_primary : th.text_secondary);

    std::u16string title =
        base::UTF8ToUTF16(h.title.empty() ? h.url : h.title);
    std::u16string dom = base::UTF8ToUTF16(FormatDomain(h.url));
    std::u16string when = FormatRelativeTime(h.last_visit_sec);

    const int right_reserve = 82;
    const int text_x = row.x() + 38;
    const int avail_w = row.right() - right_reserve - text_x;
    const gfx::FontList tf =
        UiFont(13, sel ? gfx::Font::Weight::MEDIUM : gfx::Font::Weight::NORMAL);
    const int title_max =
        std::min(avail_w, std::max(200, (avail_w * 2) / 3));
    const std::u16string elided_t =
        gfx::ElideText(title, tf, std::max(16, title_max), gfx::ELIDE_TAIL);
    const int tw = gfx::GetStringWidth(elided_t, tf);

    canvas->DrawStringRectWithFlags(
        elided_t, tf, sel ? th.text_primary : SkColorSetRGB(216, 221, 232),
        gfx::Rect(text_x, row.y(), tw + 4, row.height()),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

    int dom_x = text_x + tw + 8;
    int dom_w = row.right() - right_reserve - dom_x;
    if (dom_w > 48) {
      DrawElidedLeft(canvas, u"— " + dom, UiFont(12), th.text_muted,
                     gfx::Rect(dom_x, row.y(), dom_w, row.height()));
    }

    canvas->DrawStringRectWithFlags(
        when, MonoFont(11, gfx::Font::Weight::NORMAL), th.text_muted,
        gfx::Rect(row.right() - 76, row.y(), 66, row.height()),
        gfx::Canvas::TEXT_ALIGN_RIGHT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

    y += row_h;
  }
}

BEGIN_METADATA(KinHistoryOverlay)
END_METADATA

// ============================================================================
// KinDownloadsOverlay
// ============================================================================

KinDownloadsOverlay::KinDownloadsOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);
  backdrop_ = AddChildView(std::make_unique<views::View>());
}

KinDownloadsOverlay::~KinDownloadsOverlay() = default;

gfx::Rect KinDownloadsOverlay::PanelRect() const {
  int w = std::min(680, std::max(380, width() - 80));
  int h = std::min(460, std::max(300, height() - 96));
  return gfx::Rect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

gfx::Rect KinDownloadsOverlay::ChromeDownloadsBtnRect() const {
  gfx::Rect r = PanelRect();
  return gfx::Rect(r.right() - 152, r.y() + 14, 136, 24);
}

int KinDownloadsOverlay::MaxVisibleRows() const {
  return std::max(1, (PanelRect().height() - 72) / 56);
}

void KinDownloadsOverlay::EnsureSelectionVisible() {
  int visible = MaxVisibleRows();
  int max_off = std::max(0, static_cast<int>(downloads_.size()) - visible);
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
  if (selected_index_ < scroll_offset_) {
    scroll_offset_ = selected_index_;
  } else if (selected_index_ >= scroll_offset_ + visible) {
    scroll_offset_ = selected_index_ - visible + 1;
  }
  scroll_offset_ = std::clamp(scroll_offset_, 0, max_off);
}

void KinDownloadsOverlay::Open(std::vector<kin::DownloadEntry> downloads) {
  downloads_ = std::move(downloads);
  selected_index_ = 0;
  scroll_offset_ = 0;
  SetVisible(true);
  ConfigureBackdropBlurView(backdrop_, PanelRect());
  SchedulePaint();
}

void KinDownloadsOverlay::Refresh(std::vector<kin::DownloadEntry> downloads) {
  downloads_ = std::move(downloads);
  if (selected_index_ >= static_cast<int>(downloads_.size())) {
    selected_index_ = std::max(0, static_cast<int>(downloads_.size()) - 1);
  }
  EnsureSelectionVisible();
  SchedulePaint();
}

void KinDownloadsOverlay::MoveSelection(int delta) {
  if (downloads_.empty()) return;
  int n = static_cast<int>(downloads_.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  EnsureSelectionVisible();
  SchedulePaint();
}

void KinDownloadsOverlay::ActivateSelected() {
  if (downloads_.empty() || selected_index_ < 0 ||
      selected_index_ >= static_cast<int>(downloads_.size())) {
    return;
  }
  const auto& d = downloads_[selected_index_];
  if (d.state == "in_progress") {
    if (on_cancel_download) on_cancel_download(d.id);
  } else if (d.state == "completed" && !d.save_path.empty()) {
    if (on_open_file) on_open_file(d.save_path);
  }
}

void KinDownloadsOverlay::Layout(PassKey) {
  ConfigureBackdropBlurView(backdrop_, PanelRect());
  EnsureSelectionVisible();
}

bool KinDownloadsOverlay::OnMouseWheel(const ui::MouseWheelEvent& event) {
  if (!PanelRect().Contains(event.location())) return false;
  int max_off =
      std::max(0, static_cast<int>(downloads_.size()) - MaxVisibleRows());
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

bool KinDownloadsOverlay::OnMousePressed(const ui::MouseEvent& event) {
  gfx::Rect r = PanelRect();
  const gfx::Point pt = event.location();
  if (!r.Contains(pt)) {
    if (on_dismiss) on_dismiss();
    return true;
  }
  if (ChromeDownloadsBtnRect().Contains(pt)) {
    if (on_open_chrome_downloads) on_open_chrome_downloads();
    return true;
  }
  int slot = (pt.y() - (r.y() + 60)) / 56;
  int idx = scroll_offset_ + slot;
  if (slot >= 0 && slot < MaxVisibleRows() && idx >= 0 &&
      idx < static_cast<int>(downloads_.size())) {
    selected_index_ = idx;
    ActivateSelected();
  }
  return true;
}

void KinDownloadsOverlay::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  gfx::Rect r = PanelRect();
  DrawKinPanel(canvas, r, th.panel_radius, /*has_live_blur_layer=*/true);

  canvas->DrawStringRectWithFlags(
      u"Downloads", UiFont(15, gfx::Font::Weight::SEMIBOLD), th.text_primary,
      gfx::Rect(r.x() + 18, r.y() + 12, 220, 28),
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

  DrawKinButton(canvas, ChromeDownloadsBtnRect(), u"chrome://downloads",
                KinButtonVariant::kOutline, {}, 6);

  canvas->DrawLine(gfx::PointF(r.x() + 14.0f, r.y() + 50.0f),
                   gfx::PointF(r.right() - 14.0f, r.y() + 50.0f), th.divider);

  if (downloads_.empty()) {
    canvas->DrawStringRectWithFlags(
        u"No downloads yet", UiFont(13), th.text_muted,
        gfx::Rect(r.x() + 20, r.y() + 56, r.width() - 40, r.height() - 76),
        gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    return;
  }

  int y = r.y() + 58;
  const int row_h = 56;
  const int max_rows = MaxVisibleRows();

  for (int i = scroll_offset_;
       i < static_cast<int>(downloads_.size()) &&
       (i - scroll_offset_) < max_rows;
       ++i) {
    const auto& d = downloads_[i];
    bool sel = (i == selected_index_);
    gfx::Rect row(r.x() + 10, y, r.width() - 20, row_h - 6);
    if (sel) {
      cc::PaintFlags rf;
      rf.setAntiAlias(true);
      rf.setStyle(cc::PaintFlags::kFill_Style);
      rf.setColor(th.selection_fill);
      canvas->DrawRoundRect(gfx::RectF(row), static_cast<float>(th.row_radius),
                            rf);
    }

    std::u16string fname =
        base::UTF8ToUTF16(d.filename.empty() ? d.url : d.filename);
    canvas->DrawStringRectWithFlags(
        gfx::ElideText(fname, UiFont(13, gfx::Font::Weight::MEDIUM),
                       row.width() - 140, gfx::ELIDE_MIDDLE),
        UiFont(13, gfx::Font::Weight::MEDIUM), th.text_primary,
        gfx::Rect(row.x() + 14, row.y() + 6, row.width() - 140, 20),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

    std::u16string sub = FormatBytes(d.bytes_received);
    if (d.bytes_total > 0) sub += u" / " + FormatBytes(d.bytes_total);
    sub += u"  ·  " + base::UTF8ToUTF16(d.state);
    SkColor sc = d.state == "completed"
                     ? th.accent_green
                     : (d.state == "in_progress" ? th.accent : th.text_muted);
    DrawElidedLeft(canvas, sub, MonoFont(11, gfx::Font::Weight::NORMAL), sc,
                   gfx::Rect(row.x() + 14, row.y() + 26, row.width() - 140, 18));

    if (d.state == "in_progress" && d.bytes_total > 0) {
      double pct = std::clamp(
          static_cast<double>(d.bytes_received) / static_cast<double>(d.bytes_total),
          0.0, 1.0);
      gfx::Rect bar(row.x() + 14, row.bottom() - 4, row.width() - 28, 3);
      canvas->FillRect(bar, SkColorSetARGB(22, 255, 255, 255));
      canvas->FillRect(
          gfx::Rect(bar.x(), bar.y(), static_cast<int>(bar.width() * pct), 3),
          th.accent);
    }

    DrawKeycapBadge(canvas, row.right() - 12, row.CenterPoint().y(),
                    d.state == "in_progress" ? u"↵ cancel" : u"↵ open");
    y += row_h;
  }
}

BEGIN_METADATA(KinDownloadsOverlay)
END_METADATA

// ============================================================================
// KinOnboardingOverlay (`space o`)
// ============================================================================

KinOnboardingOverlay::KinOnboardingOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);
  backdrop_ = AddChildView(std::make_unique<views::View>());
}

KinOnboardingOverlay::~KinOnboardingOverlay() = default;

gfx::Rect KinOnboardingOverlay::PanelRect() const {
  int w = std::min(660, std::max(380, width() - 80));
  int h = std::min(490, std::max(320, height() - 96));
  return gfx::Rect((width() - w) / 2, CenteredTopY(height(), h), w, h);
}

gfx::Rect KinOnboardingOverlay::ImportBtnRect() const {
  gfx::Rect r = PanelRect();
  return gfx::Rect(r.right() - 296, r.bottom() - 52, 168, 34);
}

gfx::Rect KinOnboardingOverlay::DoneBtnRect() const {
  gfx::Rect r = PanelRect();
  return gfx::Rect(r.right() - 116, r.bottom() - 52, 96, 34);
}

void KinOnboardingOverlay::Open(
    std::vector<kin::DetectedBrowserProfile> profiles) {
  profiles_ = std::move(profiles);
  selected_index_ = 0;
  status_message_.clear();
  SetVisible(true);
  ConfigureBackdropBlurView(backdrop_, PanelRect());
  SchedulePaint();
}

void KinOnboardingOverlay::MoveSelection(int delta) {
  if (profiles_.empty()) return;
  int n = static_cast<int>(profiles_.size());
  selected_index_ = (selected_index_ + delta) % n;
  if (selected_index_ < 0) selected_index_ += n;
  SchedulePaint();
}

void KinOnboardingOverlay::TriggerImportSelected() {
  if (profiles_.empty()) {
    if (on_finish) on_finish();
    return;
  }
  if (selected_index_ >= 0 &&
      selected_index_ < static_cast<int>(profiles_.size())) {
    if (on_import_profile) on_import_profile(profiles_[selected_index_]);
  }
}

void KinOnboardingOverlay::SetStatusMessage(const std::u16string& msg) {
  status_message_ = msg;
  SchedulePaint();
}

void KinOnboardingOverlay::Layout(PassKey) {
  ConfigureBackdropBlurView(backdrop_, PanelRect());
}

bool KinOnboardingOverlay::OnMousePressed(const ui::MouseEvent& event) {
  gfx::Rect r = PanelRect();
  const gfx::Point pt = event.location();
  if (!r.Contains(pt) || DoneBtnRect().Contains(pt)) {
    if (on_finish) on_finish();
    return true;
  }
  if (!profiles_.empty() && ImportBtnRect().Contains(pt)) {
    TriggerImportSelected();
    return true;
  }
  int idx = (pt.y() - (r.y() + 106)) / 54;
  if (idx >= 0 && idx < static_cast<int>(profiles_.size())) {
    selected_index_ = idx;
    SchedulePaint();
  }
  return true;
}

void KinOnboardingOverlay::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  gfx::Rect r = PanelRect();
  DrawKinPanel(canvas, r, th.panel_radius, /*has_live_blur_layer=*/true);

  canvas->DrawStringRectWithFlags(
      u"Import Browser Data", UiFont(18, gfx::Font::Weight::SEMIBOLD),
      th.text_primary, gfx::Rect(r.x() + 24, r.y() + 20, r.width() - 48, 28),
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

  canvas->DrawStringRectWithFlags(
      u"Select a profile to import history, bookmarks, cookies, and extensions.",
      UiFont(13), th.text_secondary,
      gfx::Rect(r.x() + 24, r.y() + 52, r.width() - 48, 36),
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::MULTI_LINE |
          gfx::Canvas::NO_SUBPIXEL_RENDERING);

  canvas->DrawLine(gfx::PointF(r.x() + 20.0f, r.y() + 94.0f),
                   gfx::PointF(r.right() - 20.0f, r.y() + 94.0f), th.divider);

  if (profiles_.empty()) {
    canvas->DrawStringRectWithFlags(
        u"No browser profiles detected.", UiFont(13), th.text_muted,
        gfx::Rect(r.x() + 24, r.y() + 108, r.width() - 48, r.height() - 192),
        gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  } else {
    int y = r.y() + 106;
    int max_rows = std::max(1, (r.height() - 196) / 54);
    for (int i = 0; i < static_cast<int>(profiles_.size()) && i < max_rows; ++i) {
      const auto& pr = profiles_[i];
      bool sel = (i == selected_index_);
      gfx::Rect row(r.x() + 16, y, r.width() - 32, 48);
      if (sel) {
        cc::PaintFlags rf;
        rf.setAntiAlias(true);
        rf.setStyle(cc::PaintFlags::kFill_Style);
        rf.setColor(th.selection_fill);
        canvas->DrawRoundRect(gfx::RectF(row), static_cast<float>(th.row_radius),
                              rf);
        cc::PaintFlags st;
        st.setAntiAlias(true);
        st.setStyle(cc::PaintFlags::kStroke_Style);
        st.setStrokeWidth(1.2f);
        st.setColor(th.accent);
        gfx::RectF sf(row);
        sf.Inset(0.5f);
        canvas->DrawRoundRect(sf, static_cast<float>(th.row_radius), st);
      }

      DrawElidedLeft(
          canvas,
          base::UTF8ToUTF16(pr.browser_name + "  —  " + pr.profile_name),
          UiFont(13, gfx::Font::Weight::SEMIBOLD), th.text_primary,
          gfx::Rect(row.x() + 14, row.y() + 6, row.width() - 28, 18));

      std::u16string avail;
      auto append = [&](const std::u16string& s) {
        if (!avail.empty()) avail += u"  ·  ";
        avail += s;
      };
      if (pr.has_history) append(u"History");
      if (pr.has_bookmarks) append(u"Bookmarks");
      if (pr.has_cookies) append(u"Cookies");
      if (pr.has_extensions) append(u"Extensions");
      DrawElidedLeft(canvas, avail, MonoFont(11, gfx::Font::Weight::NORMAL),
                     th.text_muted,
                     gfx::Rect(row.x() + 14, row.y() + 26, row.width() - 28, 16));
      y += 54;
    }
  }

  if (!status_message_.empty()) {
    DrawElidedLeft(canvas, status_message_,
                   UiFont(12, gfx::Font::Weight::MEDIUM), th.accent_green,
                   gfx::Rect(r.x() + 24, r.bottom() - 82, r.width() - 48, 22));
  }

  const gfx::FontList btn_font = UiFont(13, gfx::Font::Weight::MEDIUM);
  if (!profiles_.empty()) {
    DrawKinButton(canvas, ImportBtnRect(), u"Import Selected  ↵",
                  KinButtonVariant::kOutline, {false, true, false}, 8,
                  &btn_font);
  }
  DrawKinButton(canvas, DoneBtnRect(),
                status_message_.empty() ? u"Skip" : u"Done",
                KinButtonVariant::kOutline, {false, false, false}, 8,
                &btn_font);
}

BEGIN_METADATA(KinOnboardingOverlay)
END_METADATA

// ============================================================================
// KinContextMenuOverlay
// ============================================================================

KinContextMenuOverlay::KinContextMenuOverlay() {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  SetVisible(false);
  backdrop_ = AddChildView(std::make_unique<views::View>());
}

KinContextMenuOverlay::~KinContextMenuOverlay() = default;

gfx::Rect KinContextMenuOverlay::MenuRect() const {
  const int w = 248;
  int h = 12;
  for (const auto& it : items_) {
    h += it.is_separator ? 9 : 32;
  }
  int x = anchor_.x();
  int y = anchor_.y();
  if (x + w > width() - 12) x = std::max(12, anchor_.x() - w);
  if (y + h > height() - 12) y = std::max(12, height() - h - 12);
  return gfx::Rect(x, y, w, h);
}

int KinContextMenuOverlay::RowAtY(int y) const {
  gfx::Rect r = MenuRect();
  int cy = r.y() + 6;
  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    int rh = items_[i].is_separator ? 9 : 32;
    if (!items_[i].is_separator && items_[i].enabled && y >= cy &&
        y < cy + rh) {
      return i;
    }
    cy += rh;
  }
  return -1;
}

void KinContextMenuOverlay::OpenAt(const gfx::Point& pos,
                                   std::vector<ContextMenuItem> items) {
  anchor_ = pos;
  items_ = std::move(items);
  hovered_index_ = -1;
  SetVisible(true);
  ConfigureBackdropBlurView(backdrop_, MenuRect(), 12);
  SchedulePaint();
}

void KinContextMenuOverlay::MoveSelection(int delta) {
  if (items_.empty()) return;
  int n = static_cast<int>(items_.size());
  int cur = (hovered_index_ < 0) ? (delta > 0 ? -1 : n) : hovered_index_;
  for (int step = 0; step < n; ++step) {
    cur = (cur + delta + n) % n;
    if (!items_[cur].is_separator && items_[cur].enabled) {
      hovered_index_ = cur;
      SchedulePaint();
      return;
    }
  }
}

void KinContextMenuOverlay::TriggerSelected() {
  if (hovered_index_ >= 0 &&
      hovered_index_ < static_cast<int>(items_.size())) {
    const auto& it = items_[hovered_index_];
    if (!it.is_separator && it.enabled && it.action) {
      auto fn = it.action;
      SetVisible(false);
      fn();
      return;
    }
  }
  if (on_dismiss) on_dismiss();
}

void KinContextMenuOverlay::Layout(PassKey) {
  if (GetVisible()) {
    ConfigureBackdropBlurView(backdrop_, MenuRect(), 12);
  }
}

void KinContextMenuOverlay::OnMouseMoved(const ui::MouseEvent& event) {
  gfx::Rect r = MenuRect();
  int next = r.Contains(event.location()) ? RowAtY(event.location().y()) : -1;
  if (next != hovered_index_) {
    hovered_index_ = next;
    SchedulePaint();
  }
}

bool KinContextMenuOverlay::OnMousePressed(const ui::MouseEvent& event) {
  gfx::Rect r = MenuRect();
  if (!r.Contains(event.location())) {
    if (on_dismiss) on_dismiss();
    return true;
  }
  int idx = RowAtY(event.location().y());
  if (idx >= 0) {
    hovered_index_ = idx;
    TriggerSelected();
  }
  return true;
}

void KinContextMenuOverlay::OnPaint(gfx::Canvas* canvas) {
  const auto& th = KinTheme::Current();
  gfx::Rect r = MenuRect();
  DrawKinPanel(canvas, r, 12, /*has_live_blur_layer=*/true);

  int y = r.y() + 6;
  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    const auto& it = items_[i];
    if (it.is_separator) {
      canvas->DrawLine(gfx::PointF(r.x() + 10.0f, y + 4.0f),
                       gfx::PointF(r.right() - 10.0f, y + 4.0f), th.divider);
      y += 9;
      continue;
    }

    gfx::Rect row(r.x() + 6, y, r.width() - 12, 30);
    bool sel = (i == hovered_index_) && it.enabled;
    if (sel) {
      cc::PaintFlags rf;
      rf.setAntiAlias(true);
      rf.setStyle(cc::PaintFlags::kFill_Style);
      rf.setColor(th.selection_fill);
      canvas->DrawRoundRect(gfx::RectF(row), 7.0f, rf);
    }

    int right_pad = it.shortcut.empty() ? 10 : 72;
    SkColor fg = !it.enabled ? th.text_muted
                             : (sel ? th.text_primary
                                    : SkColorSetRGB(220, 224, 234));
    DrawElidedLeft(
        canvas, it.label,
        UiFont(12, sel ? gfx::Font::Weight::MEDIUM : gfx::Font::Weight::NORMAL),
        fg, gfx::Rect(row.x() + 10, row.y(), row.width() - 10 - right_pad,
                      row.height()));

    if (!it.shortcut.empty()) {
      DrawKeycapBadge(canvas, row.right() - 8, row.CenterPoint().y(),
                      it.shortcut);
    }
    y += 32;
  }
}

BEGIN_METADATA(KinContextMenuOverlay)
END_METADATA

}  // namespace kin_ui
