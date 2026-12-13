#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
mkdir -p "$REPO_ROOT/references"
cd "$REPO_ROOT/references"

fetch() {
  local repo="$1" dir="$2"
  if [ ! -d "$dir/.git" ]; then
    if ! git clone --depth=1 --filter=blob:none "https://github.com/$repo.git" "$dir"; then
      printf '%s\t%s\t%s\n' "$repo" "FAILED" "$dir" >> sources.lock.tmp
      return 0
    fi
  fi
  local sha
  sha="$(git -C "$dir" rev-parse HEAD 2>/dev/null || echo "FAILED")"
  printf '%s\t%s\t%s\n' "$repo" "$sha" "$dir" >> sources.lock.tmp
}

: > sources.lock.tmp
fetch m5stack/M5Cardputer M5Cardputer
fetch m5stack/M5Unified M5Unified
fetch m5stack/M5GFX M5GFX
fetch bigbag/cardputer_adv_player adv-player
fetch halbeshuhn/Cardputer-WebRadio webradio
fetch wusiu/WebRadio_WuSiU_Cardputer_Adv webradio-sd
fetch bluedskim/cardputer_adv_firmware recorder-ref
fetch chongjiazhen/cardputer-synth synth-ref
fetch m0rg0t/catputer catputer-ref
# 选定 ESP-IDF 原生方案再取 espp；不要把所有参考仓库加入构建。
# fetch esp-cpp/espp espp
mv sources.lock.tmp sources.lock
cat sources.lock
