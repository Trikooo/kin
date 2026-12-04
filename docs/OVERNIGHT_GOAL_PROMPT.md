# Kin — Overnight `/goal` Prompt (12600K Omarchy Machine)

## 1. Clone on the 12600K machine

```bash
mkdir -p ~/Projects && cd ~/Projects
git clone https://github.com/Trikooo/kin.git
cd kin
```

## 2. Launch Antigravity (`agy`) inside `~/Projects/kin` and paste this prompt

```text
/goal Read docs/PHASE2_CHROMIUM_HANDOFF.md in full and execute Milestones 1 through 4 autonomously overnight on this 12600K / 32GB / 1TB Omarchy machine.

Work on a new branch `phase2-chromium-fork`. Follow every design and UX guardrail in the handoff strictly:
- Zero persistent chrome; unified Kin Views component library (outline-first, consistent 12/14/16/20px icon tokens, crisp HiDPI rendering, zero brush leaks).
- Strictly functional, neutral UI copy (zero biased/promotional text, no blocked-ad counters).
- Arc-style Settings split (Kin overlay for Kin-specific settings + searchable keybinding rebinding + named Space shortcuts, plus native `chrome://settings`, `chrome://history`, `chrome://downloads`, `chrome://extensions`).
- Native C++ adblock via URLLoaderThrottle, modal keyboard engine via PreHandleKeyboardEvent, 3-regime smooth scrolling, and Flash + 0.5s Hold-Warp Space transitions.
- After building `out/Kin/chrome`, run all unit/browser tests, capture and visually inspect screenshots of every modal/overlay to verify it looks sharp and consistent, and write verified raw benchmark numbers (startup, adblock latency, RSS vs stock Chromium, 120Hz scroll frame pacing, Speedometer 3.0) to docs/BENCHMARKS.md and progress to docs/PHASE2_PROGRESS.md.
- Keep `make test` passing and do not force-push master.
```
