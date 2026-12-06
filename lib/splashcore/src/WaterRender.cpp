#include "WaterRender.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

namespace sb {

namespace {
// 毎フレーム全体を読み書きするので、機器では内部 RAM を優先する（合わせて 25〜30KB。無ければ PSRAM）
void* fastAlloc(size_t n) {
#if defined(ESP_PLATFORM)
  void* p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (p) return p;
#endif
  return malloc(n);
}

// 濃さの単位: 粒 1 つの真ん中が kPeak。休んでいる水の中は kPeak の約 2.5 倍になる
constexpr int kPeak = 240;
constexpr int kT = 120;        // これ以上が水（離れた粒 1 つが、当たりの半径くらいの丸に見える値）
constexpr int kT1 = 200;       // 縁の明るい線の内側
constexpr int kT2 = 330;       // 明るい帯の内側（ここから奥は距離で色を決める）
constexpr int kWallD = 62;     // 入れ物の外の「距離」（空気ではないので水面を作らない）
constexpr int kMaxFoam = 48;

inline float trif(float x) {
  x -= floorf(x);
  return x < 0.5f ? 2.0f * x : 2.0f - 2.0f * x;
}
inline uint16_t mix565(int r0, int g0, int b0, int r1, int g1, int b1, float t, float dither = 0) {
  auto ch = [&](int a, int b, int bits) {
    float v = a + (b - a) * t + dither * (bits == 6 ? 2.0f : 4.0f);
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
  };
  return rgb565(ch(r0, r1, 5), ch(g0, g1, 6), ch(b0, b1, 5));
}
}  // namespace

void WaterView::release() {
  free(f_); free(d_); free(gain_); free(stamp_); free(bg_); free(chord_); free(ring_); free(decorAt_); free(clean_); free(touched_);
  clean_ = touched_ = nullptr;
  f_ = nullptr;
  d_ = gain_ = stamp_ = nullptr;
  bg_ = ring_ = decorAt_ = nullptr;
  chord_ = nullptr;
}

void WaterView::addDecor(int band, int x0, int x1, int pal) {
  // 帯ごとに x の順で並べて持つ。重なるものは入れない
  if (band < 0 || band >= bands_ || decorN_ >= (int)(sizeof(decor_) / sizeof(decor_[0])) || x1 <= x0) return;
  if (x0 < 0) x0 = 0;
  if (x1 > w_) x1 = w_;
  int a = decorAt_[band], b = decorAt_[band + 1], at = a;
  for (int q = a; q < b; ++q) {
    if (x0 < decor_[q].x1 + 1 && decor_[q].x0 < x1 + 1) return;
    if (decor_[q].x0 < x0) at = q + 1;
  }
  for (int q = decorN_; q > at; --q) decor_[q] = decor_[q - 1];
  decor_[at] = {(int16_t)x0, (int16_t)x1, (uint8_t)pal};
  ++decorN_;
  for (int q = band + 1; q <= bands_; ++q) ++decorAt_[q];
}

bool WaterView::init(int w, int h, bool round, float hr, float pr) {
  release();
  w_ = w;
  h_ = h;
  round_ = round;
  const float rk = 0.72f * hr;                 // 粒 1 つが濃さを足す半径
  c_ = 2 * (int)(hr / 8.0f + 0.5f);            // 格子の間隔: 粒の間隔（約 0.47h）の半分くらい
  if (c_ < 4) c_ = 4;
  rh_ = c_ / 2;
  k_ = (int)ceilf(rk / c_);
  pad_ = k_ + 1;
  s_ = 2 * k_ + 2;
  gw_ = (w + c_ - 1) / c_ + 1;
  gh_ = (h + c_ - 1) / c_ + 1;
  stride_ = gw_ + 2 * pad_;
  rows_ = gh_ + 2 * pad_;
  bands_ = (h + rh_ - 1) / rh_;
  const size_t cells = (size_t)stride_ * rows_;
  f_ = (uint16_t*)fastAlloc(cells * sizeof(uint16_t));
  d_ = (uint8_t*)fastAlloc(cells);
  gain_ = (uint8_t*)fastAlloc(cells);
  stamp_ = (uint8_t*)fastAlloc((size_t)16 * s_ * s_);
  bg_ = (uint16_t*)malloc(sizeof(uint16_t) * bands_);
  ring_ = (uint16_t*)malloc(sizeof(uint16_t) * bands_ * 2);
  chord_ = (int16_t*)malloc(sizeof(int16_t) * bands_ * 4);
  decorAt_ = (uint16_t*)malloc(sizeof(uint16_t) * (bands_ + 1));
  clean_ = (uint8_t*)malloc(bands_);
  touched_ = (uint8_t*)malloc(bands_);
  if (!f_ || !d_ || !gain_ || !stamp_ || !bg_ || !ring_ || !chord_ || !decorAt_ || !clean_ || !touched_) {
    release();
    return false;
  }
  memset(f_, 0, cells * sizeof(uint16_t));
  memset(d_, kWallD, cells);
  memset(clean_, 0, bands_);
  memset(touched_, 0, bands_);

  // 足し込みの型: 粒が格子の中のどこにあるか（4×4 通り）ごとに、まわりの格子点への重み (1 - r²/rk²)²
  for (int sy = 0; sy < 4; ++sy)
    for (int sx = 0; sx < 4; ++sx) {
      uint8_t* st = stamp_ + (size_t)(sy * 4 + sx) * s_ * s_;
      const float fx = (sx + 0.5f) / 4.0f, fy = (sy + 0.5f) / 4.0f;
      for (int r = 0; r < s_; ++r)
        for (int q = 0; q < s_; ++q) {
          const float dx = ((q - k_) - fx) * c_, dy = ((r - k_) - fy) * c_;
          const float t = 1.0f - (dx * dx + dy * dy) / (rk * rk);
          st[r * s_ + q] = (uint8_t)(t > 0 ? kPeak * t * t + 0.5f : 0);
        }
    }

  // 壁ぎわの補正: 壁の向こうには粒が無いので濃さが半分以下になり、そのままだと壁に沿って水面の白い線が出る。
  // 格子点ごとに「粒が居られる側に入る重みの割合」の逆数を先に求めておき、毎フレームは掛けるだけにする
  const float cx = w * 0.5f, cy = h * 0.5f, R = (w < h ? w : h) * 0.5f;
  auto allowed = [&](float x, float y, float m) {  // 壁から m 以上内側か
    if (round) {
      const float dx = x - cx, dy = y - cy, rr = R - m;
      return rr > 0 && dx * dx + dy * dy <= rr * rr;
    }
    return x >= m && x <= w - m && y >= m && y <= h - m;
  };
  for (int j = 0; j < rows_; ++j)
    for (int i = 0; i < stride_; ++i) {
      const float x = (float)((i - pad_) * c_), y = (float)((j - pad_) * c_);
      uint8_t g = 32;
      if (!allowed(x, y, pr + rk)) {
        float total = 0, in = 0;
        for (int a = -6; a <= 6; ++a)
          for (int b = -6; b <= 6; ++b) {
            const float qx = a * rk / 6.0f, qy = b * rk / 6.0f;
            const float t = 1.0f - (qx * qx + qy * qy) / (rk * rk);
            if (t <= 0) continue;
            total += t * t;
            if (allowed(x + qx, y + qy, pr * 0.8f)) in += t * t;
          }
        const float k = in > total * 0.25f ? total / in : 4.0f;
        g = (uint8_t)(k * 32.0f > 127 ? 127 : k * 32.0f);
        if (!allowed(x, y, -0.5f)) g |= 0x80;  // 入れ物の外
      }
      gain_[j * stride_ + i] = g;
    }

  // 背景: 夜空のグラデーション（上は紫がかった紺、下は深い青緑）。RGB565 の段が見えないよう帯ごとに揺らす
  for (int b = 0; b < bands_; ++b) {
    const float t = (b + 0.5f) / bands_;
    const float dz = 0;
    bg_[b] = t < 0.55f ? mix565(20, 10, 56, 34, 18, 84, t / 0.55f, dz) : mix565(34, 18, 84, 10, 34, 80, (t - 0.55f) / 0.45f, dz);
    // 丸い縁の輪: 上はすみれ色、下は水色。左上は光が当たって明るい
    ring_[b * 2] = mix565(168, 140, 255, 70, 196, 255, t);
    ring_[b * 2 + 1] = mix565(112, 88, 220, 40, 150, 236, t);
    if (round) {
      const float dy = (b + 0.5f) * rh_ - cy;
      const float ringW = 4.0f, Ri = R - ringW;
      const float ho = fabsf(dy) < R ? sqrtf(R * R - dy * dy) : 0, hi = fabsf(dy) < Ri ? sqrtf(Ri * Ri - dy * dy) : 0;
      chord_[b * 4] = (int16_t)(cx - ho + 0.5f);
      chord_[b * 4 + 3] = (int16_t)(cx + ho + 0.5f);
      chord_[b * 4 + 1] = (int16_t)(hi > 0 ? cx - hi + 0.5f : cx);
      chord_[b * 4 + 2] = (int16_t)(hi > 0 ? cx + hi + 0.5f : cx);
    }
  }

  // 飾り: 月（三日月）と星。帯ごとの区間として持ち、背景を塗るときに一緒に塗る（水の後ろに正しく隠れる）
  for (int b = 0; b <= bands_; ++b) decorAt_[b] = 0;
  decorN_ = 0;
  {
    const float mx = round ? w * 0.27f : w * 0.86f, my = round ? h * 0.35f : h * 0.24f;
    const float mr = (w < h ? w : h) * (round ? 0.052f : 0.064f);
    const float ox = mx - mr * 0.46f, oy = my - mr * 0.30f, orr = mr * 0.90f;  // 欠けを作る丸
    for (int b = (int)((my - mr) / rh_); b <= (int)((my + mr) / rh_); ++b) {
      const float y = (b + 0.5f) * rh_;
      const float dy = y - my, dy2 = y - oy;
      if (fabsf(dy) >= mr) continue;
      const float hw = sqrtf(mr * mr - dy * dy);
      int x0 = (int)(mx - hw + 0.5f), x1 = (int)(mx + hw + 0.5f);
      if (fabsf(dy2) < orr) {
        const float hw2 = sqrtf(orr * orr - dy2 * dy2);
        const int c1 = (int)(ox + hw2 + 0.5f);  // 欠けの右の端
        if (c1 > x0) x0 = c1;
      }
      addDecor(b, x0, x1, 8);
    }
    uint32_t seed = 2463534242u;
    auto rnd = [&]() { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    const int stars = round ? 64 : 46;
    const int sz = rh_;
    for (int n = 0; n < stars; ++n) {
      const int x = (int)(rnd() % (uint32_t)(w - 8)) + 4;
      const int b = (int)(rnd() % (uint32_t)(bands_ - 4)) + 2;
      const int ph = (int)(rnd() & 7);
      if (n % 6 == 0) {  // 十字の大きな星
        addDecor(b - 1, x, x + sz, ph);
        addDecor(b, x - sz, x + 2 * sz, ph);
        addDecor(b + 1, x, x + sz, ph);
      } else if (n % 3 == 0) {
        addDecor(b, x, x + sz, ph);
      } else {
        addDecor(b, x, x + (sz > 2 ? 2 : 1), ph);
      }
    }
  }

  // 水の色
  rim_[0] = rgb565(170, 228, 255);
  rim_[1] = rgb565(255, 255, 255);
  rim_[2] = rgb565(120, 204, 255);
  shallow_ = rgb565(92, 190, 255);
  // 奥の色は 8 段。段の幅は奥ほど広い（水面の近くは細かく、底はゆったり）。段を細かくしすぎると、
  // 傾いた水では 1 行の中で色が何十回も変わり、区間の数（= 描画の呼び出し）が増える
  static const uint8_t kStep[8] = {9, 15, 21, 28, 36, 45, 55, 64};  // 半格子の単位での段の終わり
  static const uint8_t kBody[8][3] = {{62, 164, 250}, {48, 144, 244}, {36, 124, 236}, {28, 106, 224},
                                      {22, 90, 208},  {18, 76, 190},  {14, 62, 170},  {12, 50, 150}};
  for (int i = 0, lv = 0; i < 64; ++i) {
    while (lv < 7 && i >= kStep[lv]) ++lv;
    body_[i] = rgb565(kBody[lv][0], kBody[lv][1], kBody[lv][2]);
  }
  bx1_ = by1_ = -1;
  box_ = Rect();
  twinkle(0);
  return true;
}

void WaterView::touch(int y0, int y1) {
  if (!touched_) return;
  int a = y0 / rh_, b = y1 / rh_;
  if (y0 < 0) a = 0;
  if (b > bands_ - 1) b = bands_ - 1;
  for (; a <= b; ++a) touched_[a] = 1;
}

void WaterView::invalidate() {
  if (clean_) memset(clean_, 0, bands_);
}

void WaterView::twinkle(uint32_t nowMs) {
  if (!twinkleOn_) nowMs = 0;
  tick_ = nowMs / 120;
  palTick_ = nowMs / 150;  // 星の色を変える刻み
  nowMs = palTick_ * 150;
  for (int k = 0; k < 8; ++k) {
    const float b = trif(nowMs / 2400.0f + k / 8.0f);
    pal_[k] = mix565(74, 70, 140, 255, 255, 236, b * b);
  }
  pal_[8] = rgb565(255, 236, 150);
}

void WaterView::clear(uint32_t nowMs) {
  if (!f_) return;
  memset(f_, 0, (size_t)stride_ * rows_ * sizeof(uint16_t));
  bx1_ = by1_ = -1;
  box_ = Rect();
  foamN_ = 0;
  twinkle(nowMs);
}

void WaterView::build(const World& w, float gx, float gy, uint32_t nowMs) {
  if (!f_) return;
  twinkle(nowMs);
  memset(f_, 0, (size_t)stride_ * rows_ * sizeof(uint16_t));
  foamN_ = 0;
  const int n = w.count();
  if (n <= 0) {
    bx1_ = by1_ = -1;
    box_ = Rect();
    return;
  }
  const float* xs = w.xs();
  const float* ys = w.ys();
  const float* vx = w.vxs();
  const float* vy = w.vys();
  const float q = 4.0f / c_;
  const int qxMax = gw_ * 4 - 1, qyMax = gh_ * 4 - 1;
  const float fast = 0.22f * w.interactionRadius(), fast2 = fast * fast;
  const int S = s_, stride = stride_;
  int minx = qxMax, maxx = 0, miny = qyMax, maxy = 0;
  uint16_t* const org = f_ + (pad_ - k_) * stride + (pad_ - k_);
  for (int i = 0; i < n; ++i) {
    int qx = (int)(xs[i] * q), qy = (int)(ys[i] * q);
    if (qx < 0) qx = 0; else if (qx > qxMax) qx = qxMax;
    if (qy < 0) qy = 0; else if (qy > qyMax) qy = qyMax;
    if (qx < minx) minx = qx;
    if (qx > maxx) maxx = qx;
    if (qy < miny) miny = qy;
    if (qy > maxy) maxy = qy;
    uint16_t* dst = org + (qy >> 2) * stride + (qx >> 2);
    const uint8_t* st = stamp_ + (size_t)((qy & 3) * 4 + (qx & 3)) * S * S;
    for (int r = 0; r < S; ++r) {
      for (int k = 0; k < S; ++k) dst[k] = (uint16_t)(dst[k] + st[k]);
      dst += stride;
      st += S;
    }
    if ((i & 3) == 1 && foamN_ < kMaxFoam && vx[i] * vx[i] + vy[i] * vy[i] > fast2) {
      foam_[foamN_ * 2] = (int16_t)xs[i];
      foam_[foamN_ * 2 + 1] = (int16_t)ys[i];
      ++foamN_;
    }
  }
  // 水に浸かったおもちゃの下は粒が押しのけられて場に穴があく。そのままだと、おもちゃの周りに水面（白い縁と
  // 浅い色の輪）ができて、見た目が変なうえ区間の数も増える。浸かり具合に応じて、おもちゃの丸の中を水で埋める
  {
    const Toy* toys = w.toys();
    for (int t = 0; t < 64; ++t) {
      const Toy& ty = toys[t];
      if (!ty.alive || ty.wet < 0.12f) continue;
      const float amp = kT2 * 1.5f * (ty.wet > 0.4f ? 1.0f : ty.wet * 2.5f);
      const float r = ty.r * 1.05f, inv = 2.5f / (r * r);
      int ta = (int)((ty.x - r) / c_), tb = (int)((ty.x + r) / c_) + 1, tc = (int)((ty.y - r) / c_), td = (int)((ty.y + r) / c_) + 1;
      if (ta < 0) ta = 0;
      if (tc < 0) tc = 0;
      if (tb > gw_ - 1) tb = gw_ - 1;
      if (td > gh_ - 1) td = gh_ - 1;
      for (int j = tc; j <= td; ++j) {
        uint16_t* row = f_ + (j + pad_) * stride + pad_;
        const float dy = j * c_ - ty.y;
        for (int i = ta; i <= tb; ++i) {
          const float dx = i * c_ - ty.x;
          float k = (r * r - dx * dx - dy * dy) * inv;  // 中は 1、縁へ向けて 0
          if (k <= 0) continue;
          if (k > 1) k = 1;
          row[i] = (uint16_t)(row[i] + (int)(amp * k));
        }
      }
      if (ta * 4 < minx) minx = ta * 4;
      if (tb * 4 > maxx) maxx = tb * 4;
      if (tc * 4 < miny) miny = tc * 4;
      if (td * 4 > maxy) maxy = td * 4;
    }
  }
  // 値の入った格子の範囲（まわり 1 つは必ず空気）
  int i0 = (minx >> 2) - k_, i1 = (maxx >> 2) + k_ + 1, j0 = (miny >> 2) - k_, j1 = (maxy >> 2) + k_ + 1;
  if (i0 < 0) i0 = 0;
  if (j0 < 0) j0 = 0;
  if (i1 > gw_ - 1) i1 = gw_ - 1;
  if (j1 > gh_ - 1) j1 = gh_ - 1;
  bx0_ = i0; bx1_ = i1; by0_ = j0; by1_ = j1;
  box_.x0 = i0 * c_; box_.x1 = i1 * c_; box_.y0 = j0 * c_; box_.y1 = j1 * c_;
  box_.clamp(w_, h_);

  // 上（重力の反対）のとなり
  const float gl2 = gx * gx + gy * gy;
  upX_ = upY_ = 0;
  if (gl2 > 0.02f) {
    const float lim2 = 0.146f * gl2;  // sin(22.5°)² ≈ 0.146: 8 方向へ丸める
    if (gx * gx > lim2) upX_ = gx > 0 ? -1 : 1;
    if (gy * gy > lim2) upY_ = gy > 0 ? -1 : 1;
  }

  // 壁ぎわの補正と、空気からの距離（2 回の走査。たて・よこ 2、ななめ 3）
  for (int j = j0; j <= j1; ++j) {
    const int base = (j + pad_) * stride + pad_;
    for (int i = i0; i <= i1; ++i) {
      const int idx = base + i;
      const uint8_t g = gain_[idx];
      int f = f_[idx];
      if (g != 32) {
        f = (f * (g & 127)) >> 5;
        f_[idx] = (uint16_t)f;
        if (g & 0x80) continue;  // 入れ物の外（距離は最大のまま）
      }
      if (f < kT) { d_[idx] = 0; continue; }
      int d = d_[idx - 1] + 2;
      const int u = d_[idx - stride] + 2, ul = d_[idx - stride - 1] + 3, ur = d_[idx - stride + 1] + 3;
      if (u < d) d = u;
      if (ul < d) d = ul;
      if (ur < d) d = ur;
      d_[idx] = (uint8_t)(d > kWallD ? kWallD : d);
    }
  }
  for (int j = j1; j >= j0; --j) {
    const int base = (j + pad_) * stride + pad_;
    for (int i = i1; i >= i0; --i) {
      const int idx = base + i;
      int d = d_[idx];
      if (d == 0 || (gain_[idx] & 0x80)) continue;
      const int r = d_[idx + 1] + 2, dn = d_[idx + stride] + 2, dl = d_[idx + stride - 1] + 3, dr = d_[idx + stride + 1] + 3;
      if (r < d) d = r;
      if (dn < d) d = dn;
      if (dl < d) d = dl;
      if (dr < d) d = dr;
      d_[idx] = (uint8_t)d;
    }
  }
}

int WaterView::waterAt(int x, int y) const {
  if (!f_ || x < 0 || y < 0 || x >= w_ || y >= h_) return 0;
  const int f = f_[((y + c_ / 2) / c_ + pad_) * stride_ + (x + c_ / 2) / c_ + pad_];
  return f >= kT2 ? 2 : (f >= kT ? 1 : 0);
}

void WaterView::paint(Gfx& g, const Rect& rg) {
  lastSpans = 0;
  if (!f_ || rg.empty()) return;
  const int c = c_, rh = rh_, stride = stride_;
  static const int kTh[3] = {kT, kT1, kT2};
  int spans = 0;
  const bool palChanged = palTick_ != paintedPal_;
  paintedPal_ = palTick_;
  for (int yb = (rg.y0 / rh) * rh; yb <= rg.y1; yb += rh) {
    const int y0 = yb < rg.y0 ? rg.y0 : yb;
    const int y1 = yb + rh - 1 > rg.y1 ? rg.y1 : yb + rh - 1;
    const int hh = y1 - y0 + 1;
    const int band = yb / rh;
    int xa = rg.x0, xb = rg.x1 + 1;  // [xa, xb)
    const bool sky = bx1_ < bx0_ || yb / c + 1 < by0_ || yb / c > by1_;  // 水の無い行
    if (sky && clean_[band]) {
      // この行は前に背景で塗ったまま: 塗り直さない。星の色が変わったときだけ、星を塗る
      if (palChanged)
        for (int q = decorAt_[band]; q < decorAt_[band + 1]; ++q) {
          const Decor& dc = decor_[q];
          if (dc.pal >= 8) continue;
          const int a = dc.x0 < xa ? xa : dc.x0, b = dc.x1 > xb ? xb : dc.x1;
          if (b > a) { g.fillSpan(a, y0, b - a, hh, pal_[dc.pal]); ++spans; }
        }
      continue;
    }
    clean_[band] = sky ? 1 : 0;
    if (round_) {  // 丸い縁の輪。その外は描かない（丸い画面の外）
      const int16_t* ch = chord_ + band * 4;
      auto ringSpan = [&](int a, int b, uint16_t col) {
        if (a < rg.x0) a = rg.x0;
        if (b > rg.x1 + 1) b = rg.x1 + 1;
        if (b > a) { g.fillSpan(a, y0, b - a, hh, col); ++spans; }
      };
      ringSpan(ch[0], ch[1], ring_[band * 2]);
      ringSpan(ch[2], ch[3], ring_[band * 2 + 1]);
      if (xa < ch[1]) xa = ch[1];
      if (xb > ch[2]) xb = ch[2];
      if (xb <= xa) continue;
    }

    // 同じ色が続く間はためて、色が変わったら 1 回で塗る
    int runX0 = xa, runX1 = xa;
    uint16_t runC = 0;
    auto emit = [&](int a, int b, uint16_t col) {
      if (a < xa) a = xa;
      if (b > xb) b = xb;
      if (b <= a) return;
      if (runX1 > runX0 && col == runC && a == runX1) { runX1 = b; return; }
      if (runX1 > runX0) { g.fillSpan(runX0, y0, runX1 - runX0, hh, runC); ++spans; }
      runX0 = a;
      runX1 = b;
      runC = col;
    };
    const uint16_t bgc = bg_[band];
    const int dA = decorAt_[band], dB = decorAt_[band + 1];
    auto emitBg = [&](int a, int b) {
      for (int q = dA; q < dB; ++q) {
        const Decor& dc = decor_[q];
        if (dc.x1 <= a || (dc.pal == 8 && !showMoon)) continue;
        if (dc.x0 >= b) break;
        if (dc.x0 > a) emit(a, dc.x0, bgc);
        emit(dc.x0 > a ? dc.x0 : a, dc.x1 < b ? dc.x1 : b, pal_[dc.pal]);
        a = dc.x1 < b ? dc.x1 : b;
      }
      if (a < b) emit(a, b, bgc);
    };

    const int j = yb / c;
    const int sub = (yb - j * c) / rh;  // 0 = 格子の行の上半分、1 = 下半分
    if (sky) {
      emitBg(xa, xb);
    } else {
      // 水のありうる列だけ格子を歩く（外は背景）
      int ia = xa / c, ib = (xb - 1) / c;
      if (ia < bx0_) ia = bx0_;
      if (ib > bx1_ - 1) ib = bx1_ - 1;
      if (ia * c > xa) emitBg(xa, ia * c);
      const uint16_t* fa = f_ + (j + pad_) * stride + pad_;
      const uint16_t* fb = fa + stride;
      const uint8_t* dr = d_ + (j + sub + pad_) * stride + pad_;
      const uint16_t* fup = (sub ? fb : fa) - upY_ * stride - upX_;  // 上のとなり
      const uint16_t* fhere = sub ? fb : fa;
      const int wa = sub ? 1 : 3, wb = 4 - wa;
      int f0 = (fa[ia] * wa + fb[ia] * wb) >> 2;
      int x = ia * c;
      for (int i = ia; i <= ib; ++i, x += c) {
        const int f1 = (fa[i + 1] * wa + fb[i + 1] * wb) >> 2;
        const int k0 = (f0 >= kT) + (f0 >= kT1) + (f0 >= kT2), k1 = (f1 >= kT) + (f1 >= kT1) + (f1 >= kT2);
        if (k0 == 0 && k1 == 0) {
          emitBg(x, x + c);
        } else if (k0 == 3 && k1 == 3) {
          emit(x, x + c, body_[dr[i]]);
        } else {
          // 縁をまたぐ升: しきい値ごとに、またぐ位置を直線補間で求める
          const int iw = f0 > f1 ? i : i + 1;  // 水の側の格子点
          uint16_t rimC = rim_[2];
          if (fup[iw] < fhere[iw]) rimC = (((uint32_t)(iw + j * 5) + tick_) & 15) < 4 ? rim_[1] : rim_[0];  // 白いきらめきが水面を流れる
          auto emitK = [&](int a, int b, int k) {
            if (k == 0) emitBg(a, b);
            else emit(a, b, k == 1 ? rimC : (k == 2 ? shallow_ : body_[dr[iw]]));
          };
          if (k0 == k1) {
            emitK(x, x + c, k0);
          } else {
            const int df = f1 - f0;
            int xs = x;
            if (k0 < k1) {
              for (int k = k0; k < k1; ++k) {
                const int xc = x + ((kTh[k] - f0) * c + (df >> 1)) / df;
                emitK(xs, xc, k);
                xs = xc;
              }
            } else {
              for (int k = k0; k > k1; --k) {
                const int xc = x + ((f0 - kTh[k - 1]) * c + ((-df) >> 1)) / (-df);
                emitK(xs, xc, k);
                xs = xc;
              }
            }
            emitK(xs, x + c, k1);
          }
        }
        f0 = f1;
      }
      if (x < xb) emitBg(x > xa ? x : xa, xb);
    }
    if (runX1 > runX0) { g.fillSpan(runX0, y0, runX1 - runX0, hh, runC); ++spans; }
  }
  // このフレームに上から描かれる行は、次のフレームで塗り直す
  for (int b = 0; b < bands_; ++b)
    if (touched_[b]) { clean_[b] = 0; touched_[b] = 0; }
  lastSpans = spans;
}

}  // namespace sb
