// 出どころ: ControlDeck ランチャー（souten-yd/M5BootLoader へ移す予定）の launcher/shim/cores3/launcher_shim.h を写した。StopWatch・CoreS3 共通（区画は開始位置 p<offset> で名乗り、像に目印を残す）。
// アプリ側に入れる最小の部品（ControlDeck ランチャー用・CoreS3 版）。設計: docs/launcher-design.md 5 章・14 章。
// StopWatch 版（../launcher_shim.h）と API は同じ。違いは「目印」: 像の中に kShimMark の文字列が残り、ランチャーは像を読んで
// 「ランチャーへ戻れるアプリか」を起動の前に判定する（目印の無いアプリは「戻れないアプリです」と確認してから起動する）。
// 入れ方: このファイルをアプリの src/ へ写し、setup() の最初で launcher::begin("<id>", VERSION) を呼ぶ。begin() を呼ぶ限り目印は消えない。
// ESP-IDF の rollback（CONFIG_APP_ROLLBACK_ENABLE）がある Arduino のアプリは、起動時に自分で「正常」と確認する（initArduino）ので、
// 戻る仕組みは otadata を消すこの shim が本体（ブートローダーの rollback には頼らない）。
// 使い方: setup() の最初で launcher::begin("chaoswatch", CW_VERSION)、30 秒ほど動いたら launcher::confirm()。
// 戻る: 電源キーの 1 クリック（リセット）でも、launcher::back() でも、必ずランチャーへ戻る。
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>

namespace launcher {

// ランチャーが像の中から探す目印（main.cpp の kShimMark と同じ文字列）。used + begin() からの参照で、リンクで消されない
__attribute__((used)) inline const char kShimMark[] = "CDLAUNCHER-SHIM:1";

// 次の起動をランチャー（factory）へ戻す。otadata を消すと、ブートローダーは factory を起動する（ESP-IDF の OTA の決まり）。
inline void arm() {
  const esp_partition_t *od = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
  if (od) esp_partition_erase_range(od, 0, od->size);
}

// 起動の最初に呼ぶ。以後のリセット・クラッシュ・電源の入れ直しはすべてランチャーへ戻る（1 回きりの起動）。
// id・version は一覧に出す名前と版（Arduino のイメージの記述は全アプリ同じ "arduino-lib-builder" なので、自分で名乗る）。
// 名乗りは区画ごとに NVS（cdlaunch の p<開始位置>）へ残る。USB で直に書いたアプリも、最初の起動でここに載る。
inline void begin(const char *id, const char *version) {
  arm();
  // 目印を volatile で読んで像に残す（ふつうの参照は定数に畳まれ、リンクの gc で文字列ごと消えた: 2026-12-06 ChaosWatch の bin に無かった）
  if (*(volatile const char *)kShimMark != 'C') return;
  const esp_partition_t *run = esp_ota_get_running_partition();
  if (!run || run->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MIN) return;
  // 区画は開始位置で名乗る（v2: 区画表をランチャーが書き換えるので、ota の番号は当てにならない）。旧版の shim の sN も、ランチャーが読み取って移す
  char key[12];
  snprintf(key, sizeof(key), "p%x", (unsigned)run->address);
  Preferences p;
  if (!p.begin("cdlaunch", false)) return;
  String now = String(id) + "|" + version;
  if (p.getString(key, "") != now) p.putString(key, now);
  p.end();
}

// 「正常に動いた」とランチャーへ知らせる（共通の NVS 名前空間 cdlaunch の ok に、起動の番号を書く）。
inline void confirm() {
  Preferences p;
  if (!p.begin("cdlaunch", false)) return;
  p.putUInt("ok", p.getUInt("try", 0));
  p.end();
}

// アプリの中から戻る（ボタンの長押しなどで呼ぶ）。ランチャーは「自分で戻った」印（stay）を見て、自動起動せず一覧に留まる。
// updateRequest = true なら「更新を頼む」印（req）も付け、ランチャーは戻ってすぐ目録を取って一覧を出す。
[[noreturn]] inline void back(bool updateRequest = false) {
  Preferences p;
  if (p.begin("cdlaunch", false)) {
    p.putUChar("stay", 1);
    if (updateRequest) p.putUChar("req", 1);
    p.end();
  }
  arm();
  esp_restart();
  for (;;) {}
}

}  // namespace launcher
