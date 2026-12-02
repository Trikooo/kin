#pragma once

#include <QCloseEvent>
#include <QFileSystemWatcher>
#include <QMainWindow>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QStackedWidget>
#include <QTimer>
#include <QWebEngineDownloadRequest>
#include <QWebEngineProfile>
#include <QWebEngineView>
#include <string>
#include <unordered_map>

#include "adblock_interceptor.h"
#include "daily_overlays.h"
#include "kin/adblock_engine.h"
#include "kin/browser_data.h"
#include "kin/browser_importer.h"
#include "kin/keymap_engine.h"
#include "kin/mode_controller.h"
#include "kin/tab_space_model.h"
#include "overlays.h"

namespace kin_preview {

class KinWindow : public QMainWindow {
 public:
  explicit KinWindow(const QString& repo_root, QWidget* parent = nullptr);
  ~KinWindow() override;

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void closeEvent(QCloseEvent* event) override;

 private:
  void SetupProfileAndAdblock();
  void InstallPhysicsScrollScript();
  void StopPhysicsScroll();
  void LoadKeybindings(bool show_toast);
  void SetupInitialSpacesAndTabs();
  void LayoutOverlays();

  uint64_t CreateRealTab(const QString& title, const QString& url, bool activate,
                         std::optional<uint64_t> space_id = std::nullopt);
  QWebEngineView* CreateViewForTab(uint64_t tab_id, const QString& url);
  void CloseRealTab(uint64_t tab_id);
  void ShowActiveTabView();
  QWebEngineView* ActiveWebView() const;
  void ScheduleSessionSave();
  void SaveSession();

  void ExecuteCommand(const std::string& command, const kin::JsonValue& args);
  void ExecutePaletteResult(const kin::PaletteResult& res, bool open_in_new_tab);
  void NavigateActiveOrNew(const QString& url, bool new_tab);
  void SwitchToSpaceAnimated(size_t target_index, int explicit_dir = 0);

  void SyncOverlayVisibility();
  void RefreshVibrancyBackdrop(bool force = false);
  void ShowKinContextMenu(QWebEngineView* view, const QPoint& view_pos);
  void CaptureTabThumbnail(uint64_t tab_id);
  void HandleDownloadRequested(QWebEngineDownloadRequest* req);
  void SaveBrowserData();
  std::vector<kin::PaletteResult> BuildPaletteResults(const QString& query) const;
  void FetchSearchSuggestions(const QString& query);
  void FocusFirstVisibleInput();
  std::vector<SettingRow> BuildSettingsRows() const;
  void ApplySettingToggle(const QString& setting_id);
  void SaveUserKeybindOverride(const std::string& command_id, const std::string& new_chord);
  void CheckPageEditableFocus(uint64_t timestamp_ms);
  void InjectCosmeticCss(QWebEngineView* view);
  void StartLinkHints(bool open_new_tab);
  void HandleLinkHintKey(QKeyEvent* ke);
  void CancelLinkHints();
  void ShowWhichKeyForPrefix(const std::string& prefix);

  static kin::KeyEvent TranslateKeyEvent(QKeyEvent* ke, kin::KeyEventType type, uint64_t ts);
  static uint64_t NowMs();

  QString repo_root_;
  QString user_keybinds_path_;
  QString session_path_;
  QString browser_data_path_;
  QTimer session_save_timer_;
  std::string last_session_json_;
  uint64_t last_backdrop_ms_ = 0;

  kin::KeymapEngine keymap_;
  kin::ModeController mode_;
  kin::TabSpaceModel tab_model_;
  kin::AdblockEngine adblock_;
  kin::BrowserDataStore data_store_;
  std::unordered_map<uint64_t, QWebEngineDownloadRequest*> active_downloads_;

  QWebEngineProfile* profile_ = nullptr;
  AdblockInterceptor* interceptor_ = nullptr;
  QStackedWidget* stack_ = nullptr;
  QWidget* empty_backdrop_ = nullptr;
  std::unordered_map<uint64_t, QWebEngineView*> views_by_tab_;
  TabVisualMap tab_visuals_;

  HudLayer* hud_ = nullptr;
  SpaceTransitionOverlay* space_transition_ = nullptr;
  TabSwitcherOverlay* tab_switcher_ = nullptr;
  CtrlTabSwitcherOverlay* ctrl_tab_switcher_ = nullptr;
  CommandPaletteOverlay* palette_ = nullptr;
  KeybindsOverlay* keybinds_overlay_ = nullptr;
  SettingsOverlay* settings_overlay_ = nullptr;
  HistoryOverlay* history_overlay_ = nullptr;
  DownloadsOverlay* downloads_overlay_ = nullptr;
  OnboardingOverlay* onboarding_overlay_ = nullptr;
  ContextMenuOverlay* context_menu_ = nullptr;
  int search_engine_index_ = 0;
  bool search_suggestions_enabled_ = true;
  QNetworkAccessManager* net_mgr_ = nullptr;
  QNetworkReply* active_suggest_reply_ = nullptr;
  QTimer suggest_debounce_timer_;
  QString last_suggest_query_;
  std::vector<QString> live_suggestions_;
  bool ctrl_tab_active_ = false;

  QFileSystemWatcher config_watcher_;
  QTimer which_key_timer_;
  QTimer chord_poll_timer_;
  std::string pending_which_key_prefix_;

  bool hints_active_ = false;
  bool hints_new_tab_ = false;
  QString hints_buffer_;
  int held_scroll_dir_ = 0;  // +1 = j held, -1 = k held, 0 = none
  bool space_held_ = false;
  bool space_warp_active_ = false;
  size_t space_warp_idx_ = 0;
  uint64_t space_s_hold_start_ms_ = 0;
  uint64_t space_warp_last_step_ms_ = 0;
  std::string capturing_rebind_command_;
};

}  // namespace kin_preview
