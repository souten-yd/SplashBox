// SplashBox - 音を流すタスク（core 0）。Synth::render() で 8ms ずつ作り、M5.Speaker.playRaw() で途切れなく並べる。
// 並べ方は ChaosWatch の AudioHal と同じ（M5Unified 0.3.1 Speaker_Class.hpp: 1 チャンネルに 2 つの枠。
// 3 つのバッファを回し、isPlaying(0) < 2 のときだけ足す。解放の知らせは早く起きるためだけに使う）。
#pragma once
#include <Arduino.h>
#include "Synth.h"

class AudioOut {
 public:
  bool begin(sb::Synth* synth, int sampleRate, int block);
  uint32_t maxRenderUs() const { return maxRenderUs_; }

 private:
  static void taskEntry(void* arg);
  static void onRelease(void* args, const void* data, uint8_t channel);
  void run();

  sb::Synth* synth_ = nullptr;
  int sr_ = 32000, block_ = 256;
  int16_t* buf_[3] = {nullptr, nullptr, nullptr};
  TaskHandle_t task_ = nullptr;
  volatile uint32_t maxRenderUs_ = 0;
};
