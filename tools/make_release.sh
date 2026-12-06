#!/bin/sh
# ランチャー用の配布物を作る: out/splashbox-launcher.bin と out/manifest.json（ControlDeck の目録が読む形。ChaosWatch と同じ）
# 使い方: tools/make_release.sh 0.1.0
set -e
cd "$(dirname "$0")/.."
VER="${1:?版を x.y.z で渡す}"
PIO="${PIO:-$HOME/.platformio/penv/bin/pio}"
PLATFORMIO_BUILD_FLAGS="-DSB_VERSION=\\\"${VER}\\\"" "$PIO" run -e m5stack-stopwatch-launcher -e m5stack-cores3
mkdir -p out
cp .pio/build/m5stack-stopwatch-launcher/firmware.bin out/splashbox-launcher.bin
cp .pio/build/m5stack-cores3/firmware.bin out/splashbox-cores3.bin
SIZE=$(stat -c %s out/splashbox-launcher.bin)
SHA=$(sha256sum out/splashbox-launcher.bin | cut -d' ' -f1)
printf '{"id":"splashbox","version":"%s","size":%s,"sha256":"%s","file":"splashbox-launcher.bin"}\n' "$VER" "$SIZE" "$SHA" > out/manifest.json
cat out/manifest.json
test "$SIZE" -le 4194304 || { echo "ランチャーのアプリ面（4MB）に入りません"; exit 1; }
