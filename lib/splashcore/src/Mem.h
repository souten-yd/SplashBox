// SplashBox - 速いメモリ（内部 RAM）の取り方を 1 か所に。
// 内部 RAM は画面のキャンバス・DMA・音・I2C も使う。物理や描画の作業場が取り尽くすと落ちるので、
// 空きが kInternalReserve を割るときは PSRAM へ回す（遅くなるだけで止まらない）。
// 根拠: 2026-12-06 実機 CoreS3 で水・オイルの描画・オイルの物理が別々に内部 RAM を取り、空きが 704 バイトまで減った。
#pragma once
#include <stddef.h>
#include <stdlib.h>
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

namespace sb {

constexpr size_t kInternalReserve = 32 * 1024;

inline void* fastAlloc(size_t n) {
#if defined(ESP_PLATFORM)
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + kInternalReserve) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) return p;
  }
  void* q = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (q) return q;
#endif
  return malloc(n);
}

}  // namespace sb
