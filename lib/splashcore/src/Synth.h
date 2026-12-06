// SplashBox - 効果音の合成（標本を持たず、その場で作る）。
// 画面の側（UI のタスク）は trigger*() と setWater() を呼ぶだけ。音の側（音のタスク）は render() を呼ぶ。
// 両者のあいだは環（出す側どうしだけ短いスピンロック、音の側はロック無し）と、volatile の水の量だけでつながる。
#pragma once
#include <stdint.h>
#include "Catalog.h"

namespace sb {

class Synth {
 public:
  static constexpr int kVoices = 14;

  void init(int sampleRate);

  // ---- 画面の側から呼ぶ（どのタスクからでもよいが、呼ぶのは 1 つのタスクだけ）----
  void triggerToy(int kind, float vol);           // おもちゃがぶつかった音（種類ごとに違う）
  void triggerBubble(float vol, float size01);    // ぽこっ（泡）
  void triggerSplash(float vol);                  // ざばっ（大きな跳ね）
  void triggerSpawn(int kind);                    // 出てきたときの「ぽん」
  void triggerClear();                            // 片付けの「しゅわっ」
  void triggerUi(int tone);                       // 設定の操作音
  // オイルタイマー（0.3.0）。どれも小さな音
  void triggerDrip(float vol, float pitch01);     // しずくが落ちて着いた「ぽちゃ・ぷつ」（pitch01 が小さいほど低い「ぽこ」）
  void triggerTick(int kind, float vol);          // 0 = 水車の「カタ」、1 = シーソーの「カコン」
  // 水の動き: flow = 流れの強さ 0..1（さらさら〜じゃばじゃば）
  void setWater(float flow) { waterTarget_ = flow < 0 ? 0 : (flow > 1 ? 1 : flow); }
  void setVolume(float v01) { volume_ = v01 < 0 ? 0 : (v01 > 1 ? 1 : v01); }
  void setWaterEnabled(bool on) { waterOn_ = on; }

  // ---- 音の側から呼ぶ ----
  void render(int16_t* out, int n);

  // 試験用
  int activeVoices() const;
  int sampleRate() const { return sr_; }

 private:
  enum class Ev : uint8_t { Toy, Bubble, Splash, Spawn, Clear, Ui, Drip, Tick };
  struct Event { Ev type; uint8_t kind; float vol; float p; };

  struct Voice {
    bool on = false;
    Wave wave = Wave::Sine;
    float ph = 0, inc = 0, incMul = 1;       // 位相は 0..1
    float amp = 0, ampMul = 1, peak = 0;
    int attack = 0, attackLen = 1;
    float fmPh = 0, fmRatio = 0, fmIdx = 0, fmIdxMul = 1;
    float noise = 0, lp = 0, lpC = 0.5f;
    float vibPh = 0, vibInc = 0, vibDepth = 0;
    float ph2 = 0, second = 0, amp2 = 0, amp2Mul = 1;
    uint32_t age = 0;
    uint8_t prio = 0;                        // 0 = 泡など（先に奪われる）、1 = おもちゃ・操作
  };

  void push(const Event& e);
  void handle(const Event& e);
  Voice* alloc(uint8_t prio);
  void startSpec(const SoundSpec& s, float vol, uint8_t prio, float pitchMul);
  void startBubble(float vol, float size01);
  void startDrip(float vol, float pitch01);
  void startNoiseBurst(float vol, float decay, float cutoff, float sweep);
  float rnd();                               // 0..1
  float noiseSample();                       // -1..1

  int sr_ = 24000;
  float invSr_ = 1.0f / 24000;
  Voice v_[kVoices];

  static constexpr int kRing = 64;
  Event ring_[kRing];
  volatile uint32_t head_ = 0, tail_ = 0;
  volatile int pushLock_ = 0;   // 知らせを出す側が 2 つ（画面のタスクと物理のタスク）あるので、出す側だけ短く排他する

  volatile float waterTarget_ = 0;
  volatile float volume_ = 0.7f;
  volatile bool waterOn_ = true;
  float water_ = 0;                          // なめらかにした水の量
  float wLp1_ = 0, wLp2_ = 0, wLp3_ = 0;     // 水の雑音のフィルタ
  float wGain_ = 0, wGainTarget_ = 0;        // じゃばじゃばの粒
  int wGrainLeft_ = 0;
  float bubbleAcc_ = 0;                      // 流れに応じて泡を出す
  uint32_t seed_ = 0x1234567u;
};

}  // namespace sb
