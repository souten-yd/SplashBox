#include "AudioOut.h"
#include <M5Unified.h>
#include <esp_heap_caps.h>

bool AudioOut::begin(sb::Synth* synth, int sampleRate, int block) {
  synth_ = synth;
  sr_ = sampleRate;
  block_ = block;
  auto cfg = M5.Speaker.config();
  cfg.sample_rate = sampleRate;
  cfg.dma_buf_len = 128;
  cfg.dma_buf_count = 8;
  cfg.task_priority = 20;
  cfg.task_pinned_core = 0;
  M5.Speaker.config(cfg);
  M5.Speaker.setBufferReleaseCallback(this, &AudioOut::onRelease);  // 最初の play の前に設定する
  if (!M5.Speaker.begin()) Serial.println("[audio] M5.Speaker.begin() に失敗");
  M5.Speaker.setVolume(128);           // 音量は Synth の中でかける（128 で等倍: StopWatch の倍率 4 の前提）
  M5.Speaker.setChannelVolume(0, 255);
  for (auto& b : buf_) {
    b = (int16_t*)heap_caps_calloc(block, sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!b) return false;
  }
  return xTaskCreatePinnedToCore(&AudioOut::taskEntry, "sb_audio", 6144, this, 19, &task_, 0) == pdPASS;
}

void AudioOut::onRelease(void* args, const void*, uint8_t channel) {
  auto self = static_cast<AudioOut*>(args);
  if (channel == 0 && self->task_) xTaskNotifyGive(self->task_);
}

void AudioOut::taskEntry(void* arg) { static_cast<AudioOut*>(arg)->run(); }

void AudioOut::run() {
  int idx = 0;
  for (;;) {
    while (M5.Speaker.isPlaying(0) >= 2) ulTaskNotifyTake(pdTRUE, 2);
    uint32_t t0 = micros();
    synth_->render(buf_[idx], block_);
    uint32_t dt = micros() - t0;
    if (dt > maxRenderUs_) maxRenderUs_ = dt;
    M5.Speaker.playRaw(buf_[idx], block_, sr_, false, 1, 0, false);
    idx = (idx + 1) % 3;
  }
}
