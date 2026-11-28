# Kin — Comprehensive UX, UI & Feature Blueprint

> **Thesis:** Existing minimal/keyboard browsers force an ugly trade-off. *qutebrowser* and *Nyxt* nail modal control but lack modern visual craft, Spaces, and Chrome extensions. *Arc* and *Zen* nail modern spatial UX but stay mouse-first, keep persistent chrome, and lack a true modal engine or VSCode-grade `keybindings.json`. *Vieb* suffers Electron overhead.
>
> **Kin synthesizes the best of both worlds:** Neovim's modal brain + Linear/Raycast/Superhuman's sub-50ms command-bar craft + Claude's ambient calm + Arc/Zen's Spaces & Glance + Brave/Helium's de-Googled native C++ performance.

---

## 1. Benchmark Study: How the Best Keyboard-First Apps & Browsers Win

| Product | Signature UX Superpower | What Kin Adopts | What Kin Rejects |
| :--- | :--- | :--- | :--- |
| **Linear** | **Speed as design material** (<50ms latency); `G` navigation chords (`G I`, `G M`); `Cmd+K` as universal fallback; `Space` peek preview; shortcuts printed on every menu item. | Context-aware `t` palette ranking, `g`-chord navigation, right-aligned shortcut badges on every command, zero-latency optimistic state updates. | Static persistent sidebars and fixed toolbars. |
| **Superhuman** | **The 100ms Rule** (if a keystroke takes >100ms, flow breaks); zero decorative animation waste; **Command Palette as Teacher** (ghost shortcuts passively graduate users to single keys). | Sub-16ms native Skia overlay summoning, zero sluggish spring animations, every item in `t` teaches its bound shortcut, avoid 3-modifier finger pretzels. | Subscription lock-in and proprietary cloud sync. |
| **Raycast** | Oversized floating **Command Bar** with hairline 1px border & inner glow; **Frecency** ranking; **Action Panel** (`Mod+K`) hiding secondary actions; **Quicklinks with argument pills**; zero layout jump during async loading. | Footer action bar (`↵ Open`, `⌘↵ New Tab`, `⌥↵ Glance`, `⌘K Actions`), inline `@yt` / `@gh` site-search pills, fixed-height suggestion rows, secondary Action Panel on tabs/items. | Heavy plugin runtime overhead. |
| **Claude Desktop** | **Unobtrusive minimalism** & typographic clarity; **Quick Entry** (global OS-level floating launcher); ambient presence with high breathing room. | Clean, restrained typography-first overlays (no visual clutter), optional **Global Quick Entry** OS hotkey to summon Kin's `t` bar / Glance window from anywhere on your desktop. | Electron wrapper memory overhead. |
| **Neovim (`Telescope`, `which-key`)** | Modal separation (`Normal` vs `Input`); **centered floating pickers** with preview panes; **`which-key` progressive disclosure** for multi-key chords. | True modal interception before Blink sees keys; centered Telescope-style `b` tab picker; unobtrusive **`which-key` chord HUD** if you pause >250ms mid-chord (`space`, `g`). | Steep day-one cliff with zero visual cues. |
| **Arc / Zen / SigmaOS** | **Spaces** (work/personal contexts); **Glance / Little Arc** (ephemeral link previews); **Split View** (2–4 tiled panes in one window); SigmaOS single-key velocity + Insert mode. | Spaces with optional cookie isolation, **Glance** floating link preview (`Alt+Click` / `g f`), native Neovim-style **Split View** (`Ctrl+h/j/k/l` pane focus), auto-archiving stale tabs. | Arc's permanent sidebar taking 240px; closed-source / Electron-heavy bloat; macOS-only lock-in. |
| **qutebrowser / Nyxt / Vieb** | Home-row **Link Hints** (`f`/`F`); per-domain **Passthrough mode** (Figma, Docs, terminals); color-coded peripheral mode cues; find-in-page `/`. | Native Chromium accessibility-tree **Link Hints** (works inside Shadow DOM/iframes), per-domain passthrough rules in `keybindings.json`, subtle peripheral mode signal. | Permanent bottom statusbar taking vertical pixels; Python/Lisp/Electron perf ceilings; broken Chrome extension support. |
| **Brave / Helium / ungoogled-chromium** | `ungoogled-chromium` source de-Googling; **Brave `adblock-rust` FlatBuffer** zero-copy memory architecture (~75% RAM cut); **Brave Sync v2** (BIP39 zero-account E2EE); Helium preserving MV2. | `ungoogled-chromium` de-Googling base, binary/FlatBuffer-compiled native C++ adblock engine, zero-account BIP39 E2EE Sync Chain, native Chrome Web Store install without Google Account. | Brave's crypto/Rewards/Leo/News bloat. |

---

## 2. Kin's UX & Visual Design Architecture

### 2.1 Solving the "Skinless Paradox" (0px Chrome Without Feeling Blind)

A completely blank viewport feels exhilarating—until you forget whether you're in `Normal` or `Input` mode, don't know if a slow page is loading, can't tell which tab is playing loud audio, or get phished by a fake login page.

Kin solves this with **Zero Persistent Chrome + Ephemeral Compositor Micro-Signals** (all drawn natively on Chromium's `ui::Compositor` via Skia, 0px layout shift):

- **Steady state in `Normal` mode**: Literally **nothing** on screen except the webpage.
- **Mode Feedback** (configurable: `micro-pill`, `2px-edge-glow`, or `off`):
  - `Normal`: Silent / invisible.
  - `Input`: Subtle warm amber `INS` corner pill (fades to a 4px dot after 1.2s) so you always know why `b`/`t` are typing text.
  - `Passthrough`: Soft violet `RAW · Shift+Esc` pill so you never forget why Kin shortcuts are bypassed on Figma/Docs.
- **Loading Feedback**: 1.5px top-edge Skia progress line that disappears cleanly upon load commit.
- **`which-key` Chord HUD**: Typing `g g` fast (<250ms) flashes *nothing*. Pausing after `space` or `g` for >250ms raises a compact floating corner legend showing valid next keys (`a: Adblock`, `s: Spaces`, `k: Keybinds`, `|: Vertical Split`).

### 2.2 Visual Tokens & Native Skia Rendering Rules

- **Latency Budget**: Overlay open `< 16ms` (1 frame at 60Hz). Keystroke-to-filter `< 2ms`. Transitions capped at **0–60ms**.
- **Surface Language**: Dark-first (`#0B0C0E` @ 92% opacity + OS backdrop blur + 1px hairline border `rgba(255,255,255,0.08)`), Light mode, and live OS/Omarchy theme sync.
- **Typography**: Inter/system UI sans (`14px`) + monospace (`JetBrains Mono` / `Geist Mono` `11px`) for keycap badges, URLs, and mode pills.

### 2.3 Core On-Demand Surfaces

- **`b` — Centered Tab Switcher**: Vertical list (default, Telescope-style with `s` to filter, `j`/`k`, `x` close, `p` pin, `m` mute, `Mod+K` Action Panel) and `v` toggle to Horizontal thumbnail strip.
- **`t` — Unified Command & Search Palette**: Instant local tier (Arc-style `@yt`/`@gh` site search pills, open tabs, frecency history/bookmarks, extensions, `>` commands with live shortcuts) + fixed-height async non-Google suggestions + Raycast footer action hints.
- **`f` / `F` / `g f` / `y f` — Native Link Hints**: Built on Chromium's accessibility/hit-test tree (works in Shadow DOM and iframes).
- **Glance & Split View**: Ephemeral floating preview (`Alt+Click` / `g f`) + Neovim-style tiled Split View (`space |`, `space -`, `Ctrl+h/j/k/l`).

---

## 3. Cross-Device Sync Architecture (Zero Google, E2EE, Cross-OS)

1. **Tier 1 — Dotfile-Native (Ships Immediately)**: Delta files (`keybindings.json`, `spaces.json`, `search_engines.json`, `adblock_custom.txt`) in `~/.config/kin/` with live hot-reload and OS-conditional `when` rules (`mod`, `os == mac`). Works out of the box with Git, Syncthing, or iCloud Drive.
2. **Tier 2 — Kin Sync Chain (Zero-Account E2EE CRDT Relay)**: Brave Sync v2-inspired **24-word BIP39 passphrase + QR pairing** (zero email/accounts), HKDF-SHA512 → Ed25519 auth, Argon2id + AES-256-GCM E2EE over CRDT deltas, with a tiny self-hostable open-source relay + optional official Kin relay.

---

## 4. Essential Daily-Driver Features Checklist

- **Security Without a URL Bar**: Non-spoofable native `views::Widget` Origin Trust Banner (on cross-origin nav & password inputs), `space u` Origin/TLS Inspector, OS-elevated permission prompts, un-hideable native Mic/Cam/ScreenShare pill, OAuth popups + WebAuthn Passkeys + HTTP Basic Auth.
- **Extensions Without a Toolbar**: Summon any extension popup from `t` or bind a shortcut (`space p` → Bitwarden), built-in Google-free Chrome Web Store CRX installer/updater, MV2 + MV3 support.
- **De-Googling & Native Adblock**: `ungoogled-chromium` patchset + `args.gn` (0 bytes to Google on boot), FlatBuffer/binary-cached EasyList/EasyPrivacy/uBO filter engine, scriptlet injection (`##+js(...)`), tracking-param stripping, DoH, GPC.
- **Everyday Ergonomics**: Find-in-page (`/`), global audio mute & PiP (`space m` / `space P`), downloads drawer (`space d`), per-Space cookie containers (`StoragePartition`), tab sleeping/memory saver, continuous session/crash recovery, split-pane DevTools, per-domain CSS Boosts, Print/PDF, and Google-free updates (AUR + Flatpak on Linux, Sparkle on macOS, WinSparkle on Windows).

---

## 5. Phased Execution Roadmap

- **P0 (Done)**: `kin_core` C++20 engine + 77 passing unit tests + de-Googled GN config.
- **P1 (Next)**: Real visual skinless desktop prototype wrapping `kin_core` around prebuilt Chromium (`Qt6 WebEngine`) so you can daily-test the UX live on this laptop + `keybindings.json` live watcher + full EasyList binary cache.
- **P2**: Full de-Googled Chromium fork (`ungoogled-chromium` + Kin's 4 patches + native Skia `views::Widget` overlays + Web Store CRX installer) on a remote build box.
- **P3**: Zero-account BIP39 E2EE CRDT Sync Chain + Linux/macOS/Windows release packaging & updaters.
