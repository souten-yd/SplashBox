// SplashBox - 描画の口の機器版（M5GFX）。App は Gfx だけを通して描く。
#pragma once
#include <M5Unified.h>
#include <vector>
#include "Gfx.h"

namespace sb {

class GfxM5 : public Gfx {
 public:
  void bind(lgfx::LovyanGFX* d, int ox, int oy, int w, int h) { d_ = d; ox_ = ox; oy_ = oy; w_ = w; h_ = h; }
  int width() const override { return w_; }
  int height() const override { return h_; }
  void fillRect(int x, int y, int w, int h, uint16_t c) override { d_->fillRect(x + ox_, y + oy_, w, h, c); }
  void drawCircle(int x, int y, int r, uint16_t c) override { d_->drawCircle(x + ox_, y + oy_, r, c); }
  void fillCircle(int x, int y, int r, uint16_t c) override { d_->fillCircle(x + ox_, y + oy_, r, c); }
  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) override {
    d_->fillTriangle(x0 + ox_, y0 + oy_, x1 + ox_, y1 + oy_, x2 + ox_, y2 + oy_, c);
  }
  void fillArc(int x, int y, int r0, int r1, float a0, float a1, uint16_t c) override {
    d_->fillArc(x + ox_, y + oy_, r0, r1, a0, a1, c);
  }
  void drawLine(int x0, int y0, int x1, int y1, uint16_t c) override { d_->drawLine(x0 + ox_, y0 + oy_, x1 + ox_, y1 + oy_, c); }
  void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) override { d_->fillRoundRect(x + ox_, y + oy_, w, h, r, c); }
  void drawText(int x, int y, const char* s, int px, uint16_t c, Align a) override {
    // 近い大きさの日本語フォント（M5GFX 同梱の IPA ゴシック由来）
    const lgfx::IFont* f = &fonts::lgfxJapanGothic_16;
    if (px <= 13) f = &fonts::lgfxJapanGothic_12;
    else if (px <= 17) f = &fonts::lgfxJapanGothic_16;
    else if (px <= 22) f = &fonts::lgfxJapanGothic_20;
    else if (px <= 26) f = &fonts::lgfxJapanGothic_24;
    else if (px <= 30) f = &fonts::lgfxJapanGothic_28;
    else f = &fonts::lgfxJapanGothic_32;
    d_->setFont(f);
    d_->setTextColor(c);
    d_->setTextDatum(a == Align::Left ? middle_left : (a == Align::Right ? middle_right : middle_center));
    d_->drawString(s, x + ox_, y + oy_);
  }
  void setClip(int x, int y, int w, int h) override { d_->setClipRect(x + ox_, y + oy_, w, h); }
  void clearClip() override { d_->clearClipRect(); }

  // 水と背景の区間。呼ぶ側（WaterView）が画面と描き直しの範囲の中へ切ってあるので、切り取りの確認を省いた口へつなぐ
  void fillSpan(int x, int y, int w, int h, uint16_t c) override { d_->writeFillRectPreclipped(x + ox_, y + oy_, w, h, c); }

  // おもちゃの絵の作り置き: PSRAM のスプライト（16 bit）。フレームでは pushRotateZoom で回して貼る（透過色つき・最近傍）
  int createImage(int w, int h, const uint16_t* px) override {
    auto* s = new (std::nothrow) M5Canvas();
    if (!s) return -1;
    s->setColorDepth(16);
    s->setPsram(true);
    if (!s->createSprite(w, h)) {
      delete s;
      return -1;
    }
    s->pushImage(0, 0, w, h, (const lgfx::rgb565_t*)px);
    s->setPivot(w * 0.5f, h * 0.5f);
    images_.push_back(s);
    return (int)images_.size() - 1;
  }
  void drawImage(int id, float cx, float cy, float angleDeg, float zx, float zy) override {
    if (id < 0 || id >= (int)images_.size()) return;
    images_[id]->pushRotateZoom(d_, cx + ox_, cy + oy_, angleDeg, zx, zy, kImageKey);
  }

  // オイルタイマー: 背景としずくを組み立てた並びを 1 回で置く（透過なし）
  void pushPixels(int x, int y, int w, int h, const uint16_t* px) override {
    d_->pushImage(x + ox_, y + oy_, w, h, (const lgfx::rgb565_t*)px);
  }

 private:
  lgfx::LovyanGFX* d_ = nullptr;
  std::vector<M5Canvas*> images_;
  int ox_ = 0, oy_ = 0, w_ = 0, h_ = 0;
};

}  // namespace sb
