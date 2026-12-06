#!/bin/sh
# ランチャー用の配布物を作る（ControlDeck の目録が読む形。ChaosWatch と同じ）:
#   out/splashbox-launcher.bin         StopWatch のランチャー用（env m5stack-stopwatch-launcher）
#   out/splashbox-cores3-launcher.bin  CoreS3 のランチャー用（env m5stack-cores3-launcher）
#   out/splashbox-cores3.bin           CoreS3 の単体用（出荷時の区画表へ USB で書く。ControlDeck は取り込まない）
#   out/manifest.json  上の段は StopWatch 用（古い ControlDeck はここだけ読む）・boards に機種ごとの file・size・sha256
# 使い方: tools/make_release.sh 0.1.0
set -e
cd "$(dirname "$0")/.."
VER="${1:?版を x.y.z で渡す}"
PIO="${PIO:-$HOME/.platformio/penv/bin/pio}"
PLATFORMIO_BUILD_FLAGS="-DSB_VERSION=\\\"${VER}\\\"" "$PIO" run -e m5stack-stopwatch-launcher -e m5stack-cores3-launcher -e m5stack-cores3
mkdir -p out
cp .pio/build/m5stack-stopwatch-launcher/firmware.bin out/splashbox-launcher.bin
cp .pio/build/m5stack-cores3-launcher/firmware.bin out/splashbox-cores3-launcher.bin
cp .pio/build/m5stack-cores3/firmware.bin out/splashbox-cores3.bin
SIZE=$(stat -c %s out/splashbox-launcher.bin)
SHA=$(sha256sum out/splashbox-launcher.bin | cut -d' ' -f1)
S3_SIZE=$(stat -c %s out/splashbox-cores3-launcher.bin)
S3_SHA=$(sha256sum out/splashbox-cores3-launcher.bin | cut -d' ' -f1)
printf '{"id":"splashbox","version":"%s","size":%s,"sha256":"%s","file":"splashbox-launcher.bin","boards":{"stopwatch":{"file":"splashbox-launcher.bin","size":%s,"sha256":"%s"},"cores3":{"file":"splashbox-cores3-launcher.bin","size":%s,"sha256":"%s"}}}\n' \
  "$VER" "$SIZE" "$SHA" "$SIZE" "$SHA" "$S3_SIZE" "$S3_SHA" > out/manifest.json
cat out/manifest.json
test "$SIZE" -le 4194304 || { echo "ランチャーのアプリ面（4MB）に入りません"; exit 1; }
test "$S3_SIZE" -le 4194304 || { echo "CoreS3 用が 4MiB（ControlDeck の上限）を超えました"; exit 1; }
for f in splashbox-launcher.bin splashbox-cores3-launcher.bin; do grep -qa "CDLAUNCHER-SHIM:1" "out/$f" || { echo "$f に shim の目印がありません"; exit 1; }; done
