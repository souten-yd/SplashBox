// アプリ側に入れる最小の部品（ControlDeck ランチャー用）。設計: docs/launcher-design.md 5 章。
// 使い方: setup() の最初で launcher::begin("chaoswatch", CW_VERSION)、30 秒ほど動いたら launcher::confirm()。
// 戻る: 電源キーの 1 クリック（リセット）でも、launcher::back() でも、必ずランチャーへ戻る。
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>

namespace launcher {

// 次の起動をランチャー（factory）へ戻す。otadata を消すと、ブートローダーは factory を起動する（ESP-IDF の OTA の決まり）。
inline void arm() {
  const esp_partition_t *od = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
  if (od) esp_partition_erase_range(od, 0, od->size);
}

// 起動の最初に呼ぶ。以後のリセット・クラッシュ・電源の入れ直しはすべてランチャーへ戻る（1 回きりの起動）。
// id・version は一覧に出す名前と版（Arduino のイメージの記述は全アプリ同じ "arduino-lib-builder" なので、自分で名乗る）。
// 名乗りは区画ごとに NVS（cdlaunch の s0〜s3）へ残る。USB で直に書いたアプリも、最初の起動でここに載る。
inline void begin(const char *id, const char *version) {
  arm();
  const esp_partition_t *run = esp_ota_get_running_partition();
  if (!run || run->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MIN) return;
  char key[4] = {'s', (char)('0' + (run->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN)), 0, 0};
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
