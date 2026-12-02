#pragma once

#include <QElapsedTimer>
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
  void ShowToast(const QString& message, int duration_ms = 1800, bool show_check = true);
  void ShowWhichKey(const QString& prefix, const std::vector<std::pair<QString, QString>>& hints);
  void HideWhichKey();

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  kin::InputMode mode_ = kin::InputMode::kNormal;
  int load_progress_ = 0;
  qreal load_opacity_ = 0.0;
  QString hover_url_;
  QString toast_text_;
  bool toast_show_check_ = true;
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
  bool IsCreatingSpace() const { return creating_space_; }
  void CancelCreateSpace();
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
  std::function<void(const QString& name)> on_create_space;
  std::function<void()> on_search_changed;
  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;

 private:
  struct GeometryCache {
    QRect panel;
    QRect space_header;
    QRect clear_btn;
    QRect search_box;
    QRect new_tab_btn;
    QRect essentials_area;
    QRect list_area;
    QRect footer_area;
    QRect new_space_btn;
    QRect space_prompt_box;
    int visible_rows = 1;
    std::vector<QRect> essential_rects;
    std::vector<QRect> tab_rects;
    std::vector<QRect> close_btn_rects;
    std::vector<QRect> space_dot_rects;
  };

  GeometryCache ComputeLayout() const;
  void LayoutInputs();
  void EnsureSelectionVisible();
  const QPixmap& GetCachedPanelBackground(const QRect& panel);

  QLineEdit* search_input_ = nullptr;
  QLineEdit* space_name_input_ = nullptr;
  bool search_active_ = false;
  bool creating_space_ = false;
  QString space_name_;
  uint64_t active_space_id_ = 0;
  uint64_t active_tab_id_ = 0;
  uint64_t blocked_total_ = 0;
  std::vector<kin::SpaceInfo> spaces_;
  std::vector<kin::TabGroupInfo> groups_;
  std::vector<kin::TabInfo> essentials_;
  std::vector<kin::TabInfo> regular_tabs_;
  const TabVisualMap* visuals_ = nullptr;
  int selected_index_ = 0;  // Indexes into essentials_ then regular_tabs_
  int scroll_offset_ = 0;   // Sticky viewport offset into regular_tabs_

  // Hover state
  int hovered_tab_index_ = -1;       // Index into regular_tabs_
  int hovered_close_index_ = -1;     // Index into regular_tabs_
  int hovered_essential_index_ = -1; // Index into essentials_
  int hovered_space_index_ = -1;
  bool hovered_new_tab_ = false;
  bool hovered_clear_ = false;
  bool hovered_new_space_ = false;

  // Cached panel glass shell for 120fps drag & hover
  QPixmap panel_cache_;
  QSize panel_cache_size_;
  qint64 panel_cache_backdrop_key_ = 0;
  QString panel_cache_theme_;

  // Drag-and-drop state
  bool press_active_ = false;
  bool dragging_ = false;
  uint64_t drag_tab_id_ = 0;
  QString drag_tab_title_;
  QPoint press_pos_;
  QPoint drag_pos_;
  QRect last_drag_ghost_rect_;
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
  void wheelEvent(QWheelEvent* event) override;

 private:
  struct DisplayRow {
    bool is_header = false;
    QString header_title;
    int hit_index = -1;
  };

  void UpdateFilter();
  void EnsureSelectionVisible();
  int MaxVisibleRows() const;
  QRect PanelRect() const;

  const kin::KeymapEngine* keymap_ = nullptr;
  QString config_path_;
  QLineEdit* input_ = nullptr;
  std::vector<kin::CommandSearchHit> hits_;
  std::vector<DisplayRow> rows_;
  int selected_row_ = 0;
  int scroll_offset_ = 0;
};

// Ardia-style Categorized Native Kin Settings Overlay (`Ctrl+,` / `space ,`), dead-center.
struct SettingRow {
  QString id;
  QString category;  // "General" | "Appearance" | "Keyboard" | "Keybindings" | "Privacy"
  QString label;
  QString description;
  QString value;
};

class SettingsOverlay : public QWidget {
 public:
  explicit SettingsOverlay(QWidget* parent = nullptr);

  void Open(std::vector<SettingRow> rows);
  void UpdateRows(std::vector<SettingRow> rows);
  void SetCapturingSettingId(const QString& id);
  bool IsSearchFocused() const;
  QLineEdit* SearchInput() const { return search_input_; }
  void MoveSelection(int delta);
  void SwitchCategory(int delta);
  void ActivateSelected();

  std::function<void(const QString& setting_id)> on_activate_setting;
  std::function<void()> on_dismiss;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;

 private:
  QRect PanelRect() const;
  QRect SearchBoxRect() const;
  int ListTopY() const;
  int MaxVisibleRows() const;
  void LayoutSearchInput();
  void EnsureSelectionVisible();
  bool IsKeybindingsCategory() const;
  std::vector<const SettingRow*> FilteredRows() const;

  QLineEdit* search_input_ = nullptr;
  std::vector<QString> categories_ = {"General", "Appearance", "Keyboard", "Keybindings", "Privacy"};
  int active_category_ = 0;
  std::vector<SettingRow> rows_;
  int selected_index_ = 0;
  int scroll_offset_ = 0;
  QString capturing_id_;
};

// 120Hz directional "Flash" Space switch transition:
// 0ms instant cut + 22px micro-kick snap + directional cinema-shutter blur + sweeping light band.
class SpaceTransitionOverlay : public QWidget {
 public:
  explicit SpaceTransitionOverlay(QWidget* parent = nullptr);

  // direction = +1: moving right (new Space enters from right)
  // direction = -1: moving left  (new Space enters from left)
  void Start(const QPixmap& from_frame, const QPixmap& to_frame, int direction);
  void StartWarp(const QPixmap& backdrop_frame);
  bool IsWarping() const { return warping_; }
  void Stop();

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QPixmap to_sharp_;
  QPixmap to_blur_;
  bool warping_ = false;
  double warp_phase_ = 0.0;
  double warp_fade_in_ = 0.0;
  int direction_ = +1;
  double s_ = 1.0;
  double s_vel_ = 0.0;
  double travel_scale_ = 1.0;
  QElapsedTimer clock_;
  qint64 last_ns_ = 0;
  QTimer frame_timer_;
};

}  // namespace kin_preview
