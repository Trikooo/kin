#include "kin_window.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>
#include <QWheelEvent>
#include <QWebEngineContextMenuRequest>
#include <QWebEngineHistory>
#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <chrono>
#include <fstream>
#include <sstream>

namespace kin_preview {

namespace {

std::string ReadFileStr(const QString& path) {
  std::ifstream f(path.toStdString());
  if (!f) return {};
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

QString JsQuote(const QString& s) {
  QString out = s;
  out.replace('\\', "\\\\");
  out.replace('\'', "\\'");
  out.replace('\n', "\\n");
  out.replace('\r', "");
  return "'" + out + "'";
}

std::string KeyFromQt(int key, const QString& text) {
  switch (key) {
    case Qt::Key_Escape:    return "escape";
    case Qt::Key_Tab:       return "tab";
    case Qt::Key_Backtab:   return "tab";
    case Qt::Key_Return:
    case Qt::Key_Enter:     return "enter";
    case Qt::Key_Space:     return "space";
    case Qt::Key_Backspace: return "backspace";
    case Qt::Key_Delete:    return "delete";
    case Qt::Key_Up:        return "up";
    case Qt::Key_Down:      return "down";
    case Qt::Key_Left:      return "left";
    case Qt::Key_Right:     return "right";
    case Qt::Key_Home:      return "home";
    case Qt::Key_End:       return "end";
    case Qt::Key_PageUp:    return "pageup";
    case Qt::Key_PageDown:  return "pagedown";
    case Qt::Key_Comma:     return ",";
    case Qt::Key_Period:    return ".";
    case Qt::Key_Slash:     return "/";
    case Qt::Key_Question:  return "?";
    default: break;
  }
  if (key >= Qt::Key_A && key <= Qt::Key_Z) {
    return std::string(1, static_cast<char>('a' + (key - Qt::Key_A)));
  }
  if (key >= Qt::Key_0 && key <= Qt::Key_9) {
    return std::string(1, static_cast<char>('0' + (key - Qt::Key_0)));
  }
  if (key >= Qt::Key_F1 && key <= Qt::Key_F12) {
    return "f" + std::to_string(key - Qt::Key_F1 + 1);
  }
  if (!text.isEmpty() && text[0].isPrint()) {
    return text.toLower().toStdString();
  }
  return {};
}

bool IsModifierOnlyKey(int key) {
  return key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt ||
         key == Qt::Key_Meta || key == Qt::Key_AltGr || key == Qt::Key_CapsLock;
}

std::string SpaceCommandId(const std::string& name) {
  std::string slug;
  for (unsigned char ch : name) {
    if (std::isalnum(ch)) slug.push_back(static_cast<char>(std::tolower(ch)));
    else if (ch == ' ' || ch == '-' || ch == '_') slug.push_back('_');
  }
  if (slug.empty()) slug = "unnamed";
  return "spaces.switch." + slug;
}

}  // namespace

KinWindow::KinWindow(const QString& repo_root, QWidget* parent)
    : QMainWindow(parent), repo_root_(repo_root) {
  setWindowTitle("Kin");
  resize(1360, 860);
  setStyleSheet("QMainWindow { background: #090a0e; }");

  // Zero persistent browser chrome: stacked webviews occupy 100% edge-to-edge.
  stack_ = new QStackedWidget(this);
  stack_->setContentsMargins(0, 0, 0, 0);
  auto* empty_lbl = new QLabel("Press  t  to open a page", stack_);
  empty_lbl->setAlignment(Qt::AlignCenter);
  empty_lbl->setStyleSheet(
      "QLabel { background: #090a0e; color: #525a6e; font-family: Inter, sans-serif; font-size: 13px; }");
  empty_backdrop_ = empty_lbl;
  stack_->addWidget(empty_backdrop_);
  setCentralWidget(stack_);

  SetupProfileAndAdblock();

  // Overlays sit directly above the central viewport
  space_transition_ = new SpaceTransitionOverlay(this);
  hud_ = new HudLayer(this);
  tab_switcher_ = new TabSwitcherOverlay(this);
  ctrl_tab_switcher_ = new CtrlTabSwitcherOverlay(this);
  palette_ = new CommandPaletteOverlay(this);
  keybinds_overlay_ = new KeybindsOverlay(this);
  settings_overlay_ = new SettingsOverlay(this);
  history_overlay_ = new HistoryOverlay(this);
  downloads_overlay_ = new DownloadsOverlay(this);
  onboarding_overlay_ = new OnboardingOverlay(this);
  context_menu_ = new ContextMenuOverlay(this);

  space_transition_->hide();
  tab_switcher_->hide();
  ctrl_tab_switcher_->hide();
  palette_->hide();
  keybinds_overlay_->hide();
  settings_overlay_->hide();
  history_overlay_->hide();
  downloads_overlay_->hide();
  onboarding_overlay_->hide();
  context_menu_->hide();

  context_menu_->on_dismiss = [this]() {
    if (auto* v = ActiveWebView()) v->setFocus(Qt::MouseFocusReason);
    context_menu_->hide();
  };

  ctrl_tab_switcher_->on_commit_tab = [this](uint64_t tab_id) {
    ctrl_tab_active_ = false;
    ctrl_tab_switcher_->hide();
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    tab_model_.ActivateTab(tab_id);
    ShowActiveTabView();
  };
  ctrl_tab_switcher_->on_commit_new_tab = [this]() {
    ctrl_tab_active_ = false;
    ctrl_tab_switcher_->hide();
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    ExecuteCommand("palette.open", {});
  };
  ctrl_tab_switcher_->on_cancel = [this]() {
    ctrl_tab_active_ = false;
    if (auto* v = ActiveWebView()) v->setFocus(Qt::MouseFocusReason);
    ctrl_tab_switcher_->hide();
  };

  // Wire overlay callbacks
  tab_switcher_->on_activate_tab = [this](uint64_t tab_id) {
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    tab_model_.ActivateTab(tab_id);
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    SyncOverlayVisibility();
    ShowActiveTabView();
  };
  tab_switcher_->on_new_tab = [this]() {
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    ExecuteCommand("palette.open", {});
  };
  tab_switcher_->on_close_tab = [this](uint64_t tab_id) {
    CloseRealTab(tab_id);
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
  };
  tab_switcher_->on_set_essential = [this](uint64_t tab_id, bool essential) {
    tab_model_.SetTabEssential(tab_id, essential);
    ScheduleSessionSave();
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    hud_->ShowToast(essential ? "Added to Essentials" : "Removed from Essentials");
  };
  tab_switcher_->on_reorder_tab = [this](uint64_t tab_id, size_t target_idx) {
    tab_model_.MoveTabInActiveSpace(tab_id, target_idx);
    ScheduleSessionSave();
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
  };
  tab_switcher_->on_clear_tabs = [this]() {
    auto removed = tab_model_.ClearRegularTabsInActiveSpace();
    for (uint64_t id : removed) {
      auto it = views_by_tab_.find(id);
      if (it != views_by_tab_.end()) {
        stack_->removeWidget(it->second);
        it->second->deleteLater();
        views_by_tab_.erase(it);
      }
      tab_visuals_.erase(id);
    }
    ShowActiveTabView();
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    hud_->ShowToast("Cleared unpinned tabs");
    if (!tab_model_.ActiveTab()) {
      mode_.DismissOverlay();
      if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
      ExecuteCommand("palette.open", {});
    }
  };
  tab_switcher_->on_switch_space = [this](size_t idx) {
    SwitchToSpaceAnimated(idx, 0);
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    tab_switcher_->raise();
  };
  tab_switcher_->on_create_space = [this](const QString& raw_name) {
    QString name = raw_name.trimmed();
    if (name.isEmpty()) name = QString("Space %1").arg(tab_model_.spaces().size() + 1);
    uint64_t sid = tab_model_.CreateSpace(name.toStdString());
    tab_model_.SwitchSpaceById(sid);
    ShowActiveTabView();
    ScheduleSessionSave();
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    hud_->ShowToast("Created Space: " + name);
    ExecuteCommand("palette.open", {});
  };
  tab_switcher_->on_search_changed = [this]() {
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
  };
  tab_switcher_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  net_mgr_ = new QNetworkAccessManager(this);
  suggest_debounce_timer_.setSingleShot(true);
  connect(&suggest_debounce_timer_, &QTimer::timeout, this, [this]() {
    if (palette_->isVisible() && search_suggestions_enabled_) {
      FetchSearchSuggestions(palette_->Query());
    }
  });

  palette_->on_query_changed = [this](const QString& q) {
    live_suggestions_.clear();
    palette_->SetResults(BuildPaletteResults(q), tab_visuals_);
    QString trimmed = q.trimmed();
    if (search_suggestions_enabled_ && trimmed.size() >= 2 &&
        !trimmed.startsWith('>') && !trimmed.startsWith('@') &&
        !trimmed.startsWith("http://") && !trimmed.startsWith("https://")) {
      suggest_debounce_timer_.start(140);
    } else {
      suggest_debounce_timer_.stop();
    }
  };
  palette_->on_execute = [this](const kin::PaletteResult& res, bool new_tab) {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    ExecutePaletteResult(res, new_tab);
  };
  palette_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  keybinds_overlay_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  settings_overlay_->on_activate_setting = [this](const QString& id) {
    ApplySettingToggle(id);
  };
  settings_overlay_->on_dismiss = [this]() {
    capturing_rebind_command_.clear();
    settings_overlay_->SetCapturingSettingId({});
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  history_overlay_->on_open_url = [this](const QString& url) {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    NavigateActiveOrNew(url, true);
  };
  history_overlay_->on_delete_url = [this](const QString& url) {
    data_store_.DeleteHistoryUrl(url.toStdString());
    SaveBrowserData();
    history_overlay_->Refresh(data_store_);
  };
  history_overlay_->on_clear_all = [this]() {
    data_store_.ClearHistory();
    SaveBrowserData();
    history_overlay_->Refresh(data_store_);
    hud_->ShowToast("Cleared browsing history");
  };
  history_overlay_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  downloads_overlay_->on_open_file = [this](const QString& path) {
    QProcess::startDetached("xdg-open", {path});
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };
  downloads_overlay_->on_cancel_download = [this](uint64_t id) {
    auto it = active_downloads_.find(id);
    if (it != active_downloads_.end() && it->second) it->second->cancel();
  };
  downloads_overlay_->on_clear_finished = [this]() {
    data_store_.ClearFinishedDownloads();
    SaveBrowserData();
    downloads_overlay_->Refresh(data_store_);
  };
  downloads_overlay_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  onboarding_overlay_->on_import_profile = [this](const kin::DetectedBrowserProfile& profile) {
    kin::ImportOptions opts;
    auto rep = kin::BrowserImporter::ImportFromProfile(profile, opts, data_store_);
    data_store_.SetOnboardingCompleted(true);
    SaveBrowserData();
    onboarding_overlay_->SetStatusMessage(QString::fromStdString(rep.summary));
    hud_->ShowToast("Import complete");
  };
  onboarding_overlay_->on_finish = [this]() {
    data_store_.SetOnboardingCompleted(true);
    SaveBrowserData();
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  // Timers for which-key HUD and chord timeouts
  which_key_timer_.setSingleShot(true);
  connect(&which_key_timer_, &QTimer::timeout, this, [this]() {
    if (keymap_.HasPendingChord() && !pending_which_key_prefix_.empty()) {
      ShowWhichKeyForPrefix(pending_which_key_prefix_);
    }
  });

  chord_poll_timer_.setInterval(80);
  connect(&chord_poll_timer_, &QTimer::timeout, this, [this]() {
    if (!keymap_.HasPendingChord()) return;
    if (auto res = keymap_.PollChordTimeout(NowMs())) {
      hud_->HideWhichKey();
      if (res->action == kin::DispatchAction::kExecuteCommand) {
        ExecuteCommand(res->command, res->args);
      }
    } else if (!keymap_.HasPendingChord()) {
      hud_->HideWhichKey();
    }
  });
  chord_poll_timer_.start();

  // Load keybindings + live file watcher
  QString cfg_dir = QDir::homePath() + "/.config/kin";
  QDir().mkpath(cfg_dir);
  user_keybinds_path_ = cfg_dir + "/keybindings.json";
  if (!QFile::exists(user_keybinds_path_)) {
    QFile f(user_keybinds_path_);
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
      f.write(
          "// Kin user keybindings (VSCode-style JSONC overrides)\n"
          "// Save this file while Kin is open for instant live reload.\n"
          "{\n"
          "  \"version\": 1,\n"
          "  \"bindings\": [\n"
          "    // Example: { \"key\": \"space y\", \"command\": \"palette.open\", \"args\": { \"initialQuery\": \"@yt \" }, \"when\": \"mode == normal && overlay == none\" }\n"
          "  ]\n"
          "}\n");
    }
  }
  LoadKeybindings(false);
  config_watcher_.addPath(user_keybinds_path_);
  connect(&config_watcher_, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
    // Re-add path in case editor used atomic rename-on-save (nvim/vim)
    if (!config_watcher_.files().contains(path) && QFile::exists(path)) {
      config_watcher_.addPath(path);
    }
    LoadKeybindings(true);
  });

  session_save_timer_.setSingleShot(true);
  session_save_timer_.setInterval(2000);
  connect(&session_save_timer_, &QTimer::timeout, this, &KinWindow::SaveSession);

  // Load persistent browser data (history, bookmarks, downloads, extensions, onboarding flag)
  browser_data_path_ = cfg_dir + "/browser_data.json";
  data_store_.LoadFromFile(browser_data_path_.toStdString());

  SetupInitialSpacesAndTabs();
  LayoutOverlays();

  // First-run Ardia-style onboarding if not yet completed
  if (!data_store_.onboarding_completed()) {
    QTimer::singleShot(450, this, [this]() {
      if (mode_.overlay() == kin::OverlayKind::kNone) {
        ExecuteCommand("onboarding.open", {});
      }
    });
  }

  qApp->installEventFilter(this);
}

KinWindow::~KinWindow() {
  SaveSession();
  SaveBrowserData();
  qApp->removeEventFilter(this);
}

void KinWindow::SetupProfileAndAdblock() {
  const QString filter_dir = repo_root_ + "/chromium/filter_lists";
  const QStringList list_names = {
      "kin_default_filters.txt",
      "easylist.txt",
      "easyprivacy.txt",
      "peter_lowe.txt",
  };

  QStringList list_paths;
  for (const QString& name : list_names) {
    const QString path = filter_dir + "/" + name;
    if (QFileInfo::exists(path)) list_paths.push_back(path);
  }

  const QString cache_path = QDir::homePath() + "/.cache/kin/filters.bin";
  const QFileInfo cache_info(cache_path);
  bool cache_fresh = cache_info.exists() && cache_info.size() > 0;
  if (cache_fresh) {
    for (const QString& path : list_paths) {
      if (QFileInfo(path).lastModified() > cache_info.lastModified()) {
        cache_fresh = false;
        break;
      }
    }
  }
  if (qEnvironmentVariableIsSet("KIN_REBUILD_FILTERS")) cache_fresh = false;

  bool loaded = false;
  if (cache_fresh) {
    std::string error;
    loaded = adblock_.LoadBinary(cache_path.toStdString(), &error);
    if (!loaded) {
      qWarning() << "Kin: could not load filter cache:"
                 << QString::fromStdString(error);
    }
  }

  if (!loaded) {
    adblock_.Clear();
    for (const QString& path : list_paths) {
      const std::string text = ReadFileStr(path);
      if (!text.empty()) adblock_.LoadFilterList(text);
    }
    QDir().mkpath(QFileInfo(cache_path).absolutePath());
    std::string error;
    if (!adblock_.SaveBinary(cache_path.toStdString(), &error)) {
      qWarning() << "Kin: could not write filter cache:"
                 << QString::fromStdString(error);
    }
  }

  const auto& stats = adblock_.stats();
  qInfo() << "Kin adblock:" << stats.network_block_rules << "network rules,"
          << stats.cosmetic_rules << "cosmetic rules"
          << (loaded ? "(binary cache)" : "(rebuilt from text)");

  profile_ = new QWebEngineProfile("kin_preview_profile", this);
  profile_->setHttpUserAgent(
      "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
  interceptor_ = new AdblockInterceptor(&adblock_, this);
  profile_->setUrlRequestInterceptor(interceptor_);
  InstallPhysicsScrollScript();
  connect(profile_, &QWebEngineProfile::downloadRequested, this,
          [this](QWebEngineDownloadRequest* req) { HandleDownloadRequested(req); });
}

void KinWindow::InstallPhysicsScrollScript() {
  if (!profile_) return;
  QWebEngineScript script;
  script.setName("kin_physics_scroll");
  script.setInjectionPoint(QWebEngineScript::DocumentReady);
  script.setWorldId(QWebEngineScript::MainWorld);
  script.setRunsOnSubFrames(false);
  script.setSourceCode(R"JS(
  (function() {
    if (window.__kinScroll) return;

    // Kin Hybrid 3-Regime Physics Engine:
    //  1) Key-down immediate kick + continuous closed-form thrust/drag (j/k hold)
    //  2) Asymmetric high-drag viscous brake on release (crisp stop, zero overshoot)
    //  3) Exact closed-form critically damped harmonic spring (zeta=1, omega=30) for jumps
    const V_KICK  = 1150.0;  // px/s immediate frame-1 impulse
    const V_MAX   = 2150.0;  // px/s asymptotic terminal hold velocity
    const K_HOLD  = 11.0;    // s^-1 thrust ramp rate (tau ~ 91ms)
    const K_COAST = 19.0;    // s^-1 release brake rate (half-life ~ 36ms)
    const V_DEAD  = 12.0;    // px/s stop deadzone
    const OMEGA   = 30.0;    // rad/s critically damped spring (matches Firefox APZ MSD)

    let mode = 'idle';       // 'idle' | 'velocity' | 'spring'
    let heldDir = 0;         // +1 down, -1 up, 0 released
    let v = 0.0;
    let virtualTop = 0.0;
    let lastApplied = 0.0;
    let springTarget = 0.0;
    let activeEl = null;
    let rafId = 0;
    let lastTs = 0;

    function deepActiveElement() {
      let el = document.activeElement;
      while (el && el.shadowRoot && el.shadowRoot.activeElement) {
        el = el.shadowRoot.activeElement;
      }
      return el;
    }

    function canScrollDir(el, dir) {
      if (!el || !el.isConnected) return false;
      const isRoot = (el === document.scrollingElement || el === document.documentElement || el === document.body);
      const st = window.getComputedStyle(el);
      if (st.visibility === 'hidden' || st.display === 'none') return false;
      const oy = st.overflowY;
      const allowed = isRoot ? (oy !== 'hidden' && oy !== 'clip')
                             : (oy === 'auto' || oy === 'scroll' || oy === 'overlay');
      if (!allowed) return false;
      const maxS = el.scrollHeight - el.clientHeight;
      if (maxS <= 1) return false;
      if (dir > 0) return el.scrollTop < maxS - 1;
      if (dir < 0) return el.scrollTop > 0.5;
      return true;
    }

    function findScrollContainer(dir) {
      if (activeEl && canScrollDir(activeEl, dir)) return activeEl;

      // Walk ancestors from focused element (crossing Shadow DOM)
      let node = deepActiveElement();
      while (node) {
        if (node.nodeType === 1 && canScrollDir(node, dir)) return node;
        if (node.parentElement) node = node.parentElement;
        else {
          const root = node.getRootNode && node.getRootNode();
          node = (root && root.host) ? root.host : null;
        }
      }

      // Standard page root (HN, GitHub, Wikipedia)
      const rootEl = document.scrollingElement || document.documentElement;
      if (canScrollDir(rootEl, dir)) return rootEl;

      // SPA nested container fallback (Claude.ai, Linear, Notion, Gmail): 3x3 interior sample
      let best = null;
      let bestArea = 0;
      const W = window.innerWidth;
      const H = window.innerHeight;
      const pts = [0.5, 0.3, 0.7];
      const seen = new Set();
      for (const fx of pts) {
        for (const fy of pts) {
          const stack = document.elementsFromPoint(W * fx, H * fy);
          for (const hit of stack) {
            let cur = hit;
            while (cur && cur.nodeType === 1) {
              if (seen.has(cur)) break;
              seen.add(cur);
              if (canScrollDir(cur, dir)) {
                const rect = cur.getBoundingClientRect();
                const area = rect.width * rect.height;
                if (area > bestArea) {
                  bestArea = area;
                  best = cur;
                }
              }
              cur = cur.parentElement;
            }
          }
        }
      }
      return best || rootEl;
    }

    function maxScrollOf(el) {
      return Math.max(0, el.scrollHeight - el.clientHeight);
    }

    function applyScroll(el, y) {
      const clamped = Math.max(0, Math.min(maxScrollOf(el), y));
      virtualTop = clamped;
      el.scrollTo({ top: clamped, behavior: 'instant' });
      lastApplied = el.scrollTop;
      return clamped;
    }

    function stopLoop() {
      if (rafId) {
        cancelAnimationFrame(rafId);
        rafId = 0;
      }
      mode = 'idle';
      v = 0.0;
      lastTs = 0;
    }

    function tick(ts) {
      rafId = 0;
      if (!activeEl || !activeEl.isConnected) {
        stopLoop();
        return;
      }

      let dtSec;
      if (lastTs === 0) {
        dtSec = 1.0 / 60.0;
      } else {
        const rawDt = ts - lastTs;
        if (rawDt > 200) {
          heldDir = 0;
          stopLoop();
          return;
        }
        dtSec = Math.min(Math.max(rawDt, 0.5), 50.0) / 1000.0;
      }
      lastTs = ts;

      const maxS = maxScrollOf(activeEl);

      if (mode === 'velocity') {
        let dx = 0.0;
        if (heldDir !== 0) {
          // Closed-form continuous thrust + viscous drag
          const vTarget = heldDir * V_MAX;
          const e = Math.exp(-K_HOLD * dtSec);
          dx = vTarget * dtSec + ((v - vTarget) / K_HOLD) * (1.0 - e);
          v = vTarget + (v - vTarget) * e;
        } else {
          // Closed-form asymmetric high-drag viscous brake
          const e = Math.exp(-K_COAST * dtSec);
          dx = (v / K_COAST) * (1.0 - e);
          v = v * e;
          if (Math.abs(v) < V_DEAD) {
            applyScroll(activeEl, virtualTop + dx);
            stopLoop();
            return;
          }
        }
        const nextY = virtualTop + dx;
        applyScroll(activeEl, nextY);
        if ((nextY <= 0 && v < 0) || (nextY >= maxS && v > 0)) {
          if (heldDir === 0) { stopLoop(); return; }
          v = 0.0;
        }
        rafId = requestAnimationFrame(tick);
      } else if (mode === 'spring') {
        // Exact closed-form critically damped harmonic spring (zeta = 1)
        const e = Math.exp(-OMEGA * dtSec);
        const y0 = virtualTop - springTarget;
        const nextY = springTarget + e * (y0 + (v + OMEGA * y0) * dtSec);
        v = e * (v - OMEGA * (v + OMEGA * y0) * dtSec);
        applyScroll(activeEl, nextY);
        if (Math.abs(virtualTop - springTarget) < 0.5 && Math.abs(v) < V_DEAD) {
          applyScroll(activeEl, springTarget);
          stopLoop();
          return;
        }
        rafId = requestAnimationFrame(tick);
      }
    }

    function ensureRunning() {
      if (!rafId) {
        lastTs = 0;
        rafId = requestAnimationFrame(tick);
      }
    }

    window.addEventListener('wheel', () => { if (mode !== 'idle') { heldDir = 0; stopLoop(); } }, { passive: true });
    window.addEventListener('pointerdown', () => { if (mode !== 'idle') { heldDir = 0; stopLoop(); } }, { passive: true });
    window.addEventListener('blur', () => { heldDir = 0; stopLoop(); });
    document.addEventListener('visibilitychange', () => { if (document.hidden) { heldDir = 0; stopLoop(); } });

    window.__kinScroll = {
      holdStart(dir) {
        const el = findScrollContainer(dir);
        if (!el) return;
        if (activeEl !== el || mode === 'idle') {
          activeEl = el;
          virtualTop = el.scrollTop;
          lastApplied = el.scrollTop;
        }
        // Instant cancellation on direction reversal (j -> k)
        if (mode === 'spring' || (v !== 0 && Math.sign(v) !== dir)) {
          v = 0.0;
        }
        if (Math.abs(v) < V_KICK) {
          v = dir * V_KICK;
        }
        heldDir = dir;
        mode = 'velocity';
        ensureRunning();
      },
      holdStop(dir) {
        if (heldDir === dir) heldDir = 0;
      },
      springBy(deltaPx) {
        const dir = deltaPx >= 0 ? 1 : -1;
        const el = findScrollContainer(dir);
        if (!el) return;
        if (activeEl !== el || mode === 'idle') {
          activeEl = el;
          virtualTop = el.scrollTop;
          lastApplied = el.scrollTop;
          v = 0.0;
        }
        const base = (mode === 'spring') ? springTarget : virtualTop;
        springTarget = Math.max(0, Math.min(maxScrollOf(el), base + deltaPx));
        heldDir = 0;
        mode = 'spring';
        ensureRunning();
      },
      springTo(where) {
        const dir = (where === 'top') ? -1 : 1;
        const el = findScrollContainer(dir);
        if (!el) return;
        if (activeEl !== el || mode === 'idle') {
          activeEl = el;
          virtualTop = el.scrollTop;
          lastApplied = el.scrollTop;
          v = 0.0;
        }
        springTarget = (where === 'top') ? 0 : maxScrollOf(el);
        heldDir = 0;
        mode = 'spring';
        ensureRunning();
      },
      wheelImpulse(deltaPx, cx, cy) {
        const dir = deltaPx >= 0 ? 1 : -1;
        let el = null;
        if (typeof cx === 'number' && typeof cy === 'number') {
          const stack = document.elementsFromPoint(cx, cy);
          for (const hit of stack) {
            let cur = hit;
            while (cur && cur.nodeType === 1) {
              if (canScrollDir(cur, dir)) { el = cur; break; }
              cur = cur.parentElement;
            }
            if (el) break;
          }
        }
        if (!el) el = findScrollContainer(dir);
        if (!el) return;
        if (activeEl !== el || mode === 'idle') {
          activeEl = el;
          virtualTop = el.scrollTop;
          lastApplied = el.scrollTop;
          v = 0.0;
        }
        const base = (mode === 'spring') ? springTarget : virtualTop;
        springTarget = Math.max(0, Math.min(maxScrollOf(el), base + deltaPx));
        heldDir = 0;
        mode = 'spring';
        ensureRunning();
      },
      stopAll() {
        heldDir = 0;
        stopLoop();
      }
    };
  })();
  )JS");
  profile_->scripts()->insert(script);
}

void KinWindow::StopPhysicsScroll() {
  if (held_scroll_dir_ != 0) {
    held_scroll_dir_ = 0;
    if (auto* v = ActiveWebView()) {
      v->page()->runJavaScript("if (window.__kinScroll) window.__kinScroll.stopAll();");
    }
  }
}

void KinWindow::LoadKeybindings(bool show_toast) {
  std::string defaults = ReadFileStr(repo_root_ + "/chromium/default_keybindings.jsonc");
  keymap_.LoadJsonc(defaults, false);

  std::string user_cfg = ReadFileStr(user_keybinds_path_);
  if (!user_cfg.empty()) {
    auto rep = keymap_.LoadJsonc(user_cfg, true);
    if (!rep.ok) {
      if (show_toast) {
        hud_->ShowToast(QString("keybindings.json error (L%1:%2): %3")
                            .arg(rep.error_line)
                            .arg(rep.error_column)
                            .arg(QString::fromStdString(rep.error)),
                        3600);
      }
      return;
    }
  }
  mode_.SetOptions(keymap_.options().mode_options);
  if (show_toast) {
    hud_->ShowToast("Reloaded keybindings.json");
  }
}

void KinWindow::SetupInitialSpacesAndTabs() {
  session_path_ = QDir::homePath() + "/.config/kin/session.json";

  if (QFile::exists(session_path_)) {
    const std::string text = ReadFileStr(session_path_);
    auto parsed = kin::ParseJsonc(text);
    if (parsed.ok()) {
      std::string error;
      if (tab_model_.FromJson(*parsed.value, &error)) {
        // Drop any legacy `kin://start` tabs from older sessions
        std::vector<uint64_t> legacy_ids;
        for (const auto& t : tab_model_.tabs()) {
          if (t.url == "kin://start" || t.url.rfind("https://kin.local", 0) == 0) {
            legacy_ids.push_back(t.id);
          }
        }
        for (uint64_t id : legacy_ids) tab_model_.CloseTab(id);

        ShowActiveTabView();
        if (!tab_model_.ActiveTab()) {
          QTimer::singleShot(150, this, [this]() { ExecuteCommand("palette.open", {}); });
        }
        ScheduleSessionSave();
        return;
      }
      qWarning() << "Kin: could not restore session:"
                 << QString::fromStdString(error);
    } else {
      qWarning() << "Kin: could not parse session (line"
                 << static_cast<qulonglong>(parsed.line) << "):"
                 << QString::fromStdString(parsed.error);
    }
    hud_->ShowToast("Could not restore session — starting fresh", 3200);
  }

  uint64_t work = tab_model_.CreateSpace("Work", "#7aa2f7");
  uint64_t media = tab_model_.CreateSpace("Media", "#a78bfa");

  CreateRealTab("Hacker News", "https://news.ycombinator.com", true, work);
  CreateRealTab("Wikipedia", "https://en.wikipedia.org/wiki/Neovim", true, media);
  CreateRealTab("DuckDuckGo", "https://duckduckgo.com", false, media);

  tab_model_.SwitchSpaceById(work);
  ShowActiveTabView();
  ScheduleSessionSave();
}

uint64_t KinWindow::CreateRealTab(const QString& title, const QString& url, bool activate,
                                  std::optional<uint64_t> space_id) {
  uint64_t tid = tab_model_.OpenTab(title.toStdString(), url.toStdString(), activate, space_id);
  CreateViewForTab(tid, url);
  ScheduleSessionSave();
  return tid;
}

QWebEngineView* KinWindow::CreateViewForTab(uint64_t tid, const QString& url) {
  auto* view = new QWebEngineView(stack_);
  auto* page = new QWebEnginePage(profile_, view);
  view->setPage(page);
  view->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(view, &QWidget::customContextMenuRequested, this,
          [this, view](const QPoint& pos) { ShowKinContextMenu(view, pos); });
  view->settings()->setAttribute(QWebEngineSettings::ShowScrollBars, false);
  view->settings()->setAttribute(QWebEngineSettings::ScrollAnimatorEnabled, true);
  view->settings()->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
  page->setBackgroundColor(QColor("#090a0e"));

  stack_->addWidget(view);
  views_by_tab_[tid] = view;

  connect(page, &QWebEnginePage::scrollPositionChanged, this, [this, tid, page, view](const QPointF& pos) {
    if (tab_model_.ActiveTab() && tab_model_.ActiveTab()->id == tid) {
      hud_->OnPageScrolled(pos.y(), page->contentsSize().height(), static_cast<qreal>(view->height()));
    }
  });

  connect(view, &QWebEngineView::titleChanged, this, [this, tid](const QString& t) {
    tab_model_.UpdateTab(tid, t.toStdString(), std::nullopt);
    ScheduleSessionSave();
    if (tab_model_.ActiveTab() && tab_model_.ActiveTab()->id == tid) {
      setWindowTitle("Kin — " + t);
    }
    if (tab_switcher_->isVisible()) {
      tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    }
  });

  connect(view, &QWebEngineView::iconChanged, this, [this, tid](const QIcon& icon) {
    if (!icon.isNull()) {
      tab_visuals_[tid].favicon = icon.pixmap(32, 32);
      if (tab_switcher_->isVisible()) tab_switcher_->update();
      if (palette_->isVisible()) palette_->update();
    }
  });

  connect(view, &QWebEngineView::urlChanged, this, [this, tid](const QUrl& u) {
    QString s = u.toString();
    if (!s.startsWith("https://kin.local")) {
      tab_model_.UpdateTab(tid, std::nullopt, s.toStdString());
      ScheduleSessionSave();
      if (tab_model_.ActiveTab() && tab_model_.ActiveTab()->id == tid) {
        hud_->UpdateCurrentUrl(s, s.startsWith("https://"));
      }
    } else if (tab_model_.ActiveTab() && tab_model_.ActiveTab()->id == tid) {
      hud_->UpdateCurrentUrl("kin://start", true);
    }
  });

  connect(view, &QWebEngineView::loadProgress, this, [this, tid](int p) {
    if (tab_model_.ActiveTab() && tab_model_.ActiveTab()->id == tid) {
      hud_->SetLoadProgress(p);
    }
  });

  connect(view, &QWebEngineView::loadFinished, this, [this, tid, view](bool ok) {
    if (!ok) return;
    InjectCosmeticCss(view);
    QString u = view->url().toString();
    if (!u.startsWith("data:") && !u.startsWith("https://kin.local")) {
      data_store_.RecordVisit(u.toStdString(), view->title().toStdString(),
                              QDateTime::currentSecsSinceEpoch());
      SaveBrowserData();
    }
    QTimer::singleShot(300, this, [this, tid]() { CaptureTabThumbnail(tid); });
    if (tab_model_.ActiveTab() && tab_model_.ActiveTab()->id == tid) {
      hud_->SetLoadProgress(100);
      mode_.OnNavigationCommitted(NowMs());
      hud_->SetMode(mode_.mode());

      if (!u.startsWith("data:") && !u.startsWith("https://kin.local")) {
        std::string host = kin::AdblockEngine::ExtractHost(u.toStdString());
        uint64_t blocked = 0;
        {
          std::lock_guard<std::mutex> lock(interceptor_->mutex());
          blocked = adblock_.BlockedCountForSite(host);
        }
        hud_->ShowOriginToast(QString::fromStdString(host), u.startsWith("https://"), blocked);
      }
    }
  });

  connect(page, &QWebEnginePage::linkHovered, this, [this, tid](const QString& link) {
    if (tab_model_.ActiveTab() && tab_model_.ActiveTab()->id == tid) {
      hud_->SetHoverUrl(link);
    }
  });

  view->setUrl(QUrl(url));
  return view;
}

void KinWindow::CloseRealTab(uint64_t tab_id) {
  auto it = views_by_tab_.find(tab_id);
  if (it != views_by_tab_.end()) {
    QWebEngineView* v = it->second;
    stack_->removeWidget(v);
    v->deleteLater();
    views_by_tab_.erase(it);
  }
  tab_visuals_.erase(tab_id);
  tab_model_.CloseTab(tab_id);
  ShowActiveTabView();
  ScheduleSessionSave();
  if (!tab_model_.ActiveTab() && mode_.overlay() == kin::OverlayKind::kNone) {
    ExecuteCommand("palette.open", {});
  }
}

void KinWindow::ScheduleSessionSave() {
  session_save_timer_.start();
}

void KinWindow::SaveSession() {
  if (session_path_.isEmpty()) return;

  const std::string json = tab_model_.ToJson().Dump(2);
  if (json == last_session_json_) return;

  QDir().mkpath(QFileInfo(session_path_).absolutePath());
  QSaveFile file(session_path_);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    qWarning() << "Kin: cannot open session file for writing:" << session_path_;
    return;
  }
  file.write(json.data(), static_cast<qint64>(json.size()));
  if (!file.commit()) {
    qWarning() << "Kin: cannot commit session file:" << session_path_;
    return;
  }
  last_session_json_ = json;
}

void KinWindow::closeEvent(QCloseEvent* event) {
  SaveSession();
  QMainWindow::closeEvent(event);
}

void KinWindow::ShowActiveTabView() {
  const auto* active = tab_model_.ActiveTab();
  if (!active) {
    stack_->setCurrentWidget(empty_backdrop_);
    setWindowTitle("Kin");
    hud_->UpdateCurrentUrl("", true);
    return;
  }

  // Restored tabs are loaded lazily: only materialize a web view when the
  // tab becomes active for the first time.
  auto it = views_by_tab_.find(active->id);
  if (it == views_by_tab_.end()) {
    CreateViewForTab(active->id, QString::fromStdString(active->url));
    it = views_by_tab_.find(active->id);
    if (it == views_by_tab_.end()) return;
  }

  stack_->setCurrentWidget(it->second);
  if (mode_.overlay() == kin::OverlayKind::kNone) {
    it->second->setFocus(Qt::MouseFocusReason);
  }
  QString title = it->second->title();
  setWindowTitle(title.isEmpty() ? "Kin" : ("Kin — " + title));
  QString u = it->second->url().toString();
  if (u.startsWith("https://kin.local") || u.isEmpty()) {
    hud_->UpdateCurrentUrl("kin://start", true);
  } else {
    hud_->UpdateCurrentUrl(u, u.startsWith("https://"));
  }
  ScheduleSessionSave();
}

QWebEngineView* KinWindow::ActiveWebView() const {
  const auto* active = tab_model_.ActiveTab();
  if (!active) return nullptr;
  auto it = views_by_tab_.find(active->id);
  return it == views_by_tab_.end() ? nullptr : it->second;
}

void KinWindow::InjectCosmeticCss(QWebEngineView* view) {
  if (!view) return;
  QString url = view->url().toString();
  if (url.startsWith("data:") || url.startsWith("https://kin.local")) return;

  std::string host = kin::AdblockEngine::ExtractHost(url.toStdString());
  std::string css;
  {
    std::lock_guard<std::mutex> lock(interceptor_->mutex());
    css = adblock_.BuildCosmeticStylesheet(host);
  }
  if (css.empty()) return;

  QString js = QString(
      "(function(){"
      "  let el = document.getElementById('__kin_cosmetic_css');"
      "  if (!el) { el = document.createElement('style'); el.id = '__kin_cosmetic_css'; "
      "    (document.head || document.documentElement).appendChild(el); }"
      "  el.textContent = %1;"
      "})();")
      .arg(JsQuote(QString::fromStdString(css)));
  view->page()->runJavaScript(js);
}

void KinWindow::LayoutOverlays() {
  QRect r = rect();
  space_transition_->setGeometry(r);
  hud_->setGeometry(r);
  tab_switcher_->setGeometry(r);
  ctrl_tab_switcher_->setGeometry(r);
  palette_->setGeometry(r);
  keybinds_overlay_->setGeometry(r);
  settings_overlay_->setGeometry(r);
  history_overlay_->setGeometry(r);
  downloads_overlay_->setGeometry(r);
  onboarding_overlay_->setGeometry(r);
  context_menu_->setGeometry(r);
  if (space_transition_->isVisible()) space_transition_->raise();
  hud_->raise();
  if (tab_switcher_->isVisible()) tab_switcher_->raise();
  if (ctrl_tab_switcher_->isVisible()) ctrl_tab_switcher_->raise();
  if (palette_->isVisible()) palette_->raise();
  if (keybinds_overlay_->isVisible()) keybinds_overlay_->raise();
  if (settings_overlay_->isVisible()) settings_overlay_->raise();
  if (history_overlay_->isVisible()) history_overlay_->raise();
  if (downloads_overlay_->isVisible()) downloads_overlay_->raise();
  if (onboarding_overlay_->isVisible()) onboarding_overlay_->raise();
  if (context_menu_->isVisible()) context_menu_->raise();
}

void KinWindow::ShowKinContextMenu(QWebEngineView* view, const QPoint& view_pos) {
  if (!view) return;
  QWebEngineContextMenuRequest* req = view->lastContextMenuRequest();
  if (!req) return;

  std::vector<ContextMenuItem> items;
  auto add_sep = [&]() {
    if (!items.empty() && !items.back().is_separator) {
      items.push_back({"", "", false, true, {}});
    }
  };

  if (req->linkUrl().isValid()) {
    QString link = req->linkUrl().toString();
    items.push_back({"Open Link in New Tab", "", true, false, [this, link]() {
      NavigateActiveOrNew(link, true);
    }});
    items.push_back({"Copy Link Address", "", true, false, [this, link]() {
      qApp->clipboard()->setText(link);
      RefreshVibrancyBackdrop();
      hud_->ShowToast("Copied Link Address");
    }});
    add_sep();
  }

  if (req->mediaType() == QWebEngineContextMenuRequest::MediaTypeImage && req->mediaUrl().isValid()) {
    QString img_url = req->mediaUrl().toString();
    items.push_back({"Open Image in New Tab", "", true, false, [this, img_url]() {
      NavigateActiveOrNew(img_url, true);
    }});
    items.push_back({"Copy Image", "", true, false, [view]() {
      view->triggerPageAction(QWebEnginePage::CopyImageToClipboard);
    }});
    items.push_back({"Copy Image Address", "", true, false, [this, img_url]() {
      qApp->clipboard()->setText(img_url);
      RefreshVibrancyBackdrop();
      hud_->ShowToast("Copied Image Address");
    }});
    items.push_back({"Save Image As…", "", true, false, [view]() {
      view->triggerPageAction(QWebEnginePage::DownloadImageToDisk);
    }});
    add_sep();
  }

  if (!req->selectedText().isEmpty()) {
    QString sel = req->selectedText().trimmed();
    items.push_back({"Copy", "ctrl+c", true, false, [view]() {
      view->triggerPageAction(QWebEnginePage::Copy);
    }});
    QString preview = sel.size() > 18 ? (sel.left(18) + "…") : sel;
    items.push_back({"Search for \"" + preview + "\"", "", true, false, [this, sel]() {
      NavigateActiveOrNew("https://duckduckgo.com/?q=" + QUrl::toPercentEncoding(sel), true);
    }});
    add_sep();
  }

  if (req->isContentEditable()) {
    items.push_back({"Cut", "ctrl+x", true, false, [view]() { view->triggerPageAction(QWebEnginePage::Cut); }});
    items.push_back({"Paste", "ctrl+v", true, false, [view]() { view->triggerPageAction(QWebEnginePage::Paste); }});
    items.push_back({"Select All", "ctrl+a", true, false, [view]() { view->triggerPageAction(QWebEnginePage::SelectAll); }});
    add_sep();
  }

  items.push_back({"Back", "H", view->history()->canGoBack(), false, [view]() { view->back(); }});
  items.push_back({"Forward", "L", view->history()->canGoForward(), false, [view]() { view->forward(); }});
  items.push_back({"Reload", "r", true, false, [view]() { view->reload(); }});
  add_sep();
  items.push_back({"Copy Page URL", "y", true, false, [this]() { ExecuteCommand("nav.yankUrl", {}); }});
  items.push_back({"Toggle Ad Blocker", "space a", true, false, [this]() { ExecuteCommand("adblock.toggleSite", {}); }});

  RefreshVibrancyBackdrop();
  QPoint win_pos = view->mapTo(this, view_pos);
  context_menu_->OpenAt(win_pos, std::move(items));
}

void KinWindow::RefreshVibrancyBackdrop(bool force) {
  uint64_t now = NowMs();
  if (!force && last_backdrop_ms_ > 0 && (now - last_backdrop_ms_) < 180) {
    return;  // Performance guard: avoid redundant GPU readbacks within 180ms
  }
  if (auto* v = ActiveWebView()) {
    if (v->width() >= 64 && v->height() >= 64) {
      SetVibrancyBackdropSource(v->grab());
      last_backdrop_ms_ = now;
    }
  }
}

void KinWindow::SaveBrowserData() {
  if (!browser_data_path_.isEmpty()) {
    data_store_.SaveToFile(browser_data_path_.toStdString());
  }
}

std::vector<kin::PaletteResult> KinWindow::BuildPaletteResults(const QString& query) const {
  std::string q = query.trimmed().toStdString();
  bool commands_only = !q.empty() && q[0] == '>';
  auto results = tab_model_.QueryPalette(q, keymap_);

  if (!commands_only) {
    std::unordered_set<std::string> seen_urls;
    for (const auto& r : results) {
      if (!r.target_url.empty()) seen_urls.insert(r.target_url);
    }

    // Populate from Browsing History (empty query -> recent visits; typed -> frecency matches)
    auto hist = data_store_.SearchHistory(q, q.empty() ? 6 : 6);
    int rank = q.empty() ? 400 : 320;
    for (const auto& h : hist) {
      if (!seen_urls.insert(h.url).second) continue;
      kin::PaletteResult r;
      r.kind = kin::PaletteResultKind::kNavigateUrl;
      r.title = h.title.empty() ? h.url : h.title;
      r.subtitle = h.url;
      r.target_url = h.url;
      r.score = rank--;
      results.push_back(std::move(r));
    }

    // Bookmarks when typing
    if (!q.empty()) {
      for (const auto& b : data_store_.SearchBookmarks(q, 3)) {
        if (!seen_urls.insert(b.url).second) continue;
        kin::PaletteResult r;
        r.kind = kin::PaletteResultKind::kNavigateUrl;
        r.title = b.title.empty() ? b.url : b.title;
        r.subtitle = b.url;
        r.target_url = b.url;
        r.score = 350;
        results.push_back(std::move(r));
      }
    }

    // Optional live search suggestions (DuckDuckGo Autocomplete, zero Google)
    if (search_suggestions_enabled_ && !q.empty() && query.trimmed() == last_suggest_query_) {
      int srank = 180;
      for (const QString& sug : live_suggestions_) {
        std::string s = sug.toStdString();
        if (s == q) continue;
        kin::PaletteResult r;
        r.kind = kin::PaletteResultKind::kWebSearch;
        r.title = s;
        r.subtitle = "Search suggestion";
        r.target_url = "https://duckduckgo.com/?q=" + QUrl::toPercentEncoding(sug).toStdString();
        r.score = srank--;
        results.push_back(std::move(r));
      }
    }

    std::sort(results.begin(), results.end(), [](const kin::PaletteResult& a, const kin::PaletteResult& b) {
      return a.score > b.score;
    });
  }
  return results;
}

void KinWindow::FetchSearchSuggestions(const QString& query) {
  if (!net_mgr_ || !search_suggestions_enabled_) return;
  QString trimmed = query.trimmed();
  if (trimmed.size() < 2) return;
  if (active_suggest_reply_) {
    QNetworkReply* old = active_suggest_reply_;
    active_suggest_reply_ = nullptr;
    old->disconnect(this);
    old->abort();
    old->deleteLater();
  }
  last_suggest_query_ = trimmed;
  QUrl url("https://duckduckgo.com/ac/?q=" + QUrl::toPercentEncoding(trimmed) + "&type=list");
  QNetworkRequest req(url);
  req.setHeader(QNetworkRequest::UserAgentHeader, "Kin/1.0");
  QNetworkReply* reply = net_mgr_->get(req);
  active_suggest_reply_ = reply;
  connect(reply, &QNetworkReply::finished, this, [this, reply, trimmed]() {
    if (active_suggest_reply_ == reply) {
      active_suggest_reply_ = nullptr;
    }
    const bool ok = (reply->error() == QNetworkReply::NoError && reply->isOpen());
    QByteArray body = ok ? reply->readAll() : QByteArray();
    reply->deleteLater();
    if (!ok || !palette_->isVisible() || palette_->Query().trimmed() != trimmed) return;

    auto parsed = kin::ParseJsonc(body.toStdString());
    if (!parsed.ok() || !parsed.value->IsArray() || parsed.value->AsArray().size() < 2) return;
    const auto& arr = parsed.value->AsArray()[1];
    if (!arr.IsArray()) return;
    live_suggestions_.clear();
    for (const auto& item : arr.AsArray()) {
      if (item.IsString() && live_suggestions_.size() < 4) {
        live_suggestions_.push_back(QString::fromStdString(item.AsString()));
      }
    }
    palette_->SetResults(BuildPaletteResults(palette_->Query()), tab_visuals_);
  });
}

void KinWindow::FocusFirstVisibleInput() {
  auto* view = ActiveWebView();
  if (!view) return;
  const QString js = R"JS(
  (function() {
    const sel = 'input:not([type="hidden"]):not([type="checkbox"]):not([type="radio"]):not([type="button"]):not([type="submit"]):not([type="reset"]):not([type="file"]):not([disabled]), textarea:not([disabled]), [contenteditable="true"]';
    const els = Array.from(document.querySelectorAll(sel));
    for (const el of els) {
      const r = el.getBoundingClientRect();
      const st = window.getComputedStyle(el);
      if (r.width > 12 && r.height > 10 && st.visibility !== 'hidden' && st.display !== 'none' &&
          r.bottom > 0 && r.top < window.innerHeight && r.right > 0 && r.left < window.innerWidth) {
        el.focus({ preventScroll: true });
        if (typeof el.setSelectionRange === 'function' && typeof el.value === 'string') {
          try { el.setSelectionRange(el.value.length, el.value.length); } catch (_) {}
        }
        return true;
      }
    }
    return false;
  })();
  )JS";
  view->page()->runJavaScript(js);
}

void KinWindow::HandleDownloadRequested(QWebEngineDownloadRequest* req) {
  if (!req) return;
  QString dl_dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
  if (dl_dir.isEmpty()) dl_dir = QDir::homePath() + "/Downloads";
  QDir().mkpath(dl_dir);

  QString fname = req->suggestedFileName();
  if (fname.isEmpty()) fname = "download";
  req->setDownloadDirectory(dl_dir);
  req->setDownloadFileName(fname);
  req->accept();

  uint64_t id = data_store_.NextDownloadId();
  active_downloads_[id] = req;

  auto sync_entry = [this, id, req, dl_dir, fname]() {
    kin::DownloadEntry e;
    e.id = id;
    e.filename = fname.toStdString();
    e.url = req->url().toString().toStdString();
    e.save_path = (dl_dir + "/" + fname).toStdString();
    e.bytes_received = req->receivedBytes();
    e.bytes_total = req->totalBytes();
    e.started_sec = QDateTime::currentSecsSinceEpoch();
    switch (req->state()) {
      case QWebEngineDownloadRequest::DownloadCompleted:   e.state = "completed"; break;
      case QWebEngineDownloadRequest::DownloadCancelled:   e.state = "cancelled"; break;
      case QWebEngineDownloadRequest::DownloadInterrupted: e.state = "failed"; break;
      default:                                             e.state = "in_progress"; break;
    }
    data_store_.UpsertDownload(std::move(e));
    if (downloads_overlay_->isVisible()) downloads_overlay_->Refresh(data_store_);
  };

  sync_entry();
  RefreshVibrancyBackdrop();
  hud_->ShowToast("Downloading " + fname);

  connect(req, &QWebEngineDownloadRequest::receivedBytesChanged, this, sync_entry);
  connect(req, &QWebEngineDownloadRequest::stateChanged, this, [this, id, fname, sync_entry](QWebEngineDownloadRequest::DownloadState st) {
    sync_entry();
    if (st != QWebEngineDownloadRequest::DownloadInProgress) {
      active_downloads_.erase(id);
      SaveBrowserData();
      if (st == QWebEngineDownloadRequest::DownloadCompleted) {
        RefreshVibrancyBackdrop();
        hud_->ShowToast("Downloaded " + fname);
      }
    }
  });
}

void KinWindow::CaptureTabThumbnail(uint64_t tab_id) {
  auto it = views_by_tab_.find(tab_id);
  if (it == views_by_tab_.end() || !it->second) return;
  QWebEngineView* view = it->second;
  if (view->width() < 64 || view->height() < 64) return;
  QPixmap shot = view->grab();
  if (!shot.isNull()) {
    tab_visuals_[tab_id].thumbnail =
        shot.scaled(384, 224, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    if (tab_switcher_->isVisible()) tab_switcher_->update();
  }
}

std::vector<SettingRow> KinWindow::BuildSettingsRows() const {
  static const char* kEngines[] = {"DuckDuckGo", "Kagi", "Startpage", "Brave Search"};
  std::vector<SettingRow> rows = {
      {"search_engine", "General", "Search Engine", "Default search provider for command bar",
       kEngines[search_engine_index_ % 4]},
      {"search_suggestions", "General", "Search Suggestions", "Show autocomplete suggestions in command bar",
       search_suggestions_enabled_ ? "On" : "Off"},
      {"open_onboarding", "General", "Import Browser Data", "Import history, bookmarks, cookies, and extensions",
       "Import  →"},
      {"session_info", "General", "Session File", "~/.config/kin/session.json", "Enabled"},

      {"theme", "Appearance", "Theme", "Interface color scheme",
       KinTheme::Current().name},
      {"tab_layout", "Appearance", "Tab Layout", "Tab list orientation",
       tab_model_.tab_layout() == kin::TabLayout::kHorizontal ? "Horizontal" : "Vertical"},

      {"auto_input", "Keyboard", "Auto Input Mode", "Switch to Input mode when clicking text fields",
       mode_.options().auto_input_on_focus ? "On" : "Off"},
      {"ignore_autofocus", "Keyboard", "Ignore Page Autofocus", "Stay in Normal mode on page load",
       mode_.options().ignore_autofocus_on_load ? "On" : "Off"},
      {"open_keybinds_ui", "Keyboard", "Keyboard Shortcuts", "View all bound commands",
       "Open (`?`)"},
      {"edit_keybinds", "Keyboard", "Keybindings File", "~/.config/kin/keybindings.json",
       "Open  →"},

      {"adblock", "Privacy", "Ad Blocker", "Block ads and trackers",
       adblock_.global_enabled() ? "On" : "Off"},
      {"open_history", "Privacy", "History",
       QString("%1 entries").arg(data_store_.history().size()), "Open (`Ctrl+H`)"},
      {"open_downloads", "Privacy", "Downloads",
       QString("%1 files").arg(data_store_.downloads().size()), "Open (`Ctrl+J`)"},
      {"clear_history", "Privacy", "Clear History", "Remove saved browsing history",
       "Clear"},
  };

  // Dynamic "Move to <Named> Space" shortcuts (distinct per Space, bindable to any key!)
  for (const auto& sp : tab_model_.spaces()) {
    std::string cmd_id = SpaceCommandId(sp.name);
    QStringList keys;
    for (const auto& b : keymap_.active_bindings()) {
      if (b.command == cmd_id) keys << QString::fromStdString(kin::FormatKeyChord(b.chord));
    }
    rows.push_back({
        "rebind:" + QString::fromStdString(cmd_id),
        "Keybindings",
        "Move to " + QString::fromStdString(sp.name) + " Space",
        QString::fromStdString(cmd_id) + "  ·  Click or Enter to bind",
        keys.isEmpty() ? "Unbound" : keys.join(" · "),
    });
  }

  for (const auto& hit : keymap_.SearchCommands("")) {
    QStringList keys;
    for (const auto& sc : hit.shortcuts) keys << QString::fromStdString(sc);
    rows.push_back({
        "rebind:" + QString::fromStdString(hit.command.id),
        "Keybindings",
        QString::fromStdString(hit.command.title),
        QString::fromStdString(hit.command.id) + "  ·  Click or Enter to rebind",
        keys.isEmpty() ? "Unbound" : keys.join(" · "),
    });
  }
  return rows;
}

void KinWindow::ApplySettingToggle(const QString& id) {
  if (id == "theme") {
    QString name = KinTheme::CyclePreset();
    RefreshVibrancyBackdrop(true);
    hud_->ShowToast("Theme: " + name);
    hud_->update();
    tab_switcher_->update();
    palette_->update();
    keybinds_overlay_->update();
    settings_overlay_->update();
    history_overlay_->update();
    downloads_overlay_->update();
    onboarding_overlay_->update();
  } else if (id == "tab_layout") {
    tab_model_.ToggleTabLayout();
    ScheduleSessionSave();
  } else if (id == "adblock") {
    std::lock_guard<std::mutex> lock(interceptor_->mutex());
    adblock_.SetGlobalEnabled(!adblock_.global_enabled());
  } else if (id == "search_engine") {
    search_engine_index_ = (search_engine_index_ + 1) % 4;
    struct Eng { const char* name; const char* url; };
    static const Eng kEngines[] = {
        {"DuckDuckGo", "https://duckduckgo.com/?q={query}"},
        {"Kagi", "https://kagi.com/search?q={query}"},
        {"Startpage", "https://www.startpage.com/sp/search?query={query}"},
        {"Brave Search", "https://search.brave.com/search?q={query}"},
    };
    const auto& e = kEngines[search_engine_index_];
    tab_model_.SetDefaultSearchTemplate(e.name, e.url);
  } else if (id == "search_suggestions") {
    search_suggestions_enabled_ = !search_suggestions_enabled_;
    if (!search_suggestions_enabled_) live_suggestions_.clear();
  } else if (id == "auto_input") {
    auto opts = mode_.options();
    opts.auto_input_on_focus = !opts.auto_input_on_focus;
    mode_.SetOptions(opts);
  } else if (id == "ignore_autofocus") {
    auto opts = mode_.options();
    opts.ignore_autofocus_on_load = !opts.ignore_autofocus_on_load;
    mode_.SetOptions(opts);
  } else if (id == "open_onboarding") {
    ExecuteCommand("onboarding.open", {});
    return;
  } else if (id == "open_keybinds_ui") {
    ExecuteCommand("keybinds.open", {});
    return;
  } else if (id == "open_history") {
    ExecuteCommand("history.open", {});
    return;
  } else if (id == "open_downloads") {
    ExecuteCommand("downloads.open", {});
    return;
  } else if (id == "clear_history") {
    data_store_.ClearHistory();
    SaveBrowserData();
    hud_->ShowToast("Cleared browsing history");
  } else if (id.startsWith("rebind:")) {
    capturing_rebind_command_ = id.mid(7).toStdString();
    settings_overlay_->SetCapturingSettingId(id);
    return;
  } else if (id == "edit_keybinds") {
    QProcess::startDetached("omarchy-launch-editor", {user_keybinds_path_});
    hud_->ShowToast("Opened keybindings.json in editor");
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    return;
  }
  settings_overlay_->UpdateRows(BuildSettingsRows());
}

void KinWindow::SaveUserKeybindOverride(const std::string& command_id, const std::string& new_chord) {
  // Determine the `when` clause and existing bound keys from active bindings
  std::string when_clause =
      (command_id.rfind("spaces.switch.", 0) == 0) ? "true" : "mode == normal && overlay == none";
  std::vector<std::string> old_keys;
  for (const auto& b : keymap_.active_bindings()) {
    if (b.command == command_id) {
      if (!b.when_raw.empty()) when_clause = b.when_raw;
      old_keys.push_back(kin::FormatKeyChord(b.chord));
    }
  }

  kin::JsonValue::Array bindings;

  std::string existing = ReadFileStr(user_keybinds_path_);
  if (!existing.empty()) {
    auto parsed = kin::ParseJsonc(existing);
    if (parsed.ok() && parsed.value->IsObject()) {
      if (const auto* arr = parsed.value->Get("bindings"); arr && arr->IsArray()) {
        for (const auto& entry : arr->AsArray()) {
          if (!entry.IsObject()) continue;
          const auto* cmd = entry.Get("command");
          if (cmd && cmd->IsString()) {
            const std::string& c = cmd->AsString();
            if (c == command_id || c == ("-" + command_id)) continue;  // Replace previous override
          }
          bindings.push_back(entry);
        }
      }
    }
  }

  // Unbind previous keys for this command
  for (const auto& ok : old_keys) {
    kin::JsonValue::Object unbind;
    unbind["key"] = ok;
    unbind["command"] = "-" + command_id;
    bindings.emplace_back(std::move(unbind));
  }

  // Bind the new key chord
  if (!new_chord.empty()) {
    kin::JsonValue::Object bind;
    bind["key"] = new_chord;
    bind["command"] = command_id;
    bind["when"] = when_clause;
    bindings.emplace_back(std::move(bind));
  }

  kin::JsonValue::Object root_obj;
  root_obj["version"] = 1;
  root_obj["bindings"] = std::move(bindings);
  const std::string out = kin::JsonValue(std::move(root_obj)).Dump(2) + "\n";

  QDir().mkpath(QFileInfo(user_keybinds_path_).absolutePath());
  QSaveFile file(user_keybinds_path_);
  if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    file.write(out.data(), static_cast<qint64>(out.size()));
    file.commit();
  }
  LoadKeybindings(false);
}

void KinWindow::resizeEvent(QResizeEvent* event) {
  QMainWindow::resizeEvent(event);
  LayoutOverlays();
}

void KinWindow::SyncOverlayVisibility() {
  hud_->SetMode(mode_.mode());
  context_menu_->hide();
  if (mode_.overlay() != kin::OverlayKind::kNone) StopPhysicsScroll();
  auto hide_others = [this](QWidget* keep) {
    if (tab_switcher_ != keep) tab_switcher_->hide();
    if (palette_ != keep) palette_->hide();
    if (keybinds_overlay_ != keep) keybinds_overlay_->hide();
    if (settings_overlay_ != keep) settings_overlay_->hide();
    if (history_overlay_ != keep) history_overlay_->hide();
    if (downloads_overlay_ != keep) downloads_overlay_->hide();
    if (onboarding_overlay_ != keep) onboarding_overlay_->hide();
  };
  switch (mode_.overlay()) {
    case kin::OverlayKind::kNone:
      // Transfer focus to the active webview with MouseFocusReason BEFORE hiding
      // overlay QLineEdits, so Qt never synthesizes a TabFocusReason that causes
      // Blink to focus "Skip to content" and scroll pages back to the top!
      if (auto* v = ActiveWebView()) v->setFocus(Qt::MouseFocusReason);
      hide_others(nullptr);
      break;
    case kin::OverlayKind::kTabList:
      hide_others(tab_switcher_);
      if (!tab_switcher_->isVisible()) {
        RefreshVibrancyBackdrop();
        if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
        tab_switcher_->Open(tab_model_, tab_visuals_, adblock_.total_blocked(), mode_.overlay_search());
      } else {
        tab_switcher_->SetSearchActive(mode_.overlay_search());
        tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
      }
      break;
    case kin::OverlayKind::kCommandPalette: {
      hide_others(palette_);
      RefreshVibrancyBackdrop();
      palette_->show();
      palette_->raise();
      // Guarantee immediate + deferred focus so QtWebEngine cannot steal it back on Wayland!
      palette_->Input()->setFocus(Qt::ActiveWindowFocusReason);
      bool select_all = palette_->IsEditUrlMode();
      if (select_all) palette_->Input()->selectAll();
      QTimer::singleShot(0, this, [this, select_all]() {
        if (palette_->isVisible()) {
          palette_->Input()->setFocus(Qt::ActiveWindowFocusReason);
          if (select_all) palette_->Input()->selectAll();
        }
      });
      break;
    }
    case kin::OverlayKind::kKeybinds:
      hide_others(keybinds_overlay_);
      RefreshVibrancyBackdrop();
      keybinds_overlay_->Open(keymap_, user_keybinds_path_);
      QTimer::singleShot(0, this, [this]() {
        if (keybinds_overlay_->isVisible()) keybinds_overlay_->Input()->setFocus(Qt::ActiveWindowFocusReason);
      });
      break;
    case kin::OverlayKind::kSettings:
      hide_others(settings_overlay_);
      RefreshVibrancyBackdrop();
      settings_overlay_->Open(BuildSettingsRows());
      break;
    case kin::OverlayKind::kHistory:
      hide_others(history_overlay_);
      RefreshVibrancyBackdrop();
      history_overlay_->Open(data_store_);
      QTimer::singleShot(0, this, [this]() {
        if (history_overlay_->isVisible()) history_overlay_->Input()->setFocus(Qt::ActiveWindowFocusReason);
      });
      break;
    case kin::OverlayKind::kDownloads:
      hide_others(downloads_overlay_);
      RefreshVibrancyBackdrop();
      downloads_overlay_->Open(data_store_);
      break;
    case kin::OverlayKind::kOnboarding:
      hide_others(onboarding_overlay_);
      RefreshVibrancyBackdrop();
      onboarding_overlay_->Open(kin::BrowserImporter::DetectProfiles(QDir::homePath().toStdString()));
      break;
    case kin::OverlayKind::kSpaceSwitcher:
      hide_others(nullptr);
      break;
  }
}

void KinWindow::CheckPageEditableFocus(uint64_t timestamp_ms) {
  auto* view = ActiveWebView();
  if (!view) return;
  const QString js =
      "(function(){"
      "  const a = document.activeElement;"
      "  if (!a) return false;"
      "  const t = (a.tagName || '').toUpperCase();"
      "  if (t === 'INPUT') {"
      "    const tp = (a.type || 'text').toLowerCase();"
      "    return !['button','submit','reset','checkbox','radio','file','image'].includes(tp);"
      "  }"
      "  return t === 'TEXTAREA' || t === 'SELECT' || a.isContentEditable === true;"
      "})();";
  view->page()->runJavaScript(js, [this, timestamp_ms](const QVariant& result) {
    mode_.OnTextInputFocusChanged(result.toBool(), timestamp_ms);
    hud_->SetMode(mode_.mode());
  });
}

void KinWindow::StartLinkHints(bool open_new_tab) {
  auto* view = ActiveWebView();
  if (!view) return;
  hints_active_ = true;
  hints_new_tab_ = open_new_tab;
  hints_buffer_.clear();
  hud_->ShowToast(open_new_tab ? "Link Hints (New Tab) — type letters, Esc cancel"
                               : "Link Hints — type letters, Esc cancel",
                  2400);

  const QString js = R"JS(
  (function(){
    const old = document.getElementById('__kin_hints_root');
    if (old) old.remove();
    const chars = 'asdfghjklqweruiopzxcvbnm';
    const els = Array.from(document.querySelectorAll('a[href],button,input,textarea,select,[role="button"],[onclick]'))
      .filter(el => {
        const r = el.getBoundingClientRect();
        return r.width > 4 && r.height > 4 && r.bottom >= 0 && r.top <= window.innerHeight && r.right >= 0 && r.left <= window.innerWidth;
      });
    const root = document.createElement('div');
    root.id = '__kin_hints_root';
    root.style.cssText = 'position:fixed;inset:0;pointer-events:none;z-index:2147483647;';
    window.__kinHints = [];
    const total = els.length;
    const labelFor = (i) => {
      if (total <= chars.length) return chars[i];
      const a = Math.floor(i / chars.length);
      const b = i % chars.length;
      return chars[a % chars.length] + chars[b];
    };
    els.forEach((el, idx) => {
      const label = labelFor(idx);
      const r = el.getBoundingClientRect();
      const tag = document.createElement('div');
      tag.textContent = label.toUpperCase();
      tag.dataset.hint = label;
      tag.style.cssText = 'position:fixed;left:' + Math.max(2, r.left) + 'px;top:' + Math.max(2, r.top) +
        'px;background:#0d0f14;color:#f59e0b;border:1px solid rgba(245,158,11,0.85);' +
        'font:700 11px/1 monospace;padding:2px 5px;border-radius:4px;box-shadow:0 2px 8px rgba(0,0,0,0.55);';
      root.appendChild(tag);
      window.__kinHints.push({ label, el, tag });
    });
    document.documentElement.appendChild(root);
    return els.length;
  })();
  )JS";
  view->page()->runJavaScript(js, [this](const QVariant& count) {
    if (count.toInt() == 0) {
      CancelLinkHints();
      hud_->ShowToast("No visible links on page");
    }
  });
}

void KinWindow::CancelLinkHints() {
  hints_active_ = false;
  hints_buffer_.clear();
  if (auto* view = ActiveWebView()) {
    view->page()->runJavaScript(
        "var r=document.getElementById('__kin_hints_root'); if(r) r.remove(); window.__kinHints=[];");
  }
}

void KinWindow::HandleLinkHintKey(QKeyEvent* ke) {
  if (ke->key() == Qt::Key_Escape) {
    CancelLinkHints();
    return;
  }
  if (ke->key() == Qt::Key_Backspace && !hints_buffer_.isEmpty()) {
    hints_buffer_.chop(1);
  } else if (ke->key() >= Qt::Key_A && ke->key() <= Qt::Key_Z) {
    hints_buffer_.append(QChar('a' + (ke->key() - Qt::Key_A)));
  } else {
    return;
  }

  auto* view = ActiveWebView();
  if (!view) return;
  QString js = QString(
      "(function(buf){"
      "  const list = window.__kinHints || [];"
      "  let matches = [];"
      "  for (const h of list) {"
      "    if (h.label.startsWith(buf)) { h.tag.style.display='block'; matches.push(h); }"
      "    else { h.tag.style.display='none'; }"
      "  }"
      "  if (matches.length === 0) return { status: 'none' };"
      "  if (matches.length === 1 && matches[0].label === buf) {"
      "    const el = matches[0].el;"
      "    window.__kinLastEl = el;"
      "    const href = el.href || '';"
      "    const t = (el.tagName || '').toUpperCase();"
      "    const editable = (t === 'INPUT' || t === 'TEXTAREA' || el.isContentEditable);"
      "    return { status: 'hit', href: href, editable: editable };"
      "  }"
      "  return { status: 'pending', count: matches.length };"
      "})(%1);")
      .arg(JsQuote(hints_buffer_));

  view->page()->runJavaScript(js, [this, view](const QVariant& res) {
    auto map = res.toMap();
    QString st = map.value("status").toString();
    if (st == "none") {
      CancelLinkHints();
    } else if (st == "hit") {
      QString href = map.value("href").toString();
      bool editable = map.value("editable").toBool();
      bool new_tab = hints_new_tab_;
      CancelLinkHints();
      if (new_tab && !href.isEmpty()) {
        CreateRealTab(href, href, false);
        hud_->ShowToast("Opened link in background tab");
      } else if (!href.isEmpty() && !editable) {
        view->setUrl(QUrl(href));
      } else {
        view->page()->runJavaScript(
            "if (window.__kinLastEl) { window.__kinLastEl.focus(); window.__kinLastEl.click(); }");
        if (editable) {
          mode_.EnterInput(false);
          hud_->SetMode(mode_.mode());
        }
      }
    }
  });
}

void KinWindow::ShowWhichKeyForPrefix(const std::string& prefix) {
  std::vector<std::pair<QString, QString>> hints;
  kin::EvalContext ctx;
  mode_.FillContext(ctx);
  ctx.SetString("os", std::string(kin::PlatformOSName(kin::CurrentPlatformOS())));

  auto parsed_prefix = kin::ParseKeyChord(prefix);
  if (!parsed_prefix) return;

  for (const auto& b : keymap_.active_bindings()) {
    if (b.chord.strokes.size() <= parsed_prefix->strokes.size()) continue;
    bool match = true;
    for (size_t i = 0; i < parsed_prefix->strokes.size(); ++i) {
      if (!(b.chord.strokes[i] == parsed_prefix->strokes[i])) {
        match = false;
        break;
      }
    }
    if (!match) continue;
    if (b.when_expr.has_value() && !b.when_expr->Evaluate(ctx)) continue;

    QString next_key = QString::fromStdString(kin::FormatKeyStroke(b.chord.strokes[parsed_prefix->strokes.size()]));
    QString title = QString::fromStdString(b.command);
    auto found = keymap_.SearchCommands(b.command);
    if (!found.empty() && found.front().command.id == b.command) {
      title = QString::fromStdString(found.front().command.title);
    }
    hints.push_back({next_key, title});
  }
  if (!hints.empty()) {
    hud_->ShowWhichKey(QString::fromStdString(prefix), hints);
  }
}

void KinWindow::SwitchToSpaceAnimated(size_t target_index, int explicit_dir) {
  const auto& spaces = tab_model_.spaces();
  if (target_index >= spaces.size()) return;

  size_t cur_idx = 0;
  const auto* cur_sp = tab_model_.ActiveSpace();
  for (size_t i = 0; i < spaces.size(); ++i) {
    if (cur_sp && spaces[i].id == cur_sp->id) {
      cur_idx = i;
      break;
    }
  }
  if (target_index == cur_idx) {
    if (space_transition_->IsWarping()) {
      QPixmap to_shot;
      if (auto* cur_w = stack_->currentWidget(); cur_w && cur_w->width() >= 32 && cur_w->height() >= 32) {
        to_shot = cur_w->grab();
      }
      if (!to_shot.isNull()) {
        space_transition_->Start(to_shot, to_shot, explicit_dir != 0 ? explicit_dir : +1);
      } else {
        space_transition_->Stop();
      }
      if (const auto* nsp = tab_model_.ActiveSpace()) {
        hud_->ShowToast("Space: " + QString::fromStdString(nsp->name), 1600, false);
      }
    }
    return;
  }

  const int dir = (explicit_dir != 0) ? explicit_dir : ((target_index > cur_idx) ? +1 : -1);

  QPixmap from_shot;
  if (space_transition_->isVisible()) {
    from_shot = space_transition_->grab();
  } else if (auto* cur_w = stack_->currentWidget()) {
    if (cur_w->width() >= 32 && cur_w->height() >= 32) from_shot = cur_w->grab();
  }
  if (const auto* cur_tab = tab_model_.ActiveTab()) {
    if (!from_shot.isNull()) {
      tab_visuals_[cur_tab->id].thumbnail =
          from_shot.scaled(384, 224, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    }
  }

  if (!tab_model_.SwitchSpaceByIndex(target_index)) return;
  ShowActiveTabView();

  QPixmap to_shot;
  if (auto* next_w = stack_->currentWidget()) {
    if (next_w->width() >= 32 && next_w->height() >= 32) to_shot = next_w->grab();
  }
  if (to_shot.isNull()) {
    if (const auto* next_tab = tab_model_.ActiveTab()) {
      auto it = tab_visuals_.find(next_tab->id);
      if (it != tab_visuals_.end() && !it->second.thumbnail.isNull()) {
        to_shot = it->second.thumbnail.scaled(size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
      }
    }
  }

  if (!from_shot.isNull() && !to_shot.isNull()) {
    space_transition_->setGeometry(rect());
    space_transition_->Start(from_shot, to_shot, dir);
    space_transition_->raise();
    hud_->raise();
    if (tab_switcher_->isVisible()) tab_switcher_->raise();
  }

  if (const auto* nsp = tab_model_.ActiveSpace()) {
    hud_->ShowToast("Space: " + QString::fromStdString(nsp->name), 1600, false);
  }
}

void KinWindow::NavigateActiveOrNew(const QString& url, bool new_tab) {
  if (new_tab || !ActiveWebView()) {
    CreateRealTab(url, url, true);
    ShowActiveTabView();
  } else {
    ActiveWebView()->setUrl(QUrl(url));
  }
}

void KinWindow::ExecutePaletteResult(const kin::PaletteResult& res, bool open_in_new_tab) {
  switch (res.kind) {
    case kin::PaletteResultKind::kOpenTab:
      tab_model_.ActivateTab(res.tab_id);
      ShowActiveTabView();
      break;
    case kin::PaletteResultKind::kCommand:
      ExecuteCommand(res.action_id, {});
      break;
    case kin::PaletteResultKind::kExtension:
      hud_->ShowToast(QString::fromStdString(res.title) + " — extension popup unavailable");
      break;
    case kin::PaletteResultKind::kSiteSearch:
    case kin::PaletteResultKind::kNavigateUrl:
    case kin::PaletteResultKind::kWebSearch:
      NavigateActiveOrNew(QString::fromStdString(res.target_url), open_in_new_tab);
      break;
  }
}

void KinWindow::ExecuteCommand(const std::string& cmd, const kin::JsonValue& args) {
  auto* view = ActiveWebView();

  if (cmd == "tabs.openList") {
    mode_.OpenOverlay(kin::OverlayKind::kTabList, false);
    SyncOverlayVisibility();
  } else if (cmd == "tabs.list.focusSearch") {
    mode_.SetOverlaySearch(true);
    SyncOverlayVisibility();
  } else if (cmd == "tabs.toggleLayout") {
    tab_model_.ToggleTabLayout();
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
  } else if (cmd == "tabs.list.closeSelected") {
    if (uint64_t tid = tab_switcher_->SelectedTabId()) {
      CloseRealTab(tid);
      tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    }
  } else if (cmd == "tabs.list.toggleEssential") {
    if (uint64_t tid = tab_switcher_->SelectedTabId()) {
      tab_model_.ToggleTabEssential(tid);
      ScheduleSessionSave();
      tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    }
  } else if (cmd == "tabs.list.toggleGroup") {
    if (uint64_t tid = tab_switcher_->SelectedTabId()) {
      uint64_t cur_gid = 0;
      for (const auto& t : tab_model_.tabs()) {
        if (t.id == tid) { cur_gid = t.group_id; break; }
      }
      if (cur_gid != 0) {
        tab_model_.AssignTabToGroup(tid, 0);
        hud_->ShowToast("Removed tab from group");
      } else {
        auto groups = tab_model_.GroupsInActiveSpace();
        uint64_t gid = groups.empty() ? tab_model_.CreateTabGroup("Group 1", "#7aa2f7")
                                      : groups.front().id;
        tab_model_.AssignTabToGroup(tid, gid);
        hud_->ShowToast("Added tab to group");
      }
      ScheduleSessionSave();
      tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    }
  } else if (cmd == "tabs.new") {
    ExecuteCommand("palette.open", {});
    return;
  } else if (cmd == "tabs.closeCurrent") {
    if (const auto* active = tab_model_.ActiveTab()) {
      CloseRealTab(active->id);
    }
  } else if (cmd == "tabs.nextMRU" || cmd == "tabs.prevMRU") {
    int delta = (cmd == "tabs.nextMRU") ? +1 : -1;
    if (!ctrl_tab_active_) {
      RefreshVibrancyBackdrop();
      if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
      ctrl_tab_active_ = true;
      ctrl_tab_switcher_->ShowCycle(tab_model_.MruTabsInActiveSpace(), tab_visuals_, delta);
    } else {
      ctrl_tab_switcher_->Step(delta);
    }
  } else if (cmd == "palette.open") {
    RefreshVibrancyBackdrop();
    QString init;
    if (const auto* q = args.Get("initialQuery"); q && q->IsString()) {
      init = QString::fromStdString(q->AsString());
    }
    mode_.OpenOverlay(kin::OverlayKind::kCommandPalette, true);
    palette_->Open(init, false);
    SyncOverlayVisibility();
  } else if (cmd == "palette.editUrl") {
    RefreshVibrancyBackdrop();
    QString cur_url;
    if (view) {
      cur_url = view->url().toString();
      if (cur_url.startsWith("https://kin.local")) cur_url.clear();
    }
    mode_.OpenOverlay(kin::OverlayKind::kCommandPalette, true);
    palette_->Open(cur_url, true);
    SyncOverlayVisibility();
  } else if (cmd == "hud.toggleUrlBar") {
    bool next = !hud_->IsPinnedUrlVisible();
    if (next) RefreshVibrancyBackdrop();
    hud_->SetPinnedUrlVisible(next);
    if (view) {
      QString u = view->url().toString();
      hud_->UpdateCurrentUrl(u.startsWith("https://kin.local") ? "kin://start" : u,
                             u.startsWith("https://") || u.startsWith("https://kin.local"));
    }
  } else if (cmd == "keybinds.open") {
    mode_.OpenOverlay(kin::OverlayKind::kKeybinds, true);
    SyncOverlayVisibility();
  } else if (cmd == "settings.open") {
    mode_.OpenOverlay(kin::OverlayKind::kSettings, false);
    SyncOverlayVisibility();
  } else if (cmd == "history.open") {
    mode_.OpenOverlay(kin::OverlayKind::kHistory, true);
    SyncOverlayVisibility();
  } else if (cmd == "downloads.open") {
    mode_.OpenOverlay(kin::OverlayKind::kDownloads, false);
    SyncOverlayVisibility();
  } else if (cmd == "onboarding.open") {
    mode_.OpenOverlay(kin::OverlayKind::kOnboarding, false);
    SyncOverlayVisibility();
  } else if (cmd == "spaces.openSwitcher") {
    size_t cur = 0;
    const auto* sp = tab_model_.ActiveSpace();
    for (size_t i = 0; i < tab_model_.spaces().size(); ++i) {
      if (sp && tab_model_.spaces()[i].id == sp->id) cur = i;
    }
    const size_t n = std::max<size_t>(1, tab_model_.spaces().size());
    size_t next = (cur + 1) % n;
    // Direction reflects visual Space order: moving right when index increases, left when wrapping back to 0
    int dir = (next > cur) ? +1 : -1;
    SwitchToSpaceAnimated(next, dir);
  } else if (cmd == "spaces.switch") {
    if (const auto* idx = args.Get("index")) {
      SwitchToSpaceAnimated(static_cast<size_t>(idx->AsInt()), 0);
    }
  } else if (cmd.rfind("spaces.switch.", 0) == 0) {
    const auto& spaces = tab_model_.spaces();
    for (size_t i = 0; i < spaces.size(); ++i) {
      if (SpaceCommandId(spaces[i].name) == cmd) {
        SwitchToSpaceAnimated(i, 0);
        break;
      }
    }
  } else if (cmd == "overlay.selectNext") {
    if (mode_.overlay() == kin::OverlayKind::kTabList) tab_switcher_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kCommandPalette) palette_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kKeybinds) keybinds_overlay_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kSettings) settings_overlay_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kHistory) history_overlay_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kDownloads) downloads_overlay_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kOnboarding) onboarding_overlay_->MoveSelection(+1);
  } else if (cmd == "overlay.selectPrev") {
    if (mode_.overlay() == kin::OverlayKind::kTabList) tab_switcher_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kCommandPalette) palette_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kKeybinds) keybinds_overlay_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kSettings) settings_overlay_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kHistory) history_overlay_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kDownloads) downloads_overlay_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kOnboarding) onboarding_overlay_->MoveSelection(-1);
  } else if (cmd == "overlay.confirm") {
    if (mode_.overlay() == kin::OverlayKind::kTabList) {
      if (uint64_t tid = tab_switcher_->SelectedTabId()) {
        if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
        tab_model_.ActivateTab(tid);
        mode_.DismissOverlay();
        if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
        SyncOverlayVisibility();
        ShowActiveTabView();
      }
    } else if (mode_.overlay() == kin::OverlayKind::kCommandPalette) {
      if (const auto* sel = palette_->SelectedResult()) {
        kin::PaletteResult copy = *sel;
        bool open_new = !palette_->IsEditUrlMode();
        mode_.DismissOverlay();
        SyncOverlayVisibility();
        ExecutePaletteResult(copy, open_new);
      }
    } else if (mode_.overlay() == kin::OverlayKind::kSettings) {
      settings_overlay_->ActivateSelected();
    } else if (mode_.overlay() == kin::OverlayKind::kHistory) {
      history_overlay_->OpenSelected();
    } else if (mode_.overlay() == kin::OverlayKind::kDownloads) {
      downloads_overlay_->ActivateSelected();
    } else if (mode_.overlay() == kin::OverlayKind::kOnboarding) {
      onboarding_overlay_->TriggerImportSelected();
    }
  } else if (cmd == "overlay.dismiss") {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  } else if (cmd == "mode.enterInputFocusFirst") {
    mode_.EnterInput(true);
    hud_->SetMode(mode_.mode());
    FocusFirstVisibleInput();
  } else if (cmd == "mode.enterInput") {
    mode_.EnterInput(true);
    hud_->SetMode(mode_.mode());
  } else if (cmd == "mode.exitInput") {
    mode_.ExitInput();
    hud_->SetMode(mode_.mode());
    if (view) view->page()->runJavaScript("if (document.activeElement) document.activeElement.blur();");
  } else if (cmd == "mode.togglePassthrough") {
    mode_.TogglePassthrough();
    hud_->SetMode(mode_.mode());
    hud_->ShowToast(mode_.mode() == kin::InputMode::kPassthrough
                        ? "Passthrough Mode ON (Shift+Esc to exit)"
                        : "Normal Mode");
  } else if (cmd == "nav.back") {
    if (view) view->back();
  } else if (cmd == "nav.forward") {
    if (view) view->forward();
  } else if (cmd == "nav.reload") {
    if (view) view->reload();
  } else if (cmd == "nav.yankUrl") {
    if (view) {
      RefreshVibrancyBackdrop();
      QString u = view->url().toString();
      if (u.startsWith("https://kin.local")) u = "kin://start";
      qApp->clipboard()->setText(u);
      hud_->ShowToast("Copied Current URL");
    }
  } else if (cmd == "page.scrollDown") {
    held_scroll_dir_ = +1;
    if (view) view->page()->runJavaScript("if (window.__kinScroll) window.__kinScroll.holdStart(1);");
  } else if (cmd == "page.scrollUp") {
    held_scroll_dir_ = -1;
    if (view) view->page()->runJavaScript("if (window.__kinScroll) window.__kinScroll.holdStart(-1);");
  } else if (cmd == "page.halfPageDown") {
    held_scroll_dir_ = 0;
    if (view) view->page()->runJavaScript("if (window.__kinScroll) window.__kinScroll.springBy(window.innerHeight * 0.5);");
  } else if (cmd == "page.halfPageUp") {
    held_scroll_dir_ = 0;
    if (view) view->page()->runJavaScript("if (window.__kinScroll) window.__kinScroll.springBy(-window.innerHeight * 0.5);");
  } else if (cmd == "page.scrollTop") {
    held_scroll_dir_ = 0;
    if (view) view->page()->runJavaScript("if (window.__kinScroll) window.__kinScroll.springTo('top');");
  } else if (cmd == "page.scrollBottom") {
    held_scroll_dir_ = 0;
    if (view) view->page()->runJavaScript("if (window.__kinScroll) window.__kinScroll.springTo('bottom');");
  } else if (cmd == "hints.follow") {
    StartLinkHints(false);
  } else if (cmd == "hints.followNewTab") {
    StartLinkHints(true);
  } else if (cmd == "adblock.toggleSite") {
    if (view) {
      std::string host = kin::AdblockEngine::ExtractHost(view->url().toString().toStdString());
      bool enabled = true;
      {
        std::lock_guard<std::mutex> lock(interceptor_->mutex());
        enabled = adblock_.ToggleSite(host);
      }
      hud_->ShowToast(QString("Adblock %1 on %2").arg(enabled ? "ON" : "OFF", QString::fromStdString(host)));
      view->reload();
    }
  } else if (cmd == "origin.inspect") {
    if (view) {
      QString u = view->url().toString();
      std::string host = kin::AdblockEngine::ExtractHost(u.toStdString());
      uint64_t blocked = 0;
      {
        std::lock_guard<std::mutex> lock(interceptor_->mutex());
        blocked = adblock_.BlockedCountForSite(host);
      }
      hud_->ShowOriginToast(QString::fromStdString(host.empty() ? "kin://start" : host),
                            u.startsWith("https://"), blocked);
    }
  }

  ScheduleSessionSave();
}

kin::KeyEvent KinWindow::TranslateKeyEvent(QKeyEvent* ke, kin::KeyEventType type, uint64_t ts) {
  kin::KeyEvent ev;
  ev.type = type;
  ev.timestamp_ms = ts;
  ev.is_repeat = ke->isAutoRepeat();
  ev.physical_code = "Qt_" + std::to_string(ke->nativeScanCode() ? ke->nativeScanCode() : static_cast<uint32_t>(ke->key()));
  ev.text = ke->text().toStdString();

  uint8_t mods = kin::kModNone;
  if (ke->modifiers() & Qt::ControlModifier) mods |= kin::kModCtrl;
  if (ke->modifiers() & Qt::AltModifier)     mods |= kin::kModAlt;
  if (ke->modifiers() & Qt::ShiftModifier)   mods |= kin::kModShift;
  if (ke->modifiers() & Qt::MetaModifier)    mods |= kin::kModMeta;
  if (ke->key() == Qt::Key_Backtab)          mods |= kin::kModShift;

  ev.stroke.key = KeyFromQt(ke->key(), ke->text());
  // Shifted punctuation symbols (e.g. `?` via Shift+/) already encode Shift in the key symbol.
  if (ev.stroke.key.size() == 1) {
    char ch = ev.stroke.key[0];
    if (std::string("?!@#$%^&*()_+{}|:\"<>~").find(ch) != std::string::npos) {
      mods &= ~kin::kModShift;
    }
  }
  ev.stroke.modifiers = mods;
  return ev;
}

uint64_t KinWindow::NowMs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

bool KinWindow::eventFilter(QObject* watched, QEvent* event) {
  auto* w = qobject_cast<QWidget*>(watched);
  if (!w || w->window() != this) return QMainWindow::eventFilter(watched, event);

  if (event->type() == QEvent::WindowDeactivate) {
    space_held_ = false;
    if (space_warp_active_) {
      space_warp_active_ = false;
      space_transition_->Stop();
    }
    StopPhysicsScroll();
    return false;
  }

  // Fast, 120Hz critically-damped smooth scrolling for discrete mouse wheels on web pages
  if (event->type() == QEvent::Wheel && mode_.overlay() == kin::OverlayKind::kNone &&
      !context_menu_->isVisible() && !ctrl_tab_active_) {
    auto* we = static_cast<QWheelEvent*>(event);
    if (auto* v = ActiveWebView()) {
      if ((w == v || v->isAncestorOf(w)) &&
          we->pixelDelta().isNull() && we->angleDelta().y() != 0 &&
          !(we->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier))) {
        const double px = -static_cast<double>(we->angleDelta().y()) * 2.2;
        const QPointF vpos = w->mapTo(v, we->position().toPoint());
        v->page()->runJavaScript(
            QString("if (window.__kinScroll) window.__kinScroll.wheelImpulse(%1, %2, %3);")
                .arg(px, 0, 'f', 1)
                .arg(vpos.x(), 0, 'f', 1)
                .arg(vpos.y(), 0, 'f', 1));
        return true;
      }
    }
  }

  // Track user mouse gestures on webview to sync Normal <-> Input mode
  if (event->type() == QEvent::MouseButtonRelease && mode_.overlay() == kin::OverlayKind::kNone) {
    uint64_t ts = NowMs();
    mode_.OnUserPointerGesture(ts);
    QTimer::singleShot(40, this, [this, ts]() { CheckPageEditableFocus(ts + 40); });
    return false;
  }

  if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease) {
    return false;
  }

  auto* ke = static_cast<QKeyEvent*>(event);

  // Commit Ctrl+Tab thumbnail switcher the instant Ctrl is released!
  if (ctrl_tab_active_) {
    if (event->type() == QEvent::KeyRelease && ke->key() == Qt::Key_Control) {
      ctrl_tab_active_ = false;
      ctrl_tab_switcher_->hide();
      if (ctrl_tab_switcher_->IsNewTabSelected()) {
        if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
        ExecuteCommand("palette.open", {});
      } else if (uint64_t tid = ctrl_tab_switcher_->SelectedTabId()) {
        if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
        tab_model_.ActivateTab(tid);
        ShowActiveTabView();
      }
      return true;
    }
    if (event->type() == QEvent::KeyPress && ke->key() == Qt::Key_Escape) {
      ctrl_tab_active_ = false;
      if (auto* v = ActiveWebView()) v->setFocus(Qt::MouseFocusReason);
      ctrl_tab_switcher_->hide();
      return true;
    }
  }

  if (IsModifierOnlyKey(ke->key())) return false;

  // Let the inline "New Space name..." popup in `b` modal receive typing directly
  if (tab_switcher_->isVisible() && tab_switcher_->IsCreatingSpace()) {
    if (event->type() == QEvent::KeyPress && ke->key() == Qt::Key_Escape) {
      tab_switcher_->CancelCreateSpace();
      return true;
    }
    return false;
  }

  // Interactive shortcut rebinding capture inside Settings -> Keybindings
  if (!capturing_rebind_command_.empty() && mode_.overlay() == kin::OverlayKind::kSettings) {
    if (event->type() == QEvent::KeyPress) {
      if (ke->key() == Qt::Key_Escape) {
        capturing_rebind_command_.clear();
        settings_overlay_->SetCapturingSettingId({});
        return true;
      }
      kin::KeyEvent kev = TranslateKeyEvent(ke, kin::KeyEventType::kRawKeyDown, NowMs());
      if (!kev.stroke.key.empty()) {
        std::string cmd = capturing_rebind_command_;
        capturing_rebind_command_.clear();
        settings_overlay_->SetCapturingSettingId({});
        std::string chord_str = kin::FormatKeyStroke(kev.stroke);
        SaveUserKeybindOverride(cmd, chord_str);
        settings_overlay_->UpdateRows(BuildSettingsRows());
        hud_->ShowToast("Rebound " + QString::fromStdString(cmd) + "  →  " + QString::fromStdString(chord_str));
      }
    }
    return true;
  }

  // Hold `Space` + tap `s` to cycle Spaces; hold `Space + s` >= 0.5s for zero-lag Hyperdrive Warp!
  auto land_space_warp = [this]() {
    space_s_hold_start_ms_ = 0;
    if (!space_warp_active_) return;
    space_warp_active_ = false;
    SwitchToSpaceAnimated(space_warp_idx_, +1);
  };

  if (mode_.overlay() == kin::OverlayKind::kNone && mode_.mode() == kin::InputMode::kNormal) {
    if (ke->key() == Qt::Key_Space && ke->modifiers() == Qt::NoModifier) {
      if (event->type() == QEvent::KeyPress) {
        if (ke->isAutoRepeat() && space_held_) return true;
        space_held_ = true;
      } else if (event->type() == QEvent::KeyRelease && !ke->isAutoRepeat()) {
        space_held_ = false;
        land_space_warp();
      }
    } else if (space_held_ && ke->key() == Qt::Key_S && ke->modifiers() == Qt::NoModifier) {
      if (event->type() == QEvent::KeyPress) {
        which_key_timer_.stop();
        hud_->HideWhichKey();
        keymap_.ClearPendingChord();
        const auto& spaces = tab_model_.spaces();
        if (spaces.size() <= 1) return true;

        const uint64_t now = NowMs();
        if (!ke->isAutoRepeat()) {
          // Deliberate tap -> normal instant Flash switch + start 0.5s hold timer
          space_s_hold_start_ms_ = now;
          ExecuteCommand("spaces.openSwitcher", {});
          return true;
        }
        // Only engage Hyperdrive Warp after a full 0.5s continuous hold
        if (space_s_hold_start_ms_ == 0 || (now - space_s_hold_start_ms_) < 500) {
          return true;
        }
        if (!space_warp_active_) {
          space_warp_active_ = true;
          space_warp_last_step_ms_ = now;
          space_warp_idx_ = 0;
          const auto* cur_sp = tab_model_.ActiveSpace();
          for (size_t i = 0; i < spaces.size(); ++i) {
            if (cur_sp && spaces[i].id == cur_sp->id) { space_warp_idx_ = i; break; }
          }
          QPixmap backdrop;
          if (auto* cur_w = stack_->currentWidget(); cur_w && cur_w->width() >= 32 && cur_w->height() >= 32) {
            backdrop = cur_w->grab();
          }
          space_transition_->setGeometry(rect());
          space_transition_->StartWarp(backdrop);
          space_transition_->raise();
          hud_->raise();
        }
        // Step calmly every 180ms (steady dark warp backdrop, zero strobing!)
        if (now - space_warp_last_step_ms_ >= 180) {
          space_warp_last_step_ms_ = now;
          space_warp_idx_ = (space_warp_idx_ + 1) % spaces.size();
          hud_->ShowToast("Space: " + QString::fromStdString(spaces[space_warp_idx_].name), 1200, false);
        }
        return true;
      } else if (event->type() == QEvent::KeyRelease && !ke->isAutoRepeat()) {
        land_space_warp();
        return true;
      }
    }
  } else if (event->type() == QEvent::KeyRelease && !ke->isAutoRepeat() &&
             (ke->key() == Qt::Key_Space || ke->key() == Qt::Key_S)) {
    if (ke->key() == Qt::Key_Space) space_held_ = false;
    land_space_warp();
  }

  // Decouple physical j/k hold from choppy OS key-repeat events!
  if (mode_.overlay() == kin::OverlayKind::kNone && mode_.mode() == kin::InputMode::kNormal &&
      ke->modifiers() == Qt::NoModifier && (ke->key() == Qt::Key_J || ke->key() == Qt::Key_K)) {
    int dir = (ke->key() == Qt::Key_J) ? +1 : -1;
    if (event->type() == QEvent::KeyPress && ke->isAutoRepeat() && held_scroll_dir_ == dir) {
      return true;  // Ignore OS repeat bursts — our VSync physics engine is already thrusting
    }
    if (event->type() == QEvent::KeyRelease && !ke->isAutoRepeat() && held_scroll_dir_ == dir) {
      held_scroll_dir_ = 0;
      if (auto* v = ActiveWebView()) {
        v->page()->runJavaScript(QString("if (window.__kinScroll) window.__kinScroll.holdStop(%1);").arg(dir));
      }
      return true;
    }
  }

  if (hints_active_ && event->type() == QEvent::KeyPress) {
    HandleLinkHintKey(ke);
    return true;
  }

  // Keyboard navigation & Esc dismissal for Kin's custom right-click context menu
  if (context_menu_->isVisible() && event->type() == QEvent::KeyPress) {
    if (ke->key() == Qt::Key_Escape) {
      if (auto* v = ActiveWebView()) v->setFocus(Qt::MouseFocusReason);
      context_menu_->hide();
      return true;
    }
    if (ke->key() == Qt::Key_Down || ke->key() == Qt::Key_J) {
      context_menu_->MoveSelection(+1);
      return true;
    }
    if (ke->key() == Qt::Key_Up || ke->key() == Qt::Key_K) {
      context_menu_->MoveSelection(-1);
      return true;
    }
    if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
      context_menu_->TriggerSelected();
      return true;
    }
  }

  // Settings -> Keybindings live search input routing
  if (mode_.overlay() == kin::OverlayKind::kSettings && settings_overlay_->IsSearchFocused()) {
    if (event->type() == QEvent::KeyPress) {
      if (ke->key() == Qt::Key_Escape) {
        if (!settings_overlay_->SearchInput()->text().isEmpty()) {
          settings_overlay_->SearchInput()->clear();
        } else {
          mode_.DismissOverlay();
          SyncOverlayVisibility();
        }
        return true;
      }
      if (ke->key() == Qt::Key_Down) {
        settings_overlay_->MoveSelection(+1);
        return true;
      }
      if (ke->key() == Qt::Key_Up) {
        settings_overlay_->MoveSelection(-1);
        return true;
      }
      if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
        settings_overlay_->ActivateSelected();
        return true;
      }
    }
    return false;  // Let search QLineEdit receive normal typing
  }

  // Settings category switching with h/l or Left/Right
  if (event->type() == QEvent::KeyPress && mode_.overlay() == kin::OverlayKind::kSettings) {
    if (ke->key() == Qt::Key_H || ke->key() == Qt::Key_Left) {
      settings_overlay_->SwitchCategory(-1);
      return true;
    }
    if (ke->key() == Qt::Key_L || ke->key() == Qt::Key_Right) {
      settings_overlay_->SwitchCategory(+1);
      return true;
    }
  }

  // Ergonomic Ctrl+Enter (inverts new-tab vs current-tab inside Command Bar)
  if (event->type() == QEvent::KeyPress && mode_.overlay() == kin::OverlayKind::kCommandPalette) {
    if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) &&
        (ke->modifiers() & Qt::ControlModifier)) {
      if (const auto* sel = palette_->SelectedResult()) {
        kin::PaletteResult copy = *sel;
        bool open_new = palette_->IsEditUrlMode();  // Inverse of default
        mode_.DismissOverlay();
        SyncOverlayVisibility();
        ExecutePaletteResult(copy, open_new);
        return true;
      }
    }
  }

  kin::KeyEventType ev_type =
      (event->type() == QEvent::KeyPress) ? kin::KeyEventType::kRawKeyDown : kin::KeyEventType::kKeyUp;
  kin::KeyEvent kev = TranslateKeyEvent(ke, ev_type, NowMs());
  if (kev.stroke.key.empty()) return false;

  kin::EvalContext ctx;
  if (auto* v = ActiveWebView()) {
    std::string u = v->url().toString().toStdString();
    ctx.SetString("url", u);
    ctx.SetString("domain", kin::AdblockEngine::ExtractHost(u));
  }

  auto res = keymap_.HandleEvent(kev, mode_, ctx);
  switch (res.action) {
    case kin::DispatchAction::kExecuteCommand:
      which_key_timer_.stop();
      hud_->HideWhichKey();
      ExecuteCommand(res.command, res.args);
      return true;
    case kin::DispatchAction::kPendingChord:
      pending_which_key_prefix_ = res.pending_chord;
      which_key_timer_.start(220);
      return true;
    case kin::DispatchAction::kConsume:
      return true;
    case kin::DispatchAction::kRouteToOverlayInput:
      return false;  // Let QLineEdit receive normal typing
    case kin::DispatchAction::kForwardToPage:
      return false;  // Let Chromium / Blink handle in Input or Passthrough mode
  }
  return false;
}

}  // namespace kin_preview
