#ifndef KIN_UI_KIN_BROWSER_CONTROLLER_H_
#define KIN_UI_KIN_BROWSER_CONTROLLER_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_path_watcher.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/timer/timer.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/history/core/browser/history_types.h"
#include "content/public/browser/download_manager.h"
#include "content/public/browser/keyboard_event_processing_result.h"
#include "content/public/browser/web_contents_observer.h"
#include "kin/browser_data.h"
#include "kin/keymap_engine.h"
#include "kin/mode_controller.h"
#include "kin/tab_space_model.h"
#include "kin/ui/kin_daily_overlays.h"
#include "kin/ui/kin_overlays.h"
#include "kin/ui/kin_theme.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/events/event_handler.h"
#include "ui/gfx/geometry/rect.h"

class BrowserView;

namespace content {
struct ContextMenuParams;
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace input {
struct NativeWebKeyboardEvent;
}

namespace ui {
class KeyEvent;
class MouseEvent;
class MouseWheelEvent;
}  // namespace ui

namespace kin_ui {

// Main per-window controller owned by BrowserView.
// Wires kin::core (modal engine, keymaps, Spaces/Tabs/Essentials/Groups,
// adblock cosmetic injection, 3-regime smooth scroll, and native Views overlays)
// directly into Chromium's BrowserView and TabStripModel.
class KinBrowserController : public TabStripModelObserver,
                             public content::WebContentsObserver,
                             public content::DownloadManager::Observer,
                             public ui::EventHandler {
 public:
  explicit KinBrowserController(BrowserView* browser_view);
  KinBrowserController(const KinBrowserController&) = delete;
  KinBrowserController& operator=(const KinBrowserController&) = delete;
  ~KinBrowserController() override;

  // Attaches native Views overlays to BrowserView and installs event/file watchers.
  void AttachToBrowserView();
  void DetachFromBrowserView();

  // Resizes all overlays to match BrowserView's full 100% viewport bounds.
  void LayoutOverlays(const gfx::Rect& bounds);

  // Hook called at top of BrowserView::PreHandleKeyboardEvent().
  content::KeyboardEventProcessingResult PreHandleKeyboardEvent(
      const input::NativeWebKeyboardEvent& event);

  // Hook called from ChromeWebContentsViewDelegateViews::ShowContextMenu().
  // Returns true if Kin displayed its custom frosted context menu.
  bool ShowContextMenu(content::RenderFrameHost& render_frame_host,
                       const content::ContextMenuParams& params);

  // Public command execution API (also used by tests and CLI automation).
  void ExecuteCommand(const std::string& cmd, const kin::JsonValue& args = {});

  // Accessors for testing & inspection.
  const kin::ModeController& mode() const { return mode_; }
  const kin::KeymapEngine& keymap() const { return keymap_; }
  const kin::TabSpaceModel& tab_model() const { return tab_model_; }
  KinHudLayer* hud() const { return hud_; }
  KinSettingsOverlay* settings_overlay() const { return settings_overlay_; }
  KinTabSwitcherOverlay* tab_switcher() const { return tab_switcher_; }
  KinCommandPaletteOverlay* palette() const { return palette_; }
  KinKeybindsOverlay* keybinds_overlay() const { return keybinds_overlay_; }
  KinContextMenuOverlay* context_menu() const { return context_menu_; }

  // TabStripModelObserver:
  void OnTabStripModelChanged(
      TabStripModel* tab_strip_model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;
  void OnTabChanged(tabs::TabHandle tab, TabChangeType change_type) override;

  // content::WebContentsObserver:
  void DOMContentLoaded(content::RenderFrameHost* render_frame_host) override;
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;
  void LoadProgressChanged(double progress) override;
  void TitleWasSet(content::NavigationEntry* entry) override;
  void UpdateTargetURL(const GURL& url);

  // content::DownloadManager::Observer:
  void OnDownloadCreated(content::DownloadManager* manager,
                         download::DownloadItem* item) override;
  void ManagerGoingDown(content::DownloadManager* manager) override;

  // ui::EventHandler (pre-target handler on BrowserView native window):
  void OnKeyEvent(ui::KeyEvent* event) override;
  void OnMouseEvent(ui::MouseEvent* event) override;

 private:
  // Keybindings & live file watcher
  void LoadKeybindings(bool show_toast);
  void StartKeybindingsWatcher();
  void OnConfigDirChanged(const base::FilePath& path, bool error);
  void SaveUserKeybindOverride(const std::string& command_id,
                               const std::string& new_chord);

  // Session & tab bridging
  void InitSpacesAndBridgeExistingTabs();
  void ScheduleSessionSave();
  void SaveSession();
  uint64_t RegisterWebContentsTab(content::WebContents* contents,
                                  std::optional<uint64_t> space_id,
                                  bool activate);
  void ActivateKinTab(uint64_t tab_id);
  void CloseKinTab(uint64_t tab_id);
  content::WebContents* WebContentsForKinTab(uint64_t tab_id) const;
  uint64_t KinTabForWebContents(content::WebContents* contents) const;
  content::WebContents* ActiveWebContents() const;
  void ObserveActiveWebContents();
  void CaptureTabThumbnail(uint64_t tab_id);
  void RefreshTabFavicon(uint64_t tab_id, content::WebContents* contents);

  // Navigation, JS injection & focus restoration
  static bool IsEmptyTabUrl(const std::string& url);
  bool IsActiveSpaceEmpty() const;
  void UpdateEmptyState(bool open_palette_if_empty);
  void NavigateActiveOrNew(const std::string& url, bool new_tab);
  void OpenInternalPage(const std::string& chrome_url);
  void RunInIsolatedWorld(content::WebContents* wc, const std::string& js);
  void InjectPhysicsScrollScript(content::WebContents* wc);
  void InjectCosmeticCss(content::WebContents* wc);
  void StopPhysicsScroll();
  void FocusFirstVisibleInput();
  void CheckPageEditableFocus(uint64_t timestamp_ms);
  void RestoreFocusToWebContentsNoTabReason();

  // Overlays & HUD
  void SyncOverlayVisibility();
  void BringOverlaysToFront();
  std::vector<kin::PaletteResult> BuildPaletteResults(
      const std::u16string& query) const;
  void ExecutePaletteResult(const kin::PaletteResult& res,
                            bool open_in_new_tab);
  void FetchSearchSuggestions(const std::u16string& query);
  void OnSearchSuggestionsFetched(const std::u16string& query,
                                  std::optional<std::string> body);
  void QueryChromiumHistory(const std::u16string& query, bool for_overlay);
  void OnChromiumHistoryQueried(bool for_overlay,
                                history::QueryResults results);
  std::vector<kin::DownloadEntry> CollectChromiumDownloads() const;
  std::vector<SettingRow> BuildSettingsRows() const;
  void ApplySettingToggle(const std::string& id);

  // Link hints & which-key
  void StartLinkHints(bool open_new_tab);
  void HandleLinkHintKey(ui::KeyboardCode vkey);
  void CancelLinkHints();
  void ShowWhichKeyForPrefix(const std::string& prefix);

  // Space transitions (Flash + 0.5s Hold-Warp)
  void SwitchToSpaceAnimated(size_t target_index, int explicit_dir = 0);
  void LandSpaceWarp();

  // Event translation
  bool HandleKeyCore(const kin::KeyEvent& kev,
                     ui::KeyboardCode vkey,
                     bool is_press,
                     bool is_repeat,
                     bool ctrl,
                     bool alt,
                     bool shift,
                     bool meta);
  static kin::KeyEvent TranslateWebKeyEvent(
      const input::NativeWebKeyboardEvent& event,
      uint64_t ts);
  static kin::KeyEvent TranslateUiKeyEvent(const ui::KeyEvent& event,
                                           uint64_t ts);
  static uint64_t NowMs();

  raw_ptr<BrowserView> browser_view_;
  bool attached_ = false;
  bool pre_target_installed_ = false;
  bool syncing_tab_strip_ = false;

  // Config paths & watchers
  base::FilePath config_dir_;
  base::FilePath user_keybinds_path_;
  base::FilePath session_path_;
  base::FilePath browser_data_path_;
  base::FilePathWatcher config_watcher_;
  base::OneShotTimer session_save_timer_;
  std::string last_session_json_;

  // Core engines
  kin::KeymapEngine keymap_;
  kin::ModeController mode_;
  kin::TabSpaceModel tab_model_;
  kin::BrowserDataStore data_store_;

  // Bidirectional tab mapping
  std::unordered_map<uint64_t, raw_ptr<content::WebContents>> wc_by_kin_id_;
  std::unordered_map<content::WebContents*, uint64_t> kin_id_by_wc_;
  TabVisualMap tab_visuals_;
  SkBitmap last_viewport_snapshot_;

  // Native Views overlays (owned by BrowserView's view hierarchy)
  raw_ptr<KinEmptyBackdropView> empty_backdrop_ = nullptr;
  raw_ptr<KinSpaceTransitionOverlay> space_transition_ = nullptr;
  raw_ptr<KinHudLayer> hud_ = nullptr;
  raw_ptr<KinTabSwitcherOverlay> tab_switcher_ = nullptr;
  raw_ptr<KinCtrlTabSwitcherOverlay> ctrl_tab_switcher_ = nullptr;
  raw_ptr<KinCommandPaletteOverlay> palette_ = nullptr;
  raw_ptr<KinKeybindsOverlay> keybinds_overlay_ = nullptr;
  raw_ptr<KinSettingsOverlay> settings_overlay_ = nullptr;
  raw_ptr<KinHistoryOverlay> history_overlay_ = nullptr;
  raw_ptr<KinDownloadsOverlay> downloads_overlay_ = nullptr;
  raw_ptr<KinOnboardingOverlay> onboarding_overlay_ = nullptr;
  raw_ptr<KinContextMenuOverlay> context_menu_ = nullptr;

  // Search engine, suggestions & Chromium history cache
  int search_engine_index_ = 0;
  bool search_suggestions_enabled_ = true;
  std::unique_ptr<network::SimpleURLLoader> suggest_loader_;
  base::OneShotTimer suggest_debounce_timer_;
  std::u16string last_suggest_query_;
  std::vector<std::string> live_suggestions_;
  std::vector<kin::HistoryEntry> cached_chrome_history_;
  base::CancelableTaskTracker history_task_tracker_;
  raw_ptr<content::DownloadManager> observed_download_manager_ = nullptr;

  // Chord, which-key, Ctrl+Tab, hints, scroll & Space warp states
  bool ctrl_tab_active_ = false;
  base::OneShotTimer which_key_timer_;
  base::RepeatingTimer chord_poll_timer_;
  std::string pending_which_key_prefix_;

  bool hints_active_ = false;
  bool hints_new_tab_ = false;
  std::string hints_buffer_;
  int held_scroll_dir_ = 0;

  bool space_held_ = false;
  bool space_warp_active_ = false;
  size_t space_warp_idx_ = 0;
  uint64_t space_s_hold_start_ms_ = 0;
  uint64_t space_warp_last_step_ms_ = 0;
  std::string capturing_rebind_command_;
  std::string last_user_keybinds_raw_;

  base::WeakPtrFactory<KinBrowserController> weak_factory_{this};
};

}  // namespace kin_ui

#endif  // KIN_UI_KIN_BROWSER_CONTROLLER_H_
