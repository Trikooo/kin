# Kin

**Kin** is a skinless, Neovim-inspired, cross-platform Chromium fork with zero persistent browser chrome, a modal keyboard-driven engine (`normal` vs `input`), VSCode-style JSON keybindings, de-Googled defaults, and a baked-in native C++ ad blocker.

## Architecture

Kin is split into two layers so core features compile and test in **< 1 second** locally before touching a Chromium build box:

- [`core/`](core/) — **`kin_core`**, a zero-dependency C++20 library (compiles with `make`, `CMake`, and Chromium's `BUILD.gn`):
  - **Modal Input Engine** (`ModeController`, `KeyEvent`, orphan `Char` suppression, anti-autofocus guard)
  - **Keymap & `when`-clause Engine** (`KeymapEngine`, `WhenExpr`, chord trie, `mod` cross-OS modifier, VSCode `-command` unbinding)
  - **JSONC Config Store** (`keybindings.json` with comments, trailing commas, line/col errors, delta overrides)
  - **Tab / Space / Palette Engine** (MRU `Ctrl+Tab`, vertical/horizontal toggle, fuzzy search, Arc-style `@site` quick search, command & extension search)
  - **Native Adblock Engine** (ABP / EasyList / uBO domain-anchored network blocking, exception rules, resource-type & third-party filters, cosmetic CSS extraction)
- [`chromium/`](chromium/) — Chromium patch-set configuration:
  - `args.gn` — Cross-platform GN flags stripping Google services, telemetry, RLZ, UMA, and Google API keys
  - `patches/` — Minimal patch integration guide for skinless `BrowserView`, `PreHandleKeyboardEvent`, native Skia `views::Widget` overlays, de-Googling (`ungoogled-chromium` patch base), and `URLLoaderThrottle` adblock hooks
- [`tools/kin_sim/`](tools/kin_sim/) — Local interactive CLI simulator for testing modal input, chords, `b`/`s`/`t` overlays, Spaces, `keybindings.json`, and adblock matching right away.

## Quick Start (Local)

```bash
make test      # Compile kin_core + run the full C++20 unit test suite
make run-sim   # Launch the interactive Kin modal & palette simulator
```
