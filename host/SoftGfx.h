// 出どころ: souten-yd/ChaosWatch（MIT）host/SoftGfx.h。文字は記録だけして、PNG にしたあと Python（Noto Sans CJK）で重ねる。
// Host-side software rasterizer implementing sb::Gfx, used by the simulator
// to produce PNG screenshots / GIF animations of the real UI code.
// Pixels outside the round 466x466 panel are masked when saving so the
// screenshots look like the actual device.
#pragma once
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include <algorithm>
#include <string>
#include "Gfx.h"

namespace sb {

class SoftGfx : public Gfx {
 public:
  SoftGfx(int w, int h) : w_(w), h_(h), px_(w * h, 0), cx1_(w - 1), cy1_(h - 1) {}
  int width() const override { return w_; }
  int height() const override { return h_; }
  const uint16_t* pixels() const { return px_.data(); }

  void setClip(int x, int y, int w, int h) { cx0_ = std::max(0, x); cy0_ = std::max(0, y); cx1_ = std::min(w_ - 1, x + w - 1); cy1_ = std::min(h_ - 1, y + h - 1); }
  void clearClip() { cx0_ = cy0_ = 0; cx1_ = w_ - 1; cy1_ = h_ - 1; }
  void fillScreen(uint16_t c) {
    if (cx0_ == 0 && cy0_ == 0 && cx1_ == w_ - 1 && cy1_ == h_ - 1) { std::fill(px_.begin(), px_.end(), c); return; }
    for (int y = cy0_; y <= cy1_; ++y) hline(cx0_, cx1_, y, c);
  }
  void drawPixel(int x, int y, uint16_t c) {
    if (x >= cx0_ && x <= cx1_ && y >= cy0_ && y <= cy1_) {
      px_[y * w_ + x] = c;
      ++statPixels;
      if (!hits.empty()) ++hits[y * w_ + x];
    }
  }
  void hline(int x0, int x1, int y, uint16_t c) {
    if (y < cy0_ || y > cy1_) return;
    if (x0 > x1) std::swap(x0, x1);
    x0 = std::max(x0, cx0_); x1 = std::min(x1, cx1_);
    if (x1 >= x0) statPixels += x1 - x0 + 1;
    for (int x = x0; x <= x1; ++x) px_[y * w_ + x] = c;
    if (!hits.empty())
      for (int x = x0; x <= x1; ++x) ++hits[y * w_ + x];
  }
  void drawLine(int x0, int y0, int x1, int y1, uint16_t c) {
    ++statCalls;
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
      drawPixel(x0, y0, c);
      if (x0 == x1 && y0 == y1) break;
      int e2 = 2 * err;
      if (e2 >= dy) { err += dy; x0 += sx; }
      if (e2 <= dx) { err += dx; y0 += sy; }
    }
  }
  void fillRect(int x, int y, int w, int h, uint16_t c) {
    ++statCalls;
    for (int j = y; j < y + h; ++j) hline(x, x + w - 1, j, c);
  }
  void drawRect(int x, int y, int w, int h, uint16_t c) {
    if (w <= 0 || h <= 0) return;
    hline(x, x + w - 1, y, c); hline(x, x + w - 1, y + h - 1, c);
    for (int j = y; j < y + h; ++j) { drawPixel(x, j, c); drawPixel(x + w - 1, j, c); }
  }
  void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    ++statCalls;
    r = std::min(r, std::min(w, h) / 2);
    for (int j = 0; j < h; ++j) {
      int inset = 0;
      int dy = -1;
      if (j < r) dy = r - j - 1; else if (j >= h - r) dy = j - (h - r);
      if (dy >= 0) {
        float fy = dy + 0.5f;
        inset = r - (int)floorf(sqrtf(std::max(0.f, (float)r * r - fy * fy)) + 0.5f);
      }
      hline(x + inset, x + w - 1 - inset, y + j, c);
    }
  }
  // outline = fillRoundRect(outer) minus fillRoundRect(inner, inset 1): same rasterization as the fills
  void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    if (w <= 1 || h <= 1) { fillRect(x, y, w, h, c); return; }
    auto span = [&](int rx, int ry, int rw, int rh, int rr, int j, int& a, int& b) {
      rr = std::min(rr, std::min(rw, rh) / 2);
      int inset = 0, dy = -1;
      if (j < rr) dy = rr - j - 1; else if (j >= rh - rr) dy = j - (rh - rr);
      if (dy >= 0) { float fy = dy + 0.5f; inset = rr - (int)floorf(sqrtf(std::max(0.f, (float)rr * rr - fy * fy)) + 0.5f); }
      a = rx + inset; b = rx + rw - 1 - inset; (void)ry;
    };
    for (int j = 0; j < h; ++j) {
      int a0, a1;
      span(x, y, w, h, r, j, a0, a1);
      if (j == 0 || j == h - 1 || w <= 2 || h <= 2) { hline(a0, a1, y + j, c); continue; }
      int b0, b1;
      span(x + 1, y + 1, w - 2, h - 2, std::max(0, r - 1), j - 1, b0, b1);
      if (b0 > a0) hline(a0, std::min(b0 - 1, a1), y + j, c);
      if (b1 < a1) hline(std::max(b1 + 1, a0), a1, y + j, c);
    }
  }
  void drawCircle(int cx, int cy, int r, uint16_t c) {
    ++statCalls;
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
      drawPixel(cx + x, cy + y, c); drawPixel(cx + y, cy + x, c);
      drawPixel(cx - y, cy + x, c); drawPixel(cx - x, cy + y, c);
      drawPixel(cx - x, cy - y, c); drawPixel(cx - y, cy - x, c);
      drawPixel(cx + y, cy - x, c); drawPixel(cx + x, cy - y, c);
      ++y;
      if (err < 0) err += 2 * y + 1; else { --x; err += 2 * (y - x) + 1; }
    }
  }
  void fillCircle(int cx, int cy, int r, uint16_t c) {
    ++statCalls;
    for (int dy = -r; dy <= r; ++dy) {
      int dx = (int)sqrtf((float)(r * r - dy * dy) + 0.5f);
      hline(cx - dx, cx + dx, cy + dy, c);
    }
  }
  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    ++statCalls;
    if (y0 > y1) { std::swap(y0, y1); std::swap(x0, x1); }
    if (y1 > y2) { std::swap(y1, y2); std::swap(x1, x2); }
    if (y0 > y1) { std::swap(y0, y1); std::swap(x0, x1); }
    if (y0 == y2) { hline(std::min({x0, x1, x2}), std::max({x0, x1, x2}), y0, c); return; }
    for (int y = y0; y <= y2; ++y) {
      float xa = x0 + (float)(x2 - x0) * (y - y0) / (y2 - y0);
      float xb;
      if (y < y1) xb = (y1 == y0) ? x1 : x0 + (float)(x1 - x0) * (y - y0) / (y1 - y0);
      else xb = (y2 == y1) ? x1 : x1 + (float)(x2 - x1) * (y - y1) / (y2 - y1);
      hline((int)lroundf(xa), (int)lroundf(xb), y, c);
    }
  }
  void fillArc(int cx, int cy, int r0, int r1, float a0, float a1, uint16_t c) {
    ++statCalls;
    int rin = std::min(r0, r1), rout = std::max(r0, r1);
    a0 = fmodf(a0, 360.f); if (a0 < 0) a0 += 360.f;
    a1 = fmodf(a1, 360.f); if (a1 < 0) a1 += 360.f;
    float span = a1 - a0; if (span < 0) span += 360.f;
    bool full = span == 0.f;
    for (int dy = -rout; dy <= rout; ++dy) {
      for (int dx = -rout; dx <= rout; ++dx) {
        int d2 = dx * dx + dy * dy;
        if (d2 > rout * rout + rout || d2 < rin * rin - rin) continue;
        if (!full) {
          float a = atan2f((float)dy, (float)dx) * 57.29578f;
          if (a < 0) a += 360.f;
          float rel = a - a0; if (rel < 0) rel += 360.f;
          if (rel > span) continue;
        }
        drawPixel(cx + dx, cy + dy, c);
      }
    }
  }

  // ---- 作り置きの画像（機器の M5Canvas + pushRotateZoom と同じ: 最近傍・透過色）----
  int createImage(int w, int h, const uint16_t* px) override {
    images_.push_back({w, h, std::vector<uint16_t>(px, px + (size_t)w * h)});
    return (int)images_.size() - 1;
  }
  void drawImage(int id, float cx, float cy, float angleDeg, float zx, float zy) override {
    if (id < 0 || id >= (int)images_.size() || zx <= 0 || zy <= 0) return;
    ++statCalls;
    const Image& im = images_[id];
    const float a = angleDeg * 0.017453293f, c = cosf(a), s = sinf(a);
    const float hw = im.w * 0.5f * zx, hh = im.h * 0.5f * zy;
    const float ext = sqrtf(hw * hw + hh * hh) + 1;
    const int x0 = std::max(cx0_, (int)floorf(cx - ext)), x1 = std::min(cx1_, (int)ceilf(cx + ext));
    const int y0 = std::max(cy0_, (int)floorf(cy - ext)), y1 = std::min(cy1_, (int)ceilf(cy + ext));
    // 行ごとに元の画像の座標を 16.16 の固定小数で進める（LovyanGFX の pushImageAffine と同じやり方）
    const int stepX = (int)(c / zx * 65536.0f), stepY = (int)(-s / zy * 65536.0f);
    for (int y = y0; y <= y1; ++y) {
      const float dx = x0 + 0.5f - cx, dy = y + 0.5f - cy;
      int fx = (int)(((dx * c + dy * s) / zx + im.w * 0.5f) * 65536.0f);
      int fy = (int)(((-dx * s + dy * c) / zy + im.h * 0.5f) * 65536.0f);
      // この行で画像の中に入る x の範囲だけを歩く（LovyanGFX も行ごとに左右の端を先に求める）
      int ka = 0, kb = x1 - x0;
      auto clipAxis = [&](int f0, int step, int size) {
        const long long lim = (long long)size << 16;
        if (step == 0) {
          if (f0 < 0 || f0 >= lim) kb = -1;
          return;
        }
        // 0 <= f0 + step*k < lim
        double a = -(double)f0 / step, b = ((double)lim - 1 - f0) / step;
        if (a > b) std::swap(a, b);
        const int lo = (int)ceil(a - 1e-9), hi = (int)floor(b + 1e-9);
        if (lo > ka) ka = lo;
        if (hi < kb) kb = hi;
      };
      clipAxis(fx, stepX, im.w);
      clipAxis(fy, stepY, im.h);
      if (kb < ka) continue;
      fx += stepX * ka;
      fy += stepY * ka;
      uint16_t* dst = &px_[y * w_ + x0 + ka];
      for (int x = x0 + ka; x <= x0 + kb; ++x, fx += stepX, fy += stepY, ++dst) {
        const int sx = fx >> 16, sy = fy >> 16;
        if ((unsigned)sx >= (unsigned)im.w || (unsigned)sy >= (unsigned)im.h) continue;
        const uint16_t v = im.px[(size_t)sy * im.w + sx];
        if (v == kImageKey) continue;
        *dst = v;
        ++statPixels;
      }
    }
  }

  // 組み立て済みの画素をそのまま置く（機器の pushImage と同じ。切り取りの範囲は守る）
  void pushPixels(int x, int y, int w, int h, const uint16_t* px) override {
    ++statCalls;
    for (int r = 0; r < h; ++r) {
      const int yy = y + r;
      if (yy < cy0_ || yy > cy1_) continue;
      for (int k = 0; k < w; ++k) {
        const int xx = x + k;
        if (xx < cx0_ || xx > cx1_) continue;
        px_[yy * w_ + xx] = px[(size_t)r * w + k];
        ++statPixels;
        if (!hits.empty()) ++hits[yy * w_ + xx];
      }
    }
  }

  // Write RGB888 with the round panel mask applied (outside = dark bezel).
  void toRGB(std::vector<uint8_t>& out, bool roundMask = true) const {
    out.resize((size_t)w_ * h_ * 3);
    float cx = (w_ - 1) * 0.5f, cy = (h_ - 1) * 0.5f, R = w_ * 0.5f;
    for (int y = 0; y < h_; ++y)
      for (int x = 0; x < w_; ++x) {
        uint16_t c = px_[y * w_ + x];
        uint8_t r = ((c >> 11) & 31) * 255 / 31, g = ((c >> 5) & 63) * 255 / 63, b = (c & 31) * 255 / 31;
        if (roundMask) {
          float d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));
          if (d > R) { r = 18; g = 18; b = 20; }
        }
        size_t i = ((size_t)y * w_ + x) * 3;
        out[i] = r; out[i + 1] = g; out[i + 2] = b;
      }
  }
  bool savePPM(const char* path) const {
    std::vector<uint8_t> rgb; toRGB(rgb);
    FILE* f = fopen(path, "wb"); if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w_, h_);
    fwrite(rgb.data(), 1, rgb.size(), f); fclose(f); return true;
  }

 public:
  struct Text { int x, y, px; uint16_t c; Align a; std::string s; int cx0, cy0, cx1, cy1; };
  std::vector<Text> texts;
  // 重さの見積り用: 描画の呼び出しの数と、書いた画素の数（切り取りの後）
  long statCalls = 0, statPixels = 0;
  // 試験用: 画素ごとの書いた回数（w*h に resize すると数え始める）
  std::vector<uint8_t> hits;
  void drawText(int x, int y, const char* s, int px, uint16_t c, Align a) override {
    ++statCalls;
    texts.push_back({x, y, px, c, a, s, cx0_, cy0_, cx1_, cy1_});
  }

 private:
  struct Image { int w, h; std::vector<uint16_t> px; };
  std::vector<Image> images_;
  int w_, h_;
  std::vector<uint16_t> px_;
  int cx0_ = 0, cy0_ = 0, cx1_, cy1_;
};

}  // namespace sb
