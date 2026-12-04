#include "kin/ui/kin_browser_controller.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <unordered_set>
#include <utility>

#include "base/base_paths.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "base/process/launch.h"
#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/devtools/devtools_window.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "components/download/public/common/download_item.h"
#include "components/favicon/content/content_favicon_driver.h"
#include "components/history/core/browser/history_service.h"
#include "components/input/native_web_keyboard_event.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "content/public/browser/context_menu_params.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "kin/adblock/kin_adblock_service.h"
#include "kin/adblock_engine.h"
#include "kin/browser_importer.h"
#include "kin/jsonc.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "ui/aura/window.h"
#include "ui/base/clipboard/clipboard_buffer.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/compositor/layer.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace kin_ui {

namespace {

constexpr char kPhysicsScrollScript[] = R"JS(
(function() {
  if (window.__kinScroll) return;

  // Kin Hybrid 3-Regime Physics Engine:
  //  1) Key-down immediate kick + continuous closed-form thrust/drag (j/k hold)
  //  2) Asymmetric high-drag viscous brake on release (crisp stop, zero overshoot)
  //  3) Exact closed-form critically damped harmonic spring (zeta=1, omega=30) for jumps & wheel
  const V_KICK  = 1150.0;
  const V_MAX   = 2150.0;
  const K_HOLD  = 11.0;
  const K_COAST = 19.0;
  const V_DEAD  = 12.0;
  const OMEGA   = 30.0;

  let mode = 'idle';
  let heldDir = 0;
  let v = 0.0;
  let virtualTop = 0.0;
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
    let node = deepActiveElement();
    while (node) {
      if (node.nodeType === 1 && canScrollDir(node, dir)) return node;
      if (node.parentElement) node = node.parentElement;
      else {
        const root = node.getRootNode && node.getRootNode();
        node = (root && root.host) ? root.host : null;
      }
    }
    const rootEl = document.scrollingElement || document.documentElement;
    if (canScrollDir(rootEl, dir)) return rootEl;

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
              if (area > bestArea) { bestArea = area; best = cur; }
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
    return clamped;
  }

  function stopLoop() {
    if (rafId) { cancelAnimationFrame(rafId); rafId = 0; }
    mode = 'idle';
    v = 0.0;
    lastTs = 0;
  }

  function tick(ts) {
    rafId = 0;
    if (!activeEl || !activeEl.isConnected) { stopLoop(); return; }
    let dtSec;
    if (lastTs === 0) {
      dtSec = 1.0 / 120.0;
    } else {
      const rawDt = ts - lastTs;
      if (rawDt > 200) { heldDir = 0; stopLoop(); return; }
      dtSec = Math.min(Math.max(rawDt, 0.5), 50.0) / 1000.0;
    }
    lastTs = ts;
    const maxS = maxScrollOf(activeEl);

    if (mode === 'velocity') {
      let dx = 0.0;
      if (heldDir !== 0) {
        const vTarget = heldDir * V_MAX;
        const e = Math.exp(-K_HOLD * dtSec);
        dx = vTarget * dtSec + ((v - vTarget) / K_HOLD) * (1.0 - e);
        v = vTarget + (v - vTarget) * e;
      } else {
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
    if (!rafId) { lastTs = 0; rafId = requestAnimationFrame(tick); }
  }

  window.addEventListener('pointerdown', () => { if (mode !== 'idle') { heldDir = 0; stopLoop(); } }, { passive: true });
  window.addEventListener('blur', () => { heldDir = 0; stopLoop(); });
  document.addEventListener('visibilitychange', () => { if (document.hidden) { heldDir = 0; stopLoop(); } });

  window.__kinScroll = {
    holdStart(dir) {
      const el = findScrollContainer(dir);
      if (!el) return;
      if (activeEl !== el || mode === 'idle') { activeEl = el; virtualTop = el.scrollTop; }
      if (mode === 'spring' || (v !== 0 && Math.sign(v) !== dir)) v = 0.0;
      if (Math.abs(v) < V_KICK) v = dir * V_KICK;
      heldDir = dir;
      mode = 'velocity';
      ensureRunning();
    },
    holdStop(dir) { if (heldDir === dir) heldDir = 0; },
    springBy(deltaPx) {
      const dir = deltaPx >= 0 ? 1 : -1;
      const el = findScrollContainer(dir);
      if (!el) return;
      if (activeEl !== el || mode === 'idle') { activeEl = el; virtualTop = el.scrollTop; v = 0.0; }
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
      if (activeEl !== el || mode === 'idle') { activeEl = el; virtualTop = el.scrollTop; v = 0.0; }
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
      if (activeEl !== el || mode === 'idle') { activeEl = el; virtualTop = el.scrollTop; v = 0.0; }
      const base = (mode === 'spring') ? springTarget : virtualTop;
      springTarget = Math.max(0, Math.min(maxScrollOf(el), base + deltaPx));
      heldDir = 0;
      mode = 'spring';
      ensureRunning();
    },
    stopAll() { heldDir = 0; stopLoop(); }
  };
})();
)JS";

std::string JsQuote(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  out.push_back('\'');
  for (char c : s) {
    if (c == '\\') out += "\\\\";
    else if (c == '\'') out += "\\'";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') continue;
    else out.push_back(c);
  }
  out.push_back('\'');
  return out;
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

bool IsModifierOnlyVKey(ui::KeyboardCode vkey) {
  return vkey == ui::VKEY_SHIFT || vkey == ui::VKEY_LSHIFT ||
         vkey == ui::VKEY_RSHIFT || vkey == ui::VKEY_CONTROL ||
         vkey == ui::VKEY_LCONTROL || vkey == ui::VKEY_RCONTROL ||
         vkey == ui::VKEY_MENU || vkey == ui::VKEY_LMENU ||
         vkey == ui::VKEY_RMENU || vkey == ui::VKEY_LWIN ||
         vkey == ui::VKEY_RWIN || vkey == ui::VKEY_CAPITAL;
}

std::string KeyFromVKey(ui::KeyboardCode vkey, bool shift) {
  switch (vkey) {
    case ui::VKEY_ESCAPE: return "escape";
    case ui::VKEY_TAB: return "tab";
    case ui::VKEY_RETURN: return "enter";
    case ui::VKEY_SPACE: return "space";
    case ui::VKEY_BACK: return "backspace";
    case ui::VKEY_DELETE: return "delete";
    case ui::VKEY_UP: return "up";
    case ui::VKEY_DOWN: return "down";
    case ui::VKEY_LEFT: return "left";
    case ui::VKEY_RIGHT: return "right";
    case ui::VKEY_HOME: return "home";
    case ui::VKEY_END: return "end";
    case ui::VKEY_PRIOR: return "pageup";
    case ui::VKEY_NEXT: return "pagedown";
    case ui::VKEY_OEM_COMMA: return ",";
    case ui::VKEY_OEM_PERIOD: return ".";
    case ui::VKEY_OEM_2: return shift ? "?" : "/";
    default: break;
  }
  if (vkey >= ui::VKEY_A && vkey <= ui::VKEY_Z) {
    return std::string(1, static_cast<char>('a' + (vkey - ui::VKEY_A)));
  }
  if (vkey >= ui::VKEY_0 && vkey <= ui::VKEY_9) {
    return std::string(1, static_cast<char>('0' + (vkey - ui::VKEY_0)));
  }
  if (vkey >= ui::VKEY_F1 && vkey <= ui::VKEY_F12) {
    return "f" + std::to_string(vkey - ui::VKEY_F1 + 1);
  }
  return {};
}

base::FilePath FindDefaultKeybindingsPath() {
  std::vector<base::FilePath> candidates;
  base::FilePath exe_dir;
  if (base::PathService::Get(base::DIR_EXE, &exe_dir)) {
    candidates.push_back(exe_dir.Append("kin_default_keybindings.jsonc"));
    candidates.push_back(exe_dir.DirName()
                             .DirName()
                             .Append("kin")
                             .Append("default_keybindings.jsonc"));
  }
  base::FilePath home;
  if (base::PathService::Get(base::DIR_HOME, &home)) {
    candidates.push_back(home.Append("Projects")
                             .Append("kin")
                             .Append("chromium")
                             .Append("default_keybindings.jsonc"));
  }
  for (const auto& p : candidates) {
    if (base::PathExists(p)) return p;
  }
  return {};
}

constexpr char kFallbackDefaultKeybindings[] = R"JSON(
{
  "version": 1,
  "options": {
    "chordTimeoutMs": 600,
    "layoutMode": "logical",
    "autoInputOnFocus": true,
    "ignoreAutofocusOnLoad": true
  },
  "bindings": [
    { "key": "b", "command": "tabs.openList", "when": "mode == normal && overlay == none" },
    { "key": "b", "command": "overlay.dismiss", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "s", "command": "tabs.list.focusSearch", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "e", "command": "tabs.list.toggleEssential", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "g", "command": "tabs.list.toggleGroup", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "v", "command": "tabs.toggleLayout", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "x", "command": "tabs.list.closeSelected", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "t", "command": "palette.open", "when": "mode == normal && overlay == none" },
    { "key": "l", "command": "palette.editUrl", "when": "mode == normal && overlay == none" },
    { "key": "u", "command": "hud.toggleUrlBar", "when": "mode == normal && overlay == none" },
    { "key": "space k", "command": "keybinds.open", "when": "mode == normal && overlay == none" },
    { "key": "?", "command": "keybinds.open", "when": "mode == normal && overlay == none" },
    { "key": "space ,", "command": "settings.open", "when": "mode == normal && overlay == none" },
    { "key": "mod+,", "command": "settings.open", "when": "true" },
    { "key": "space h", "command": "history.open", "when": "mode == normal && overlay == none" },
    { "key": "mod+h", "command": "history.open", "when": "true" },
    { "key": "space d", "command": "downloads.open", "when": "mode == normal && overlay == none" },
    { "key": "mod+j", "command": "downloads.open", "when": "true" },
    { "key": "space o", "command": "onboarding.open", "when": "mode == normal && overlay == none" },
    { "key": "space s", "command": "spaces.openSwitcher", "when": "mode == normal && (overlay == none || (overlay == tab_list && !overlaySearch))" },
    { "key": "f", "command": "hints.follow", "when": "mode == normal && overlay == none" },
    { "key": "F", "command": "hints.followNewTab", "when": "mode == normal && overlay == none" },
    { "key": "ctrl+shift+c", "command": "nav.yankUrl", "when": "true" },
    { "key": "y", "command": "nav.yankUrl", "when": "mode == normal && overlay == none" },
    { "key": "ctrl+tab", "command": "tabs.nextMRU", "when": "true" },
    { "key": "ctrl+shift+tab", "command": "tabs.prevMRU", "when": "true" },
    { "key": "H", "command": "nav.back", "when": "mode == normal && overlay == none" },
    { "key": "L", "command": "nav.forward", "when": "mode == normal && overlay == none" },
    { "key": "alt+left", "command": "nav.back", "when": "overlay == none" },
    { "key": "alt+right", "command": "nav.forward", "when": "overlay == none" },
    { "key": "alt+1", "command": "spaces.switch", "args": { "index": 0 }, "when": "true" },
    { "key": "alt+2", "command": "spaces.switch", "args": { "index": 1 }, "when": "true" },
    { "key": "alt+3", "command": "spaces.switch", "args": { "index": 2 }, "when": "true" },
    { "key": "j", "command": "page.scrollDown", "when": "mode == normal && overlay == none" },
    { "key": "k", "command": "page.scrollUp", "when": "mode == normal && overlay == none" },
    { "key": "ctrl+d", "command": "page.halfPageDown", "when": "mode == normal && overlay == none" },
    { "key": "ctrl+u", "command": "page.halfPageUp", "when": "mode == normal && overlay == none" },
    { "key": "g g", "command": "page.scrollTop", "when": "mode == normal && overlay == none" },
    { "key": "G", "command": "page.scrollBottom", "when": "mode == normal && overlay == none" },
    { "key": "r", "command": "nav.reload", "when": "mode == normal && overlay == none" },
    { "key": "x", "command": "tabs.closeCurrent", "when": "mode == normal && overlay == none" },
    { "key": "mod+w", "command": "tabs.closeCurrent", "when": "true" },
    { "key": "j", "command": "overlay.selectNext", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "k", "command": "overlay.selectPrev", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "l", "command": "overlay.selectNext", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "h", "command": "overlay.selectPrev", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "right", "command": "overlay.selectNext", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "left", "command": "overlay.selectPrev", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "j", "command": "overlay.selectNext", "when": "overlay == settings || overlay == downloads || overlay == onboarding" },
    { "key": "k", "command": "overlay.selectPrev", "when": "overlay == settings || overlay == downloads || overlay == onboarding" },
    { "key": "down", "command": "overlay.selectNext", "when": "overlay != none" },
    { "key": "up", "command": "overlay.selectPrev", "when": "overlay != none" },
    { "key": "enter", "command": "overlay.confirm", "when": "overlay != none" },
    { "key": "i", "command": "mode.enterInputFocusFirst", "when": "mode == normal && overlay == none" },
    { "key": "a", "command": "mode.enterInput", "when": "mode == normal && overlay == none" },
    { "key": "escape", "command": "mode.exitInput", "when": "mode == input && overlay == none" },
    { "key": "escape", "command": "overlay.dismiss", "when": "overlay != none" },
    { "key": "shift+escape", "command": "mode.togglePassthrough", "when": "overlay == none" },
    { "key": "space a", "command": "adblock.toggleSite", "when": "mode == normal && overlay == none" }
  ]
}
)JSON";

}  // namespace

KinBrowserController::KinBrowserController(BrowserView* browser_view)
    : browser_view_(browser_view) {
  keymap_.RegisterCommand({"settings.more", "More Settings", "Config",
                           "Open chrome://settings"});
  keymap_.RegisterCommand({"extensions.open", "Extensions", "Config",
                           "Open chrome://extensions"});

  base::FilePath home;
  if (base::PathService::Get(base::DIR_HOME, &home)) {
    config_dir_ = home.Append(".config").Append("kin");
  } else {
    config_dir_ = base::FilePath("/tmp/kin_config");
  }
  base::CreateDirectory(config_dir_);
  user_keybinds_path_ = config_dir_.Append("keybindings.json");
  session_path_ = config_dir_.Append("session.json");
  browser_data_path_ = config_dir_.Append("browser_data.json");
}

KinBrowserController::~KinBrowserController() {
  DetachFromBrowserView();
}

void KinBrowserController::AttachToBrowserView() {
  if (attached_ || !browser_view_) return;
  attached_ = true;

  // Initialize adblock service lazily on first browser window.
  kin_adblock::KinAdblockService::GetInstance()->EnsureInitialized();

  // Add native Views overlays directly into BrowserView above web contents.
  empty_backdrop_ =
      browser_view_->AddChildView(std::make_unique<KinEmptyBackdropView>());
  space_transition_ =
      browser_view_->AddChildView(std::make_unique<KinSpaceTransitionOverlay>());
  hud_ = browser_view_->AddChildView(std::make_unique<KinHudLayer>());
  tab_switcher_ =
      browser_view_->AddChildView(std::make_unique<KinTabSwitcherOverlay>());
  ctrl_tab_switcher_ =
      browser_view_->AddChildView(std::make_unique<KinCtrlTabSwitcherOverlay>());
  palette_ =
      browser_view_->AddChildView(std::make_unique<KinCommandPaletteOverlay>());
  keybinds_overlay_ =
      browser_view_->AddChildView(std::make_unique<KinKeybindsOverlay>());
  settings_overlay_ =
      browser_view_->AddChildView(std::make_unique<KinSettingsOverlay>());
  history_overlay_ =
      browser_view_->AddChildView(std::make_unique<KinHistoryOverlay>());
  downloads_overlay_ =
      browser_view_->AddChildView(std::make_unique<KinDownloadsOverlay>());
  onboarding_overlay_ =
      browser_view_->AddChildView(std::make_unique<KinOnboardingOverlay>());
  context_menu_ =
      browser_view_->AddChildView(std::make_unique<KinContextMenuOverlay>());

  // Wire overlay callbacks
  context_menu_->on_dismiss = [this]() {
    RestoreFocusToWebContentsNoTabReason();
    context_menu_->SetVisible(false);
  };

  ctrl_tab_switcher_->on_commit_tab = [this](uint64_t tab_id) {
    ctrl_tab_active_ = false;
    ctrl_tab_switcher_->SetVisible(false);
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    ActivateKinTab(tab_id);
  };
  ctrl_tab_switcher_->on_cancel = [this]() {
    ctrl_tab_active_ = false;
    RestoreFocusToWebContentsNoTabReason();
    ctrl_tab_switcher_->SetVisible(false);
  };

  tab_switcher_->on_activate_tab = [this](uint64_t tab_id) {
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    SyncOverlayVisibility();
    ActivateKinTab(tab_id);
  };
  tab_switcher_->on_new_tab = [this]() {
    if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    ExecuteCommand("palette.open");
  };
  tab_switcher_->on_close_tab = [this](uint64_t tab_id) {
    CloseKinTab(tab_id);
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
  };
  tab_switcher_->on_set_essential = [this](uint64_t tab_id, bool essential) {
    tab_model_.SetTabEssential(tab_id, essential);
    ScheduleSessionSave();
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
    hud_->ShowToast(essential ? u"Added to Essentials"
                              : u"Removed from Essentials");
  };
  tab_switcher_->on_reorder_tab = [this](uint64_t tab_id, size_t target_idx) {
    tab_model_.MoveTabInActiveSpace(tab_id, target_idx);
    ScheduleSessionSave();
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
  };
  tab_switcher_->on_clear_tabs = [this]() {
    auto removed = tab_model_.ClearRegularTabsInActiveSpace();
    auto* tsm = browser_view_->browser()->GetTabStripModel();
    for (uint64_t id : removed) {
      if (auto* wc = WebContentsForKinTab(id)) {
        int idx = tsm->GetIndexOfWebContents(wc);
        if (idx != TabStripModel::kNoTab && tsm->count() > 1) {
          syncing_tab_strip_ = true;
          tsm->CloseWebContentsAt(idx, TabCloseTypes::CLOSE_NONE);
          syncing_tab_strip_ = false;
        } else if (idx != TabStripModel::kNoTab) {
          wc->GetController().LoadURL(GURL("about:blank"), content::Referrer(),
                                      ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
                                      std::string());
        }
        kin_id_by_wc_.erase(wc);
      }
      wc_by_kin_id_.erase(id);
      tab_visuals_.erase(id);
    }
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
    hud_->ShowToast(u"Cleared unpinned tabs");
    ScheduleSessionSave();
    if (IsActiveSpaceEmpty()) {
      mode_.DismissOverlay();
      if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
      UpdateEmptyState(/*open_palette_if_empty=*/true);
    }
  };
  tab_switcher_->on_switch_space = [this](size_t idx) {
    SwitchToSpaceAnimated(idx, 0);
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
  };
  tab_switcher_->on_create_space = [this](const std::u16string& raw_name) {
    std::string name =
        base::UTF16ToUTF8(base::TrimWhitespace(raw_name, base::TRIM_ALL));
    if (name.empty()) {
      name = "Space " + std::to_string(tab_model_.spaces().size() + 1);
    }
    uint64_t sid = tab_model_.CreateSpace(name);
    tab_model_.SwitchSpaceById(sid);
    ScheduleSessionSave();
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    hud_->ShowToast(u"Created Space: " + base::UTF8ToUTF16(name), 1600, false);
    ExecuteCommand("palette.open");
  };
  tab_switcher_->on_search_changed = [this]() {
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
  };
  tab_switcher_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  palette_->on_query_changed = [this](const std::u16string& q) {
    live_suggestions_.clear();
    QueryChromiumHistory(q, /*for_overlay=*/false);
    palette_->SetResults(BuildPaletteResults(q), tab_visuals_);
    std::string trimmed =
        base::UTF16ToUTF8(base::TrimWhitespace(q, base::TRIM_ALL));
    if (search_suggestions_enabled_ && trimmed.size() >= 2 &&
        trimmed[0] != '>' && trimmed[0] != '@' &&
        trimmed.rfind("http://", 0) != 0 &&
        trimmed.rfind("https://", 0) != 0 &&
        trimmed.rfind("chrome://", 0) != 0) {
      suggest_debounce_timer_.Start(
          FROM_HERE, base::Milliseconds(140),
          base::BindOnce(&KinBrowserController::FetchSearchSuggestions,
                         weak_factory_.GetWeakPtr(), q));
    } else {
      suggest_debounce_timer_.Stop();
    }
  };
  palette_->on_execute = [this](const kin::PaletteResult& res, bool new_tab) {
    mode_.DismissOverlay();
    ExecutePaletteResult(res, new_tab);
    SyncOverlayVisibility();
  };
  palette_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  keybinds_overlay_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  settings_overlay_->on_activate_setting = [this](const std::string& id) {
    ApplySettingToggle(id);
  };
  settings_overlay_->on_dismiss = [this]() {
    capturing_rebind_command_.clear();
    settings_overlay_->SetCapturingSettingId({});
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  history_overlay_->on_query_changed = [this](const std::u16string& q) {
    QueryChromiumHistory(q, /*for_overlay=*/true);
  };
  history_overlay_->on_open_url = [this](const std::string& url) {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    NavigateActiveOrNew(url, true);
  };
  history_overlay_->on_delete_url = [this](const std::string& url) {
    if (auto* hs = HistoryServiceFactory::GetForProfile(
            browser_view_->GetProfile(), ServiceAccessType::EXPLICIT_ACCESS)) {
      hs->DeleteURLs({GURL(url)});
    }
    data_store_.DeleteHistoryUrl(url);
    QueryChromiumHistory(std::u16string(history_overlay_->Input()->GetText()),
                         /*for_overlay=*/true);
  };
  history_overlay_->on_open_chrome_history = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    OpenInternalPage("chrome://history");
  };
  history_overlay_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  downloads_overlay_->on_open_file = [this](const std::string& path) {
    base::LaunchProcess(std::vector<std::string>{"xdg-open", path},
                        base::LaunchOptions());
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };
  downloads_overlay_->on_cancel_download = [this](uint64_t id) {
    if (auto* dm = browser_view_->GetProfile()->GetDownloadManager()) {
      if (auto* item = dm->GetDownload(static_cast<uint32_t>(id))) {
        item->Cancel(/*user_cancel=*/true);
      }
      downloads_overlay_->Refresh(CollectChromiumDownloads());
    }
  };
  downloads_overlay_->on_open_chrome_downloads = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    OpenInternalPage("chrome://downloads");
  };
  downloads_overlay_->on_dismiss = [this]() {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  onboarding_overlay_->on_import_profile =
      [this](const kin::DetectedBrowserProfile& profile) {
        kin::ImportOptions opts;
        auto rep = kin::BrowserImporter::ImportFromProfile(profile, opts,
                                                           data_store_);
        data_store_.SetOnboardingCompleted(true);
        data_store_.SaveToFile(browser_data_path_.value());
        onboarding_overlay_->SetStatusMessage(base::UTF8ToUTF16(rep.summary));
        hud_->ShowToast(u"Import complete");
      };
  onboarding_overlay_->on_finish = [this]() {
    data_store_.SetOnboardingCompleted(true);
    data_store_.SaveToFile(browser_data_path_.value());
    mode_.DismissOverlay();
    SyncOverlayVisibility();
  };

  // Ensure ~/.config/kin/keybindings.json exists
  if (!base::PathExists(user_keybinds_path_)) {
    constexpr char kTemplate[] =
        "// Kin user keybindings (VSCode-style JSONC overrides)\n"
        "// Save this file while Kin is open for instant live reload.\n"
        "{\n"
        "  \"version\": 1,\n"
        "  \"bindings\": [\n"
        "  ]\n"
        "}\n";
    base::ImportantFileWriter::WriteFileAtomically(user_keybinds_path_,
                                                   kTemplate);
  }
  LoadKeybindings(/*show_toast=*/false);
  StartKeybindingsWatcher();

  data_store_.LoadFromFile(browser_data_path_.value());

  // Observe Chromium TabStripModel and DownloadManager
  browser_view_->browser()->GetTabStripModel()->AddObserver(this);
  if (auto* dm = browser_view_->GetProfile()->GetDownloadManager()) {
    observed_download_manager_ = dm;
    dm->AddObserver(this);
  }

  // Install pre-target EventHandler on native Aura window for wheel/release/overlay keys
  if (auto* widget = browser_view_->GetWidget()) {
    if (auto* native_win = widget->GetNativeWindow()) {
      native_win->AddPreTargetHandler(this);
      pre_target_installed_ = true;
    }
  }

  chord_poll_timer_.Start(
      FROM_HERE, base::Milliseconds(80),
      base::BindRepeating(
          [](KinBrowserController* self) {
            if (!self->keymap_.HasPendingChord()) return;
            if (auto res = self->keymap_.PollChordTimeout(NowMs())) {
              self->hud_->HideWhichKey();
              if (res->action == kin::DispatchAction::kExecuteCommand) {
                self->ExecuteCommand(res->command, res->args);
              }
            } else if (!self->keymap_.HasPendingChord()) {
              self->hud_->HideWhichKey();
            }
          },
          base::Unretained(this)));

  InitSpacesAndBridgeExistingTabs();
  LayoutOverlays(browser_view_->GetLocalBounds());
  BringOverlaysToFront();

  // Optional CLI/test automation hook (`--kin-open-overlay=tab_list|palette|keybinds|settings|settings_keybindings|url_pill|context_menu|ctrl_tab`)
  const auto* cmd = base::CommandLine::ForCurrentProcess();
  if (cmd && cmd->HasSwitch("kin-open-overlay")) {
    std::string target = cmd->GetSwitchValueASCII("kin-open-overlay");
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(
            [](base::WeakPtr<KinBrowserController> self, std::string which) {
              if (!self) return;
              if (which == "tab_list") {
                self->ExecuteCommand("tabs.openList");
              } else if (which == "palette") {
                self->ExecuteCommand("palette.open");
              } else if (which == "keybinds") {
                self->ExecuteCommand("keybinds.open");
              } else if (which == "settings") {
                self->ExecuteCommand("settings.open");
              } else if (which == "settings_keybindings") {
                self->ExecuteCommand("settings.open");
                if (self->settings_overlay_) {
                  self->settings_overlay_->SetActiveCategory(3);
                }
              } else if (which == "url_pill") {
                self->ExecuteCommand("hud.toggleUrlBar");
                if (self->hud_) {
                  self->hud_->ShowToast(u"Copied Current URL", 10000, true);
                }
              } else if (which == "ctrl_tab") {
                self->ExecuteCommand("tabs.nextMRU");
              } else if (which == "context_menu") {
                if (auto* wc = self->ActiveWebContents()) {
                  content::ContextMenuParams fake_params;
                  fake_params.x = 420;
                  fake_params.y = 260;
                  fake_params.page_url = wc->GetVisibleURL();
                  self->ShowContextMenu(*wc->GetPrimaryMainFrame(), fake_params);
                }
              }
            },
            weak_factory_.GetWeakPtr(), std::move(target)),
        base::Milliseconds(1800));
  }
}

void KinBrowserController::DetachFromBrowserView() {
  if (!attached_) return;
  attached_ = false;
  SaveSession();
  data_store_.SaveToFile(browser_data_path_.value());

  which_key_timer_.Stop();
  chord_poll_timer_.Stop();
  session_save_timer_.Stop();
  suggest_debounce_timer_.Stop();
  suggest_loader_.reset();
  Observe(nullptr);

  if (observed_download_manager_) {
    observed_download_manager_->RemoveObserver(this);
    observed_download_manager_ = nullptr;
  }
  if (browser_view_ && browser_view_->browser() &&
      browser_view_->browser()->GetTabStripModel()) {
    browser_view_->browser()->GetTabStripModel()->RemoveObserver(this);
  }
  if (pre_target_installed_ && browser_view_ && browser_view_->GetWidget() &&
      browser_view_->GetWidget()->GetNativeWindow()) {
    browser_view_->GetWidget()->GetNativeWindow()->RemovePreTargetHandler(this);
    pre_target_installed_ = false;
  }
}

void KinBrowserController::LayoutOverlays(const gfx::Rect& bounds) {
  if (!attached_) return;
  if (!pre_target_installed_ && browser_view_ && browser_view_->GetWidget() &&
      browser_view_->GetWidget()->GetNativeWindow()) {
    browser_view_->GetWidget()->GetNativeWindow()->AddPreTargetHandler(this);
    pre_target_installed_ = true;
  }
  views::View* all[] = {empty_backdrop_,   space_transition_, hud_,
                        tab_switcher_,     ctrl_tab_switcher_, palette_,
                        keybinds_overlay_, settings_overlay_,  history_overlay_,
                        downloads_overlay_, onboarding_overlay_,
                        context_menu_};
  for (auto* v : all) {
    if (v) v->SetBoundsRect(bounds);
  }
  BringOverlaysToFront();
  if (!bounds.IsEmpty() && mode_.overlay() == kin::OverlayKind::kCommandPalette &&
      palette_ && palette_->GetVisible() && !palette_->Input()->HasFocus()) {
    palette_->Input()->RequestFocus();
  }
}

void KinBrowserController::BringOverlaysToFront() {
  if (!attached_ || !browser_view_) return;
  views::View* order[] = {empty_backdrop_,   space_transition_, hud_,
                          tab_switcher_,     ctrl_tab_switcher_, palette_,
                          keybinds_overlay_, settings_overlay_,  history_overlay_,
                          downloads_overlay_, onboarding_overlay_,
                          context_menu_};
  for (auto* v : order) {
    if (v && v->parent() == browser_view_) {
      browser_view_->ReorderChildView(v, browser_view_->children().size() - 1);
    }
  }
}

void KinBrowserController::LoadKeybindings(bool show_toast) {
  std::string defaults;
  base::FilePath def_path = FindDefaultKeybindingsPath();
  if (!def_path.empty()) {
    base::ReadFileToString(def_path, &defaults);
  }
  if (defaults.empty()) {
    defaults = kFallbackDefaultKeybindings;
  }
  keymap_.LoadJsonc(defaults, /*is_user_layer=*/false);

  std::string user_cfg;
  if (base::ReadFileToString(user_keybinds_path_, &user_cfg) &&
      !user_cfg.empty()) {
    last_user_keybinds_raw_ = user_cfg;
    auto rep = keymap_.LoadJsonc(user_cfg, /*is_user_layer=*/true);
    if (!rep.ok) {
      if (show_toast && hud_) {
        hud_->ShowToast(
            u"keybindings.json error (L" +
                base::UTF8ToUTF16(std::to_string(rep.error_line)) + u":" +
                base::UTF8ToUTF16(std::to_string(rep.error_column)) + u"): " +
                base::UTF8ToUTF16(rep.error),
            3600);
      }
      return;
    }
  } else {
    last_user_keybinds_raw_.clear();
  }
  mode_.SetOptions(keymap_.options().mode_options);
  if (show_toast && hud_) {
    hud_->ShowToast(u"Reloaded keybindings.json");
  }
}

void KinBrowserController::StartKeybindingsWatcher() {
  config_watcher_.Watch(
      config_dir_, base::FilePathWatcher::Type::kNonRecursive,
      base::BindRepeating(&KinBrowserController::OnConfigDirChanged,
                          weak_factory_.GetWeakPtr()));
}

void KinBrowserController::OnConfigDirChanged(const base::FilePath&,
                                              bool error) {
  if (error) return;
  std::string current_raw;
  base::ReadFileToString(user_keybinds_path_, &current_raw);
  if (current_raw == last_user_keybinds_raw_) return;
  LoadKeybindings(/*show_toast=*/true);
  if (settings_overlay_ && settings_overlay_->GetVisible()) {
    settings_overlay_->UpdateRows(BuildSettingsRows());
  }
}

void KinBrowserController::SaveUserKeybindOverride(
    const std::string& command_id,
    const std::string& new_chord) {
  std::string when_clause = (command_id.rfind("spaces.switch.", 0) == 0)
                                ? "true"
                                : "mode == normal && overlay == none";
  std::vector<std::string> old_keys;
  for (const auto& b : keymap_.active_bindings()) {
    if (b.command == command_id) {
      if (!b.when_raw.empty()) when_clause = b.when_raw;
      old_keys.push_back(kin::FormatKeyChord(b.chord));
    }
  }

  kin::JsonValue::Array bindings;
  std::string existing;
  if (base::ReadFileToString(user_keybinds_path_, &existing) &&
      !existing.empty()) {
    auto parsed = kin::ParseJsonc(existing);
    if (parsed.ok() && parsed.value->IsObject()) {
      if (const auto* arr = parsed.value->Get("bindings");
          arr && arr->IsArray()) {
        for (const auto& entry : arr->AsArray()) {
          if (!entry.IsObject()) continue;
          if (const auto* cmd = entry.Get("command"); cmd && cmd->IsString()) {
            const std::string& c = cmd->AsString();
            if (c == command_id || c == ("-" + command_id)) continue;
          }
          bindings.push_back(entry);
        }
      }
    }
  }

  for (const auto& ok : old_keys) {
    kin::JsonValue::Object unbind;
    unbind["key"] = ok;
    unbind["command"] = "-" + command_id;
    bindings.emplace_back(std::move(unbind));
  }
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
  std::string out = kin::JsonValue(std::move(root_obj)).Dump(2) + "\n";
  base::ImportantFileWriter::WriteFileAtomically(user_keybinds_path_, out);
  LoadKeybindings(/*show_toast=*/false);
}

void KinBrowserController::InitSpacesAndBridgeExistingTabs() {
  bool restored = false;
  std::string session_text;
  if (base::ReadFileToString(session_path_, &session_text) &&
      !session_text.empty()) {
    auto parsed = kin::ParseJsonc(session_text);
    if (parsed.ok()) {
      std::string err;
      if (tab_model_.FromJson(*parsed.value, &err)) {
        // Strip any legacy kin://start or blank/NTP placeholder tabs
        std::vector<uint64_t> legacy;
        for (const auto& t : tab_model_.tabs()) {
          if (t.url == "kin://start" ||
              t.url.rfind("https://kin.local", 0) == 0 ||
              IsEmptyTabUrl(t.url)) {
            legacy.push_back(t.id);
          }
        }
        for (uint64_t id : legacy) tab_model_.CloseTab(id);
        restored = true;
      }
    }
  }

  if (!restored && tab_model_.spaces().size() < 2) {
    // Ensure default Spaces exist (Primary already exists; add Work & Media if empty)
    if (tab_model_.spaces().size() == 1 &&
        tab_model_.spaces()[0].name == "Primary") {
      tab_model_.CreateSpace("Work", "#7aa2f7");
      tab_model_.CreateSpace("Media", "#a78bfa");
    }
  }

  // Register any real (non-blank/non-NTP) tabs already in Chromium's TabStripModel
  auto* tsm = browser_view_->browser()->GetTabStripModel();
  for (int i = 0; i < tsm->count(); ++i) {
    content::WebContents* wc = tsm->GetWebContentsAt(i);
    if (!wc || KinTabForWebContents(wc) != 0) continue;
    const std::string url = wc->GetVisibleURL().spec();
    if (IsEmptyTabUrl(url)) {
      if (const auto* active = tab_model_.ActiveTab();
          active && WebContentsForKinTab(active->id) == nullptr &&
          !IsEmptyTabUrl(active->url)) {
        wc_by_kin_id_[active->id] = wc;
        kin_id_by_wc_[wc] = active->id;
        wc->GetController().LoadURL(GURL(active->url), content::Referrer(),
                                    ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
                                    std::string());
        continue;
      }
      if (url != "about:blank") {
        wc->GetController().LoadURL(GURL("about:blank"), content::Referrer(),
                                    ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
                                    std::string());
      }
      continue;
    }
    RegisterWebContentsTab(wc, std::nullopt, i == tsm->active_index());
  }
  ObserveActiveWebContents();
  UpdateEmptyState(/*open_palette_if_empty=*/true);
  ScheduleSessionSave();
}

void KinBrowserController::ScheduleSessionSave() {
  session_save_timer_.Start(
      FROM_HERE, base::Seconds(2),
      base::BindOnce(&KinBrowserController::SaveSession,
                     weak_factory_.GetWeakPtr()));
}

void KinBrowserController::SaveSession() {
  if (session_path_.empty()) return;
  const std::string json = tab_model_.ToJson().Dump(2);
  if (json == last_session_json_) return;
  if (base::ImportantFileWriter::WriteFileAtomically(session_path_, json)) {
    last_session_json_ = json;
  }
}

uint64_t KinBrowserController::RegisterWebContentsTab(
    content::WebContents* contents,
    std::optional<uint64_t> space_id,
    bool activate) {
  if (!contents) return 0;
  if (uint64_t existing = KinTabForWebContents(contents); existing != 0) {
    if (activate) tab_model_.ActivateTab(existing);
    return existing;
  }
  std::string title = base::UTF16ToUTF8(contents->GetTitle());
  std::string url = contents->GetVisibleURL().spec();
  if (title.empty()) title = url.empty() ? "New Tab" : FormatDomain(url);
  uint64_t tid = tab_model_.OpenTab(title, url, activate, space_id);
  wc_by_kin_id_[tid] = contents;
  kin_id_by_wc_[contents] = tid;
  RefreshTabFavicon(tid, contents);
  return tid;
}

void KinBrowserController::ActivateKinTab(uint64_t tab_id) {
  tab_model_.ActivateTab(tab_id);
  auto* tsm = browser_view_->browser()->GetTabStripModel();
  content::WebContents* wc = WebContentsForKinTab(tab_id);
  if (!wc) {
    // Lazy-materialize restored tab from session.json
    for (const auto& t : tab_model_.tabs()) {
      if (t.id == tab_id && !t.url.empty()) {
        content::WebContents* cur_wc = ActiveWebContents();
        if (cur_wc && KinTabForWebContents(cur_wc) == 0 &&
            IsEmptyTabUrl(cur_wc->GetVisibleURL().spec())) {
          wc = cur_wc;
          wc->GetController().LoadURL(GURL(t.url), content::Referrer(),
                                      ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
                                      std::string());
        } else {
          syncing_tab_strip_ = true;
          wc = chrome::AddAndReturnTabAt(browser_view_->browser(), GURL(t.url),
                                         -1, /*foreground=*/true);
          syncing_tab_strip_ = false;
        }
        if (wc) {
          wc_by_kin_id_[tab_id] = wc;
          kin_id_by_wc_[wc] = tab_id;
        }
        break;
      }
    }
  }
  if (wc) {
    int idx = tsm->GetIndexOfWebContents(wc);
    if (idx != TabStripModel::kNoTab && idx != tsm->active_index()) {
      syncing_tab_strip_ = true;
      tsm->ActivateTabAt(idx);
      syncing_tab_strip_ = false;
    }
  }
  ObserveActiveWebContents();
  if (mode_.overlay() == kin::OverlayKind::kNone) {
    RestoreFocusToWebContentsNoTabReason();
  }
  ScheduleSessionSave();
}

void KinBrowserController::CloseKinTab(uint64_t tab_id) {
  auto* tsm = browser_view_->browser()->GetTabStripModel();
  if (content::WebContents* wc = WebContentsForKinTab(tab_id)) {
    int idx = tsm->GetIndexOfWebContents(wc);
    kin_id_by_wc_.erase(wc);
    wc_by_kin_id_.erase(tab_id);
    if (idx != TabStripModel::kNoTab) {
      if (tsm->count() > 1) {
        syncing_tab_strip_ = true;
        tsm->CloseWebContentsAt(idx, TabCloseTypes::CLOSE_USER_GESTURE);
        syncing_tab_strip_ = false;
      } else {
        // Keep the browser window alive with a hidden blank placeholder;
        // UpdateEmptyState() covers it with the themed canvas + `t` modal.
        wc->GetController().LoadURL(GURL("about:blank"), content::Referrer(),
                                    ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
                                    std::string());
      }
    }
  }
  tab_visuals_.erase(tab_id);
  tab_model_.CloseTab(tab_id);
  if (const auto* active = tab_model_.ActiveTab()) {
    ActivateKinTab(active->id);
    UpdateEmptyState(/*open_palette_if_empty=*/false);
  } else {
    if (mode_.overlay() == kin::OverlayKind::kTabList) {
      mode_.DismissOverlay();
      if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
    }
    UpdateEmptyState(/*open_palette_if_empty=*/true);
  }
  ScheduleSessionSave();
}

content::WebContents* KinBrowserController::WebContentsForKinTab(
    uint64_t tab_id) const {
  auto it = wc_by_kin_id_.find(tab_id);
  return it == wc_by_kin_id_.end() ? nullptr : it->second.get();
}

uint64_t KinBrowserController::KinTabForWebContents(
    content::WebContents* contents) const {
  auto it = kin_id_by_wc_.find(contents);
  return it == kin_id_by_wc_.end() ? 0 : it->second;
}

content::WebContents* KinBrowserController::ActiveWebContents() const {
  if (!browser_view_ || !browser_view_->browser()) return nullptr;
  return browser_view_->browser()->GetTabStripModel()->GetActiveWebContents();
}

void KinBrowserController::ObserveActiveWebContents() {
  content::WebContents* wc = ActiveWebContents();
  Observe(wc);
  if (wc && hud_) {
    std::string u = wc->GetVisibleURL().spec();
    hud_->UpdateCurrentUrl(base::UTF8ToUTF16(u),
                           u.rfind("https://", 0) == 0 ||
                               u.rfind("chrome://", 0) == 0);
  }
}

void KinBrowserController::RefreshTabFavicon(uint64_t tab_id,
                                             content::WebContents* contents) {
  if (!contents || tab_id == 0) return;
  if (auto* driver = favicon::ContentFaviconDriver::FromWebContents(contents)) {
    gfx::Image img = driver->GetFavicon();
    if (!img.IsEmpty()) {
      tab_visuals_[tab_id].favicon = img.AsImageSkia();
    }
  }
}

void KinBrowserController::CaptureTabThumbnail(uint64_t tab_id) {
  content::WebContents* wc = WebContentsForKinTab(tab_id);
  if (!wc) wc = ActiveWebContents();
  if (!wc) return;
  auto* rwhv = wc->GetRenderWidgetHostView();
  if (!rwhv) return;
  rwhv->CopyFromSurface(
      gfx::Rect(), gfx::Size(384, 224), base::Seconds(1),
      base::BindOnce(
          [](base::WeakPtr<KinBrowserController> self, uint64_t tid,
             const content::CopyFromSurfaceResult& result) {
            if (!self || !result.has_value() || result->bitmap.drawsNothing()) {
              return;
            }
            self->tab_visuals_[tid].thumbnail =
                gfx::ImageSkia::CreateFrom1xBitmap(result->bitmap);
            if (self->ctrl_tab_switcher_ &&
                self->ctrl_tab_switcher_->GetVisible()) {
              self->ctrl_tab_switcher_->SchedulePaint();
            }
          },
          weak_factory_.GetWeakPtr(), tab_id));
}

void KinBrowserController::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (!attached_) return;
  if (change.type() == TabStripModelChange::kInserted && !syncing_tab_strip_) {
    for (const auto& contents : change.GetInsert()->contents) {
      const std::string url = contents.contents->GetVisibleURL().spec();
      if (IsEmptyTabUrl(url)) {
        // Materialize restored active tab from session.json into Chromium's
        // initial blank/NTP placeholder tab so startup never stalls on black.
        if (const auto* active = tab_model_.ActiveTab();
            active && WebContentsForKinTab(active->id) == nullptr &&
            !IsEmptyTabUrl(active->url)) {
          wc_by_kin_id_[active->id] = contents.contents;
          kin_id_by_wc_[contents.contents] = active->id;
          contents.contents->GetController().LoadURL(
              GURL(active->url), content::Referrer(),
              ui::PAGE_TRANSITION_AUTO_TOPLEVEL, std::string());
          continue;
        }
        if (url != "about:blank") {
          contents.contents->GetController().LoadURL(
              GURL("about:blank"), content::Referrer(),
              ui::PAGE_TRANSITION_AUTO_TOPLEVEL, std::string());
        }
        continue;
      }
      RegisterWebContentsTab(contents.contents, std::nullopt,
                             contents.contents == selection.new_contents);
    }
    UpdateEmptyState(/*open_palette_if_empty=*/true);
  } else if (change.type() == TabStripModelChange::kRemoved &&
             !syncing_tab_strip_) {
    for (const auto& contents : change.GetRemove()->contents) {
      if (uint64_t tid = KinTabForWebContents(contents.contents); tid != 0) {
        kin_id_by_wc_.erase(contents.contents);
        wc_by_kin_id_.erase(tid);
        tab_visuals_.erase(tid);
        tab_model_.CloseTab(tid);
      }
    }
  }
  if (selection.active_tab_changed() && selection.new_contents) {
    if (uint64_t tid = KinTabForWebContents(selection.new_contents);
        tid != 0 && !syncing_tab_strip_) {
      tab_model_.ActivateTab(tid);
    }
    ObserveActiveWebContents();
  }
  if (tab_switcher_ && tab_switcher_->GetVisible()) {
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
  }
  ScheduleSessionSave();
}

void KinBrowserController::OnTabChanged(tabs::TabHandle tab,
                                        TabChangeType change_type) {
  if (!attached_) return;
  tabs::TabInterface* ti = tab.Get();
  if (!ti) return;
  content::WebContents* wc = ti->GetContents();
  if (!wc) return;
  uint64_t tid = KinTabForWebContents(wc);
  if (tid == 0) return;
  tab_model_.UpdateTab(tid, base::UTF16ToUTF8(wc->GetTitle()),
                       wc->GetVisibleURL().spec());
  RefreshTabFavicon(tid, wc);
  if (tab_switcher_ && tab_switcher_->GetVisible()) {
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
  }
}

void KinBrowserController::DOMContentLoaded(
    content::RenderFrameHost* render_frame_host) {
  if (!render_frame_host || !render_frame_host->IsInPrimaryMainFrame()) return;
  content::WebContents* wc =
      content::WebContents::FromRenderFrameHost(render_frame_host);
  if (!wc) return;
  InjectPhysicsScrollScript(wc);
  InjectCosmeticCss(wc);
}

void KinBrowserController::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  if (!navigation_handle || !navigation_handle->IsInPrimaryMainFrame() ||
      !navigation_handle->HasCommitted()) {
    return;
  }
  content::WebContents* wc = navigation_handle->GetWebContents();
  if (!wc) return;
  const std::string url = wc->GetVisibleURL().spec();
  if (uint64_t tid = KinTabForWebContents(wc); tid != 0) {
    tab_model_.UpdateTab(tid, base::UTF16ToUTF8(wc->GetTitle()), url);
    RefreshTabFavicon(tid, wc);
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&KinBrowserController::CaptureTabThumbnail,
                       weak_factory_.GetWeakPtr(), tid),
        base::Milliseconds(350));
  }
  mode_.OnNavigationCommitted(NowMs());
  if (IsEmptyTabUrl(url) && IsActiveSpaceEmpty() &&
      mode_.overlay() == kin::OverlayKind::kCommandPalette && palette_ &&
      palette_->GetVisible() && !palette_->Input()->HasFocus()) {
    palette_->Input()->RequestFocus();
  }
  if (hud_) {
    hud_->SetMode(mode_.mode());
    hud_->UpdateCurrentUrl(base::UTF8ToUTF16(url),
                           url.rfind("https://", 0) == 0 ||
                               url.rfind("chrome://", 0) == 0);
    if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) {
      std::string host = kin::AdblockEngine::ExtractHost(url);
      hud_->ShowOriginToast(base::UTF8ToUTF16(host),
                            url.rfind("https://", 0) == 0);
    }
  }
  ScheduleSessionSave();
}

void KinBrowserController::LoadProgressChanged(double progress) {
  if (hud_) {
    hud_->SetLoadProgress(static_cast<int>(std::round(progress * 100.0)));
  }
}

void KinBrowserController::TitleWasSet(content::NavigationEntry* entry) {
  content::WebContents* wc = web_contents();
  if (!wc || !entry) return;
  if (uint64_t tid = KinTabForWebContents(wc); tid != 0) {
    tab_model_.UpdateTab(tid, base::UTF16ToUTF8(entry->GetTitleForDisplay()),
                         std::nullopt);
    if (tab_switcher_ && tab_switcher_->GetVisible()) {
      tab_switcher_->Refresh(tab_model_, tab_visuals_);
    }
  }
}

void KinBrowserController::UpdateTargetURL(const GURL& url) {
  if (hud_) {
    hud_->SetHoverUrl(url.is_valid() ? base::UTF8ToUTF16(url.spec()) : u"");
  }
}

void KinBrowserController::OnDownloadCreated(content::DownloadManager* manager,
                                             download::DownloadItem* item) {
  if (item && hud_) {
    hud_->ShowToast(
        u"Downloading " +
        base::UTF8ToUTF16(item->GetTargetFilePath().BaseName().value()));
  }
  if (downloads_overlay_ && downloads_overlay_->GetVisible()) {
    downloads_overlay_->Refresh(CollectChromiumDownloads());
  }
}

void KinBrowserController::ManagerGoingDown(content::DownloadManager* manager) {
  if (observed_download_manager_ == manager) {
    observed_download_manager_->RemoveObserver(this);
    observed_download_manager_ = nullptr;
  }
}

void KinBrowserController::RunInIsolatedWorld(content::WebContents* wc,
                                              const std::string& js) {
  if (!wc) return;
  auto* rfh = wc->GetPrimaryMainFrame();
  if (!rfh || !rfh->IsRenderFrameLive()) return;
  const GURL url = wc->GetVisibleURL();
  if (url.SchemeIs("chrome") || url.SchemeIs("devtools") ||
      url.SchemeIs("chrome-extension")) {
    return;
  }
  rfh->ExecuteJavaScriptInIsolatedWorld(base::UTF8ToUTF16(js),
                                        base::NullCallback(),
                                        ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void KinBrowserController::InjectPhysicsScrollScript(content::WebContents* wc) {
  RunInIsolatedWorld(wc, kPhysicsScrollScript);
}

void KinBrowserController::InjectCosmeticCss(content::WebContents* wc) {
  if (!wc) return;
  const GURL url = wc->GetVisibleURL();
  if (!url.SchemeIs("http") && !url.SchemeIs("https")) return;
  std::string css =
      kin_adblock::KinAdblockService::GetInstance()->BuildCosmeticStylesheet(
          std::string(url.host()));
  if (css.empty()) return;
  std::string js =
      "(function(){"
      "  let el = document.getElementById('__kin_cosmetic_css');"
      "  if (!el) { el = document.createElement('style'); el.id = '__kin_cosmetic_css';"
      "    (document.head || document.documentElement).appendChild(el); }"
      "  el.textContent = " +
      JsQuote(css) + ";})();";
  RunInIsolatedWorld(wc, js);
}

void KinBrowserController::StopPhysicsScroll() {
  if (held_scroll_dir_ != 0) {
    held_scroll_dir_ = 0;
    RunInIsolatedWorld(ActiveWebContents(),
                       "if (window.__kinScroll) window.__kinScroll.stopAll();");
  }
}

void KinBrowserController::FocusFirstVisibleInput() {
  constexpr char kJs[] = R"JS(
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
  RunInIsolatedWorld(ActiveWebContents(), kJs);
}

void KinBrowserController::CheckPageEditableFocus(uint64_t timestamp_ms) {
  auto* wc = ActiveWebContents();
  if (!wc) return;
  auto* rfh = wc->GetPrimaryMainFrame();
  if (!rfh || !rfh->IsRenderFrameLive()) return;
  const GURL url = wc->GetVisibleURL();
  if (url.SchemeIs("chrome") || url.SchemeIs("devtools")) return;
  constexpr char16_t kJs[] =
      u"(function(){"
      u"  const a = document.activeElement;"
      u"  if (!a) return false;"
      u"  const t = (a.tagName || '').toUpperCase();"
      u"  if (t === 'INPUT') {"
      u"    const tp = (a.type || 'text').toLowerCase();"
      u"    return !['button','submit','reset','checkbox','radio','file','image'].includes(tp);"
      u"  }"
      u"  return t === 'TEXTAREA' || t === 'SELECT' || a.isContentEditable === true;"
      u"})();";
  rfh->ExecuteJavaScriptInIsolatedWorld(
      kJs,
      base::BindOnce(
          [](base::WeakPtr<KinBrowserController> self, uint64_t ts,
             base::Value result) {
            if (!self) return;
            bool editable = result.is_bool() && result.GetBool();
            self->mode_.OnTextInputFocusChanged(editable, ts);
            if (self->hud_) self->hud_->SetMode(self->mode_.mode());
          },
          weak_factory_.GetWeakPtr(), timestamp_ms),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void KinBrowserController::RestoreFocusToWebContentsNoTabReason() {
  // Directly focus ContentsWebView & RenderWidgetHostView without calling
  // FocusManager::AdvanceFocus, so Blink NEVER receives TabFocusReason and
  // GitHub "Skip to content" never scrolls the page back to top.
  if (auto* web_view = browser_view_->GetActiveContentsWebView()) {
    web_view->RequestFocus();
  }
  if (auto* wc = ActiveWebContents()) {
    if (auto* rwhv = wc->GetRenderWidgetHostView()) {
      rwhv->Focus();
    }
  }
}

// static
bool KinBrowserController::IsEmptyTabUrl(const std::string& url) {
  return url.empty() || url == "about:blank" || url == "chrome://newtab" ||
         url == "chrome://newtab/" || url == "chrome://new-tab-page" ||
         url == "chrome://new-tab-page/";
}

bool KinBrowserController::IsActiveSpaceEmpty() const {
  return tab_model_.TabsInActiveSpace().empty();
}

void KinBrowserController::UpdateEmptyState(bool open_palette_if_empty) {
  if (!attached_ || !empty_backdrop_) return;
  const bool empty = IsActiveSpaceEmpty();
  empty_backdrop_->SetVisible(empty);
  if (empty) {
    empty_backdrop_->SchedulePaint();
    const auto* cmd = base::CommandLine::ForCurrentProcess();
    const bool has_cli_overlay = cmd && cmd->HasSwitch("kin-open-overlay");
    if (open_palette_if_empty && !has_cli_overlay &&
        mode_.overlay() == kin::OverlayKind::kNone) {
      mode_.OpenOverlay(kin::OverlayKind::kCommandPalette, true);
      palette_->Open(u"", /*edit_current_url_mode=*/false);
      SyncOverlayVisibility();
    } else {
      BringOverlaysToFront();
    }
    // Re-assert focus on the Command Bar after Chromium's startup tab creation
    // finishes showing the window (which otherwise steals focus to WebContents).
    if (!has_cli_overlay &&
        mode_.overlay() == kin::OverlayKind::kCommandPalette && palette_ &&
        palette_->GetVisible()) {
      auto ensure_focus = [](base::WeakPtr<KinBrowserController> self) {
        if (!self || !self->attached_) return;
        if (self->mode_.overlay() == kin::OverlayKind::kCommandPalette &&
            self->palette_ && self->palette_->GetVisible() &&
            !self->palette_->Input()->HasFocus()) {
          self->palette_->Input()->RequestFocus();
        }
      };
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(ensure_focus, weak_factory_.GetWeakPtr()),
          base::Milliseconds(120));
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(ensure_focus, weak_factory_.GetWeakPtr()),
          base::Milliseconds(350));
    }
  }
}

void KinBrowserController::NavigateActiveOrNew(const std::string& url,
                                               bool new_tab) {
  GURL gurl(url);
  if (!gurl.is_valid()) return;
  auto* wc = ActiveWebContents();
  const bool reuse_placeholder =
      wc && KinTabForWebContents(wc) == 0 &&
      IsEmptyTabUrl(wc->GetVisibleURL().spec());
  if ((new_tab && !reuse_placeholder) || !wc) {
    wc = chrome::AddAndReturnTabAt(browser_view_->browser(), gurl, -1,
                                   /*foreground=*/true);
    if (wc && KinTabForWebContents(wc) == 0) {
      RegisterWebContentsTab(wc, std::nullopt, /*activate=*/true);
    }
  } else {
    wc->GetController().LoadURL(gurl, content::Referrer(),
                                ui::PAGE_TRANSITION_TYPED, std::string());
    if (KinTabForWebContents(wc) == 0) {
      uint64_t tid =
          tab_model_.OpenTab(FormatDomain(url), url, /*activate=*/true);
      wc_by_kin_id_[tid] = wc;
      kin_id_by_wc_[wc] = tid;
    }
  }
  UpdateEmptyState(/*open_palette_if_empty=*/false);
  ScheduleSessionSave();
}

void KinBrowserController::OpenInternalPage(const std::string& chrome_url) {
  NavigateActiveOrNew(chrome_url, /*new_tab=*/true);
}

void KinBrowserController::SyncOverlayVisibility() {
  if (!attached_) return;
  if (hud_) hud_->SetMode(mode_.mode());
  if (context_menu_) context_menu_->SetVisible(false);
  if (mode_.overlay() != kin::OverlayKind::kNone) StopPhysicsScroll();

  auto hide_others = [this](views::View* keep) {
    views::View* all[] = {tab_switcher_,     palette_,          keybinds_overlay_,
                          settings_overlay_, history_overlay_,  downloads_overlay_,
                          onboarding_overlay_};
    for (auto* v : all) {
      if (v && v != keep) v->SetVisible(false);
    }
  };

  switch (mode_.overlay()) {
    case kin::OverlayKind::kNone:
      hide_others(nullptr);
      if (IsActiveSpaceEmpty()) {
        if (empty_backdrop_) empty_backdrop_->SetVisible(true);
      } else {
        RestoreFocusToWebContentsNoTabReason();
      }
      break;
    case kin::OverlayKind::kTabList:
      hide_others(tab_switcher_);
      if (!tab_switcher_->GetVisible()) {
        if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
        tab_switcher_->Open(tab_model_, tab_visuals_, mode_.overlay_search());
      } else {
        tab_switcher_->SetSearchActive(mode_.overlay_search());
        tab_switcher_->Refresh(tab_model_, tab_visuals_);
      }
      break;
    case kin::OverlayKind::kCommandPalette:
      hide_others(palette_);
      palette_->SetVisible(true);
      break;
    case kin::OverlayKind::kKeybinds:
      hide_others(keybinds_overlay_);
      keybinds_overlay_->Open(keymap_, u"~/.config/kin/keybindings.json");
      break;
    case kin::OverlayKind::kSettings:
      hide_others(settings_overlay_);
      settings_overlay_->Open(BuildSettingsRows());
      break;
    case kin::OverlayKind::kHistory:
      hide_others(history_overlay_);
      history_overlay_->Open(cached_chrome_history_);
      QueryChromiumHistory(u"", /*for_overlay=*/true);
      break;
    case kin::OverlayKind::kDownloads:
      hide_others(downloads_overlay_);
      downloads_overlay_->Open(CollectChromiumDownloads());
      break;
    case kin::OverlayKind::kOnboarding: {
      hide_others(onboarding_overlay_);
      base::FilePath home;
      std::string home_str =
          base::PathService::Get(base::DIR_HOME, &home) ? home.value() : "";
      onboarding_overlay_->Open(kin::BrowserImporter::DetectProfiles(home_str));
      break;
    }
    case kin::OverlayKind::kSpaceSwitcher:
      hide_others(nullptr);
      break;
  }
  BringOverlaysToFront();
}

void KinBrowserController::QueryChromiumHistory(const std::u16string& query,
                                                bool for_overlay) {
  auto* hs = HistoryServiceFactory::GetForProfile(
      browser_view_->GetProfile(), ServiceAccessType::EXPLICIT_ACCESS);
  if (!hs) return;
  history::QueryOptions opts;
  opts.max_count = for_overlay ? 100 : 8;
  hs->QueryHistory(
      query, opts,
      base::BindOnce(&KinBrowserController::OnChromiumHistoryQueried,
                     weak_factory_.GetWeakPtr(), for_overlay),
      &history_task_tracker_);
}

void KinBrowserController::OnChromiumHistoryQueried(
    bool for_overlay,
    history::QueryResults results) {
  std::vector<kin::HistoryEntry> entries;
  entries.reserve(results.size());
  for (const auto& r : results) {
    kin::HistoryEntry e;
    e.url = r.url().spec();
    e.title = base::UTF16ToUTF8(r.title());
    e.last_visit_sec = r.visit_time().InSecondsFSinceUnixEpoch();
    e.visit_count = 1;
    entries.push_back(std::move(e));
  }
  cached_chrome_history_ = entries;
  if (for_overlay && history_overlay_ && history_overlay_->GetVisible()) {
    history_overlay_->SetEntries(std::move(entries));
  } else if (!for_overlay && palette_ && palette_->GetVisible()) {
    palette_->SetResults(BuildPaletteResults(palette_->Query()), tab_visuals_);
  }
}

std::vector<kin::DownloadEntry> KinBrowserController::CollectChromiumDownloads()
    const {
  std::vector<kin::DownloadEntry> out;
  auto* dm = browser_view_->GetProfile()->GetDownloadManager();
  if (!dm) return out;
  content::DownloadManager::DownloadVector items;
  dm->GetAllDownloads(&items);
  std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
    return a->GetStartTime() > b->GetStartTime();
  });
  for (const auto& item_ptr : items) {
    download::DownloadItem* item = item_ptr.get();
    kin::DownloadEntry e;
    e.id = item->GetId();
    e.filename = item->GetTargetFilePath().BaseName().value();
    e.url = item->GetURL().spec();
    e.save_path = item->GetTargetFilePath().value();
    e.bytes_received = item->GetReceivedBytes();
    e.bytes_total = item->GetTotalBytes();
    e.started_sec =
        static_cast<int64_t>(item->GetStartTime().InSecondsFSinceUnixEpoch());
    switch (item->GetState()) {
      case download::DownloadItem::COMPLETE: e.state = "completed"; break;
      case download::DownloadItem::CANCELLED: e.state = "cancelled"; break;
      case download::DownloadItem::INTERRUPTED: e.state = "failed"; break;
      default: e.state = "in_progress"; break;
    }
    out.push_back(std::move(e));
  }
  return out;
}

std::vector<kin::PaletteResult> KinBrowserController::BuildPaletteResults(
    const std::u16string& query) const {
  std::string q = base::UTF16ToUTF8(base::TrimWhitespace(query, base::TRIM_ALL));
  bool commands_only = !q.empty() && q[0] == '>';
  auto results = tab_model_.QueryPalette(q, keymap_);

  // Strictly enforce "no Switch to Tab" in Command Bar (matches handoff rule 5)
  results.erase(std::remove_if(results.begin(), results.end(),
                               [](const kin::PaletteResult& r) {
                                 return r.kind == kin::PaletteResultKind::kOpenTab;
                               }),
                results.end());

  if (!commands_only) {
    std::unordered_set<std::string> seen_urls;
    for (const auto& r : results) {
      if (!r.target_url.empty()) seen_urls.insert(r.target_url);
    }

    int rank = q.empty() ? 400 : 320;
    for (const auto& h : cached_chrome_history_) {
      if (!seen_urls.insert(h.url).second) continue;
      kin::PaletteResult r;
      r.kind = kin::PaletteResultKind::kNavigateUrl;
      r.title = h.title.empty() ? h.url : h.title;
      r.subtitle = h.url;
      r.target_url = h.url;
      r.score = rank--;
      results.push_back(std::move(r));
    }

    for (const auto& h : data_store_.SearchHistory(q, 6)) {
      if (!seen_urls.insert(h.url).second) continue;
      kin::PaletteResult r;
      r.kind = kin::PaletteResultKind::kNavigateUrl;
      r.title = h.title.empty() ? h.url : h.title;
      r.subtitle = h.url;
      r.target_url = h.url;
      r.score = rank--;
      results.push_back(std::move(r));
    }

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

    if (search_suggestions_enabled_ && !q.empty() &&
        base::TrimWhitespace(query, base::TRIM_ALL) == last_suggest_query_) {
      int srank = 180;
      for (const std::string& sug : live_suggestions_) {
        if (sug == q) continue;
        kin::PaletteResult r;
        r.kind = kin::PaletteResultKind::kWebSearch;
        r.title = sug;
        r.subtitle = "Search suggestion";
        r.target_url =
            "https://duckduckgo.com/?q=" + base::EscapeQueryParamValue(sug, true);
        r.score = srank--;
        results.push_back(std::move(r));
      }
    }

    std::sort(results.begin(), results.end(),
              [](const kin::PaletteResult& a, const kin::PaletteResult& b) {
                return a.score > b.score;
              });
  }
  return results;
}

void KinBrowserController::FetchSearchSuggestions(const std::u16string& query) {
  if (!search_suggestions_enabled_ || !palette_ || !palette_->GetVisible()) {
    return;
  }
  std::u16string trimmed(base::TrimWhitespace(query, base::TRIM_ALL));
  if (trimmed.size() < 2) return;
  last_suggest_query_ = trimmed;

  auto req = std::make_unique<network::ResourceRequest>();
  req->url = GURL("https://duckduckgo.com/ac/?q=" +
                  base::EscapeQueryParamValue(base::UTF16ToUTF8(trimmed), true) +
                  "&type=list");
  req->method = "GET";
  req->credentials_mode = network::mojom::CredentialsMode::kOmit;

  static constexpr net::NetworkTrafficAnnotationTag kSuggestTrafficAnnotation =
      net::DefineNetworkTrafficAnnotation("kin_command_bar_suggest", R"(
        semantics {
          sender: "Kin Command Bar"
          description:
            "Optional DuckDuckGo autocomplete suggestions while typing in the "
            "Kin Command Bar when search suggestions are enabled."
          trigger: "User types a query in the Kin Command Bar."
          data: "The partial query string typed by the user."
          destination: OTHER
          destination_other: "DuckDuckGo autocomplete API"
        }
        policy {
          cookies_allowed: NO
          setting: "Can be toggled in Kin Settings (Search Suggestions)."
          policy_exception_justification: "Not applicable."
        })");
  suggest_loader_ = network::SimpleURLLoader::Create(
      std::move(req), kSuggestTrafficAnnotation);
  suggest_loader_->DownloadToString(
      browser_view_->GetProfile()->GetURLLoaderFactory().get(),
      base::BindOnce(&KinBrowserController::OnSearchSuggestionsFetched,
                     weak_factory_.GetWeakPtr(), trimmed),
      64 * 1024);
}

void KinBrowserController::OnSearchSuggestionsFetched(
    const std::u16string& query,
    std::optional<std::string> body) {
  if (!body.has_value() || !palette_ || !palette_->GetVisible()) return;
  if (base::TrimWhitespace(palette_->Query(), base::TRIM_ALL) != query) return;
  auto parsed = kin::ParseJsonc(*body);
  if (!parsed.ok() || !parsed.value->IsArray() ||
      parsed.value->AsArray().size() < 2) {
    return;
  }
  const auto& arr = parsed.value->AsArray()[1];
  if (!arr.IsArray()) return;
  live_suggestions_.clear();
  for (const auto& item : arr.AsArray()) {
    if (item.IsString() && live_suggestions_.size() < 4) {
      live_suggestions_.push_back(item.AsString());
    }
  }
  palette_->SetResults(BuildPaletteResults(palette_->Query()), tab_visuals_);
}

void KinBrowserController::ExecutePaletteResult(const kin::PaletteResult& res,
                                                bool open_in_new_tab) {
  switch (res.kind) {
    case kin::PaletteResultKind::kOpenTab:
      ActivateKinTab(res.tab_id);
      break;
    case kin::PaletteResultKind::kCommand:
      ExecuteCommand(res.action_id);
      break;
    case kin::PaletteResultKind::kExtension:
      OpenInternalPage("chrome://extensions");
      break;
    case kin::PaletteResultKind::kSiteSearch:
    case kin::PaletteResultKind::kNavigateUrl:
    case kin::PaletteResultKind::kWebSearch:
      NavigateActiveOrNew(res.target_url, open_in_new_tab);
      break;
  }
}

std::vector<SettingRow> KinBrowserController::BuildSettingsRows() const {
  static const char16_t* kEngines[] = {u"DuckDuckGo", u"Kagi", u"Startpage",
                                       u"Brave Search"};
  bool adblock_on =
      kin_adblock::KinAdblockService::GetInstance()->GlobalEnabled();

  std::vector<SettingRow> rows = {
      {"search_engine", "General", u"Search Engine",
       u"Default search provider for command bar",
       kEngines[search_engine_index_ % 4]},
      {"search_suggestions", "General", u"Search Suggestions",
       u"Show autocomplete suggestions in command bar",
       search_suggestions_enabled_ ? u"On" : u"Off"},
      {"more_settings", "General", u"More Settings",
       u"Open Chromium settings (permissions, passwords, certificates, proxy)",
       u"chrome://settings  →"},
      {"open_extensions", "General", u"Extensions",
       u"Manage installed browser extensions", u"chrome://extensions  →"},
      {"open_onboarding", "General", u"Import Browser Data",
       u"Import history, bookmarks, cookies, and extensions", u"Import  →"},
      {"session_info", "General", u"Session File",
       u"~/.config/kin/session.json", u"Enabled"},

      {"theme", "Appearance", u"Theme", u"Interface color scheme",
       base::UTF8ToUTF16(KinTheme::Current().name)},
      {"tab_layout", "Appearance", u"Tab Layout", u"Tab list orientation",
       tab_model_.tab_layout() == kin::TabLayout::kHorizontal ? u"Horizontal"
                                                              : u"Vertical"},

      {"auto_input", "Keyboard", u"Auto Input Mode",
       u"Switch to Input mode when clicking text fields",
       mode_.options().auto_input_on_focus ? u"On" : u"Off"},
      {"ignore_autofocus", "Keyboard", u"Ignore Page Autofocus",
       u"Stay in Normal mode on page load",
       mode_.options().ignore_autofocus_on_load ? u"On" : u"Off"},
      {"open_keybinds_ui", "Keyboard", u"Keyboard Shortcuts",
       u"View all bound commands", u"?"},
      {"edit_keybinds", "Keyboard", u"Keybindings File",
       u"~/.config/kin/keybindings.json", u"Open  →"},

      {"adblock", "Privacy", u"Ad Blocker", u"Block ads and trackers",
       adblock_on ? u"On" : u"Off"},
      {"open_history", "Privacy", u"History", u"Search browsing history",
       u"ctrl+h"},
      {"open_chrome_history", "Privacy", u"Full History Page",
       u"Open native Chromium history view", u"chrome://history  →"},
      {"open_downloads", "Privacy", u"Downloads", u"View recent downloads",
       u"ctrl+j"},
      {"open_chrome_downloads", "Privacy", u"Full Downloads Page",
       u"Open native Chromium downloads view", u"chrome://downloads  →"},
  };

  // Dynamic "Move to <Name> Space" bindable shortcuts
  for (const auto& sp : tab_model_.spaces()) {
    std::string cmd_id = SpaceCommandId(sp.name);
    std::u16string keys;
    for (const auto& b : keymap_.active_bindings()) {
      if (b.command == cmd_id) {
        if (!keys.empty()) keys += u" · ";
        keys += base::UTF8ToUTF16(kin::FormatKeyChord(b.chord));
      }
    }
    rows.push_back(
        {"rebind:" + cmd_id, "Keybindings",
         u"Move to " + base::UTF8ToUTF16(sp.name) + u" Space",
         base::UTF8ToUTF16(cmd_id) + u"  ·  Click or Enter to bind",
         keys.empty() ? u"Unbound" : keys});
  }

  for (const auto& hit : keymap_.SearchCommands("")) {
    std::u16string keys;
    for (size_t i = 0; i < hit.shortcuts.size(); ++i) {
      if (i > 0) keys += u" · ";
      keys += base::UTF8ToUTF16(hit.shortcuts[i]);
    }
    rows.push_back(
        {"rebind:" + hit.command.id, "Keybindings",
         base::UTF8ToUTF16(hit.command.title),
         base::UTF8ToUTF16(hit.command.id) + u"  ·  Click or Enter to rebind",
         keys.empty() ? u"Unbound" : keys});
  }
  return rows;
}

void KinBrowserController::ApplySettingToggle(const std::string& id) {
  if (id == "theme") {
    std::string name = KinTheme::CyclePreset();
    hud_->ShowToast(u"Theme: " + base::UTF8ToUTF16(name));
    if (empty_backdrop_) empty_backdrop_->SchedulePaint();
    browser_view_->SchedulePaint();
  } else if (id == "tab_layout") {
    tab_model_.ToggleTabLayout();
    ScheduleSessionSave();
  } else if (id == "adblock") {
    auto* svc = kin_adblock::KinAdblockService::GetInstance();
    svc->SetGlobalEnabled(!svc->GlobalEnabled());
  } else if (id == "search_engine") {
    search_engine_index_ = (search_engine_index_ + 1) % 4;
    struct Eng {
      const char* name;
      const char* url;
    };
    static constexpr Eng kEngines[] = {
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
  } else if (id == "more_settings") {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    OpenInternalPage("chrome://settings");
    return;
  } else if (id == "open_extensions") {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    OpenInternalPage("chrome://extensions");
    return;
  } else if (id == "open_chrome_history") {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    OpenInternalPage("chrome://history");
    return;
  } else if (id == "open_chrome_downloads") {
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    OpenInternalPage("chrome://downloads");
    return;
  } else if (id == "open_onboarding") {
    ExecuteCommand("onboarding.open");
    return;
  } else if (id == "open_keybinds_ui") {
    ExecuteCommand("keybinds.open");
    return;
  } else if (id == "open_history") {
    ExecuteCommand("history.open");
    return;
  } else if (id == "open_downloads") {
    ExecuteCommand("downloads.open");
    return;
  } else if (id.rfind("rebind:", 0) == 0) {
    capturing_rebind_command_ = id.substr(7);
    settings_overlay_->SetCapturingSettingId(id);
    return;
  } else if (id == "edit_keybinds") {
    base::LaunchProcess(
        std::vector<std::string>{"xdg-open", user_keybinds_path_.value()},
        base::LaunchOptions());
    hud_->ShowToast(u"Opened keybindings.json");
    mode_.DismissOverlay();
    SyncOverlayVisibility();
    return;
  }
  settings_overlay_->UpdateRows(BuildSettingsRows());
}

bool KinBrowserController::ShowContextMenu(
    content::RenderFrameHost& render_frame_host,
    const content::ContextMenuParams& params) {
  if (!attached_ || !context_menu_) return false;
  content::WebContents* wc =
      content::WebContents::FromRenderFrameHost(&render_frame_host);
  if (!wc) return false;

  std::vector<ContextMenuItem> items;
  auto add_sep = [&]() {
    if (!items.empty() && !items.back().is_separator) {
      items.push_back({u"", u"", false, true, {}});
    }
  };

  if (params.link_url.is_valid()) {
    std::string link = params.link_url.spec();
    items.push_back({u"Open Link in New Tab", u"", true, false,
                     [this, link]() { NavigateActiveOrNew(link, true); }});
    items.push_back({u"Copy Link Address", u"", true, false, [this, link]() {
                       ui::ScopedClipboardWriter scw(
                           ui::ClipboardBuffer::kCopyPaste);
                       scw.WriteText(base::UTF8ToUTF16(link));
                       hud_->ShowToast(u"Copied Link Address");
                     }});
    add_sep();
  }

  if (params.has_image_contents && params.src_url.is_valid()) {
    std::string img = params.src_url.spec();
    items.push_back({u"Open Image in New Tab", u"", true, false,
                     [this, img]() { NavigateActiveOrNew(img, true); }});
    items.push_back({u"Copy Image Address", u"", true, false, [this, img]() {
                       ui::ScopedClipboardWriter scw(
                           ui::ClipboardBuffer::kCopyPaste);
                       scw.WriteText(base::UTF8ToUTF16(img));
                       hud_->ShowToast(u"Copied Image Address");
                     }});
    add_sep();
  }

  if (!params.selection_text.empty()) {
    std::u16string sel(
        base::TrimWhitespace(params.selection_text, base::TRIM_ALL));
    if (!sel.empty()) {
      items.push_back({u"Copy", u"ctrl+c", true, false, [this]() {
                         if (auto* w = ActiveWebContents()) w->Copy();
                       }});
      std::u16string prev = sel.size() > 18 ? (sel.substr(0, 18) + u"…") : sel;
      items.push_back(
          {u"Search for \"" + prev + u"\"", u"", true, false, [this, sel]() {
             NavigateActiveOrNew(
                 "https://duckduckgo.com/?q=" +
                     base::EscapeQueryParamValue(base::UTF16ToUTF8(sel), true),
                 true);
           }});
      add_sep();
    }
  }

  if (params.is_editable) {
    items.push_back({u"Cut", u"ctrl+x", true, false, [this]() {
                       if (auto* w = ActiveWebContents()) w->Cut();
                     }});
    items.push_back({u"Paste", u"ctrl+v", true, false, [this]() {
                       if (auto* w = ActiveWebContents()) w->Paste();
                     }});
    items.push_back({u"Select All", u"ctrl+a", true, false, [this]() {
                       if (auto* w = ActiveWebContents()) w->SelectAll();
                     }});
    add_sep();
  }

  items.push_back({u"Back", u"H", wc->GetController().CanGoBack(), false,
                   [this]() { ExecuteCommand("nav.back"); }});
  items.push_back({u"Forward", u"L", wc->GetController().CanGoForward(), false,
                   [this]() { ExecuteCommand("nav.forward"); }});
  items.push_back({u"Reload", u"r", true, false,
                   [this]() { ExecuteCommand("nav.reload"); }});
  add_sep();
  items.push_back({u"Copy Page URL", u"y", true, false,
                   [this]() { ExecuteCommand("nav.yankUrl"); }});
  items.push_back({u"Toggle Ad Blocker", u"space a", true, false,
                   [this]() { ExecuteCommand("adblock.toggleSite"); }});
  add_sep();
  int px = params.x;
  int py = params.y;
  items.push_back({u"Inspect", u"", true, false, [this, px, py]() {
                     if (auto* w = ActiveWebContents()) {
                       DevToolsWindow::InspectElement(
                           w->GetPrimaryMainFrame(), px, py);
                     }
                   }});

  context_menu_->OpenAt(gfx::Point(params.x, params.y), std::move(items));
  BringOverlaysToFront();
  return true;
}

void KinBrowserController::SwitchToSpaceAnimated(size_t target_index,
                                                 int explicit_dir) {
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
    if (space_transition_ && space_transition_->IsWarping()) {
      space_transition_->Stop();
      if (const auto* nsp = tab_model_.ActiveSpace(); nsp && hud_) {
        hud_->ShowToast(u"Space: " + base::UTF8ToUTF16(nsp->name), 1600, false);
      }
    }
    return;
  }

  const int dir =
      (explicit_dir != 0) ? explicit_dir : ((target_index > cur_idx) ? +1 : -1);

  // If the `b` Tab Switcher modal is open, switch Spaces cleanly in-place
  // and animate the `b` modal horizontally toward the destination Space!
  if (mode_.overlay() == kin::OverlayKind::kTabList && tab_switcher_ &&
      tab_switcher_->GetVisible()) {
    if (!tab_model_.SwitchSpaceByIndex(target_index)) return;
    if (const auto* nsp = tab_model_.ActiveSpace(); nsp && hud_) {
      hud_->ShowToast(u"Space: " + base::UTF8ToUTF16(nsp->name), 1600, false);
    }
    if (IsActiveSpaceEmpty()) {
      UpdateEmptyState(/*open_palette_if_empty=*/false);
    } else {
      if (const auto* next_tab = tab_model_.ActiveTab()) {
        ActivateKinTab(next_tab->id);
      }
      UpdateEmptyState(/*open_palette_if_empty=*/false);
    }
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
    tab_switcher_->AnimateSpaceSlide(dir);
    BringOverlaysToFront();
    ScheduleSessionSave();
    return;
  }

  auto finish_switch = [this](size_t tgt, int anim_dir, SkBitmap from_bmp) {
    if (!tab_model_.SwitchSpaceByIndex(tgt)) return;
    if (const auto* nsp = tab_model_.ActiveSpace(); nsp && hud_) {
      hud_->ShowToast(u"Space: " + base::UTF8ToUTF16(nsp->name), 1600, false);
    }
    ScheduleSessionSave();

    if (IsActiveSpaceEmpty()) {
      if (space_transition_) space_transition_->Stop();
      UpdateEmptyState(/*open_palette_if_empty=*/true);
      return;
    }

    if (const auto* next_tab = tab_model_.ActiveTab()) {
      ActivateKinTab(next_tab->id);
    }
    UpdateEmptyState(/*open_palette_if_empty=*/false);
    if (mode_.overlay() == kin::OverlayKind::kCommandPalette) {
      mode_.DismissOverlay();
      SyncOverlayVisibility();
    }

    // Capture incoming Space snapshot for tack-sharp 150ms Quintic full-width slide
    if (auto* wc = ActiveWebContents()) {
      if (auto* rwhv = wc->GetRenderWidgetHostView()) {
        rwhv->CopyFromSurface(
            gfx::Rect(), browser_view_->size(), base::Milliseconds(250),
            base::BindOnce(
                [](base::WeakPtr<KinBrowserController> self, int d,
                   SkBitmap outgoing,
                   const content::CopyFromSurfaceResult& result) {
                  if (!self || !self->space_transition_) return;
                  if (result.has_value() && !result->bitmap.drawsNothing()) {
                    self->last_viewport_snapshot_ = result->bitmap;
                    self->space_transition_->Start(outgoing, result->bitmap, d);
                    self->BringOverlaysToFront();
                  } else {
                    self->space_transition_->Stop();
                  }
                },
                weak_factory_.GetWeakPtr(), anim_dir, std::move(from_bmp)));
        return;
      }
    }
    if (space_transition_) space_transition_->Stop();
  };

  // Capture outgoing Space frame first (unless already in Hyperdrive Warp)
  if (space_transition_ && !space_transition_->IsWarping()) {
    if (auto* wc = ActiveWebContents()) {
      if (auto* rwhv = wc->GetRenderWidgetHostView()) {
        rwhv->CopyFromSurface(
            gfx::Rect(), browser_view_->size(), base::Milliseconds(250),
            base::BindOnce(
                [](base::WeakPtr<KinBrowserController> self, size_t tgt,
                   int anim_dir,
                   const content::CopyFromSurfaceResult& result) {
                  if (!self) return;
                  SkBitmap from_bmp =
                      (result.has_value() && !result->bitmap.drawsNothing())
                          ? result->bitmap
                          : self->last_viewport_snapshot_;
                  if (!from_bmp.drawsNothing()) {
                    self->last_viewport_snapshot_ = from_bmp;
                  }
                  if (!self->tab_model_.SwitchSpaceByIndex(tgt)) return;
                  if (const auto* nsp = self->tab_model_.ActiveSpace();
                      nsp && self->hud_) {
                    self->hud_->ShowToast(
                        u"Space: " + base::UTF8ToUTF16(nsp->name), 1600, false);
                  }
                  self->ScheduleSessionSave();
                  if (self->IsActiveSpaceEmpty()) {
                    if (self->space_transition_) self->space_transition_->Stop();
                    self->UpdateEmptyState(/*open_palette_if_empty=*/true);
                    return;
                  }
                  if (const auto* next_tab = self->tab_model_.ActiveTab()) {
                    self->ActivateKinTab(next_tab->id);
                  }
                  self->UpdateEmptyState(/*open_palette_if_empty=*/false);
                  if (self->mode_.overlay() ==
                      kin::OverlayKind::kCommandPalette) {
                    self->mode_.DismissOverlay();
                    self->SyncOverlayVisibility();
                  }
                  if (auto* next_wc = self->ActiveWebContents()) {
                    if (auto* next_rwhv = next_wc->GetRenderWidgetHostView()) {
                      next_rwhv->CopyFromSurface(
                          gfx::Rect(), self->browser_view_->size(),
                          base::Milliseconds(250),
                          base::BindOnce(
                              [](base::WeakPtr<KinBrowserController> s, int d,
                                 SkBitmap outgoing,
                                 const content::CopyFromSurfaceResult& res) {
                                if (!s || !s->space_transition_) return;
                                if (res.has_value() &&
                                    !res->bitmap.drawsNothing()) {
                                  s->last_viewport_snapshot_ = res->bitmap;
                                  s->space_transition_->Start(
                                      outgoing, res->bitmap, d);
                                  s->BringOverlaysToFront();
                                } else {
                                  s->space_transition_->Stop();
                                }
                              },
                              self->weak_factory_.GetWeakPtr(), anim_dir,
                              std::move(from_bmp)));
                      return;
                    }
                  }
                  if (self->space_transition_) self->space_transition_->Stop();
                },
                weak_factory_.GetWeakPtr(), target_index, dir));
        return;
      }
    }
  }

  finish_switch(target_index, dir, last_viewport_snapshot_);
}

void KinBrowserController::LandSpaceWarp() {
  space_s_hold_start_ms_ = 0;
  if (!space_warp_active_) return;
  space_warp_active_ = false;
  SwitchToSpaceAnimated(space_warp_idx_, +1);
}

void KinBrowserController::StartLinkHints(bool open_new_tab) {
  auto* wc = ActiveWebContents();
  if (!wc) return;
  hints_active_ = true;
  hints_new_tab_ = open_new_tab;
  hints_buffer_.clear();
  hud_->ShowToast(open_new_tab ? u"Link Hints (New Tab) — type letters, Esc cancel"
                               : u"Link Hints — type letters, Esc cancel",
                  2400);
  constexpr char kJs[] = R"JS(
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
      return chars[Math.floor(i / chars.length) % chars.length] + chars[i % chars.length];
    };
    els.forEach((el, idx) => {
      const label = labelFor(idx);
      const r = el.getBoundingClientRect();
      const tag = document.createElement('div');
      tag.textContent = label.toUpperCase();
      tag.style.cssText = 'position:fixed;left:' + Math.max(2, r.left) + 'px;top:' + Math.max(2, r.top) +
        'px;background:#0d0f14;color:#f59e0b;border:1px solid rgba(245,158,11,0.85);' +
        'font:700 11px/1 monospace;padding:2px 5px;border-radius:4px;box-shadow:0 2px 8px rgba(0,0,0,0.55);';
      root.appendChild(tag);
      window.__kinHints.push({ label, el, tag });
    });
    document.documentElement.appendChild(root);
  })();
  )JS";
  RunInIsolatedWorld(wc, kJs);
}

void KinBrowserController::CancelLinkHints() {
  hints_active_ = false;
  hints_buffer_.clear();
  RunInIsolatedWorld(
      ActiveWebContents(),
      "var r=document.getElementById('__kin_hints_root'); if(r) r.remove(); window.__kinHints=[];");
}

void KinBrowserController::HandleLinkHintKey(ui::KeyboardCode vkey) {
  if (vkey == ui::VKEY_ESCAPE) {
    CancelLinkHints();
    return;
  }
  if (vkey == ui::VKEY_BACK && !hints_buffer_.empty()) {
    hints_buffer_.pop_back();
  } else if (vkey >= ui::VKEY_A && vkey <= ui::VKEY_Z) {
    hints_buffer_.push_back(static_cast<char>('a' + (vkey - ui::VKEY_A)));
  } else {
    return;
  }

  auto* wc = ActiveWebContents();
  if (!wc || !wc->GetPrimaryMainFrame()) return;
  std::string js =
      "(function(buf){"
      "  const list = window.__kinHints || [];"
      "  let matches = [];"
      "  for (const h of list) {"
      "    if (h.label.startsWith(buf)) { h.tag.style.display='block'; matches.push(h); }"
      "    else { h.tag.style.display='none'; }"
      "  }"
      "  if (matches.length === 0) return 'none';"
      "  if (matches.length === 1 && matches[0].label === buf) {"
      "    const el = matches[0].el;"
      "    const href = el.href || '';"
      "    const t = (el.tagName || '').toUpperCase();"
      "    const editable = (t === 'INPUT' || t === 'TEXTAREA' || el.isContentEditable);"
      "    if (!editable && !href) { el.focus(); el.click(); return 'clicked'; }"
      "    if (editable) { el.focus(); return 'editable'; }"
      "    return 'href:' + href;"
      "  }"
      "  return 'pending';"
      "})(" +
      JsQuote(hints_buffer_) + ");";
  wc->GetPrimaryMainFrame()->ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16(js),
      base::BindOnce(
          [](base::WeakPtr<KinBrowserController> self, base::Value val) {
            if (!self || !val.is_string()) return;
            const std::string& res = val.GetString();
            if (res == "none" || res == "clicked") {
              self->CancelLinkHints();
            } else if (res == "editable") {
              self->CancelLinkHints();
              self->mode_.EnterInput(false);
              if (self->hud_) self->hud_->SetMode(self->mode_.mode());
            } else if (res.rfind("href:", 0) == 0) {
              std::string href = res.substr(5);
              bool new_tab = self->hints_new_tab_;
              self->CancelLinkHints();
              self->NavigateActiveOrNew(href, new_tab);
            }
          },
          weak_factory_.GetWeakPtr()),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void KinBrowserController::ShowWhichKeyForPrefix(const std::string& prefix) {
  std::vector<std::pair<std::u16string, std::u16string>> hints;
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

    std::u16string next_key = base::UTF8ToUTF16(
        kin::FormatKeyStroke(b.chord.strokes[parsed_prefix->strokes.size()]));
    std::u16string title = base::UTF8ToUTF16(b.command);
    auto found = keymap_.SearchCommands(b.command);
    if (!found.empty() && found.front().command.id == b.command) {
      title = base::UTF8ToUTF16(found.front().command.title);
    }
    hints.emplace_back(std::move(next_key), std::move(title));
  }
  if (!hints.empty() && hud_) {
    hud_->ShowWhichKey(base::UTF8ToUTF16(prefix), hints);
  }
}

void KinBrowserController::ExecuteCommand(const std::string& cmd,
                                          const kin::JsonValue& args) {
  auto* wc = ActiveWebContents();

  if (cmd == "tabs.openList") {
    mode_.OpenOverlay(kin::OverlayKind::kTabList, false);
    SyncOverlayVisibility();
  } else if (cmd == "tabs.list.focusSearch") {
    mode_.SetOverlaySearch(true);
    SyncOverlayVisibility();
  } else if (cmd == "tabs.toggleLayout") {
    tab_model_.ToggleTabLayout();
    tab_switcher_->Refresh(tab_model_, tab_visuals_);
  } else if (cmd == "tabs.list.closeSelected") {
    if (uint64_t tid = tab_switcher_->SelectedTabId()) {
      CloseKinTab(tid);
      tab_switcher_->Refresh(tab_model_, tab_visuals_);
    }
  } else if (cmd == "tabs.list.toggleEssential") {
    if (uint64_t tid = tab_switcher_->SelectedTabId()) {
      tab_model_.ToggleTabEssential(tid);
      ScheduleSessionSave();
      tab_switcher_->Refresh(tab_model_, tab_visuals_);
    }
  } else if (cmd == "tabs.list.toggleGroup") {
    if (uint64_t tid = tab_switcher_->SelectedTabId()) {
      uint64_t cur_gid = 0;
      for (const auto& t : tab_model_.tabs()) {
        if (t.id == tid) { cur_gid = t.group_id; break; }
      }
      if (cur_gid != 0) {
        tab_model_.AssignTabToGroup(tid, 0);
        hud_->ShowToast(u"Removed tab from group");
      } else {
        auto groups = tab_model_.GroupsInActiveSpace();
        uint64_t gid = groups.empty()
                           ? tab_model_.CreateTabGroup("Group 1", "#7aa2f7")
                           : groups.front().id;
        tab_model_.AssignTabToGroup(tid, gid);
        hud_->ShowToast(u"Added tab to group");
      }
      ScheduleSessionSave();
      tab_switcher_->Refresh(tab_model_, tab_visuals_);
    }
  } else if (cmd == "tabs.new") {
    ExecuteCommand("palette.open");
    return;
  } else if (cmd == "tabs.closeCurrent") {
    if (const auto* active = tab_model_.ActiveTab()) {
      CloseKinTab(active->id);
    }
  } else if (cmd == "tabs.nextMRU" || cmd == "tabs.prevMRU") {
    int delta = (cmd == "tabs.nextMRU") ? +1 : -1;
    if (!ctrl_tab_active_) {
      auto mru = tab_model_.MruTabsInActiveSpace();
      if (mru.empty()) return;
      if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
      ctrl_tab_active_ = true;
      ctrl_tab_switcher_->ShowCycle(std::move(mru), tab_visuals_, delta);
      BringOverlaysToFront();
    } else {
      ctrl_tab_switcher_->Step(delta);
    }
  } else if (cmd == "palette.open") {
    std::u16string init;
    if (const auto* q = args.Get("initialQuery"); q && q->IsString()) {
      init = base::UTF8ToUTF16(q->AsString());
    }
    mode_.OpenOverlay(kin::OverlayKind::kCommandPalette, true);
    palette_->Open(init, /*edit_current_url_mode=*/false);
    SyncOverlayVisibility();
  } else if (cmd == "palette.editUrl") {
    std::u16string cur_url;
    if (!IsActiveSpaceEmpty() && wc) {
      std::string raw = wc->GetVisibleURL().spec();
      if (!IsEmptyTabUrl(raw)) cur_url = base::UTF8ToUTF16(raw);
    }
    mode_.OpenOverlay(kin::OverlayKind::kCommandPalette, true);
    palette_->Open(cur_url, /*edit_current_url_mode=*/!cur_url.empty());
    SyncOverlayVisibility();
  } else if (cmd == "hud.toggleUrlBar") {
    bool next = !hud_->IsPinnedUrlVisible();
    hud_->SetPinnedUrlVisible(next);
    if (wc) {
      std::string u = wc->GetVisibleURL().spec();
      hud_->UpdateCurrentUrl(base::UTF8ToUTF16(u),
                             u.rfind("https://", 0) == 0 ||
                                 u.rfind("chrome://", 0) == 0);
    }
  } else if (cmd == "keybinds.open") {
    mode_.OpenOverlay(kin::OverlayKind::kKeybinds, true);
    SyncOverlayVisibility();
  } else if (cmd == "settings.open") {
    mode_.OpenOverlay(kin::OverlayKind::kSettings, false);
    SyncOverlayVisibility();
  } else if (cmd == "settings.more") {
    OpenInternalPage("chrome://settings");
  } else if (cmd == "extensions.open") {
    OpenInternalPage("chrome://extensions");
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
        mode_.DismissOverlay();
        if (mode_.overlay() != kin::OverlayKind::kNone) mode_.DismissOverlay();
        SyncOverlayVisibility();
        ActivateKinTab(tid);
      }
    } else if (mode_.overlay() == kin::OverlayKind::kCommandPalette) {
      if (const auto* sel = palette_->SelectedResult()) {
        kin::PaletteResult copy = *sel;
        bool open_new = !palette_->IsEditUrlMode();
        mode_.DismissOverlay();
        ExecutePaletteResult(copy, open_new);
        SyncOverlayVisibility();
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
    RunInIsolatedWorld(wc, "if (document.activeElement) document.activeElement.blur();");
  } else if (cmd == "mode.togglePassthrough") {
    mode_.TogglePassthrough();
    hud_->SetMode(mode_.mode());
    hud_->ShowToast(mode_.mode() == kin::InputMode::kPassthrough
                        ? u"Passthrough Mode On  ·  Shift+Esc to exit"
                        : u"Normal Mode");
  } else if (cmd == "nav.back") {
    if (wc && wc->GetController().CanGoBack()) wc->GetController().GoBack();
  } else if (cmd == "nav.forward") {
    if (wc && wc->GetController().CanGoForward()) wc->GetController().GoForward();
  } else if (cmd == "nav.reload") {
    if (wc) wc->GetController().Reload(content::ReloadType::NORMAL, true);
  } else if (cmd == "nav.yankUrl") {
    if (wc) {
      std::string u = wc->GetVisibleURL().spec();
      ui::ScopedClipboardWriter scw(ui::ClipboardBuffer::kCopyPaste);
      scw.WriteText(base::UTF8ToUTF16(u));
      hud_->ShowToast(u"Copied Current URL");
    }
  } else if (cmd == "page.scrollDown") {
    held_scroll_dir_ = +1;
    RunInIsolatedWorld(wc, "if (window.__kinScroll) window.__kinScroll.holdStart(1);");
  } else if (cmd == "page.scrollUp") {
    held_scroll_dir_ = -1;
    RunInIsolatedWorld(wc, "if (window.__kinScroll) window.__kinScroll.holdStart(-1);");
  } else if (cmd == "page.halfPageDown") {
    held_scroll_dir_ = 0;
    RunInIsolatedWorld(wc, "if (window.__kinScroll) window.__kinScroll.springBy(window.innerHeight * 0.5);");
  } else if (cmd == "page.halfPageUp") {
    held_scroll_dir_ = 0;
    RunInIsolatedWorld(wc, "if (window.__kinScroll) window.__kinScroll.springBy(-window.innerHeight * 0.5);");
  } else if (cmd == "page.scrollTop") {
    held_scroll_dir_ = 0;
    RunInIsolatedWorld(wc, "if (window.__kinScroll) window.__kinScroll.springTo('top');");
  } else if (cmd == "page.scrollBottom") {
    held_scroll_dir_ = 0;
    RunInIsolatedWorld(wc, "if (window.__kinScroll) window.__kinScroll.springTo('bottom');");
  } else if (cmd == "hints.follow") {
    StartLinkHints(false);
  } else if (cmd == "hints.followNewTab") {
    StartLinkHints(true);
  } else if (cmd == "adblock.toggleSite") {
    if (wc) {
      std::string host(wc->GetVisibleURL().host());
      bool enabled =
          kin_adblock::KinAdblockService::GetInstance()->ToggleSite(host);
      hud_->ShowToast(u"Ad Blocker " + std::u16string(enabled ? u"On" : u"Off") +
                      u" — " + base::UTF8ToUTF16(host));
      wc->GetController().Reload(content::ReloadType::NORMAL, true);
    }
  }
  ScheduleSessionSave();
}

// static
uint64_t KinBrowserController::NowMs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch())
          .count());
}

// static
kin::KeyEvent KinBrowserController::TranslateWebKeyEvent(
    const input::NativeWebKeyboardEvent& event,
    uint64_t ts) {
  kin::KeyEvent ev;
  ev.timestamp_ms = ts;
  if (event.GetType() == blink::WebInputEvent::Type::kRawKeyDown ||
      event.GetType() == blink::WebInputEvent::Type::kKeyDown) {
    ev.type = kin::KeyEventType::kRawKeyDown;
  } else if (event.GetType() == blink::WebInputEvent::Type::kChar) {
    ev.type = kin::KeyEventType::kChar;
  } else {
    ev.type = kin::KeyEventType::kKeyUp;
  }
  ev.is_repeat =
      (event.GetModifiers() & blink::WebInputEvent::kIsAutoRepeat) != 0;
  ev.physical_code = "VK_" + std::to_string(event.windows_key_code);

  uint8_t mods = kin::kModNone;
  if (event.GetModifiers() & blink::WebInputEvent::kControlKey) mods |= kin::kModCtrl;
  if (event.GetModifiers() & blink::WebInputEvent::kAltKey) mods |= kin::kModAlt;
  if (event.GetModifiers() & blink::WebInputEvent::kShiftKey) mods |= kin::kModShift;
  if (event.GetModifiers() & blink::WebInputEvent::kMetaKey) mods |= kin::kModMeta;

  bool shift = (mods & kin::kModShift) != 0;
  ev.stroke.key =
      KeyFromVKey(static_cast<ui::KeyboardCode>(event.windows_key_code), shift);
  if (ev.stroke.key == "?") mods &= ~kin::kModShift;
  ev.stroke.modifiers = mods;
  return ev;
}

// static
kin::KeyEvent KinBrowserController::TranslateUiKeyEvent(
    const ui::KeyEvent& event,
    uint64_t ts) {
  kin::KeyEvent ev;
  ev.timestamp_ms = ts;
  ev.type = (event.type() == ui::EventType::kKeyPressed)
                ? kin::KeyEventType::kRawKeyDown
                : kin::KeyEventType::kKeyUp;
  ev.is_repeat = event.is_repeat();
  ev.physical_code = "VK_" + std::to_string(event.key_code());

  uint8_t mods = kin::kModNone;
  if (event.IsControlDown()) mods |= kin::kModCtrl;
  if (event.IsAltDown()) mods |= kin::kModAlt;
  if (event.IsShiftDown()) mods |= kin::kModShift;
  if (event.IsCommandDown()) mods |= kin::kModMeta;

  ev.stroke.key = KeyFromVKey(event.key_code(), event.IsShiftDown());
  if (ev.stroke.key == "?") mods &= ~kin::kModShift;
  ev.stroke.modifiers = mods;
  return ev;
}

bool KinBrowserController::HandleKeyCore(const kin::KeyEvent& kev,
                                         ui::KeyboardCode vkey,
                                         bool is_press,
                                         bool is_repeat,
                                         bool ctrl,
                                         bool alt,
                                         bool shift,
                                         bool meta) {
  const bool no_mods = !ctrl && !alt && !shift && !meta;

  // Intercept Ctrl+W / Cmd+W so closing the last tab never closes the window
  // via Chromium's native IDC_CLOSE_TAB accelerator; instead routes through
  // Kin's CloseKinTab() -> themed empty canvas + `t` Command Bar.
  if (is_press && !is_repeat && (ctrl || meta) && !alt && !shift &&
      vkey == ui::VKEY_W) {
    if (!IsActiveSpaceEmpty()) {
      ExecuteCommand("tabs.closeCurrent");
    }
    return true;
  }

  // Commit Ctrl+Tab switcher immediately when Ctrl is released
  if (ctrl_tab_active_) {
    if (!is_press && (vkey == ui::VKEY_CONTROL || vkey == ui::VKEY_LCONTROL ||
                      vkey == ui::VKEY_RCONTROL)) {
      ctrl_tab_active_ = false;
      ctrl_tab_switcher_->SetVisible(false);
      if (uint64_t tid = ctrl_tab_switcher_->SelectedTabId()) {
        if (const auto* cur = tab_model_.ActiveTab()) CaptureTabThumbnail(cur->id);
        ActivateKinTab(tid);
      }
      return true;
    }
    if (is_press && vkey == ui::VKEY_ESCAPE) {
      ctrl_tab_active_ = false;
      RestoreFocusToWebContentsNoTabReason();
      ctrl_tab_switcher_->SetVisible(false);
      return true;
    }
  }

  if (IsModifierOnlyVKey(vkey)) return false;

  // Interactive shortcut rebinding inside Settings -> Keybindings
  if (!capturing_rebind_command_.empty() &&
      mode_.overlay() == kin::OverlayKind::kSettings) {
    if (is_press) {
      if (vkey == ui::VKEY_ESCAPE) {
        capturing_rebind_command_.clear();
        settings_overlay_->SetCapturingSettingId({});
        return true;
      }
      if (!kev.stroke.key.empty()) {
        std::string cmd = capturing_rebind_command_;
        capturing_rebind_command_.clear();
        settings_overlay_->SetCapturingSettingId({});
        std::string chord_str = kin::FormatKeyStroke(kev.stroke);
        SaveUserKeybindOverride(cmd, chord_str);
        settings_overlay_->UpdateRows(BuildSettingsRows());
        hud_->ShowToast(u"Rebound " + base::UTF8ToUTF16(cmd) + u"  →  " +
                        base::UTF8ToUTF16(chord_str));
      }
    }
    return true;
  }

  // Space + s Slide & 0.5s Hold-Warp Hyperdrive
  // Also works inside `b` Tab Switcher when search/create-space inputs aren't focused!
  const bool space_switch_allowed =
      mode_.mode() == kin::InputMode::kNormal &&
      (mode_.overlay() == kin::OverlayKind::kNone ||
       (mode_.overlay() == kin::OverlayKind::kTabList &&
        !mode_.overlay_search() &&
        (!tab_switcher_ || !tab_switcher_->IsCreatingSpace())));
  if (space_switch_allowed) {
    if (vkey == ui::VKEY_SPACE && no_mods) {
      if (is_press) {
        if (is_repeat && space_held_) return true;
        space_held_ = true;
      } else if (!is_repeat) {
        space_held_ = false;
        LandSpaceWarp();
      }
    } else if (space_held_ && vkey == ui::VKEY_S && no_mods) {
      if (is_press) {
        which_key_timer_.Stop();
        hud_->HideWhichKey();
        keymap_.ClearPendingChord();
        const auto& spaces = tab_model_.spaces();
        if (spaces.size() <= 1) return true;
        const uint64_t now = NowMs();
        if (!is_repeat) {
          space_s_hold_start_ms_ = now;
          ExecuteCommand("spaces.openSwitcher");
          return true;
        }
        if (space_s_hold_start_ms_ == 0 || (now - space_s_hold_start_ms_) < 500) {
          return true;
        }
        // Inside `b` Tab Switcher, calm-step Spaces with modal glide instead of full-screen Warp
        if (mode_.overlay() == kin::OverlayKind::kTabList) {
          if (now - space_warp_last_step_ms_ >= 220) {
            space_warp_last_step_ms_ = now;
            ExecuteCommand("spaces.openSwitcher");
          }
          return true;
        }
        if (!space_warp_active_) {
          space_warp_active_ = true;
          space_warp_last_step_ms_ = now;
          space_warp_idx_ = 0;
          const auto* cur_sp = tab_model_.ActiveSpace();
          for (size_t i = 0; i < spaces.size(); ++i) {
            if (cur_sp && spaces[i].id == cur_sp->id) {
              space_warp_idx_ = i;
              break;
            }
          }
          space_transition_->StartWarp(last_viewport_snapshot_);
          BringOverlaysToFront();
        }
        if (now - space_warp_last_step_ms_ >= 180) {
          space_warp_last_step_ms_ = now;
          space_warp_idx_ = (space_warp_idx_ + 1) % spaces.size();
          hud_->ShowToast(
              u"Space: " + base::UTF8ToUTF16(spaces[space_warp_idx_].name),
              1200, false);
        }
        return true;
      } else if (!is_repeat) {
        LandSpaceWarp();
        return true;
      }
    }
  } else if (!is_press && !is_repeat &&
             (vkey == ui::VKEY_SPACE || vkey == ui::VKEY_S)) {
    if (vkey == ui::VKEY_SPACE) space_held_ = false;
    LandSpaceWarp();
  }

  // Decouple physical j/k hold from OS key-repeat bursts
  if (mode_.overlay() == kin::OverlayKind::kNone &&
      mode_.mode() == kin::InputMode::kNormal && no_mods &&
      (vkey == ui::VKEY_J || vkey == ui::VKEY_K)) {
    int dir = (vkey == ui::VKEY_J) ? +1 : -1;
    if (is_press && is_repeat && held_scroll_dir_ == dir) {
      return true;
    }
    if (!is_press && !is_repeat && held_scroll_dir_ == dir) {
      held_scroll_dir_ = 0;
      RunInIsolatedWorld(
          ActiveWebContents(),
          std::string("if (window.__kinScroll) window.__kinScroll.holdStop(") +
              std::to_string(dir) + ");");
      return true;
    }
  }

  if (hints_active_ && is_press) {
    HandleLinkHintKey(vkey);
    return true;
  }

  // Custom frosted right-click menu keyboard navigation
  if (context_menu_ && context_menu_->GetVisible() && is_press) {
    if (vkey == ui::VKEY_ESCAPE) {
      RestoreFocusToWebContentsNoTabReason();
      context_menu_->SetVisible(false);
      return true;
    }
    if (vkey == ui::VKEY_DOWN || vkey == ui::VKEY_J) {
      context_menu_->MoveSelection(+1);
      return true;
    }
    if (vkey == ui::VKEY_UP || vkey == ui::VKEY_K) {
      context_menu_->MoveSelection(-1);
      return true;
    }
    if (vkey == ui::VKEY_RETURN) {
      context_menu_->TriggerSelected();
      return true;
    }
  }

  // Settings category switching with h/l or Left/Right (when not typing in search)
  if (is_press && mode_.overlay() == kin::OverlayKind::kSettings &&
      !settings_overlay_->IsSearchFocused()) {
    if (vkey == ui::VKEY_H || vkey == ui::VKEY_LEFT) {
      settings_overlay_->SwitchCategory(-1);
      return true;
    }
    if (vkey == ui::VKEY_L || vkey == ui::VKEY_RIGHT) {
      settings_overlay_->SwitchCategory(+1);
      return true;
    }
  }

  // Let TextfieldController handle typing when overlay search input is focused
  if (mode_.overlay() == kin::OverlayKind::kSettings &&
      settings_overlay_->IsSearchFocused()) {
    return false;
  }
  if (tab_switcher_ && tab_switcher_->GetVisible() &&
      tab_switcher_->IsCreatingSpace()) {
    return false;
  }

  if (kev.stroke.key.empty()) return false;

  kin::EvalContext ctx;
  if (auto* wc = ActiveWebContents()) {
    std::string u = wc->GetVisibleURL().spec();
    ctx.SetString("url", u);
    ctx.SetString("domain", kin::AdblockEngine::ExtractHost(u));
  }

  auto res = keymap_.HandleEvent(kev, mode_, ctx);
  switch (res.action) {
    case kin::DispatchAction::kExecuteCommand:
      which_key_timer_.Stop();
      hud_->HideWhichKey();
      ExecuteCommand(res.command, res.args);
      return true;
    case kin::DispatchAction::kPendingChord:
      pending_which_key_prefix_ = res.pending_chord;
      which_key_timer_.Start(
          FROM_HERE, base::Milliseconds(220),
          base::BindOnce(&KinBrowserController::ShowWhichKeyForPrefix,
                         weak_factory_.GetWeakPtr(),
                         pending_which_key_prefix_));
      return true;
    case kin::DispatchAction::kConsume:
      return true;
    case kin::DispatchAction::kRouteToOverlayInput:
    case kin::DispatchAction::kForwardToPage:
      return false;
  }
  return false;
}

content::KeyboardEventProcessingResult
KinBrowserController::PreHandleKeyboardEvent(
    const input::NativeWebKeyboardEvent& event) {
  if (!attached_) return content::KeyboardEventProcessingResult::NOT_HANDLED;

  const auto type = event.GetType();
  if (type != blink::WebInputEvent::Type::kRawKeyDown &&
      type != blink::WebInputEvent::Type::kKeyUp &&
      type != blink::WebInputEvent::Type::kChar) {
    return content::KeyboardEventProcessingResult::NOT_HANDLED;
  }

  if (mode_.overlay() == kin::OverlayKind::kCommandPalette && palette_ &&
      palette_->GetVisible() && !palette_->Input()->HasFocus()) {
    palette_->Input()->RequestFocus();
  }

  kin::KeyEvent kev = TranslateWebKeyEvent(event, NowMs());
  if (type == blink::WebInputEvent::Type::kChar) {
    if (mode_.ShouldSuppressFollowup(kev)) {
      return content::KeyboardEventProcessingResult::HANDLED;
    }
    return content::KeyboardEventProcessingResult::NOT_HANDLED;
  }

  const bool is_press = (type == blink::WebInputEvent::Type::kRawKeyDown);
  const bool ctrl =
      (event.GetModifiers() & blink::WebInputEvent::kControlKey) != 0;
  const bool alt = (event.GetModifiers() & blink::WebInputEvent::kAltKey) != 0;
  const bool shift =
      (event.GetModifiers() & blink::WebInputEvent::kShiftKey) != 0;
  const bool meta = (event.GetModifiers() & blink::WebInputEvent::kMetaKey) != 0;

  if (HandleKeyCore(kev, static_cast<ui::KeyboardCode>(event.windows_key_code),
                    is_press, kev.is_repeat, ctrl, alt, shift, meta)) {
    return content::KeyboardEventProcessingResult::HANDLED;
  }
  return content::KeyboardEventProcessingResult::NOT_HANDLED;
}

void KinBrowserController::OnKeyEvent(ui::KeyEvent* event) {
  if (!attached_ || !event) return;
  if (event->type() != ui::EventType::kKeyPressed &&
      event->type() != ui::EventType::kKeyReleased) {
    return;
  }
  // When no overlay is open and not holding Ctrl+Tab / context menu / hints /
  // j-k hold / Space warp, let BrowserView::PreHandleKeyboardEvent handle web
  // content keys directly so we never double-dispatch a keystroke.
  const bool overlay_or_modal =
      mode_.overlay() != kin::OverlayKind::kNone || ctrl_tab_active_ ||
      (context_menu_ && context_menu_->GetVisible()) || hints_active_;
  const bool release_cleanup =
      event->type() == ui::EventType::kKeyReleased &&
      (held_scroll_dir_ != 0 || space_held_ || space_warp_active_);

  bool web_contents_focused = false;
  if (auto* wc = ActiveWebContents()) {
    if (auto* rwhv = wc->GetRenderWidgetHostView()) {
      web_contents_focused = rwhv->HasFocus();
    }
  }
  // Only defer to PreHandleKeyboardEvent when the web page actually holds
  // focus; otherwise handle keys here so shortcuts work even on blank/startup.
  if (!overlay_or_modal && !release_cleanup && web_contents_focused) return;

  // If the Command Bar is visible but lost focus (e.g. startup focus steal),
  // immediately reclaim focus so typing works right away.
  if (event->type() == ui::EventType::kKeyPressed &&
      mode_.overlay() == kin::OverlayKind::kCommandPalette && palette_ &&
      palette_->GetVisible() && !palette_->Input()->HasFocus()) {
    palette_->Input()->RequestFocus();
  }

  kin::KeyEvent kev = TranslateUiKeyEvent(*event, NowMs());
  if (HandleKeyCore(kev, event->key_code(),
                    event->type() == ui::EventType::kKeyPressed,
                    event->is_repeat(), event->IsControlDown(),
                    event->IsAltDown(), event->IsShiftDown(),
                    event->IsCommandDown())) {
    event->StopPropagation();
    event->SetHandled();
  }
}

void KinBrowserController::OnMouseEvent(ui::MouseEvent* event) {
  if (!attached_ || !event) return;
  if (mode_.overlay() != kin::OverlayKind::kNone || ctrl_tab_active_ ||
      (context_menu_ && context_menu_->GetVisible())) {
    return;
  }

  // 2.6x discrete mouse-wheel critically-damped spring impulse
  if (event->type() == ui::EventType::kMousewheel) {
    auto* we = event->AsMouseWheelEvent();
    if (we && we->y_offset() != 0 && !we->IsControlDown() &&
        !we->IsShiftDown() && !we->IsAltDown()) {
      const double px = -static_cast<double>(we->y_offset()) * 2.6;
      char buf[160];
      std::snprintf(buf, sizeof(buf),
                    "if (window.__kinScroll) window.__kinScroll.wheelImpulse(%.1f, %d, %d);",
                    px, we->location().x(), we->location().y());
      RunInIsolatedWorld(ActiveWebContents(), buf);
      event->StopPropagation();
      event->SetHandled();
    }
    return;
  }

  // Sync Normal <-> Input mode on web page mouse click
  if (event->type() == ui::EventType::kMouseReleased) {
    uint64_t ts = NowMs();
    mode_.OnUserPointerGesture(ts);
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&KinBrowserController::CheckPageEditableFocus,
                       weak_factory_.GetWeakPtr(), ts + 40),
        base::Milliseconds(40));
  }
}

}  // namespace kin_ui
