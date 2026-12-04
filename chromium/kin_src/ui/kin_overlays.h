#ifndef KIN_UI_KIN_OVERLAYS_H_
#define KIN_UI_KIN_OVERLAYS_H_

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "kin/keymap_engine.h"
#include "kin/mode_controller.h"
#include "kin/tab_space_model.h"
#include "kin/ui/kin_theme.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/view.h"

namespace kin_ui {

// Transparent dark-glass Views Textfield with zero native border/focus ring.
class KinTextfield : public views::Textfield {
  METADATA_HEADER(KinTextfield, views::Textfield)
 public:
  explicit KinTextfield(int font_px);
  ~KinTextfield() override;

  void ApplyKinColors();
  // Focuses the field while discarding any trailing char event from the
  // opening shortcut key (e.g. 't', 'l', 's', '?') on Wayland/Ozone.
  void FocusWithoutLeakingChar();
  void OnThemeChanged() override;
  void OnPaint(gfx::Canvas* canvas) override;
  void OnKeyEvent(ui::KeyEvent* event) override;
  void InsertChar(const ui::KeyEvent& event) override;

 private:
  void ClearOpeningCharSuppression();

  bool suppress_opening_char_ = false;
  base::TimeTicks suppress_deadline_;
  base::WeakPtrFactory<KinTextfield> weak_factory_{this};
};

// ============================================================================
// KinEmptyBackdropView — Full-viewport themed canvas when no real tab is open
// ============================================================================
class KinEmptyBackdropView : public views::View {
  METADATA_HEADER(KinEmptyBackdropView, views::View)
 public:
  KinEmptyBackdropView();
  ~KinEmptyBackdropView() override;

  void OnPaint(gfx::Canvas* canvas) override;
};

// ============================================================================
// KinHudLayer — Transparent pass-through HUD over edge-to-edge webview
// ============================================================================
class KinHudLayer : public views::View {
  METADATA_HEADER(KinHudLayer, views::View)
 public:
  KinHudLayer();
  ~KinHudLayer() override;

  void SetMode(kin::InputMode mode);
  void SetLoadProgress(int percent);
  void SetHoverUrl(const std::u16string& url);
  void OnPageScrolled(double scroll_y, double content_h, double viewport_h);
  void SetPinnedUrlVisible(bool visible);
  bool IsPinnedUrlVisible() const { return pinned_url_visible_; }
  void UpdateCurrentUrl(const std::u16string& full_url, bool is_https);
  void ShowOriginToast(const std::u16string& domain, bool is_https);
  void ShowToast(const std::u16string& message,
                 int duration_ms = 1800,
                 bool show_check = true);
  void ShowWhichKey(
      const std::u16string& prefix,
      const std::vector<std::pair<std::u16string, std::u16string>>& hints);
  void HideWhichKey();

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override;

 private:
  kin::InputMode mode_ = kin::InputMode::kNormal;
  int load_progress_ = 0;
  float load_opacity_ = 0.0f;
  std::u16string hover_url_;
  std::u16string toast_text_;
  bool toast_show_check_ = true;
  std::u16string origin_text_;
  bool origin_https_ = true;

  bool pinned_url_visible_ = false;
  std::u16string pinned_full_url_;
  bool pinned_url_https_ = true;

  std::u16string which_key_prefix_;
  std::vector<std::pair<std::u16string, std::u16string>> which_key_hints_;

  double scroll_y_ = 0.0;
  double scroll_content_h_ = 0.0;
  double scroll_viewport_h_ = 0.0;
  float scroll_opacity_ = 0.0f;

  base::OneShotTimer toast_timer_;
  base::OneShotTimer origin_timer_;
  base::RepeatingTimer load_fade_timer_;
  base::OneShotTimer scroll_hold_timer_;
  base::RepeatingTimer scroll_fade_timer_;
};

// ============================================================================
// KinTabSwitcherOverlay (`b`) — Centered Zen/Arc Floating Tab Panel
// ============================================================================
class KinTabSwitcherOverlay : public views::View,
                              public views::TextfieldController {
  METADATA_HEADER(KinTabSwitcherOverlay, views::View)
 public:
  KinTabSwitcherOverlay();
  ~KinTabSwitcherOverlay() override;

  void Open(const kin::TabSpaceModel& model,
            const TabVisualMap& visuals,
            bool focus_search);
  void Refresh(const kin::TabSpaceModel& model, const TabVisualMap& visuals);
  void AnimateSpaceSlide(int direction);
  void SetSearchActive(bool active);
  bool IsSearchActive() const { return search_active_; }
  bool IsCreatingSpace() const { return creating_space_; }
  void CancelCreateSpace();
  void MoveSelection(int delta);
  uint64_t SelectedTabId() const;
  std::u16string SearchQuery() const;
  KinTextfield* SearchInput() const { return search_input_; }
  KinTextfield* SpaceNameInput() const { return space_name_input_; }

  std::function<void(uint64_t tab_id)> on_activate_tab;
  std::function<void()> on_new_tab;
  std::function<void(uint64_t tab_id)> on_close_tab;
  std::function<void(uint64_t tab_id, bool essential)> on_set_essential;
  std::function<void(uint64_t tab_id, size_t target_index)> on_reorder_tab;
  std::function<void()> on_clear_tabs;
  std::function<void(size_t space_index)> on_switch_space;
  std::function<void(const std::u16string& name)> on_create_space;
  std::function<void()> on_search_changed;
  std::function<void()> on_dismiss;

  // views::View:
  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override;
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnMouseMoved(const ui::MouseEvent& event) override;
  void OnMouseExited(const ui::MouseEvent& event) override;
  bool OnMouseWheel(const ui::MouseWheelEvent& event) override;

  // views::TextfieldController:
  void ContentsChanged(views::Textfield* sender,
                       const std::u16string& new_contents) override;
  bool HandleKeyEvent(views::Textfield* sender,
                      const ui::KeyEvent& key_event) override;

 private:
  struct GeometryCache {
    gfx::Rect panel;
    gfx::Rect space_header;
    gfx::Rect clear_btn;
    gfx::Rect search_box;
    gfx::Rect new_tab_btn;
    gfx::Rect essentials_area;
    gfx::Rect list_area;
    gfx::Rect footer_area;
    gfx::Rect new_space_btn;
    gfx::Rect space_prompt_box;
    int visible_rows = 1;
    std::vector<gfx::Rect> essential_rects;
    std::vector<gfx::Rect> tab_rects;
    std::vector<gfx::Rect> close_btn_rects;
    std::vector<gfx::Rect> space_dot_rects;
  };

  GeometryCache ComputeLayout() const;
  void LayoutInputs();
  void EnsureSelectionVisible();
  void OnSlideTick();

  raw_ptr<views::View> backdrop_ = nullptr;
  raw_ptr<KinTextfield> search_input_ = nullptr;
  raw_ptr<KinTextfield> space_name_input_ = nullptr;
  bool search_active_ = false;
  bool creating_space_ = false;
  float slide_offset_x_ = 0.0f;
  int slide_dir_ = 0;
  base::TimeTicks slide_start_;
  base::RepeatingTimer slide_timer_;
  std::u16string space_name_;
  uint64_t active_space_id_ = 0;
  uint64_t active_tab_id_ = 0;
  std::vector<kin::SpaceInfo> spaces_;
  std::vector<kin::TabGroupInfo> groups_;
  std::vector<kin::TabInfo> essentials_;
  std::vector<kin::TabInfo> regular_tabs_;
  raw_ptr<const TabVisualMap> visuals_ = nullptr;
  int selected_index_ = 0;
  int scroll_offset_ = 0;

  int hovered_tab_index_ = -1;
  int hovered_close_index_ = -1;
  int hovered_essential_index_ = -1;
  int hovered_space_index_ = -1;
  bool hovered_new_tab_ = false;
  bool hovered_clear_ = false;
  bool hovered_new_space_ = false;

  bool press_active_ = false;
  bool dragging_ = false;
  uint64_t drag_tab_id_ = 0;
  std::u16string drag_tab_title_;
  gfx::Point press_pos_;
  gfx::Point drag_pos_;
  bool drop_over_essentials_ = false;
  int drop_list_index_ = -1;
};

// ============================================================================
// KinCtrlTabSwitcherOverlay (`Ctrl+Tab`) — 5-Tab Live Thumbnail MRU Strip
// ============================================================================
class KinCtrlTabSwitcherOverlay : public views::View {
  METADATA_HEADER(KinCtrlTabSwitcherOverlay, views::View)
 public:
  KinCtrlTabSwitcherOverlay();
  ~KinCtrlTabSwitcherOverlay() override;

  void ShowCycle(std::vector<kin::TabInfo> mru_tabs,
                 const TabVisualMap& visuals,
                 int delta);
  void Step(int delta);
  uint64_t SelectedTabId() const;

  std::function<void(uint64_t tab_id)> on_commit_tab;
  std::function<void()> on_cancel;

  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;

 private:
  int TotalItems() const;
  gfx::Rect PanelRect() const;

  raw_ptr<views::View> backdrop_ = nullptr;
  std::vector<kin::TabInfo> tabs_;
  raw_ptr<const TabVisualMap> visuals_ = nullptr;
  int selected_index_ = 0;
};

// ============================================================================
// KinCommandPaletteOverlay (`t` / `l`) — Centered Command & Search Bar
// ============================================================================
class KinCommandPaletteOverlay : public views::View,
                                 public views::TextfieldController {
  METADATA_HEADER(KinCommandPaletteOverlay, views::View)
 public:
  KinCommandPaletteOverlay();
  ~KinCommandPaletteOverlay() override;

  void Open(const std::u16string& initial_query = {},
            bool edit_current_url_mode = false);
  bool IsEditUrlMode() const { return edit_url_mode_; }
  void SetResults(std::vector<kin::PaletteResult> results,
                  const TabVisualMap& visuals);
  void MoveSelection(int delta);
  const kin::PaletteResult* SelectedResult() const;
  std::u16string Query() const;
  KinTextfield* Input() const { return input_; }

  std::function<void(const std::u16string& query)> on_query_changed;
  std::function<void(const kin::PaletteResult&, bool open_in_new_tab)>
      on_execute;
  std::function<void()> on_dismiss;

  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;

  void ContentsChanged(views::Textfield* sender,
                       const std::u16string& new_contents) override;
  bool HandleKeyEvent(views::Textfield* sender,
                      const ui::KeyEvent& key_event) override;

 private:
  gfx::Rect PanelRect() const;
  void LayoutInput();

  raw_ptr<views::View> backdrop_ = nullptr;
  raw_ptr<KinTextfield> input_ = nullptr;
  bool edit_url_mode_ = false;
  std::vector<kin::PaletteResult> results_;
  raw_ptr<const TabVisualMap> visuals_ = nullptr;
  int selected_index_ = 0;
};

// ============================================================================
// KinKeybindsOverlay (`?` / `space k`) — Categorized Shortcuts with Sticky Scroll
// ============================================================================
class KinKeybindsOverlay : public views::View,
                           public views::TextfieldController {
  METADATA_HEADER(KinKeybindsOverlay, views::View)
 public:
  KinKeybindsOverlay();
  ~KinKeybindsOverlay() override;

  void Open(const kin::KeymapEngine& keymap,
            const std::u16string& config_path);
  KinTextfield* Input() const { return input_; }
  void MoveSelection(int delta);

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
  struct DisplayRow {
    bool is_header = false;
    std::u16string header_title;
    int hit_index = -1;
  };

  void UpdateFilter();
  void EnsureSelectionVisible();
  int MaxVisibleRows() const;
  gfx::Rect PanelRect() const;

  raw_ptr<views::View> backdrop_ = nullptr;
  raw_ptr<const kin::KeymapEngine> keymap_ = nullptr;
  std::u16string config_path_;
  raw_ptr<KinTextfield> input_ = nullptr;
  std::vector<kin::CommandSearchHit> hits_;
  std::vector<DisplayRow> rows_;
  int selected_row_ = 0;
  int scroll_offset_ = 0;
};

// ============================================================================
// KinSettingsOverlay (`Ctrl+,` / `space ,`) — Arc-Style Categorized Settings
// ============================================================================
struct SettingRow {
  std::string id;
  std::string category;  // "General" | "Appearance" | "Keyboard" | "Keybindings" | "Privacy"
  std::u16string label;
  std::u16string description;
  std::u16string value;
};

class KinSettingsOverlay : public views::View,
                           public views::TextfieldController {
  METADATA_HEADER(KinSettingsOverlay, views::View)
 public:
  KinSettingsOverlay();
  ~KinSettingsOverlay() override;

  void Open(std::vector<SettingRow> rows);
  void UpdateRows(std::vector<SettingRow> rows);
  void SetCapturingSettingId(const std::string& id);
  bool IsSearchFocused() const;
  KinTextfield* SearchInput() const { return search_input_; }
  void MoveSelection(int delta);
  void SwitchCategory(int delta);
  void SetActiveCategory(int idx);
  void ActivateSelected();

  std::function<void(const std::string& setting_id)> on_activate_setting;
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
  gfx::Rect SearchBoxRect() const;
  int ListTopY() const;
  int MaxVisibleRows() const;
  void LayoutSearchInput();
  void EnsureSelectionVisible();
  bool IsKeybindingsCategory() const;
  std::vector<const SettingRow*> FilteredRows() const;

  raw_ptr<views::View> backdrop_ = nullptr;
  raw_ptr<KinTextfield> search_input_ = nullptr;
  std::vector<std::string> categories_ = {
      "General", "Appearance", "Keyboard", "Keybindings", "Privacy"};
  int active_category_ = 0;
  std::vector<SettingRow> rows_;
  int selected_index_ = 0;
  int scroll_offset_ = 0;
  std::string capturing_id_;
};

// ============================================================================
// KinSpaceTransitionOverlay — Pure Full-Width Quintic Ease-Out Slide (150ms)
// + 0.5s Hold `Space + s` Hyperdrive Warp
// ============================================================================
class KinSpaceTransitionOverlay : public views::View {
  METADATA_HEADER(KinSpaceTransitionOverlay, views::View)
 public:
  KinSpaceTransitionOverlay();
  ~KinSpaceTransitionOverlay() override;

  // direction = +1: moving right (new Space enters from right)
  // direction = -1: moving left  (new Space enters from left)
  void Start(const SkBitmap& from_frame, const SkBitmap& to_frame, int direction);
  void StartWarp(const SkBitmap& backdrop_frame);
  bool IsWarping() const { return warping_; }
  void Stop();

  void OnPaint(gfx::Canvas* canvas) override;

 private:
  void OnFrameTick();

  gfx::ImageSkia from_sharp_;
  gfx::ImageSkia to_sharp_;
  gfx::ImageSkia to_blur_;
  bool warping_ = false;
  double warp_phase_ = 0.0;
  double warp_fade_in_ = 0.0;
  int direction_ = +1;
  double s_ = 1.0;
  base::TimeTicks anim_start_;
  base::TimeTicks last_tick_;
  base::RepeatingTimer frame_timer_;
  static constexpr double kDurationSec = 0.150;
};

}  // namespace kin_ui

#endif  // KIN_UI_KIN_OVERLAYS_H_
