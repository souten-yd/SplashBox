// SplashBox - 機器ごとの定数。
#pragma once
#include <stdint.h>

#ifndef SB_VERSION
#define SB_VERSION "0.1.0"
#endif

namespace board {

#if defined(SB_BOARD_STOPWATCH)
// M5Stack StopWatch（C152）: 466x466 の丸い AMOLED（M5GFX のパネルは 468x468、横に 1px ずれ）・A（黄）B（青）キー・タッチ・BMI270・振動
constexpr bool kRound = true;
constexpr int kW = 466, kH = 466;
constexpr float kScale = 466.0f / 240.0f;   // おもちゃの大きさ・重力
constexpr float kFluidScale = 1.60f;        // 水の粒（大きいほど少ない粒で満ちる＝軽い）
constexpr int kCapacity = 1600;             // 粒子の領域（上限の上限）
constexpr int kAutoStart = 650;             // 自動の上限の最初の値（実測で上げ下げ）
constexpr bool kHasKeys = true;             // 物理キー A・B
constexpr bool kHasVibration = true;
constexpr bool kDrawDirect = true;          // パネルのフレームバッファへ直接描く（写しの 27ms を省く: ChaosWatch の実測）
constexpr const char* kName = "SplashBox";
#elif defined(SB_BOARD_CORES3)
// M5Stack CoreS3: 320x240 の液晶（SPI）・ボタン無し（画面の下の帯を 3 つのボタンにする）・電源キー・BMI270
constexpr bool kRound = false;
constexpr int kW = 320, kH = 240;
constexpr float kScale = 1.0f;
constexpr float kFluidScale = 1.15f;
constexpr int kCapacity = 1400;
constexpr int kAutoStart = 900;             // 物理は別のコア（実機 454 粒で 12.7ms、1 フレーム 28ms に対し余裕）
constexpr bool kHasKeys = false;
constexpr bool kHasVibration = false;
constexpr bool kDrawDirect = false;         // 内部 RAM の画面の写しへ描き、DMA で送る（送る間に物理を計算する）
constexpr const char* kName = "SplashBox";
#else
#error "SB_BOARD_STOPWATCH か SB_BOARD_CORES3 を定義する"
#endif

constexpr int kSampleRate = 32000;          // ChaosWatch と同じ（StopWatch・CoreS3 の両方で実績）
constexpr int kAudioBlock = 256;            // 8 ms
constexpr int kSubstepHz = 60;              // 物理の小刻みの回数 / 秒
constexpr int kMaxSubstepsPerFrame = 3;     // 遅いときはこれ以上追いかけない（ゆっくりになる）
constexpr uint32_t kTargetFrameMs = 33;     // 目標 30fps。負荷の調整はこれを基準にする

}  // namespace board
