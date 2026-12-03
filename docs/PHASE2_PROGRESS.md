# Kin Browser — Phase 2 Chromium Fork Progress

**Branch:** `phase2-chromium-fork`
**Chromium Base:** `161.0.8198.0` (`6476afc67543284f8811a571a95a57a7a8f1f773`)
**Build Host:** Intel Core i5-12600K (10C/16T) · 31 GiB RAM · Omarchy Linux (Hyprland / Wayland 160 Hz, 1.6× HiDPI)
**Status:** **Milestones 1–4 COMPLETE**

---

## Milestone Summary

### Milestone 1 — Chromium Source Sync, Build & `core/` Integration (`DONE`)
- Installed `depot_tools` in `~/depot_tools` and synced Chromium `161.0.8198.0` into `~/chromium/src` (`250/250` gclient repos, `115/115` hooks).
- Audited and updated `core/` (`core/src/jsonc.cpp`, `core/src/when_expr.cpp`, `core/BUILD.gn`) to compile cleanly with `-fno-exceptions -fno-rtti` under Chromium Clang 24 + hardened libc++ + `//third_party/sqlite`.
- Added `tools/sync_kin_to_chromium.sh` to mirror `core/`, `tests/`, `tools/kin_adblock_bench.cpp`, and `chromium/kin_src/` into `~/chromium/src/kin/`.
- Verified `make test` (`139 passed, 0 failed`) and `out/Kin/kin_tests` (`139 passed, 0 failed`).

### Milestone 2 — De-Googling, Skinless Edge-to-Edge Frame & Native Adblock (`DONE`)
- **De-Google & Zero Telemetry** (`chromium/patches/001-degoogle-defaults.patch`):
  - DuckDuckGo default fallback search engine (`components/search_engines/template_url_prepopulate_data.cc`).
  - Suppressed Chrome first-run flow (`chrome/browser/first_run/first_run.cc`).
  - Hard-disabled metrics reporting (`chrome/browser/metrics/chrome_metrics_service_accessor.cc`).
  - Stripped `CreateGoogleURLLoaderThrottle` and `MaybeCreateSafeBrowsingURLLoaderThrottle` in `chrome/browser/chrome_content_browser_client.cc`.
- **Zero Persistent Chrome** (`chromium/patches/002-skinless-browser-view.patch`, `003-context-menu-hook.patch`):
  - Added `BrowserView::IsKinSkinlessMode()` hiding `TabStrip`, `ToolbarView`, `BookmarkBarView`, window title/icon/caption buttons, and 3px Linux top frame inset so web content fills 100% of the viewport edge-to-edge.
  - Routed page context menus from `ChromeWebContentsViewDelegateViews::ShowContextMenu` into Kin's frosted Skia context menu.
- **Native C++ Adblock** (`chromium/patches/004-native-adblock-throttle.patch`, `chromium/kin_src/adblock/`):
  - `KinAdblockService`: thread-safe browser-process singleton with mtime-checked binary cache (`~/.cache/kin/filters.bin`, `30.31 ms` median load for `113,595` network block rules, `1,610` exceptions, `24,288` cosmetic rules).
  - `KinAdblockURLLoaderThrottle` (wired in `CreateURLLoaderThrottles()`) + `KinAdblockURLLoaderFactoryProxy` (wired in `WillCreateURLLoaderFactory()` for `kDocumentSubResource`), cancelling ad/tracker requests with `net::ERR_BLOCKED_BY_CLIENT` before touching the network stack with zero per-renderer memory duplication.
  - Cosmetic CSS injection via isolated world on document ready.

### Milestone 3 — Modal Keyboard Engine, Kin Views Component Library & Overlays (`DONE`)
- **Unified Kin Views Component Library** (`chromium/kin_src/ui/kin_theme.h/.cc`):
  - Theme presets (`Dark`, `Slate`, `Graphite`), outline-first buttons (`kPrimary`, `kSecondary`, `kOutline`, `kGhost`, `kDanger`), consistent icon tokens (`icon_xs=12`, `icon_sm=14`, `icon_md=16`, `icon_lg=20`), 0.5px-inset antialiased HiDPI strokes, dual-stage GPU Gaussian shadow + micro-grain + specular glass rim, and live `ui::Layer::SetBackgroundBlur` attached via `views::LayerRegion::kBelow` so only the web viewport behind each modal is blurred.
- **Complete Modal Overlays & Navigation** (`kin_overlays.h/.cc`, `kin_daily_overlays.h/.cc`, `kin_browser_controller.h/.cc`):
  - `PreHandleKeyboardEvent()` + pre-target `ui::EventHandler` wired directly into `BrowserView`, with live `base::FilePathWatcher` on `~/.config/kin/keybindings.json`.
  - Exact input modes: `i` enters Input mode + focuses first visible text input; `a` enters Input mode preserving focus; `Esc` exits Input mode; `Shift+Esc` toggles Passthrough.
  - `b` Tab Switcher (Space header + `Clear`, search + squared outline `+` button, Essentials grid above regular tabs, drag-to-reorder / drag-to-Essentials, bottom-right `+` inline `"New space name…"` input, sticky viewport scrolling).
  - `t` / `l` Command Bar (Chromium `HistoryService` + bookmarks + optional DuckDuckGo autocomplete, no `"Switch to Tab"`, no `kin://start` / `space n`).
  - `Ctrl+Tab` horizontal live-thumbnail MRU switcher (`CopyFromSurface`) capped to **5 most recent tabs** + `+ New tab` card.
  - `?` / `space k` Categorized Shortcuts modal (`~/.config/kin/keybindings.json` header, live search, sticky viewport scrolling).
  - `Ctrl+,` / `space ,` Arc-style Settings overlay (strictly neutral copy, zero blocked-ad counters, searchable Keybindings tab with click/Enter rebinding and dynamic `"Move to <Name> Space"` shortcuts, plus `"More Settings"` -> `chrome://settings`, `chrome://extensions`, `chrome://history`, `chrome://downloads`).
  - `u` full URL pill + aligned top-right toast, custom frosted right-click context menu, 3-regime smooth scrolling (`j`/`k` hold, viscous brake, critically-damped spring jumps, `2.6×` discrete wheel impulse), Flash + `0.5s` Hold-Warp Space transitions, and non-`TabFocusReason` focus restoration on overlay dismissal.

### Milestone 4 — Release Build, Automated Tests, Visual Audit & Benchmarks (`DONE`)
- Built standalone release binary `~/chromium/src/out/Kin/chrome` (`538 MB`, `Chromium 161.0.8198.0`), plus `out/Kin/kin_tests`, `out/Kin/kin_integration_tests`, and `out/Kin/kin_adblock_bench`.
- Staged runtime assets (`out/Kin/kin_filter_lists`, `out/Kin/kin_default_keybindings.jsonc`).
- **All test suites passing:**
  - `make test`: **139 passed, 0 failed**
  - `out/Kin/kin_tests` (Chromium Clang 24 + hardened libc++): **139 passed, 0 failed**
  - `out/Kin/kin_integration_tests` (native `KinAdblockURLLoaderThrottle` + default keybindings + modal engine + `TabSpaceModel` JSON roundtrip): **62 passed, 0 failed**
- **Visual Verification & Polish Audit (10 Wayland HiDPI screenshots inspected):**
  1. Edge-to-edge web page (zero persistent chrome, zero infobar, zero startup toast).
  2. `b` Tab Switcher (crisp outline `+` buttons, Essentials drop zone, Space footer).
  3. `t` Command Bar (History results, zero "Switch to Tab").
  4. `?` Categorized Shortcuts (`All Shortcuts (44)`, `~/.config/kin/keybindings.json`).
  5. `Ctrl+,` Settings General (Arc-style split, neutral copy, `chrome://settings ->`).
  6. `Ctrl+,` Settings Keybindings (searchable, `"Move to Default Space"` bindable row).
  7. `u` URL pill + top-right `✓ Copied Current URL` toast.
  8. `Ctrl+Tab` 5-tab live-thumbnail MRU switcher + `+ New tab` card.
  9. Right-click frosted context menu (`Back`, `Forward`, `Reload`, `Copy Page URL`, `Toggle Ad Blocker`, `Inspect`).
  10. Native `chrome://settings` & de-Googled DuckDuckGo default search page.
- **Bugs caught and fixed during visual & integration audits:**
  - Fixed child `backdrop_` layer sitting on top of overlay `OnPaint()` layers (blurring overlay text) by moving the backdrop blur layer to `views::LayerRegion::kBelow` via `AddLayerToRegion()`.
  - Fixed spurious `"Reloaded keybindings.json"` toast on startup caused by `session.json` writes triggering `FilePathWatcher` on `~/.config/kin/`.
  - Fixed `KinAdblockURLLoaderThrottle` & `KinAdblockURLLoaderFactoryProxy` resource-type classification to fall back to `network::mojom::RequestDestination` when `resource_type == 0` (ensuring `fetch()` and subresource requests are never misclassified as `kDocument`).
  - Polished `Keybinds` header path to display `~/.config/kin/keybindings.json` and `Ctrl+Tab` New Tab card footer icon from globe to `+`.
- **Benchmarks recorded in `docs/BENCHMARKS.md`:**
  - Live adblock verified `BLOCKED` on `pagead2.googlesyndication.com`.
  - `160.0 Hz` smooth scroll pacing (`6.25 ms` mean, `6.3 ms` p50/p95, `6.4 ms` p99, `0%` frame drops across `361` frames).
  - Adblock binary cache load `30.31 ms` median, `1.78 µs` p50 lookup across `113,595` network rules.
  - Per-tab PSS scaling `+11.70 MB/tab` (`22` processes at 10 tabs) vs stock Chromium `+12.21 MB/tab` (`24` processes).
  - Speedometer 3.0: `25.1 ± 1.3` (non-official `out/Kin/chrome`) vs `37.0 ± 1.9` (Arch official PGO+ThinLTO stock Chromium).

---

## Exported Patch Set (`chromium/patches/`)

Only **12 upstream Chromium files** are modified (`+125 / -16` lines total):
- `chromium/patches/001-degoogle-defaults.patch`
- `chromium/patches/002-skinless-browser-view.patch`
- `chromium/patches/003-context-menu-hook.patch`
- `chromium/patches/004-native-adblock-throttle.patch`
