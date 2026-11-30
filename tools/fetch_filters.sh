#!/usr/bin/env bash
# Refresh the third-party filter lists bundled with Kin.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
dest="${1:-$root/chromium/filter_lists}"
mkdir -p "$dest"

fetch() {
  local url="$1" name="$2"
  echo "Fetching $name..."
  curl -fsSL --retry 3 --max-time 180 "$url" -o "$dest/$name"
}

fetch "https://easylist.to/easylist/easylist.txt" "easylist.txt"
fetch "https://easylist.to/easylist/easyprivacy.txt" "easyprivacy.txt"
fetch "https://pgl.yoyo.org/adservers/serverlist.php?hostformat=adblockplus&showintro=0&mimetype=plaintext" "peter_lowe.txt"

echo "Filter lists updated in $dest"
