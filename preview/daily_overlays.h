#pragma once

#include <QLineEdit>
#include <QString>
#include <QWidget>
#include <functional>
#include <string>
#include <vector>

#include "kin/browser_data.h"
#include "kin/browser_importer.h"
#include "theme.h"

namespace kin_preview {

// Searchable Browsing History Overlay (`Ctrl+H` / `space h`).
class HistoryOverlay : public QWidget {
 public:
  explicit HistoryOverlay(QWidget* parent = nullptr);

  void Open(const kin::BrowserDataStore& store);
  void Refresh(const kin::BrowserDataStore& store);
  void MoveSelection(int delta);
  void OpenSelected();
  void DeleteSelected();
  QLineEdit* Input() const { return input_; }

  std::function<void(const QString& url)> on_open_url;
  std::function<void(const QString& url)> on_delete_url;
  std::function<void()> on_clear_all;
  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  QRect PanelRect() const;
  QRect ClearButtonRect() const;
  void UpdateResults();

  const kin::BrowserDataStore* store_ = nullptr;
  QLineEdit* input_ = nullptr;
  std::vector<kin::HistoryEntry> entries_;
  int selected_index_ = 0;
};

// Live Downloads Manager Overlay (`Ctrl+J` / `space d`).
class DownloadsOverlay : public QWidget {
 public:
  explicit DownloadsOverlay(QWidget* parent = nullptr);

  void Open(const kin::BrowserDataStore& store);
  void Refresh(const kin::BrowserDataStore& store);
  void MoveSelection(int delta);
  void ActivateSelected();

  std::function<void(const QString& save_path)> on_open_file;
  std::function<void(uint64_t id)> on_cancel_download;
  std::function<void()> on_clear_finished;
  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  QRect PanelRect() const;
  QRect ClearButtonRect() const;

  std::vector<kin::DownloadEntry> downloads_;
  int selected_index_ = 0;
};

// Ardia-inspired First-Run Onboarding & Browser Data Importer Overlay (`space o`).
class OnboardingOverlay : public QWidget {
 public:
  explicit OnboardingOverlay(QWidget* parent = nullptr);

  void Open(std::vector<kin::DetectedBrowserProfile> profiles);
  void MoveSelection(int delta);
  void TriggerImportSelected();
  void SetStatusMessage(const QString& msg);

  std::function<void(const kin::DetectedBrowserProfile&)> on_import_profile;
  std::function<void()> on_finish;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  QRect PanelRect() const;
  QRect ImportBtnRect() const;
  QRect DoneBtnRect() const;

  std::vector<kin::DetectedBrowserProfile> profiles_;
  int selected_index_ = 0;
  QString status_message_;
};

// Custom Kin Frosted-Glass Right-Click Context Menu (replaces Qt's default QMenu).
struct ContextMenuItem {
  QString label;
  QString shortcut;
  bool enabled = true;
  bool is_separator = false;
  std::function<void()> action;
};

class ContextMenuOverlay : public QWidget {
 public:
  explicit ContextMenuOverlay(QWidget* parent = nullptr);

  void OpenAt(const QPoint& pos, std::vector<ContextMenuItem> items);
  void MoveSelection(int delta);
  void TriggerSelected();

  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  QRect MenuRect() const;
  int RowAtY(int y) const;

  QPoint anchor_;
  std::vector<ContextMenuItem> items_;
  int hovered_index_ = -1;
};

}  // namespace kin_preview
