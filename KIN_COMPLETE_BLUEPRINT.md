# Kin — Complete Architecture, UX/UI & Feature Blueprint

> **Vision:** **Kin** is a cross-platform (Linux, macOS, Windows), de-Googled Chromium fork with **zero persistent browser chrome**, a **Neovim-inspired modal keyboard engine** (`normal` vs `input`), **VSCode-style JSON keybindings**, a **baked-in native C++ ad blocker**, and **zero-account E2EE cross-device sync**.

---

## 1. Executive Thesis: Why Kin Exists

Every existing minimal or keyboard-driven browser forces a painful trade-off:
- **qutebrowser / Nyxt** nail modal control, but lack modern visual craft, Spaces, and the Chrome extension ecosystem.
- **Arc / Zen** nail modern spatial UX, but remain mouse-first, keep persistent sidebars on screen, and lack a real modal engine or VSCode-grade `keybindings.json`.
- **Vieb / Electron forks** suffer heavy memory/overlay overhead and lack native Chrome extension support.
- **Chrome / Brave** either phone home to Google or ship crypto/AI bloat.

**Kin's synthesis:** Neovim's modal brain + Linear / Raycast / Superhuman's sub-50ms command-bar craft + Claude Desktop's ambient calm + Arc / Zen's Spaces & Glance + Brave / Helium / `ungoogled-chromium`'s de-Googled native C++ performance.

---

## 2. Cross-Platform & Build Architecture

### 2.1 Why Forking Chromium Directly (Not Electron or `cef-rs`)
- Full native **Chrome Extension** support (Bitwarden, 1Password, React DevTools, etc.).
- Native **browser-process key interception** (`BrowserView::PreHandleKeyboardEvent`) *before* Blink/DOM sees keystrokes.
- Native **TextInput focus detection** (`ui::TextInputClient` / `ui::TextInputType`) for accurate modal transitions.
- Direct access to `TabStripModel`, `AutocompleteController`, `TemplateURLService`, `URLLoaderThrottle`, and `ui::Compositor`.

### 2.2 Cross-Platform Support (Linux, macOS, Windows)
Both layers of Kin are cross-platform:
- **`kin_core` (Pure C++20, zero Chromium deps):** Compiles identically on Linux, macOS, and Windows in `< 1s` locally via `make` / `CMake` and drops straight into Chromium's `BUILD.gn`.
- **Chromium Views + Skia (`views::Widget` / `views::View` / `gfx::Canvas`):** Chromium's own cross-platform native UI toolkit (`Aura` on Linux/Windows, `MacViews` on macOS). Overlays are written **once in C++** with zero extra renderer processes.
- **Small OS-specific surface area:**
  - Frameless window chrome (`BrowserFrameViewLinux`, `BrowserFrameViewWin`, `BrowserFrameViewMac` + macOS `NSMenu`).
  - Modifier normalization (`mod` = `Cmd` on macOS, `Ctrl` on Linux/Windows).
  - Config directory (`~/.config/kin`, `~/Library/Application Support/Kin`, `%APPDATA%\Kin`).
  - Release binaries are compiled natively per OS (Linux build box + macOS/Windows CI runners).

### 2.3 Patch-Set Architecture (Never Carry a Monolithic Git Fork)
Follow the `brave-core` / `ungoogled-chromium` model: maintain a small Kin repository (`src/kin/` + minimal `.patch` files) applied on top of a pinned Chromium release tag so rebasing onto new security releases stays fast and survivable.

### 2.4 Hardware Reality Check
Full Chromium compilation requires **~120–150 GB free disk** and **32–64 GB RAM** (for `lld` linking). That is why Kin isolates all business logic inside `kin_core` locally first, then compiles the full fork on a remote/dedicated build box.

---

## 3. Benchmark Study: How the Best Keyboard-First Apps & Browsers Win

| Product | Signature UX Superpower | What Kin Adopts | What Kin Rejects |
| :--- | :--- | :--- | :--- |
| **Linear** | **Speed as design material** (<50ms latency); `G` navigation chords (`G I`, `G M`); `Cmd+K` as universal fallback; `Space` peek preview; shortcuts displayed on every menu item. | Context-aware `t` palette ranking, `g`-chord navigation, right-aligned shortcut badges on every command, instant optimistic state updates. | Persistent sidebars and fixed toolbars. |
| **Superhuman** | **The 100ms Rule** (latency >100ms breaks flow); zero decorative animation waste; **Command Palette as Teacher** (ghost shortcuts graduate users to direct single keys). | Sub-16ms native Skia overlay summoning, zero sluggish spring animations, every row in `t` teaches its bound shortcut, avoid 3-modifier finger pretzels. | Subscription lock-in and proprietary cloud sync. |
| **Raycast** | Oversized floating **Command Bar** with hairline 1px border & inner glow; **Frecency** ranking; **Action Panel** (`Mod+K`) hiding secondary actions; **Quicklinks with argument pills**; zero layout jump during async loading. | Footer action bar (`↵ Open`, `⌘↵ New Tab`, `⌥↵ Glance`, `⌘K Actions`), inline `@yt` / `@gh` site-search pills, fixed-height suggestion rows, secondary Action Panel on tabs/items. | Heavy plugin runtime overhead. |
| **Claude Desktop** | **Unobtrusive minimalism** & typographic clarity; **Quick Entry** (global OS-level floating launcher); ambient calm with generous breathing room. | Clean, restrained typography-first overlays, optional **Global Quick Entry** OS hotkey to summon Kin's `t` palette / Glance window from anywhere on your desktop. | Electron wrapper memory overhead. |
| **Neovim (`Telescope`, `which-key`)** | Modal separation (`Normal` vs `Input`); **centered floating pickers** with preview panes; **`which-key` progressive disclosure** for multi-key chords. | True modal interception before Blink sees keys; centered Telescope-style `b` tab picker; unobtrusive **`which-key` chord HUD** when pausing >250ms mid-chord (`space`, `g`). | Steep day-one cliff with zero visual cues. |
| **Arc / Zen / SigmaOS** | **Spaces** (work/personal contexts); **Glance / Little Arc** (ephemeral link previews); **Split View** (2–4 tiled panes); SigmaOS single-key velocity + Insert mode. | Spaces with optional cookie isolation, **Glance** floating link preview (`Alt+Click` / `g f`), native Neovim-style **Split View** (`Ctrl+h/j/k/l` focus), auto-archiving stale tabs. | Arc's permanent 240px sidebar; closed-source / macOS-only lock-in. |
| **qutebrowser / Nyxt / Vieb** | Home-row **Link Hints** (`f`/`F`); per-domain **Passthrough mode** (Figma, Docs, terminals); color-coded peripheral mode cues; find-in-page `/`. | Native Chromium accessibility-tree **Link Hints** (works inside Shadow DOM & iframes), per-domain passthrough rules in `keybindings.json`, subtle peripheral mode signal. | Permanent bottom statusbar; Python/Lisp/Electron perf ceilings; broken Chrome extension support. |
| **Brave / Helium / ungoogled-chromium** | `ungoogled-chromium` source de-Googling; **Brave `adblock-rust` FlatBuffer** zero-copy memory architecture (~75% RAM reduction); **Brave Sync v2** (BIP39 zero-account E2EE); Helium preserving MV2. | `ungoogled-chromium` de-Googling base, binary/FlatBuffer-compiled native C++ adblock engine, zero-account BIP39 E2EE Sync Chain, native Chrome Web Store install without Google Account. | Brave's crypto/Rewards/Leo/News bloat. |

---

## 4. UX & Visual Design System

### 4.1 Solving the "Skinless Paradox" (0px Chrome Without Feeling Blind)
Steady state in `Normal` mode shows **literally 100% edge-to-edge webpage**—zero persistent toolbars, tab strips, or status bars. Instead, Kin uses **ephemeral OS-composited micro-signals** drawn natively via Skia (0px layout shift):

```text
┌────────────────────────────────────────────────────────────────────┐
│░░░░░░░░░░░░░░░░░░░░░ 1.5px top loading hairline (fades on done) ░░░│
│                                                                    │
│                                                                    │
│                     100% Edge-to-Edge Webpage                      │
│                      (Zero persistent bars)                        │
│                                                                    │
│                                                                    │
│  [hover: https://github.com/...]        [INS]  ● Mic  [g → g/G/f]  │
└────────────────────────────────────────────────────────────────────┘
       ▲ Only appears on hover         ▲ Ephemeral corner micro-pills
                                         (only shown when active)
```

- **Mode Feedback** (configurable: `micro-pill`, `2px-edge-glow`, or `off`):
  - `Normal`: Silent / invisible.
  - `Input`: Subtle warm amber `INS` corner pill (fades to a 4px dot after 1.2s) so you always know why `b`/`t` are typing text.
  - `Passthrough`: Soft violet `RAW · Shift+Esc` pill so you never forget why Kin shortcuts are bypassed on Figma/Docs.
- **Loading Feedback**: 1.5px top-edge Skia progress line that fades out cleanly on load commit.
- **`which-key` Chord HUD**: Completing `g g` fast (<250ms) flashes *nothing*. Pausing after `space` or `g` for >250ms reveals a compact corner legend of valid follow-up keys (`a: Adblock`, `s: Spaces`, `k: Keybinds`, `|: Vertical Split`).

### 4.2 Visual Tokens & Native Skia Rendering Rules
- **Latency Budget**: Overlay open `< 16ms` (1 frame at 60Hz). Keystroke-to-filter `< 2ms`. Transitions capped at **0–60ms** (snap-ease, zero spring lag).
- **Surface Language**: Dark-first (`#0B0C0E` @ 92% opacity + OS compositor backdrop blur + 1px hairline border `rgba(255,255,255,0.08)` + subtle inner glow), Auto-Light mode, and live OS/Omarchy theme sync.
- **Typography**: Inter / system UI sans (`14px`) + monospace (`JetBrains Mono` / `Geist Mono` `11px`) for keycap shortcut badges, URLs, and mode pills.

### 4.3 Core On-Demand Surfaces

1. **`b` — Centered Tab Switcher (Vertical & Horizontal Modes)**
   - **Vertical Mode (Default, Telescope-style)**: Centered floating overlay (`~680px` wide). Header shows active Space name, layout badge, and Space dots. Rows show favicon, title, domain, and status icons (audio, sleeping/discarded, pinned, blocked tracker count).
   - **Horizontal Mode (`v` toggles)**: Compact card strip of live compositor tab thumbnails.
   - **Controls**: `j`/`k` navigate, `s` (or `/`) focuses inline fuzzy search (1st `Esc` exits search, 2nd `Esc` closes overlay), `x` closes highlighted tab, `p` pins, `m` mutes, `Mod+K` opens Raycast-style Action Panel (Split View, Move to Space, Duplicate, Copy URL, Suspend).
   - **`Ctrl+Tab` / `Ctrl+Shift+Tab`**: Instant MRU switching; holding `Ctrl` shows the compact switcher and commits on `Ctrl` release.

2. **`t` — Unified Command & Search Palette (Arc + Raycast + Linear)**
   - **Instant local tier (<5ms)**: Arc-style site search match → Open Tabs → Frecency Bookmarks/History → Extensions → Kin Commands (`>`).
   - **Async tier**: Non-Google search suggestions (DuckDuckGo / Kagi / SearXNG / customizable) stream into reserved fixed-height slots so selection never jumps.
   - **Arc-Style Quick Site Search Pills**: Typing `@yt ` or `gh ` transforms the prefix into a colored pill (`[ YouTube ]`) inside the input box; `Backspace` removes the pill cleanly.
   - **Command Palette as Teacher**: Every command & extension shows its live keybinding badge from `keybindings.json` on the right edge.
   - **Footer Action Bar**: `↵ Open` · `Mod+↵ New Tab` · `Alt+↵ Glance Preview` · `Mod+K Actions`.

3. **`f` / `F` / `g f` / `y f` — Native Link Hints**
   - Built directly into Chromium using Blink's accessibility / hit-test tree (works inside Shadow DOM and cross-origin iframes).
   - Home-row letter prefixes (`a s d f g h j k l`), dimming non-matching hints as you type.
   - `f` (follow), `F` (background tab), `g f` (Glance floating preview), `y f` (yank URL).

4. **Glance (Floating Link Preview) & Neovim-Style Split View**
   - **Glance**: Opens links in a centered 85% floating modal over the current page (`Alt+Click` or `g f`). Press `Esc` to discard without polluting your tab list, or `space e` to promote to a real tab.
   - **Split View**: Tile 2–4 tabs inside one skinless window (`space |` vertical split, `space -` horizontal split, `Ctrl+h/j/k/l` move focus between panes, `space =` equalize).

---

## 5. Deep-Dive: Modal Input Engine

### 5.1 Modes & Overlay Contexts

| State Dimension | Values | Behavior |
| :--- | :--- | :--- |
| `mode` | `normal` \| `input` \| `passthrough` | Controls whether unmodified keys go to Kin or the webpage |
| `overlay` | `none` \| `tab_list` \| `command_palette` \| `space_switcher` \| `keybinds` | When `!= none`, Kin's native `views::Widget` owns all keyboard input |
| `overlaySearch` | `true` \| `false` | Inside `tab_list`, `false` enables Vim navigation (`j`/`k`, `s` to search); `true` routes typing to the filter input |

### 5.2 Mode Transitions & Edge-Case Protections

```mermaid
stateDiagram-v2
    [*] --> Normal
    Normal --> Input : Manual "i" OR user-triggered focus on TextInput
    Input --> Normal : "Esc" (blurs page element) OR TextInput blurs
    Normal --> Passthrough : Passthrough chord ("Shift+Esc") or domain rule
    Passthrough --> Normal : Passthrough exit chord ("Shift+Esc")
```

- **Auto-enter `input` mode**: Chromium's `ui::TextInputClient` natively reports `ui::TextInputType` (`TEXT`, `SEARCH`, `EMAIL`, `PASSWORD`, `CONTENT_EDITABLE`, etc.). `NONE` → non-`NONE` transitions into `input`.
- **Anti-autofocus trap**: Ignores unsolicited `NONE` → non-`NONE` transitions within `600ms` of a navigation commit unless preceded by a user pointer/key gesture (`ignoreAutofocusOnLoad: true`). Opening Google or Notion won't steal Normal mode.
- **Manual pin (`i`)**: Pressing `i` pins `input` mode (essential for canvas apps like Google Docs / Figma) until you press `Esc`.
- **Leaving `input` (`Esc`)**: Blurs `document.activeElement` and switches to `normal`. Use `Shift+Esc` for `passthrough` when web apps need raw `Esc`.

### 5.3 Pre-Blink Event Dispatch Pipeline

```mermaid
flowchart TD
    A["OS KeyEvent (RawKeyDown / Char / KeyUp)"] --> B{"Was this physical key consumed on KeyDown?"}
    B -- "Yes (Char/KeyUp)" --> C["Consume & suppress orphan event"]
    B -- "No" --> D{"overlay != none?"}
    D -- "Yes" --> E["Route to Kin Overlay Keymap + Native Views Widget"]
    D -- "No" --> F["Evaluate KeymapEngine (mode + when + active chord)"]
    F -- "Exact Match" --> G["Execute Command & Consume"]
    F -- "Prefix Match (e.g. 'g')" --> H["Buffer chord, start timeout, Consume"]
    F -- "No Match" --> I{"mode == normal?"}
    I -- "Yes" --> J["Consume (prevent accidental webpage hotkeys)"]
    I -- "No (input / passthrough)" --> K["Forward to Blink Renderer"]
```

- **Orphan `kChar`/`kKeyUp` suppression**: Consuming `kRawKeyDown` records the physical key code in `consumed_physical_keys_` and suppresses follow-up `kChar`/`kKeyUp` until release so stray characters never leak into an overlay search box or webpage.
- **IME & Non-US Layouts**: Active OS IME composition (`is_composing == true`) bypasses `KeymapEngine` completely; supports both `logical` (character) and `physical` (scancode) layout modes.

---

## 6. Keybindings JSON Specification (`keybindings.json`)

Modeled after VSCode: **layered delta overrides**, **JSONC** (comments + trailing commas), **contextual `when` expressions**, **multi-key chords**, and **cross-OS `mod` normalization**.

- **Layer 1 (Compiled Defaults)** + **Layer 2 (User `keybindings.json` deltas & `-command` unbinds)** so Kin upgrades never overwrite user configs and synced files stay tiny.
- **Canonical key normalization**: `ctrl` → `alt` → `shift` → `meta`; `mod` maps to `meta` (`Cmd`) on macOS and `ctrl` on Linux/Windows; uppercase single letters (`H`, `G`) normalize to `shift+h`, `shift+g`.
- **Zero-latency conflict detection**: Validator flags prefix-shadowing conflicts (e.g. binding both `t` and `t y` in the same context) so instant keys remain 0ms latency.
- **`when` expression grammar**: `&&`, `||`, `!`, `==`, `!=`, `=~` (regex), `in`, parentheses. Built-in context keys: `mode`, `overlay`, `overlaySearch`, `tabLayout`, `domain`, `url`, `space`, `os`, `canGoBack`, `canGoForward`, `hasInputFocus`, `isFullscreen`.

```jsonc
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
    { "key": "s", "command": "tabs.list.focusSearch", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "v", "command": "tabs.toggleLayout", "when": "overlay == tab_list && !overlaySearch" },
    { "key": "t", "command": "palette.open", "when": "mode == normal && overlay == none" },
    { "key": "ctrl+tab", "command": "tabs.nextMRU", "when": "true" },
    { "key": "ctrl+shift+tab", "command": "tabs.prevMRU", "when": "true" },
    { "key": "H", "command": "nav.back", "when": "mode == normal && overlay == none" },
    { "key": "L", "command": "nav.forward", "when": "mode == normal && overlay == none" },
    { "key": "alt+1", "command": "spaces.switch", "args": { "index": 0 }, "when": "true" },
    { "key": "g g", "command": "page.scrollTop", "when": "mode == normal && overlay == none" },
    { "key": "space a", "command": "adblock.toggleSite", "when": "mode == normal && overlay == none" },
    { "key": "i", "command": "mode.enterInput", "when": "mode == normal && overlay == none" },
    { "key": "escape", "command": "mode.exitInput", "when": "mode == input && overlay == none" },
    { "key": "escape", "command": "overlay.dismiss", "when": "overlay != none" },
    { "key": "shift+escape", "command": "mode.togglePassthrough", "when": "overlay == none" },
    // Unbind a default with "-"
    { "key": "ctrl+w", "command": "-tabs.close" }
  ]
}
```

---

## 7. Cross-Device Sync Architecture (Zero Google, E2EE, Cross-OS)

### Comparing Sync Architectures

| Approach | How It Works | Pros | Cons |
| :--- | :--- | :--- | :--- |
| **1. BYOS (File / Git / Syncthing)** | Human-editable delta files in `~/.config/kin/` synced via Git dotfiles, Syncthing, or iCloud Drive. | Zero servers, zero accounts, ships Day 1. | No automatic history/open-tab sync; manual setup for casual users. |
| **2. Brave Sync v2 Chain (BIP39 + Chromium Sync)** | 24-word BIP39 seed derives Ed25519 auth (`HKDF-SHA512`) + `scrypt` → `AES-CTR-HMAC` E2EE keys; talks to an open-source zero-knowledge relay. | Zero email/account, proven E2EE, syncs bookmarks/history/open tabs natively. | Chromium `sync.proto` is heavy for custom Kin configs. |
| **3. Local-First CRDT + E2EE Relay (Automerge / LWW-Map)** | Structured JSON state stored as CRDT ops, encrypted with `Argon2id` + `AES-256-GCM`, relayed via dumb WebSocket/HTTP blob store. | Zero merge conflicts even after weeks offline; tiny single-binary self-hostable relay; ideal for `keybindings.json` & Spaces. | Needs lightweight bridge for open-tab/history ring buffer. |

### Recommended Two-Tier Kin Sync Architecture

```mermaid
flowchart LR
    subgraph DeviceA["Kin (Linux)"]
        A1["keybindings.json / spaces / rules"]
        A2["CRDT State + Local Store"]
        A3["BIP39 24-Word Seed → Argon2id + AES-256-GCM"]
        A1 <--> A2 --> A3
    end

    subgraph Relay["Zero-Knowledge Relay (Self-Hosted OR Official Kin Relay OR Git/Syncthing)"]
        R1["Opaque Encrypted CRDT Blobs (Zero Account / Ed25519 Auth)"]
    end

    subgraph DeviceB["Kin (macOS / Windows)"]
        B3["Same BIP39 24-Word Seed / QR Code"]
        B2["CRDT Merge (Conflict-Free)"]
        B1["keybindings.json (OS 'when' rules applied)"]
        B3 --> B2 <--> B1
    end

    A3 <== "Encrypted Sync Deltas" ==> R1 <== "Encrypted Sync Deltas" ==> B3
```

- **Tier 1 (Immediate):** Dotfile-native delta files (`keybindings.json`, `spaces.json`, `search_engines.json`, `adblock_custom.txt`) watched live in `~/.config/kin/`. Cross-OS via `mod` and `os == ...` `when` rules.
- **Tier 2 (Kin Sync Chain):** Brave-inspired **24-word BIP39 seed + QR code pairing** (no email/account/Google), `HKDF-SHA512` → `Ed25519` stateless auth, `Argon2id` + `AES-256-GCM` E2EE over CRDT deltas, with a 1-command self-hostable open-source relay + optional hosted Kin relay.

### What Syncs vs. Stays Local

| Data Type | Syncs? | Notes |
| :--- | :--- | :--- |
| **`keybindings.json`** | Yes (Default) | Delta CRDT map; cross-OS via `mod` & `os == ...`. |
| **Spaces & Pinned Tabs** | Yes (Default) | CRDT ordered list + Space metadata. |
| **Bookmarks & Quick Site Searches** | Yes (Default) | Flat-ID CRDT tree + `@keyword` map. |
| **Adblock Custom Rules & Site Toggles** | Yes (Default) | CRDT set of custom filter lines + disabled domains. |
| **Installed Extension IDs** | Opt-in | Lets new devices 1-click reinstall extensions via CRX. |
| **Open Tabs & History** | Opt-in | Encrypted ring buffer / active-session snapshot. |
| **Cookies / Login Sessions** | Never | Local-only per device/Space. |
| **Passwords / Passkeys** | Delegated | First-class Bitwarden / 1Password / KeePassXC extension popup summoning (`space p`). |

---

## 8. De-Googling & Native Adblock Engine

### 8.1 Zero-Google Baseline
- Base on **`ungoogled-chromium`** patch stack + `chromium/args.gn` (`is_chrome_branded = false`, `use_official_google_api_keys = false`, `enable_reporting = false`, `enable_rlz = false`, `safe_browsing_mode = 0`, `enable_google_now = false`, `enable_hangout_services_extension = false`).
- Startup audit target: **0 bytes sent to Google** on fresh launch (no SafeBrowsing, UMA/UKM, RLZ, Finch, Translate, Spellcheck fetches, Account promos, or Component Updater pings).

### 8.2 Native C++ Ad Blocker (`kin::AdblockEngine`)
- Hooks directly into Chromium's `blink::URLLoaderThrottle` (subresources), `content::NavigationThrottle` (documents), and `RenderFrameObserver` (`DOCUMENT_START` cosmetic CSS injection so ads never flash).
- Supports EasyList / EasyPrivacy / Peter Lowe / uBO syntax: domain-indexed `||domain.com^`, `@@` exceptions, `$third-party`/`$first-party`, resource types (`$script`, `$image`, `$xhr`, etc.), `$domain=`, generic & domain-specific cosmetic `##` and `#@#` exceptions, and per-site toggles (`space a`).
- **Next evolution**: Compile large filter lists into a **memory-mapped FlatBuffer/binary cache** (inspired by Brave `adblock-rust` for ~75% lower RAM + `<1ms` cold load), add **Scriptlet Injection** (`##+js(...)` for YouTube/anti-adblock), **URL tracking parameter stripping** (`utm_*`, `fbclid`, `gclid`), DNS-over-HTTPS (Quad9/Mullvad/Cloudflare), and `Sec-GPC: 1`.

---

## 9. The "Do Your Homework" Daily-Driver Checklist

Everything people forget until Day 2 of daily-driving a skinless, de-Googled browser:

### A. Security & Anti-Phishing Without a URL Bar (CRITICAL)
1. **Non-Spoofable Origin Trust Banner**: OS-composited native `views::Widget` *above* Blink (unforgeable by webpage HTML). Briefly flashes verified eTLD+1 + TLS status on cross-origin nav, and **auto-pins** when entering `input` mode inside a password or payment field.
2. **Origin & TLS Inspector (`space u`)**: Floating card with full URL, bolded registrable domain, TLS cert chain, cookies, active permissions, and blocked tracker count.
3. **OS-Elevated Permission Prompts**: Camera, mic, geolocation, clipboard, WebUSB, and notifications always render as native compositor dialogs—never webpage-styled overlays.
4. **Un-hideable Hardware Privacy Pill**: Persistent native red/amber indicator pill whenever mic, camera, or screen share is active.
5. **Auth & Popup Flows**: Native handling for OAuth/SSO popups, WebAuthn / Passkeys (YubiKey, Touch ID, FIDO2), and HTTP Basic Auth.

### B. Extensions Without a Toolbar & Chrome Web Store Access
1. **Toolbar-less Extension Popups**: Summon Bitwarden, 1Password, MetaMask, Dark Reader, or React DevTools directly from `t` palette or bind a shortcut (`space p`).
2. **Active-Extension Audit**: Inspect which extensions have host access on the current tab inside `space u`.
3. **Google-Free Chrome Web Store Installer**: Built-in `chromium-web-store`-style direct CRX download and update checker—no Google Account or manual Developer Mode drag-and-drop.
4. **Manifest V2 + V3**: Preserve MV2 compatibility where practical while keeping core adblocking native in C++.

### C. Everyday Browser Essentials
- **Find-in-Page (`/`, `n`, `N`, `*`)**: Minimal bottom-right floating pill with live match counter (`3/17`), regex & case toggles.
- **Audio & Media Without a Tab Bar**: Audio badge inside `b`, global `space m` (mute/jump to audible tab), and Picture-in-Picture (`space P`).
- **Downloads UX**: Subtle floating progress toast + `space d` downloads drawer (open, reveal in folder, copy path, cancel).
- **Per-Space Cookie / Profile Containers**: Optional isolated `StoragePartition` per Space so Work and Personal Spaces stay logged into separate accounts simultaneously.
- **Tab Sleeping / Memory Saver**: Automatic background tab discarding via Chromium's `TabLifecycleUnit`, visually dimmed in `b`.
- **Session Restore & Crash Recovery**: Continuous snapshots of Spaces, splits, pinned tabs, and scroll offsets.
- **DevTools & Developer Ergonomics**: Keyboard-toggleable DevTools (`F12` / `Mod+Shift+I`) docked cleanly as a Split View pane, `View Source`, per-domain **CSS Boosts** (`~/.config/kin/boosts/*.css`), full-page screenshots via `t`.
- **Bookmarks & History**: Tag-based bookmarks (`space B`) and frecency history searched through `t`—no bookmark bar.
- **Printing & PDF**: Native PDF viewer + `Mod+P` Print / Save as PDF.
- **Google-Free Auto-Updates**: **AUR + Flatpak** on Linux, **Sparkle** (EdDSA appcast) on macOS, **WinSparkle** on Windows.
- **Accessibility & Mouse Escape Hatch**: Full ARIA/screen-reader preservation, right-click menus with shortcut hints, optional edge-hover peek mode.

---

## 10. Current Implementation Status (`~/Projects/kin`) & Roadmap

### Already Built & Verified (P0 — Complete)
- **`kin_core` (C++20, zero warnings under `-Wall -Wextra -Wpedantic -O2`, 77/77 unit tests passing):**
  - `key_event.h/.cpp` — Key & chord parser, canonical normalization, cross-OS `mod` modifier.
  - `when_expr.h/.cpp` — Fast `when`-clause parser & evaluator (`&&`, `||`, `!`, `==`, `!=`, `=~`, `in`).
  - `jsonc.h/.cpp` — Zero-dependency JSONC parser (comments, trailing commas, line/col errors) & serializer.
  - `mode_controller.h/.cpp` — `normal`/`input`/`passthrough` state machine, overlay contexts, anti-autofocus guard, orphan `kChar`/`kKeyUp` suppression.
  - `keymap_engine.h/.cpp` — Layered defaults + user overrides, `-command` unbinding, chord timeout, prefix-shadow warnings, IME bypass, searchable command registry.
  - `tab_space_model.h/.cpp` — Spaces, MRU `Ctrl+Tab`/`Ctrl+Shift+Tab`, vertical/horizontal toggle, `b`/`s` tab filter, unified `t` palette with Arc-style `@yt`/`@gh`/`@w`/`@mdn` search + extensions + DuckDuckGo default.
  - `adblock_engine.h/.cpp` — Native ABP/EasyList/uBO network + cosmetic CSS blocker with domain-suffix indexing and per-site toggles.
- **Chromium Scaffolding:** `chromium/args.gn`, `chromium/patches/README.md`, `chromium/default_keybindings.jsonc`, `chromium/filter_lists/kin_default_filters.txt`, `core/BUILD.gn`, `CMakeLists.txt`, `Makefile`.
- **Local Test Bench:** `tools/kin_sim/main.cpp` (`make run-sim`).

### Phased Roadmap

| Phase | Milestone | Environment |
| :--- | :--- | :--- |
| **P0 (Done)** | `kin_core` C++20 engine + 77 passing tests + de-Googled GN config & starter filters. | Local laptop (`< 4s` build) |
| **P1 (Next)** | **Real Visual Skinless Prototype + Core Upgrades**: Wrap `kin_core` around prebuilt Chromium (`Qt6 WebEngine`) so you can daily-test `b`, `s`, `t`, `f` link hints, Glance, Split View, micro-pills, and `which-key` live on real websites today; add `keybindings.json` live file watcher + binary EasyList cache. | Local laptop |
| **P2** | **Full De-Googled Chromium Fork**: Remote build box + automated patch script applying `ungoogled-chromium` + Kin's 4 patches (`BrowserView` skinless, `PreHandleKeyboardEvent`, native Skia `views::Widget` overlays, `URLLoaderThrottle` adblock + Web Store CRX installer). | Remote build box (64 GB RAM / 250 GB NVMe) |
| **P3** | **Kin Sync Chain & Distribution**: Zero-account BIP39 E2EE CRDT sync relay (self-hostable Docker + optional hosted relay) + AUR/Flatpak, macOS Sparkle, Windows WinSparkle packaging. | CI runners (Linux/macOS/Windows) |

---

## 11. Open Decisions to Lock In
1. **Sync pairing model:** Zero-account 24-word BIP39 Sync Chain vs. traditional email/login account?
2. **Origin security UX:** Approve brief unforgeable native Origin Trust toast on cross-origin navigation & password fields?
3. **Next milestone (P1):** Build the real visual skinless desktop prototype on this laptop first, or jump straight to the remote Chromium fork patch-set & build scripts?
