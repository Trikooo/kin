#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CHROMIUM_SRC="${CHROMIUM_SRC:-$HOME/chromium/src}"
TARGET="$CHROMIUM_SRC/kin"

mkdir -p "$TARGET"
rm -rf "$TARGET/core" "$TARGET/tests" "$TARGET/tools" "$TARGET/adblock" "$TARGET/ui" "$TARGET/filter_lists" "$TARGET/BUILD.gn" "$TARGET/default_keybindings.jsonc"

cp -a "$REPO_ROOT/core" "$TARGET/core"
cp -a "$REPO_ROOT/tests" "$TARGET/tests"
if [ -d "$REPO_ROOT/chromium/kin_src/tests" ]; then
  cp -a "$REPO_ROOT/chromium/kin_src/tests/." "$TARGET/tests/"
fi
mkdir -p "$TARGET/tools"
cp -a "$REPO_ROOT/tools/kin_adblock_bench.cpp" "$TARGET/tools/kin_adblock_bench.cpp"
cp -a "$REPO_ROOT/chromium/kin_src/adblock" "$TARGET/adblock"
cp -a "$REPO_ROOT/chromium/kin_src/ui" "$TARGET/ui"
cp -a "$REPO_ROOT/chromium/kin_src/BUILD.gn" "$TARGET/BUILD.gn"
cp -a "$REPO_ROOT/chromium/filter_lists" "$TARGET/filter_lists"
cp -a "$REPO_ROOT/chromium/default_keybindings.jsonc" "$TARGET/default_keybindings.jsonc"

echo "Synced Kin sources into $TARGET"
