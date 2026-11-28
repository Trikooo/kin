#pragma once

#include <QLineEdit>
#include <QPoint>
#include <QString>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <string>
#include <vector>

#include "kin/keymap_engine.h"
#include "kin/mode_controller.h"
#include "kin/tab_space_model.h"
#include "theme.h"

namespace kin_preview {

// Transparent pass-through HUD drawn natively over the edge-to-edge webview.
class HudLayer : public QWidget {
 public:
  explicit HudLayer(QWidget* parent = nullptr);

  void SetMode(kin::InputMode mode);
  void SetLoadProgress(int percent);
  void SetHoverUrl(const QString& url);
  void OnPageScrolled(qreal scroll_y, qreal content_h, qreal viewport_h);
  void SetPinnedUrlVisible(bool visible);
  bool IsPinnedUrlVisible() const { return pinned_url_visible_; }
  void UpdateCurrentUrl(const QString& full_url, bool is_https);
  void ShowOriginToast(const QString& domain, bool is_https, uint64_t blocked_count);
  void ShowToast(const QString& message, int duration_ms = 1800);
  void ShowWhichKey(const QString& prefix, const std::vector<std::pair<QString, QString>>& hints);
  void HideWhichKey();

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  kin::InputMode mode_ = kin::InputMode::kNormal;
  int load_progress_ = 0;
  QString hover_url_;
  QString toast_text_;
  QString origin_text_;
  bool origin_https_ = true;

  // Toggleable full-URL pill up top (`u`)
  bool pinned_url_visible_ = false;
  QString pinned_full_url_;
  bool pinned_url_https_ = true;

  QString which_key_prefix_;
  std::vector<std::pair<QString, QString>> which_key_hints_;

  qreal scroll_y_ = 0.0;
  qreal scroll_content_h_ = 0.0;
  qreal scroll_viewport_h_ = 0.0;
  qreal scroll_opacity_ = 0.0;
  QTimer scroll_hold_timer_;
  QTimer scroll_fade_timer_;

  QTimer toast_timer_;
  QTimer origin_timer_;
  QTimer load_fade_timer_;
};

// Centered Zen/Arc-style floating Tab Panel (`b`) — narrow, tall, Essentials grid,
// search box, Spaces footer, and full drag-and-drop reorder / drag-to-Essentials.
class TabSwitcherOverlay : public QWidget {
 public:
  explicit TabSwitcherOverlay(QWidget* parent = nullptr);

  void Open(const kin::TabSpaceModel& model, const TabVisualMap& visuals,
            uint64_t blocked_total, bool focus_search);
  void Refresh(const kin::TabSpaceModel& model, const TabVisualMap& visuals,
               uint64_t blocked_total);
  void SetSearchActive(bool active);
  bool IsSearchActive() const { return search_active_; }
  void MoveSelection(int delta);
  uint64_t SelectedTabId() const;
  QString SearchQuery() const;

  std::function<void(uint64_t tab_id)> on_activate_tab;
  std::function<void()> on_new_tab;
  std::function<void(uint64_t tab_id)> on_close_tab;
  std::function<void(uint64_t tab_id, bool essential)> on_set_essential;
  std::function<void(uint64_t tab_id, size_t target_index)> on_reorder_tab;
  std::function<void()> on_clear_tabs;
  std::function<void(size_t space_index)> on_switch_space;
  std::function<void()> on_create_space;
  std::function<void()> on_search_changed;
  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;

 private:
  struct GeometryCache {
    QRect panel;
    QRect search_box;
    QRect essentials_area;
    QRect space_header;
    QRect clear_btn;
    QRect new_tab_row;
    QRect list_area;
    QRect footer_area;
    QRect new_space_btn;
    std::vector<QRect> essential_rects;
    std::vector<QRect> tab_rects;
    std::vector<QRect> space_dot_rects;
  };

  GeometryCache ComputeLayout() const;
  void LayoutSearchInput();

  QLineEdit* search_input_ = nullptr;
  bool search_active_ = false;
  QString space_name_;
  uint64_t active_space_id_ = 0;
  uint64_t active_tab_id_ = 0;
  uint64_t blocked_total_ = 0;
  std::vector<kin::SpaceInfo> spaces_;
  std::vector<kin::TabInfo> essentials_;
  std::vector<kin::TabInfo> regular_tabs_;
  const TabVisualMap* visuals_ = nullptr;
  int selected_index_ = 0;  // Indexes into essentials_ then regular_tabs_

  // Drag-and-drop state
  bool press_active_ = false;
  bool dragging_ = false;
  uint64_t drag_tab_id_ = 0;
  QString drag_tab_title_;
  QPoint press_pos_;
  QPoint drag_pos_;
  bool drop_over_essentials_ = false;
  int drop_list_index_ = -1;
};

// Hold-Ctrl Horizontal Live-Thumbnail Switcher (`Ctrl+Tab` / `Ctrl+Shift+Tab`), dead-center.
class CtrlTabSwitcherOverlay : public QWidget {
 public:
  explicit CtrlTabSwitcherOverlay(QWidget* parent = nullptr);

  void ShowCycle(std::vector<kin::TabInfo> mru_tabs, const TabVisualMap& visuals, int delta);
  void Step(int delta);
  bool IsNewTabSelected() const;
  uint64_t SelectedTabId() const;

  std::function<void(uint64_t tab_id)> on_commit_tab;
  std::function<void()> on_commit_new_tab;
  std::function<void()> on_cancel;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  int TotalItems() const;
  QRect PanelRect() const;

  std::vector<kin::TabInfo> tabs_;
  const TabVisualMap* visuals_ = nullptr;
  int selected_index_ = 0;
};

// Dead-center Arc/Spotlight Command Bar (`t` = new tab, `l` = edit current URL pre-selected).
// Input box anchors at dead-center vertically and expands downwards for search results.
class CommandPaletteOverlay : public QWidget {
 public:
  explicit CommandPaletteOverlay(QWidget* parent = nullptr);

  void Open(const QString& initial_query = {}, bool edit_current_url_mode = false);
  bool IsEditUrlMode() const { return edit_url_mode_; }
  void SetResults(std::vector<kin::PaletteResult> results, const TabVisualMap& visuals);
  void MoveSelection(int delta);
  const kin::PaletteResult* SelectedResult() const;
  QString Query() const;
  QLineEdit* Input() const { return input_; }

  std::function<void(const QString& query)> on_query_changed;
  std::function<void(const kin::PaletteResult&, bool open_in_new_tab)> on_execute;
  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  QRect PanelRect() const;
  void LayoutInput();

  QLineEdit* input_ = nullptr;
  bool edit_url_mode_ = false;
  std::vector<kin::PaletteResult> results_;
  const TabVisualMap* visuals_ = nullptr;
  int selected_index_ = 0;
};

// Searchable live Keybindings Cheat Sheet (`space k`), dead-center.
class KeybindsOverlay : public QWidget {
 public:
  explicit KeybindsOverlay(QWidget* parent = nullptr);

  void Open(const kin::KeymapEngine& keymap, const QString& config_path);
  QLineEdit* Input() const { return input_; }
  void MoveSelection(int delta);

  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  void UpdateFilter();
  QRect PanelRect() const;

  const kin::KeymapEngine* keymap_ = nullptr;
  QString config_path_;
  QLineEdit* input_ = nullptr;
  std::vector<kin::CommandSearchHit> hits_;
  int selected_index_ = 0;
};

// Native Kin Settings Overlay (`Ctrl+,` / `space ,`), dead-center.
struct SettingRow {
  QString id;
  QString label;
  QString description;
  QString value;
};

class SettingsOverlay : public QWidget {
 public:
  explicit SettingsOverlay(QWidget* parent = nullptr);

  void Open(std::vector<SettingRow> rows);
  void UpdateRows(std::vector<SettingRow> rows);
  void MoveSelection(int delta);
  void ActivateSelected();

  std::function<void(const QString& setting_id)> on_activate_setting;
  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  QRect PanelRect() const;

  std::vector<SettingRow> rows_;
  int selected_index_ = 0;
};

}  // namespace kin_preview
