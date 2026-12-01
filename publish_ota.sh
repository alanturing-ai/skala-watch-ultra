#!/bin/zsh
set -e
cd /Users/danilasurikov/skala-watch-ultra
VER=$(grep 'SKALA_FW_VERSION' src/ota_wifi.h | head -n 1 | cut -d'"' -f2)
TAG="v${VER}"
echo "=== Building SKALA Watch Ultra ${TAG} ==="
/tmp/esp-venv/bin/pio run
BIN=".pio/build/skala-watch-ultra-c6/firmware.bin"
echo "=== Publishing ${TAG} to GitHub Releases ==="
if gh release view "${TAG}" --repo alanturing-ai/skala-watch-ultra >/dev/null 2>&1; then
  gh release upload "${TAG}" "${BIN}" --clobber --repo alanturing-ai/skala-watch-ultra
else
  gh release create "${TAG}" "${BIN}" --title "SKALA Watch Ultra ${TAG}" --notes "Cloud OTA build ${TAG}" --latest --repo alanturing-ai/skala-watch-ultra
fi
echo "=== LIVE OTA URL: https://github.com/alanturing-ai/skala-watch-ultra/releases/latest/download/firmware.bin ==="
