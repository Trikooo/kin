# Kin Browser — Phase 2 Chromium Fork Overnight Handoff

> **Target Machine**: Intel i5-12600K (10C/16T), 32 GiB RAM, 1 TB NVMe, Omarchy (Arch Linux / Hyprland / Wayland)
> **Repository**: `https://github.com/Trikooo/kin.git` (`master`)
> **Baseline**: Phase 1 (`core/` + `preview/`) is complete with **139/139 unit tests passing** (`make test`).

---

## 1. Current Architecture & What Already Exists

Kin is built in two strictly separated layers so Phase 1 logic drops straight into Chromium's `BUILD.gn`:

- **`core/` (`libkin_core.a`, C++20 + `sqlite3`, zero Chromium/Qt deps)** — ready to link via `core/BUILD.gn`:
  - `key_event.h/.cpp`, `when_expr.h/.cpp`, `jsonc.h/.cpp`: VSCode-style JSONC keybinding parser & evaluator.
  - `mode_controller.h/.cpp`, `keymap_engine.h/.cpp`: Neovim-inspired modal engine (`normal` / `input` / `passthrough`), orphan-char suppression, IME guard, anti-autofocus guard, chord timeout + `which-key`.
  - `tab_space_model.h/.cpp`: Spaces, MRU tab order, Essentials, Tab Groups, command bar palette query (History + Bookmarks, **no** "Switch to Tab"), JSON session serialization.
  - `adblock_engine.h/.cpp`: Native C++ adblock engine (113,595 network + 24,288 cosmetic rules, binary cache `~/.cache/kin/filters.bin`).
  - `browser_data.h/.cpp`, `browser_importer.h/.cpp`: Persistent History, Bookmarks, Downloads, Extensions inventory, and real `sqlite3` importer for Chrome, Chromium, Brave, Vivaldi, Zen, and Firefox.
- **`preview/` (`build/kin_preview`, Qt6 WebEngine)** — our visual/UX reference implementation:
  - `theme.h/.cpp`: Centralized design tokens, vibrancy backdrop blur, unified component library (`DrawKinButton` with `kPrimary`, `kSecondary`, `kOutline`, `kGhost`, `kDanger`; `DrawKinInputShell`; global icon sizes `icon_xs=12`, `icon_sm=14`, `icon_md=16`, `icon_lg=20`; `CreateHorizontalMotionBlur`).
  - `overlays.h/.cpp` & `daily_overlays.h/.cpp`: Exact reference UX for `b` Tab Switcher, `Ctrl+Tab` (capped to 5 tabs), `t`/`l` Command Bar, `?` Categorized Shortcuts, `Ctrl+,` Settings + searchable Keybindings rebinding, `u` full URL pill, Ardia-style 4px luminous loading bar, custom frosted right-click menu, and Flash + Hold-Warp Space transitions.
  - `kin_window.h/.cpp`: Reference wiring, 3-regime physics scrolling (`window.__kinScroll`), discrete mouse-wheel spring impulse (`2.2×`), named Space shortcuts (`spaces.switch.<slug>`), and `Qt::MouseFocusReason` focus handoff (prevents GitHub `"Skip to content"` scroll-to-top).

---

## 2. Non-Negotiable Design & UX Rules

1. **Zero persistent chrome**: Edge-to-edge web viewport (100% of window). No always-visible tab bar, toolbar, or bookmarks bar. Every UI element is summoned on demand.
2. **Unified component library**: Never invent one-off buttons, borders, or icon sizes. Port `KinTheme` tokens (`kPrimary`, `kSecondary`, `kOutline`, `kGhost`, `kDanger`; outline-first aesthetic with no gratuitous primary-color fills; consistent icon sizes `12/14/16/20px`; HiDPI-antialiased borders; never leak painter brush state).
3. **Strict functional, neutral copy**: Zero promotional or biased text anywhere in the UI (no `(zero Google)`, no `%1 blocked` counters, no marketing slogans). Plain, functional labels only (`Search Engine`, `Ad Blocker: On/Off`, `Settings`, `Dark / Slate / Graphite`).
4. **Arc-style Settings split**:
   - Keep Kin's fast keyboard-driven Settings overlay (`Ctrl+,` / `space ,`) for basic & Kin-specific settings (Search Engine, Search Suggestions, Theme, Modal Input, Searchable Keybindings Rebinding including `Move to <Name> Space`, Ad Blocker toggle).
   - Provide a `"More Settings"` action that opens Chromium's native `chrome://settings` directly for deep browser internals (site permissions, certificates, passwords, autofill, proxy, flags, `chrome://extensions`).
   - Wire `History` and `Downloads` to Chromium's real `HistoryService` and `DownloadManager` (with `chrome://history` and `chrome://downloads` accessible directly).
5. **Exact modal & navigation behaviors**:
   - `i` enters Input mode **and** focuses the first visible text input; `a` enters Input mode **without** changing focus; `Esc` exits Input mode; `Shift+Esc` toggles Passthrough.
   - No `kin://start` tab and no `space n` shortcut (`t` opens the Command Bar to create tabs).
   - `t` and `l` Command Bar: Browsing History + Bookmarks + optional DuckDuckGo autocomplete (toggled in Settings), **no** "Switch to Tab".
   - `b` Tab Switcher: Space name + `Clear` at the very top; search box + squared `kOutline` `+` button side-by-side below it; Essentials tightly above regular tabs; hover highlight + inline `×` close button; 120fps cached drag-to-reorder & drag-to-Essentials; clicking `+` at bottom-right opens inline `"New space name…"` input; sticky viewport scrolling (scrolling up never shifts the container until hitting the top edge).
   - `Ctrl+Tab`: horizontal live-thumbnail MRU switcher capped to the **5 most recent tabs**.
   - `?` / `space k`: Categorized Shortcuts modal with sticky viewport scrolling.
   - Space transitions:
     - Single `Space + s` / `Alt+1..3` / named Space shortcut: **Flash** transition (`pad_x = 11px`, `kick_x = 10px` aligned with physical Space direction, 16px horizontal motion blur, soft entry-edge glow, ~120ms critically-damped spring).
     - Hold `Space + s` continuously (`>= 0.5s`): **Hyperdrive Warp** — zero webview switching while held, one steady panning dark blurred backdrop (zero light/dark strobing), 3-layer parallax streaks, calm 180ms Space stepping in the top-right text-only toast (no checkmark), landing cleanly on release.
   - Focus restoration on overlay close must **never** trigger Blink's `TabFocusReason` (`Skip to content` scroll-to-top bug).

---

## 3. Overnight Execution Plan (12600K / 32 GiB RAM / 1 TB NVMe)

Execute these milestones in order. Verify each milestone before moving to the next, and log progress/results in `docs/PHASE2_PROGRESS.md`.

### Milestone 1 — Toolchain & Chromium Source Checkout
1. Verify disk space (`df -h`), RAM (`free -h`), and install Arch build deps (`git`, `python`, `ninja`, `gn`, `clang`, `lld`, `pkgconf`, `sqlite`, `gtk3`, `nss`, `alsa-lib`, `libva`, `wayland`, `libxkbcommon`, `cups`, `dbus`, `pciutils`, `gperf`, `bison`, `flex`).
2. Clone `depot_tools` to `~/depot_tools` and add to `PATH`.
3. Create `~/chromium` and run a shallow checkout:
   ```bash
   mkdir -p ~/chromium && cd ~/chromium
   fetch --nohooks --no-history chromium
   cd src
   gclient runhooks
   ```
4. Configure `out/Kin/args.gn` tuned for **i5-12600K (16T) + 32 GiB RAM** (never OOM during link!):
   ```gn
   is_debug = false
   dcheck_always_on = false
   is_component_build = false
   symbol_level = 0
   blink_symbol_level = 0
   v8_symbol_level = 0
   use_lld = true
   concurrent_links = 2
   enable_nacl = false
   enable_remoting = false
   enable_reporting = false
   google_api_key = ""
   google_default_client_id = ""
   google_default_client_secret = ""
   use_official_google_api_keys = false
   proprietary_codecs = true
   ffmpeg_branding = "Chrome"
   ozone_platform_wayland = true
   ozone_platform_x11 = true
   use_vaapi = true
   use_sysroot = true
   ```
   *(Use `is_component_build = true` in `out/KinDev` for fast incremental C++ iteration while wiring UI, then build `out/Kin` release for final benchmarks.)*
5. Build baseline `chrome` (`autoninja -C out/KinDev -j 14 chrome`) and verify it launches cleanly on Wayland (`--ozone-platform=wayland`).

### Milestone 2 — Integrate `kin::core` & De-Google Defaults
1. Symlink or vendor `core/` into `src/kin/core/` and verify `core/BUILD.gn` builds cleanly under Chromium's GN/Clang toolchain (`autoninja -C out/KinDev kin_core kin_tests`).
2. Run `out/KinDev/kin_tests` and confirm all 139+ tests pass under Chromium's toolchain.
3. Strip Google services & telemetry defaults:
   - Default search engine: DuckDuckGo (configurable: DuckDuckGo, Kagi, Startpage, Brave Search).
   - Disable UMA/metrics upload, RLZ, Google Sign-In/Sync prompts, SafeBrowsing telemetry pings, and First-Run Google welcome flow.

### Milestone 3 — Native Browser Shell Wiring (Chromium Views)
1. **Zero persistent chrome**: Subclass/modify `BrowserView` & `BrowserViewLayout` so `TopContainerView` (toolbar + tab strip + bookmarks bar) is hidden by default and `ContentsWebView` fills 100% of the window.
2. **Modal keyboard engine**: Hook `kin::KeymapEngine` + `kin::ModeController` into `BrowserView::PreHandleKeyboardEvent()` with `user_keybinds_path = ~/.config/kin/keybindings.json` + live `base::FilePathWatcher` hot-reload.
3. **Native C++ Ad Blocker**: Wire `kin::AdblockEngine` into `ChromeContentBrowserClient::CreateURLLoaderThrottles()` (blocking ad/tracker requests at the network layer with zero JS overhead) + inject cosmetic CSS on document ready.
4. **Smooth Scrolling**: Enable smooth impulse scrolling + wire Kin's 3-regime `j`/`k` hold + viscous brake + critically-damped spring jumps + 2.6× discrete wheel impulse.
5. **Spaces, Essentials, Tab Groups**: Bridge `kin::TabSpaceModel` with Chromium's `TabStripModel` and persist to `~/.config/kin/session.json`, including dynamic `spaces.switch.<slug>` commands.
6. **Unified Kin Views UI**:
   - Port `KinTheme` design tokens (`kPrimary`/`kSecondary`/`kOutline`/`kGhost`/`kDanger`, icon sizes `12/14/16/20px`, frosted vibrancy panels, HiDPI crisp borders) into `src/kin/ui/`.
   - Build native Views overlays matching `preview/` pixel-for-pixel: `b` Tab Switcher, `Ctrl+Tab` (5-tab live thumbnails), `t`/`l` Command Bar, `?` Categorized Shortcuts, `Ctrl+,` Settings + Searchable Keybindings Rebinding + `"More Settings (chrome://settings)"`, `u` full URL pill, Ardia-style 4px luminous loading bar, custom frosted context menu, and Flash + 0.5s Hold-Warp Space transitions.
   - Ensure overlay dismissal restores focus to `ContentsWebView` without `TabFocusReason` (zero `"Skip to content"` scroll-to-top).

### Milestone 4 — Automated Tests, Visual Polish Audit & Benchmarks
1. **Unit & integration tests**: Run `kin_tests` + Chromium browser tests for modal input, adblock throttling, session persistence, and tab/space switching.
2. **Visual verification**: Launch `out/Kin/chrome` on Wayland, capture screenshots of:
   - Edge-to-edge web page (zero chrome)
   - `b` Tab Switcher (hover state, outline `+` button, Space name at top, crisp Retina borders)
   - `t` Command Bar (History + suggestions, no "Switch to Tab")
   - `?` Categorized Shortcuts
   - `Ctrl+,` Settings (Kin settings + Keybindings search + `"More Settings"` opening `chrome://settings`)
   - Right-click custom context menu & `u` URL pill + aligned top-right toast
   Inspect every screenshot and fix any contrast, alignment, HiDPI pixelation, or visual flaw before finishing.
3. **Benchmarks** (record exact raw measurements in `docs/BENCHMARKS.md`):
   - Cold & warm launch time (ms, median of 5 runs)
   - Adblock lookup latency (ns/URL across 113,595 rules) & binary cache load time (ms)
   - Memory footprint (RSS MB): 1 tab & 10 tabs vs stock Chromium
   - Scroll frame pacing (120Hz `requestAnimationFrame` frame-time p50/p95/p99 during `j` hold and wheel scroll)
   - Speedometer 3.0 score (or local JS/DOM benchmark if offline)

---

## 4. Definition of Done
- `out/Kin/chrome` builds cleanly and launches on Omarchy/Wayland with zero persistent chrome.
- All Kin core features (modal engine, live keybinds, adblock, Spaces/Essentials/Groups, smooth scroll, Arc-style Settings split with `chrome://settings`, Flash Space transition) work smoothly and look crisp at native HiDPI.
- All unit tests pass (`139+ passed, 0 failed`).
- `docs/PHASE2_PROGRESS.md` and `docs/BENCHMARKS.md` contain verified numbers and visual audit results.
- All code is committed cleanly on a dedicated branch (`phase2-chromium-fork`) without force-pushing `master`.
