#include "kin_window.h"

#include <QApplication>
#include <QClipboard>
#include <QDebug>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>
#include <QWebEnginePage>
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

}  // namespace

KinWindow::KinWindow(const QString& repo_root, QWidget* parent)
    : QMainWindow(parent), repo_root_(repo_root) {
  setWindowTitle("Kin — Visual Preview");
  resize(1360, 860);
  setStyleSheet("QMainWindow { background: #090a0e; }");

  // Zero persistent browser chrome: stacked webviews occupy 100% edge-to-edge.
  stack_ = new QStackedWidget(this);
  stack_->setContentsMargins(0, 0, 0, 0);
  setCentralWidget(stack_);

  SetupProfileAndAdblock();

  // Overlays sit directly above the central viewport
  hud_ = new HudLayer(this);
  tab_switcher_ = new TabSwitcherOverlay(this);
  ctrl_tab_switcher_ = new CtrlTabSwitcherOverlay(this);
  palette_ = new CommandPaletteOverlay(this);
  keybinds_overlay_ = new KeybindsOverlay(this);
  settings_overlay_ = new SettingsOverlay(this);

  tab_switcher_->hide();
  ctrl_tab_switcher_->hide();
  palette_->hide();
  keybinds_overlay_->hide();
  settings_overlay_->hide();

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
    CreateRealTab("Kin — Start", "kin://start", true);
    ShowActiveTabView();
  };
  ctrl_tab_switcher_->on_cancel = [this]() {
    ctrl_tab_active_ = false;
    ctrl_tab_switcher_->hide();
    if (auto* v = ActiveWebView()) v->setFocus();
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
    CreateRealTab("Kin — Start", "kin://start", true);
    SyncOverlayVisibility();
    ShowActiveTabView();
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
    if (!tab_model_.ActiveTab()) {
      CreateRealTab("Kin — Start", "kin://start", true);
    }
    ShowActiveTabView();
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    hud_->ShowToast("Cleared unpinned tabs");
  };
  tab_switcher_->on_switch_space = [this](size_t idx) {
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    if (tab_model_.SwitchSpaceByIndex(idx)) {
      ShowActiveTabView();
      tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    }
  };
  tab_switcher_->on_create_space = [this]() {
    size_t n = tab_model_.spaces().size() + 1;
    uint64_t sid = tab_model_.CreateSpace("Space " + std::to_string(n));
    tab_model_.SwitchSpaceById(sid);
    CreateRealTab("Kin — Start", "kin://start", true, sid);
    ShowActiveTabView();
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    hud_->ShowToast(QString("Created Space %1").arg(n));
  };
  tab_switcher_->on_search_changed = [this]() {
    tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
  };
  tab_switcher_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  palette_->on_query_changed = [this](const QString& q) {
    palette_->SetResults(tab_model_.QueryPalette(q.toStdString(), keymap_), tab_visuals_);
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

  SetupInitialSpacesAndTabs();
  LayoutOverlays();

  qApp->installEventFilter(this);
}

KinWindow::~KinWindow() {
  SaveSession();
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
        if (tab_model_.ActiveTab()) {
          ShowActiveTabView();
        } else {
          CreateRealTab("Kin — Start", "kin://start", true);
        }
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

  CreateRealTab("Kin — Start", "kin://start", true, work);
  CreateRealTab("Hacker News", "https://news.ycombinator.com", false, work);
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
    QTimer::singleShot(300, this, [this, tid]() { CaptureTabThumbnail(tid); });
    if (tab_model_.ActiveTab() && tab_model_.ActiveTab()->id == tid) {
      hud_->SetLoadProgress(100);
      mode_.OnNavigationCommitted(NowMs());
      hud_->SetMode(mode_.mode());

      QString u = view->url().toString();
      if (!u.startsWith("data:")) {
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

  if (url == "kin://start") {
    view->setHtml(StartPageHtml(), QUrl("https://kin.local/"));
  } else {
    view->setUrl(QUrl(url));
  }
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
  if (!tab_model_.ActiveTab()) {
    CreateRealTab("Kin — Start", "kin://start", true);
  }
  ShowActiveTabView();
  ScheduleSessionSave();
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
  if (!active) return;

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
    it->second->setFocus();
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
  hud_->setGeometry(r);
  tab_switcher_->setGeometry(r);
  ctrl_tab_switcher_->setGeometry(r);
  palette_->setGeometry(r);
  keybinds_overlay_->setGeometry(r);
  settings_overlay_->setGeometry(r);
  hud_->raise();
  if (tab_switcher_->isVisible()) tab_switcher_->raise();
  if (ctrl_tab_switcher_->isVisible()) ctrl_tab_switcher_->raise();
  if (palette_->isVisible()) palette_->raise();
  if (keybinds_overlay_->isVisible()) keybinds_overlay_->raise();
  if (settings_overlay_->isVisible()) settings_overlay_->raise();
}

void KinWindow::RefreshVibrancyBackdrop() {
  if (auto* v = ActiveWebView()) {
    if (v->width() >= 64 && v->height() >= 64) {
      SetVibrancyBackdropSource(v->grab());
    }
  }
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
  uint64_t blocked = adblock_.total_blocked();
  return {
      {"theme", "Appearance Theme", "Centralized overlay surface & accent", KinTheme::Current().name},
      {"tab_layout", "Tab Switcher View", "Default `b` presentation style",
       tab_model_.tab_layout() == kin::TabLayout::kHorizontal ? "Horizontal Thumbnails" : "Vertical List"},
      {"adblock", "Built-in Ad Blocker", "Native EasyList network + CSS filter",
       adblock_.global_enabled() ? QString("On (%1 blocked)").arg(blocked) : "Off"},
      {"search_engine", "Default Search Engine", "Used in `t` palette (zero Google)",
       kEngines[search_engine_index_ % 4]},
      {"auto_input", "Auto Input Mode", "Enter Input mode when clicking inputs",
       mode_.options().auto_input_on_focus ? "On" : "Off"},
      {"ignore_autofocus", "Anti-Autofocus Guard", "Stay in Normal mode on page load",
       mode_.options().ignore_autofocus_on_load ? "On" : "Off"},
      {"edit_keybinds", "Keybindings Config", "~/.config/kin/keybindings.json", "Open in Editor  →"},
  };
}

void KinWindow::ApplySettingToggle(const QString& id) {
  if (id == "theme") {
    QString name = KinTheme::CyclePreset();
    RefreshVibrancyBackdrop();
    hud_->ShowToast("Theme: " + name);
    hud_->update();
    tab_switcher_->update();
    palette_->update();
    keybinds_overlay_->update();
    settings_overlay_->update();
  } else if (id == "tab_layout") {
    tab_model_.ToggleTabLayout();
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
  } else if (id == "auto_input") {
    auto opts = mode_.options();
    opts.auto_input_on_focus = !opts.auto_input_on_focus;
    mode_.SetOptions(opts);
  } else if (id == "ignore_autofocus") {
    auto opts = mode_.options();
    opts.ignore_autofocus_on_load = !opts.ignore_autofocus_on_load;
    mode_.SetOptions(opts);
  } else if (id == "edit_keybinds") {
    QProcess::startDetached("omarchy-launch-editor", {user_keybinds_path_});
    hud_->ShowToast("Opened keybindings.json in editor");
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    return;
  }
  settings_overlay_->UpdateRows(BuildSettingsRows());
}

void KinWindow::resizeEvent(QResizeEvent* event) {
  QMainWindow::resizeEvent(event);
  LayoutOverlays();
}

void KinWindow::SyncOverlayVisibility() {
  hud_->SetMode(mode_.mode());
  switch (mode_.overlay()) {
    case kin::OverlayKind::kNone:
      tab_switcher_->hide();
      palette_->hide();
      keybinds_overlay_->hide();
      settings_overlay_->hide();
      if (auto* v = ActiveWebView()) v->setFocus();
      break;
    case kin::OverlayKind::kTabList:
      palette_->hide();
      keybinds_overlay_->hide();
      settings_overlay_->hide();
      if (!tab_switcher_->isVisible()) {
        RefreshVibrancyBackdrop();
        if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
        tab_switcher_->Open(tab_model_, tab_visuals_, adblock_.total_blocked(), mode_.overlay_search());
      } else {
        tab_switcher_->SetSearchActive(mode_.overlay_search());
        tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
      }
      break;
    case kin::OverlayKind::kCommandPalette:
      tab_switcher_->hide();
      keybinds_overlay_->hide();
      settings_overlay_->hide();
      if (!palette_->isVisible()) {
        RefreshVibrancyBackdrop();
        palette_->Open();
      }
      break;
    case kin::OverlayKind::kKeybinds:
      tab_switcher_->hide();
      palette_->hide();
      settings_overlay_->hide();
      if (!keybinds_overlay_->isVisible()) {
        RefreshVibrancyBackdrop();
        keybinds_overlay_->Open(keymap_, user_keybinds_path_);
      }
      break;
    case kin::OverlayKind::kSettings:
      tab_switcher_->hide();
      palette_->hide();
      keybinds_overlay_->hide();
      if (!settings_overlay_->isVisible()) {
        RefreshVibrancyBackdrop();
        settings_overlay_->Open(BuildSettingsRows());
      }
      break;
    case kin::OverlayKind::kSpaceSwitcher:
      tab_switcher_->hide();
      palette_->hide();
      keybinds_overlay_->hide();
      settings_overlay_->hide();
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
      hud_->ShowToast(QString::fromStdString(res.title) + " — extension popups arrive in Chromium P2");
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
      tab_switcher_->Refresh(tab_model_, tab_visuals_, adblock_.total_blocked());
    }
  } else if (cmd == "tabs.new") {
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    CreateRealTab("Kin — Start", "kin://start", true);
    ShowActiveTabView();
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
  } else if (cmd == "spaces.openSwitcher") {
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    size_t cur = 0;
    const auto* sp = tab_model_.ActiveSpace();
    for (size_t i = 0; i < tab_model_.spaces().size(); ++i) {
      if (sp && tab_model_.spaces()[i].id == sp->id) cur = i;
    }
    size_t next = (cur + 1) % std::max<size_t>(1, tab_model_.spaces().size());
    tab_model_.SwitchSpaceByIndex(next);
    ShowActiveTabView();
    if (const auto* nsp = tab_model_.ActiveSpace()) {
      hud_->ShowToast("Space: " + QString::fromStdString(nsp->name));
    }
  } else if (cmd == "spaces.switch") {
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    if (const auto* idx = args.Get("index")) {
      if (tab_model_.SwitchSpaceByIndex(static_cast<size_t>(idx->AsInt()))) {
        ShowActiveTabView();
        if (const auto* sp = tab_model_.ActiveSpace()) {
          hud_->ShowToast("Space: " + QString::fromStdString(sp->name));
        }
      }
    }
  } else if (cmd == "overlay.selectNext") {
    if (mode_.overlay() == kin::OverlayKind::kTabList) tab_switcher_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kCommandPalette) palette_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kKeybinds) keybinds_overlay_->MoveSelection(+1);
    else if (mode_.overlay() == kin::OverlayKind::kSettings) settings_overlay_->MoveSelection(+1);
  } else if (cmd == "overlay.selectPrev") {
    if (mode_.overlay() == kin::OverlayKind::kTabList) tab_switcher_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kCommandPalette) palette_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kKeybinds) keybinds_overlay_->MoveSelection(-1);
    else if (mode_.overlay() == kin::OverlayKind::kSettings) settings_overlay_->MoveSelection(-1);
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
    }
  } else if (cmd == "overlay.dismiss") {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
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
    if (view) view->page()->runJavaScript("window.scrollBy({top: 140, behavior: 'smooth'});");
  } else if (cmd == "page.scrollUp") {
    if (view) view->page()->runJavaScript("window.scrollBy({top: -140, behavior: 'smooth'});");
  } else if (cmd == "page.scrollTop") {
    if (view) view->page()->runJavaScript("window.scrollTo({top: 0, behavior: 'smooth'});");
  } else if (cmd == "page.scrollBottom") {
    if (view) view->page()->runJavaScript("window.scrollTo({top: document.body.scrollHeight, behavior: 'smooth'});");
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

  ev.stroke.modifiers = mods;
  ev.stroke.key = KeyFromQt(ke->key(), ke->text());
  return ev;
}

uint64_t KinWindow::NowMs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

bool KinWindow::eventFilter(QObject* watched, QEvent* event) {
  auto* w = qobject_cast<QWidget*>(watched);
  if (!w || w->window() != this) return QMainWindow::eventFilter(watched, event);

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
        CreateRealTab("Kin — Start", "kin://start", true);
      } else if (uint64_t tid = ctrl_tab_switcher_->SelectedTabId()) {
        if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
        tab_model_.ActivateTab(tid);
      }
      ShowActiveTabView();
      return true;
    }
    if (event->type() == QEvent::KeyPress && ke->key() == Qt::Key_Escape) {
      ctrl_tab_active_ = false;
      ctrl_tab_switcher_->hide();
      if (auto* v = ActiveWebView()) v->setFocus();
      return true;
    }
  }

  if (IsModifierOnlyKey(ke->key())) return false;

  if (hints_active_ && event->type() == QEvent::KeyPress) {
    HandleLinkHintKey(ke);
    return true;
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

QString KinWindow::StartPageHtml() {
  return R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8" />
<title>Kin</title>
<style>
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body {
    background: radial-gradient(circle at 50% 24%, #131724 0%, #090a0e 65%);
    color: #eef1f8;
    font-family: Inter, -apple-system, BlinkMacSystemFont, sans-serif;
    min-height: 100vh;
    display: flex;
    align-items: center;
    justify-content: center;
  }
  .wrap { width: min(680px, 90vw); }
  .brand {
    font-size: 44px; font-weight: 600; letter-spacing: -0.04em;
    margin-bottom: 8px;
  }
  .brand span { color: #7aa2f7; }
  .sub {
    color: #8f9ab2; font-size: 15px; margin-bottom: 34px; line-height: 1.5;
  }
  .grid {
    display: grid; grid-template-columns: repeat(2, 1fr); gap: 10px;
    margin-bottom: 32px;
  }
  .card {
    background: rgba(255,255,255,0.03);
    border: 1px solid rgba(255,255,255,0.07);
    border-radius: 10px; padding: 13px 16px;
    display: flex; align-items: center; justify-content: space-between;
  }
  .label { color: #cfd6e6; font-size: 13px; }
  kbd {
    font-family: "JetBrains Mono", monospace; font-size: 11px;
    color: #7aa2f7; background: rgba(122,162,247,0.12);
    border: 1px solid rgba(122,162,247,0.3);
    padding: 3px 8px; border-radius: 5px;
  }
  .links { display: flex; gap: 10px; flex-wrap: wrap; }
  a {
    color: #b7c2da; text-decoration: none; font-size: 13px;
    padding: 8px 14px; border-radius: 8px;
    background: rgba(255,255,255,0.03);
    border: 1px solid rgba(255,255,255,0.07);
    transition: border-color 120ms, color 120ms;
  }
  a:hover { border-color: rgba(122,162,247,0.5); color: #fff; }
  .note {
    margin-top: 28px; color: #616b82; font-family: "JetBrains Mono", monospace; font-size: 11px;
  }
</style>
</head>
<body>
  <div class="wrap">
    <div class="brand">kin<span>.</span></div>
    <div class="sub">Skinless, modal, keyboard-first Chromium preview powered by <code>kin_core</code>. Zero persistent chrome — summon everything on command.</div>
    <div class="grid">
      <div class="card"><span class="label">Centered Tab List (s search · v layout)</span><kbd>b</kbd></div>
      <div class="card"><span class="label">Command &amp; @site Search Palette</span><kbd>t</kbd></div>
      <div class="card"><span class="label">Link Hints (F for new tab)</span><kbd>f</kbd></div>
      <div class="card"><span class="label">Switch Tabs (MRU)</span><kbd>ctrl+tab</kbd></div>
      <div class="card"><span class="label">Switch Spaces (Work / Media)</span><kbd>alt+1 / 2</kbd></div>
      <div class="card"><span class="label">Pause for which-key Chord HUD</span><kbd>space</kbd></div>
      <div class="card"><span class="label">Scroll / Top / Bottom</span><kbd>j k g g G</kbd></div>
      <div class="card"><span class="label">Input Mode / Exit / Raw</span><kbd>i · esc · S-esc</kbd></div>
    </div>
    <div class="links">
      <a href="https://news.ycombinator.com">Hacker News</a>
      <a href="https://github.com">GitHub</a>
      <a href="https://en.wikipedia.org/wiki/Neovim">Wikipedia</a>
      <a href="https://duckduckgo.com">DuckDuckGo</a>
      <a href="https://www.youtube.com">YouTube</a>
    </div>
    <div class="note">Config live-reloads from ~/.config/kin/keybindings.json  ·  Native Adblock active</div>
  </div>
</body>
</html>)HTML";
}

}  // namespace kin_preview
