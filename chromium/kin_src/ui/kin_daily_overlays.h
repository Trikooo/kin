#ifndef KIN_UI_KIN_DAILY_OVERLAYS_H_
#define KIN_UI_KIN_DAILY_OVERLAYS_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "kin/browser_data.h"
#include "kin/browser_importer.h"
#include "kin/ui/kin_overlays.h"
#include "kin/ui/kin_theme.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/view.h"

namespace kin_ui {

// ============================================================================
// KinHistoryOverlay (`Ctrl+H` / `space h`) — Backed by Chromium HistoryService
// ============================================================================
class KinHistoryOverlay : public views::View,
                          public views::TextfieldController {
  METADATA_HEADER(KinHistoryOverlay, views::View)
 public:
  KinHistoryOverlay();
  ~KinHistoryOverlay() override;

  void Open(std::vector<kin::HistoryEntry> entries);
  void SetEntries(std::vector<kin::HistoryEntry> entries);
  void MoveSelection(int delta);
  void OpenSelected();
  void DeleteSelected();
  KinTextfield* Input() const { return input_; }

  std::function<void(const std::u16string& query)> on_query_changed;
  std::function<void(const std::string& url)> on_open_url;
  std::function<void(const std::string& url)> on_delete_url;
  std::function<void()> on_open_chrome_history;
  std::function<void()> on_dismiss;

  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseWheel(const ui::MouseWheelEvent& event) override;

  void ContentsChanged(views::Textfield* sender,
                       const std::u16string& new_contents) override;
  bool HandleKeyEvent(views::Textfield* sender,
                      const ui::KeyEvent& key_event) override;

 private:
  gfx::Rect PanelRect() const;
  gfx::Rect ChromeHistoryBtnRect() const;
  int MaxVisibleRows() const;
  void EnsureSelectionVisible();

  raw_ptr<views::View> backdrop_ = nullptr;
  raw_ptr<KinTextfield> input_ = nullptr;
  std::vector<kin::HistoryEntry> entries_;
  int selected_index_ = 0;
  int scroll_offset_ = 0;
};

// ============================================================================
// KinDownloadsOverlay (`Ctrl+J` / `space d`) — Backed by Chromium DownloadManager
// ============================================================================
class KinDownloadsOverlay : public views::View {
  METADATA_HEADER(KinDownloadsOverlay, views::View)
 public:
  KinDownloadsOverlay();
  ~KinDownloadsOverlay() override;

  void Open(std::vector<kin::DownloadEntry> downloads);
  void Refresh(std::vector<kin::DownloadEntry> downloads);
  void MoveSelection(int delta);
  void ActivateSelected();

  std::function<void(const std::string& save_path)> on_open_file;
  std::function<void(uint64_t id)> on_cancel_download;
  std::function<void()> on_open_chrome_downloads;
  std::function<void()> on_dismiss;

  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseWheel(const ui::MouseWheelEvent& event) override;

 private:
  gfx::Rect PanelRect() const;
  gfx::Rect ChromeDownloadsBtnRect() const;
  int MaxVisibleRows() const;
  void EnsureSelectionVisible();

  raw_ptr<views::View> backdrop_ = nullptr;
  std::vector<kin::DownloadEntry> downloads_;
  int selected_index_ = 0;
  int scroll_offset_ = 0;
};

// ============================================================================
// KinOnboardingOverlay (`space o`) — Browser Profile Importer
// ============================================================================
class KinOnboardingOverlay : public views::View {
  METADATA_HEADER(KinOnboardingOverlay, views::View)
 public:
  KinOnboardingOverlay();
  ~KinOnboardingOverlay() override;

  void Open(std::vector<kin::DetectedBrowserProfile> profiles);
  void MoveSelection(int delta);
  void TriggerImportSelected();
  void SetStatusMessage(const std::u16string& msg);

  std::function<void(const kin::DetectedBrowserProfile&)> on_import_profile;
  std::function<void()> on_finish;

  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;

 private:
  gfx::Rect PanelRect() const;
  gfx::Rect ImportBtnRect() const;
  gfx::Rect DoneBtnRect() const;

  raw_ptr<views::View> backdrop_ = nullptr;
  std::vector<kin::DetectedBrowserProfile> profiles_;
  int selected_index_ = 0;
  std::u16string status_message_;
};

// ============================================================================
// KinContextMenuOverlay — Custom Frosted Right-Click Context Menu
// ============================================================================
struct ContextMenuItem {
  std::u16string label;
  std::u16string shortcut;
  bool enabled = true;
  bool is_separator = false;
  std::function<void()> action;
};

class KinContextMenuOverlay : public views::View {
  METADATA_HEADER(KinContextMenuOverlay, views::View)
 public:
  KinContextMenuOverlay();
  ~KinContextMenuOverlay() override;

  void OpenAt(const gfx::Point& pos, std::vector<ContextMenuItem> items);
  void MoveSelection(int delta);
  void TriggerSelected();

  std::function<void()> on_dismiss;

  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  void OnMouseMoved(const ui::MouseEvent& event) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;

 private:
  gfx::Rect MenuRect() const;
  int RowAtY(int y) const;

  raw_ptr<views::View> backdrop_ = nullptr;
  gfx::Point anchor_;
  std::vector<ContextMenuItem> items_;
  int hovered_index_ = -1;
};

}  // namespace kin_ui

#endif  // KIN_UI_KIN_DAILY_OVERLAYS_H_
