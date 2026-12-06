#!/bin/sh
# PC で芯（物理・音）と遊びの本体（操作・設定・負荷・画面）の試験を走らせる。
#   host/run.sh          … 試験だけ
#   host/run.sh --png    … 試験＋画面のプレビュー（host/build/*.view.png。オイルタイマーの一覧は oil_sheet_*.view.png）
set -e
cd "$(dirname "$0")/.."
mkdir -p host/build
CXX="g++ -std=gnu++17 -O2 -Wall -Wextra -Wno-unused-parameter -Ilib/splashcore/src -Ihost"
$CXX host/sim_test.cpp lib/splashcore/src/*.cpp -o host/build/sim_test
$CXX host/app_test.cpp lib/splashcore/src/*.cpp -o host/build/app_test
$CXX host/oil_test.cpp lib/splashcore/src/*.cpp -o host/build/oil_test
host/build/sim_test "$@"
host/build/app_test
host/build/oil_test "$@"
if [ "$1" = "--png" ]; then python3 host/overlay_text.py host/build >/dev/null && echo "プレビュー: host/build/*.view.png"; fi
