#include "World.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include "Catalog.h"
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

namespace sb {

namespace {
// 物理の配列は毎小刻み何度も読み書きするので、機器では内部 RAM を優先する（大きな malloc は PSRAM へ行くことがあり遅い）
void* fastAlloc(size_t n) {
#if defined(ESP_PLATFORM)
  void* p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (p) return p;
#endif
  return malloc(n);
}
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
// 1/√x の近似（ニュートン 1 回で誤差 0.2% 以下）。ESP32-S3 は sqrt と割り算の命令が無く、ライブラリ呼び出しで重いため、
// 毎小刻み何千回も通る所はこれと掛け算だけで済ませる（実機 0.1.0 で 1 粒 1 小刻み ~30µs、PC の約 100 倍だった）
inline float rsqrtFast(float x) {
  union { float f; uint32_t i; } u;
  u.f = x;
  u.i = 0x5f3759dfu - (u.i >> 1);
  return u.f * (1.5f - 0.5f * x * u.f * u.f);
}
constexpr int kMaxNeighbors = 48;
}  // namespace

bool World::init(const Config& cfg) {
  release();
  cfg_ = cfg;
  const float s = cfg.scale;
  h_ = 14.0f * cfg.fluidScale;  // 近傍の半径（粒の「大きさ」を決める）。休んだときの間隔は約 0.47h
  pr_ = 0.38f * h_;        // 当たりの半径（壁・おもちゃ）
  g0_ = 0.22f * s;         // 1g のときの 1 小刻みあたりの加速
  vmax_ = 0.45f * h_;      // 1 小刻みで動ける最大（抜け・爆発を防ぐ）
  cap_ = cfg.capacity;
  limit_ = cap_;
  n_ = 0;

  size_t fb = sizeof(float) * (size_t)cap_;
  x_ = (float*)fastAlloc(fb);
  y_ = (float*)fastAlloc(fb);
  px_ = (float*)fastAlloc(fb);
  py_ = (float*)fastAlloc(fb);
  vx_ = (float*)fastAlloc(fb);
  vy_ = (float*)fastAlloc(fb);
  rho_ = (float*)fastAlloc(fb);
  gw_ = (int)ceilf(cfg.width / h_) + 2;
  gh_ = (int)ceilf(cfg.height / h_) + 2;
  cellStart_ = (uint16_t*)fastAlloc(sizeof(uint16_t) * (size_t)(gw_ * gh_ + 1));
  cellOf_ = (uint16_t*)fastAlloc(sizeof(uint16_t) * (size_t)cap_);
  sorted_ = (uint16_t*)fastAlloc(sizeof(uint16_t) * (size_t)cap_);
  toyCap_ = 64;
  toys_ = new Toy[toyCap_];
  maxToys_ = cfg.maxToys < toyCap_ ? cfg.maxToys : toyCap_;
  if (!x_ || !y_ || !px_ || !py_ || !vx_ || !vy_ || !rho_ || !cellStart_ || !cellOf_ || !sorted_) {
    release();
    return false;
  }
  memset(vx_, 0, fb);
  memset(vy_, 0, fb);
  memset(rho_, 0, fb);
  return true;
}

void World::release() {
  free(x_); free(y_); free(px_); free(py_); free(vx_); free(vy_); free(rho_);
  free(cellStart_); free(cellOf_); free(sorted_);
  x_ = y_ = px_ = py_ = vx_ = vy_ = rho_ = nullptr;
  cellStart_ = cellOf_ = sorted_ = nullptr;
  delete[] toys_;
  toys_ = nullptr;
  free(vx0_); free(vy0_); free(vvx_); free(vvy_); free(vrho_);
  vx0_ = vy0_ = vvx_ = vvy_ = vrho_ = nullptr;
  delete[] vToys_;
  vToys_ = nullptr;
  view_ = false;
  cap_ = n_ = 0;
}

bool World::enableView() {
  if (view_) return true;
  // 写しは 1 フレームに 1 回読むだけなので普通の malloc（機器では大きいものは PSRAM へ行き、内部 RAM を空けておける）
  const size_t fb = sizeof(float) * (size_t)cap_;
  vx0_ = (float*)malloc(fb);
  vy0_ = (float*)malloc(fb);
  vvx_ = (float*)malloc(fb);
  vvy_ = (float*)malloc(fb);
  vrho_ = (float*)malloc(fb);
  vToys_ = new Toy[toyCap_];
  if (!vx0_ || !vy0_ || !vvx_ || !vvy_ || !vrho_ || !vToys_) return false;
  view_ = true;
  publish();
  return true;
}

void World::publish() {
  if (!view_) return;
  const size_t b = sizeof(float) * (size_t)n_;
  memcpy(vx0_, x_, b);
  memcpy(vy0_, y_, b);
  memcpy(vvx_, vx_, b);
  memcpy(vvy_, vy_, b);
  memcpy(vrho_, rho_, b);
  for (int i = 0; i < toyCap_; ++i) vToys_[i] = toys_[i];
}

bool World::contain(float& x, float& y, float r, float& nx, float& ny) const {
  nx = ny = 0;
  if (cfg_.round) {
    const float cx = cfg_.width * 0.5f, cy = cfg_.height * 0.5f;
    const float R = (cfg_.width < cfg_.height ? cfg_.width : cfg_.height) * 0.5f - r;
    float dx = x - cx, dy = y - cy;
    float d2 = dx * dx + dy * dy;
    if (d2 <= R * R) return false;
    const float id = rsqrtFast(d2);
    nx = -dx * id;
    ny = -dy * id;
    x = cx + dx * id * R;
    y = cy + dy * id * R;
    return true;
  }
  bool hit = false;
  if (x < r) { x = r; nx += 1; hit = true; }
  if (x > cfg_.width - r) { x = cfg_.width - r; nx -= 1; hit = true; }
  if (y < r) { y = r; ny += 1; hit = true; }
  if (y > cfg_.height - r) { y = cfg_.height - r; ny -= 1; hit = true; }
  if (hit) {  // 角では 2 つの壁の法線を合わせる（角に引っかかる）
    float l = sqrtf(nx * nx + ny * ny);
    nx /= l;
    ny /= l;
  }
  return hit;
}

// ---- 格子 ---------------------------------------------------------------------------------
void World::buildGrid() {
  const int cells = gw_ * gh_;
  memset(cellStart_, 0, sizeof(uint16_t) * (size_t)(cells + 1));
  const float inv = 1.0f / h_;
  for (int i = 0; i < n_; ++i) {
    int cx = (int)(x_[i] * inv) + 1, cy = (int)(y_[i] * inv) + 1;
    cx = cx < 1 ? 1 : (cx > gw_ - 2 ? gw_ - 2 : cx);
    cy = cy < 1 ? 1 : (cy > gh_ - 2 ? gh_ - 2 : cy);
    uint16_t c = (uint16_t)(cy * gw_ + cx);
    cellOf_[i] = c;
    cellStart_[c + 1]++;
  }
  for (int c = 0; c < cells; ++c) cellStart_[c + 1] += cellStart_[c];
  // cellStart_[c] を書き込み位置として使い、あとで戻す
  for (int i = 0; i < n_; ++i) sorted_[cellStart_[cellOf_[i]]++] = (uint16_t)i;
  for (int c = cells; c > 0; --c) cellStart_[c] = cellStart_[c - 1];
  cellStart_[0] = 0;
}

// ---- 流体: 二重密度の緩和 -----------------------------------------------------------------
void World::relax() {
  const float h = h_, h2 = h * h, invH = 1.0f / h;
  const float dmax = 0.5f * h;
  int nb[kMaxNeighbors];
  float nq[kMaxNeighbors], nux[kMaxNeighbors], nuy[kMaxNeighbors];
  for (int s = 0; s < n_; ++s) {
    const int i = sorted_[s];  // 格子順に回る（メモリの近さ）
    const float xi = x_[i], yi = y_[i];
    const int c0 = cellOf_[i];
    float rho = 0, rhoN = 0;
    int m = 0;
    for (int oy = -1; oy <= 1; ++oy) {
      const int row = c0 + oy * gw_;
      const int b = cellStart_[row - 1], e = cellStart_[row + 2];  // 横に並んだ 3 マスは連続
      for (int k = b; k < e; ++k) {
        const int j = sorted_[k];
        if (j == i) continue;
        const float dx = x_[j] - xi, dy = y_[j] - yi;
        const float r2 = dx * dx + dy * dy;
        if (r2 >= h2 || r2 < 1e-8f) continue;
        const float ir = rsqrtFast(r2);
        const float q = 1.0f - r2 * ir * invH;
        const float q2 = q * q;
        rho += q2;
        rhoN += q2 * q;
        if (m < kMaxNeighbors) {
          nb[m] = j;
          nq[m] = q;
          nux[m] = dx * ir;
          nuy[m] = dy * ir;
          ++m;
        }
      }
    }
    rho_[i] = rho;
    const float P = k_ * (rho - rho0_);
    const float PN = kNear_ * rhoN;
    const float vxi = vx_[i], vyi = vy_[i];
    float dxi = 0, dyi = 0;
    for (int t = 0; t < m; ++t) {
      const float q = nq[t];
      const int j = nb[t];
      // 粘り（Clavet の粘性の衝撃を位置の差として入れる）: 近づく・離れる速さを少し打ち消す＝ぶつぶつ沸かない
      const float u = (vxi - vx_[j]) * nux[t] + (vyi - vy_[j]) * nuy[t];
      const float un = u * invH;  // 速さを h で割って大きさに依らない形にする
      float visc = q * (visc_ * un + (un > 0 ? viscQ_ * un * un : 0.0f)) * 0.5f * h;
      float D = (P * q + PN * q * q) * 0.5f + visc;
      D = clampf(D, -dmax, dmax);
      x_[j] += D * nux[t];
      y_[j] += D * nuy[t];
      dxi -= D * nux[t];
      dyi -= D * nuy[t];
    }
    x_[i] += dxi;
    y_[i] += dyi;
  }
}

// ---- おもちゃ -----------------------------------------------------------------------------
void World::collideToysWater() {
  const float invH = 1.0f / h_;
  const float spacing = 0.5f * h_;
  for (int ti = 0; ti < toyCap_; ++ti) {
    Toy& t = toys_[ti];
    if (!t.alive) continue;
    const float R = t.r + pr_;
    const float R2 = R * R;
    int x0 = (int)((t.x - R) * invH) + 1, x1 = (int)((t.x + R) * invH) + 1;
    int y0 = (int)((t.y - R) * invH) + 1, y1 = (int)((t.y + R) * invH) + 1;
    x0 = x0 < 1 ? 1 : x0;  y0 = y0 < 1 ? 1 : y0;
    x1 = x1 > gw_ - 2 ? gw_ - 2 : x1;  y1 = y1 > gh_ - 2 ? gh_ - 2 : y1;
    const float share = 1.0f / (1.0f + t.invMass);     // 粒子が動く割合
    const float toyShare = t.invMass * share;          // おもちゃが動く割合
    int touching = 0;
    float mvx = 0, mvy = 0;
    for (int cy = y0; cy <= y1; ++cy) {
      const int b = cellStart_[cy * gw_ + x0], e = cellStart_[cy * gw_ + x1 + 1];
      for (int k = b; k < e; ++k) {
        const int j = sorted_[k];
        float dx = x_[j] - t.x, dy = y_[j] - t.y;
        float d2 = dx * dx + dy * dy;
        if (d2 >= R2) continue;
        float d, nx, ny;
        if (d2 < 1e-8f) { nx = 0; ny = -1; d = 0; }
        else { const float id = rsqrtFast(d2); d = d2 * id; nx = dx * id; ny = dy * id; }
        const float pen = R - d;
        x_[j] += nx * pen * share;
        y_[j] += ny * pen * share;
        mvx -= nx * pen * toyShare;
        mvy -= ny * pen * toyShare;
        ++touching;
      }
    }
    if (touching) {
      // 押し合いをそのまま足すと 1 小刻みで大きく動きすぎるので上限を付ける
      const float lim = 0.35f * t.r;
      float ml = sqrtf(mvx * mvx + mvy * mvy);
      if (ml > lim) { mvx *= lim / ml; mvy *= lim / ml; }
      t.x += mvx;
      t.y += mvy;
      t.vx += mvx * 0.9f;
      t.vy += mvy * 0.9f;
    }
    // 浸かり具合（周りの面積に入る粒の数の割合）
    const float full = 0.5f * 3.14159f * R2 / (spacing * spacing);
    const float wet = clampf(touching / full, 0, 1);
    const float speed = sqrtf(t.vx * t.vx + t.vy * t.vy);
    if (t.wet < 0.08f && wet >= 0.2f && speed > 1.2f * cfg_.scale && t.hitCool <= 0) {
      float st = clampf((speed - 1.2f * cfg_.scale) / (4.0f * cfg_.scale), 0, 1);
      if (listener_.splash && splashCool_ <= 0) {
        listener_.splash(listener_.ctx, 0.3f + 0.7f * st);
        splashCool_ = 4;
      }
      t.hitCool = 4;
    }
    t.wet += (wet - t.wet) * 0.3f;
    if (t.wet > 0.02f) {  // 水の抵抗
      const float drag = 1.0f - 0.035f * t.wet;
      t.vx *= drag;
      t.vy *= drag;
      t.av *= 1.0f - 0.05f * t.wet;
    }
  }
}

void World::toyWalls(Toy& t) {
  float nx, ny;
  if (!contain(t.x, t.y, t.r, nx, ny)) return;
  const float vn = t.vx * nx + t.vy * ny;
  if (vn < 0) {
    const float impact = -vn;
    t.vx -= (1.0f + t.bounce) * vn * nx;
    t.vy -= (1.0f + t.bounce) * vn * ny;
    const float thr = 0.45f * cfg_.scale;
    if (impact > thr && t.hitCool <= 0) {
      if (listener_.toyHit) listener_.toyHit(listener_.ctx, t.kind, clampf((impact - thr) / (3.0f * cfg_.scale), 0, 1));
      t.hitCool = 5;
    }
  }
  // 転がり: 接点の滑り = 接線方向の速さ − ω r。摩擦で滑りを減らす（円板: 慣性 1/2 m r²）
  const float tx = -ny, ty = nx;
  const float vt = t.vx * tx + t.vy * ty;
  const float slip = vt - t.av * t.r;
  const float j = slip * t.friction / 3.0f;
  t.vx -= tx * j;
  t.vy -= ty * j;
  t.av += 2.0f * j / t.r;
}

void World::collideToys() {
  for (int a = 0; a < toyCap_; ++a) {
    Toy& A = toys_[a];
    if (!A.alive) continue;
    for (int b = a + 1; b < toyCap_; ++b) {
      Toy& B = toys_[b];
      if (!B.alive) continue;
      float dx = B.x - A.x, dy = B.y - A.y;
      const float R = A.r + B.r;
      float d2 = dx * dx + dy * dy;
      if (d2 >= R * R) continue;
      float d = sqrtf(d2);
      float nx = d > 1e-4f ? dx / d : 0, ny = d > 1e-4f ? dy / d : 1;
      const float pen = R - d;
      const float w = A.invMass + B.invMass;
      A.x -= nx * pen * A.invMass / w;
      A.y -= ny * pen * A.invMass / w;
      B.x += nx * pen * B.invMass / w;
      B.y += ny * pen * B.invMass / w;
      const float vrel = (B.vx - A.vx) * nx + (B.vy - A.vy) * ny;
      if (vrel < 0) {
        const float e = A.bounce < B.bounce ? A.bounce : B.bounce;
        const float jn = -(1.0f + e) * vrel / w;
        A.vx -= jn * A.invMass * nx;
        A.vy -= jn * A.invMass * ny;
        B.vx += jn * B.invMass * nx;
        B.vy += jn * B.invMass * ny;
        // 接する面のこすれで少し回す
        const float tx = -ny, ty = nx;
        const float vt = (B.vx - A.vx) * tx + (B.vy - A.vy) * ty;
        A.av += vt * 0.15f / A.r;
        B.av -= vt * 0.15f / B.r;
        const float thr = 0.5f * cfg_.scale;
        if (-vrel > thr && listener_.toyHit) {
          const float st = clampf((-vrel - thr) / (3.0f * cfg_.scale), 0, 1);
          if (A.hitCool <= 0) { listener_.toyHit(listener_.ctx, A.kind, st); A.hitCool = 5; }
          if (B.hitCool <= 0) { listener_.toyHit(listener_.ctx, B.kind, st * 0.8f); B.hitCool = 5; }
        }
      }
    }
  }
}

// ---- 1 小刻み ------------------------------------------------------------------------------
void World::substep() {
  float gx = gx_ * g0_ * gScale_, gy = gy_ * g0_ * gScale_;
  const float gl = sqrtf(gx * gx + gy * gy), gmax = 4.0f * g0_;
  if (gl > gmax) { gx *= gmax / gl; gy *= gmax / gl; }

  // 1) 重力と移動
  const float vmax2 = vmax_ * vmax_;
  for (int i = 0; i < n_; ++i) {
    float vx = vx_[i] + gx, vy = vy_[i] + gy;
    float v2 = vx * vx + vy * vy;
    if (v2 > vmax2) {
      float k = vmax_ / sqrtf(v2);
      vx *= k;
      vy *= k;
    }
    vx_[i] = vx;
    vy_[i] = vy;
    px_[i] = x_[i];
    py_[i] = y_[i];
    x_[i] += vx;
    y_[i] += vy;
  }
  for (int t = 0; t < toyCap_; ++t) {
    Toy& T = toys_[t];
    if (!T.alive) continue;
    T.vx += gx;
    T.vy += gy;
    float v2 = T.vx * T.vx + T.vy * T.vy;
    const float tv = 0.6f * T.r + vmax_;
    if (v2 > tv * tv) {
      float k = tv / sqrtf(v2);
      T.vx *= k;
      T.vy *= k;
    }
    T.x += T.vx;
    T.y += T.vy;
    T.ang += T.av;
    if (T.ang > 6.2831853f) T.ang -= 6.2831853f;
    if (T.ang < 0) T.ang += 6.2831853f;
    if (T.hitCool > 0) T.hitCool -= 1;
    if (T.bornFx > 0) T.bornFx -= 0.04f;
  }

  // 2) 流体の緩和とおもちゃ
  if (n_ > 0) {
    buildGrid();
    relax();
  }
  collideToys();
  if (n_ > 0) collideToysWater();
  for (int t = 0; t < toyCap_; ++t)
    if (toys_[t].alive) toyWalls(toys_[t]);

  // 3) 壁と速度の更新・音のための様子
  float speedSum = 0, impact = 0;
  const float gmag = sqrtf(gx * gx + gy * gy);
  const float wallR = pr_ * 0.8f;
  const float slapThr = 0.6f * gmag + 0.04f * h_;
  for (int i = 0; i < n_; ++i) {
    float nx, ny;
    if (contain(x_[i], y_[i], wallR, nx, ny)) {
      // 壁を打つ（ばしゃっ）: 壁へ向かう速さ（重力で押し付けている分は除く）
      const float vn = -(vx_[i] * nx + vy_[i] * ny);
      if (vn > slapThr) impact += vn - slapThr;
    }
    const float nvx = x_[i] - px_[i], nvy = y_[i] - py_[i];
    const float b2 = vx_[i] * vx_[i] + vy_[i] * vy_[i], a2 = nvx * nvx + nvy * nvy;
    const float before = b2 > 1e-12f ? b2 * rsqrtFast(b2) : 0.0f;
    const float after = a2 > 1e-12f ? a2 * rsqrtFast(a2) : 0.0f;
    const float lost = before - after - 1.1f * gmag - 0.04f * h_;  // 止まっているときに重力で毎回失う分は除く
    if (lost > 0) impact += 0.5f * lost;
    speedSum += after;
    vx_[i] = nvx * 0.998f;
    vy_[i] = nvy * 0.998f;
  }
  if (n_ > 0) {
    const float mean = speedSum / n_;
    const float raw = clampf(mean / (0.16f * h_) - 0.06f, 0, 1);
    flow_ += (raw - flow_) * 0.15f;
    // 跳ね: 一度に失った速さの合計（粒子数ではなく量で決める＝大波ほど大きい）
    const float sp = impact / (h_ * 0.6f);
    if (sp > dbgMaxSplash) dbgMaxSplash = sp;
    if (splashCool_ > 0) splashCool_ -= 1;
    if (bubbleCool_ > 0) bubbleCool_ -= 1;
    if (sp > 0.6f && splashCool_ <= 0 && listener_.splash) {
      listener_.splash(listener_.ctx, clampf((sp - 0.6f) / 3.0f, 0, 1));
      splashCool_ = 8;
    } else if (sp > 0.15f && bubbleCool_ <= 0 && listener_.bubble) {
      listener_.bubble(listener_.ctx, clampf(sp, 0, 1));
      bubbleCool_ = 5;
    }
  } else {
    flow_ *= 0.85f;
  }
}

// ---- 水を足す・敷く ------------------------------------------------------------------------
int World::addWater(float x, float y, int n, float spread) {
  int added = 0;
  const float ga = 2.39996323f;  // 黄金角（重ならないように渦巻きに並べる）
  float gx = gx_, gy = gy_;
  float gl = sqrtf(gx * gx + gy * gy);
  if (gl < 0.1f) { gx = 0; gy = 1; gl = 1; }
  for (int k = 0; k < n && n_ < limit_; ++k) {
    float rr = spread * sqrtf((k + 0.5f) / n);
    float a = k * ga;
    float px = x + cosf(a) * rr, py = y + sinf(a) * rr;
    float nx, ny;
    contain(px, py, pr_, nx, ny);
    const int i = n_++;
    x_[i] = px;
    y_[i] = py;
    // 重力の向きへ少し勢いを付けて出す
    vx_[i] = gx / gl * 0.8f * cfg_.scale;
    vy_[i] = gy / gl * 0.8f * cfg_.scale;
    px_[i] = px;
    py_[i] = py;
    rho_[i] = rho0_;
    ++added;
  }
  // 写しを使っているときは、増えた粒を写しにも載せる（同じフレームの描画・しぶきの計算が、写しに無い粒を読まないように）
  if (added && view_) publish();
  return added;
}

void World::fillWater(int n) {
  if (n > limit_) n = limit_;
  n_ = 0;
  float gx = gx_, gy = gy_;
  float gl = sqrtf(gx * gx + gy * gy);
  if (gl < 0.2f) { gx = 0; gy = 1; gl = 1; }
  gx /= gl;
  gy /= gl;
  const float s = 0.45f * h_;  // 休んだときの間隔より少し詰めて置く（すぐ落ち着く）
  const int cols = (int)(cfg_.width / s), rows = (int)(cfg_.height / s);
  const int total = cols * rows;
  float* key = (float*)malloc(sizeof(float) * (size_t)total);
  int* idx = (int*)malloc(sizeof(int) * (size_t)total);
  if (!key || !idx) { free(key); free(idx); return; }
  int m = 0;
  for (int r = 0; r < rows; ++r)
    for (int c = 0; c < cols; ++c) {
      float x = (c + 0.5f) * s + ((r & 1) ? 0.25f * s : 0), y = (r + 0.5f) * s;
      float tx = x, ty = y, nx, ny;
      if (contain(tx, ty, pr_, nx, ny)) continue;  // 入れ物の外は使わない
      key[m] = x * gx + y * gy;
      idx[m] = r * cols + c;
      ++m;
    }
  // 重力の向きの奥（下）から使う
  int* order = (int*)malloc(sizeof(int) * (size_t)m);
  if (order) {
    for (int i = 0; i < m; ++i) order[i] = i;
    std::sort(order, order + m, [&](int a, int b) { return key[a] > key[b]; });
    for (int k = 0; k < n && k < m; ++k) {
      const int id = idx[order[k]];
      const int r = id / cols, c = id % cols;
      const int i = n_++;
      x_[i] = px_[i] = (c + 0.5f) * s + ((r & 1) ? 0.25f * s : 0);
      y_[i] = py_[i] = (r + 0.5f) * s;
      vx_[i] = vy_[i] = 0;
      rho_[i] = rho0_;
    }
    free(order);
  }
  free(key);
  free(idx);
  if (view_) publish();
}

void World::setLimit(int n) {
  if (n < 0) n = 0;
  if (n > cap_) n = cap_;
  limit_ = n;  // 超えている分は呼ぶ側が trim() で少しずつ消す（一度に消えると不自然）
}

void World::trim(int n) {
  n_ -= n;
  if (n_ < 0) n_ = 0;
}

void World::stir(float x, float y, float dx, float dy, float rad) {
  const float r2 = rad * rad;
  const float lim = vmax_;
  float l = sqrtf(dx * dx + dy * dy);
  if (l > lim) { dx *= lim / l; dy *= lim / l; }
  for (int i = 0; i < n_; ++i) {
    const float ex = x_[i] - x, ey = y_[i] - y;
    const float d2 = ex * ex + ey * ey;
    if (d2 >= r2) continue;
    const float w = 1.0f - d2 / r2;
    // 次の小刻みの最初に速さとして使われる
    vx_[i] += dx * w * 0.7f;
    vy_[i] += dy * w * 0.7f;
  }
  for (int t = 0; t < toyCap_; ++t) {
    Toy& T = toys_[t];
    if (!T.alive) continue;
    const float ex = T.x - x, ey = T.y - y;
    const float rr = rad + T.r;
    if (ex * ex + ey * ey >= rr * rr) continue;
    T.vx += dx * 0.5f;
    T.vy += dy * 0.5f;
    T.av += (ex * dy - ey * dx) / (rr * rr) * 0.5f;
  }
}

int World::toyCount() const {
  int c = 0;
  for (int i = 0; i < toyCap_; ++i) c += toys_[i].alive ? 1 : 0;
  return c;
}

void World::setMaxToys(int n) {
  if (n < 1) n = 1;
  if (n > toyCap_) n = toyCap_;
  maxToys_ = n;
  // 多すぎる分は古いものから消す
  while (toyCount() > maxToys_) {
    int oldest = -1;
    for (int i = 0; i < toyCap_; ++i)
      if (toys_[i].alive && (oldest < 0 || toys_[i].born < toys_[oldest].born)) oldest = i;
    if (oldest < 0) break;
    toys_[oldest].alive = false;
  }
}

void World::clearToys() {
  for (int i = 0; i < toyCap_; ++i) toys_[i].alive = false;
}

int World::spawnToy(int kind, float a, float b) {
  int slot = -1;
  if (toyCount() < maxToys_) {
    for (int i = 0; i < toyCap_; ++i)
      if (!toys_[i].alive) { slot = i; break; }
  }
  if (slot < 0) {  // いっぱい: 一番古いものと入れ替える
    for (int i = 0; i < toyCap_; ++i)
      if (toys_[i].alive && (slot < 0 || toys_[i].born < toys_[slot].born)) slot = i;
  }
  if (slot < 0) return -1;
  const ToyKind& k = toyKind(kind);
  Toy& t = toys_[slot];
  t = Toy();
  t.alive = true;
  t.kind = (uint8_t)k.id;
  t.r = k.radius * cfg_.scale;
  const float spacing = 0.5f * h_;
  const float mass = k.density * 3.14159f * t.r * t.r / (spacing * spacing);
  t.invMass = 1.0f / (mass < 0.05f ? 0.05f : mass);
  t.bounce = k.bounce;
  t.friction = k.friction;
  t.bornFx = 1.0f;
  t.born = ++bornSerial_;
  t.ang = a * 6.2831853f;
  t.av = (b - 0.5f) * 0.1f;

  const float cx = cfg_.width * 0.5f, cy = cfg_.height * 0.5f;
  float gx = gx_, gy = gy_;
  const float gl = sqrtf(gx * gx + gy * gy);
  if (gl < 0.25f) {  // 平らに置いている: その場に「ぽん」と現れる
    float R = (cfg_.width < cfg_.height ? cfg_.width : cfg_.height) * 0.35f;
    float ang = a * 6.2831853f, rr = sqrtf(b) * R;
    t.x = cx + cosf(ang) * rr;
    t.y = cy + sinf(ang) * rr;
  } else {  // 上（重力の反対）から落ちてくる
    const float ux = -gx / gl, uy = -gy / gl;      // 上向き
    const float qx = -uy, qy = ux;                  // 横向き
    float ext;
    if (cfg_.round) ext = (cfg_.width < cfg_.height ? cfg_.width : cfg_.height) * 0.5f;
    else {
      const float ex = fabsf(ux) > 1e-3f ? (cfg_.width * 0.5f) / fabsf(ux) : 1e9f;
      const float ey = fabsf(uy) > 1e-3f ? (cfg_.height * 0.5f) / fabsf(uy) : 1e9f;
      ext = ex < ey ? ex : ey;
    }
    const float up = ext - t.r - 2.0f;
    const float side = (a - 0.5f) * ext * (cfg_.round ? 0.9f : 1.4f);
    t.x = cx + ux * up + qx * side;
    t.y = cy + uy * up + qy * side;
    t.vx = -ux * 0.6f * cfg_.scale + (b - 0.5f) * 0.6f * cfg_.scale;
    t.vy = -uy * 0.6f * cfg_.scale;
  }
  float nx, ny;
  contain(t.x, t.y, t.r, nx, ny);
  return slot;
}

int World::spawnToyAt(int kind, float x, float y, float rnd01) {
  const int slot = spawnToy(kind, rnd01, 0.5f);
  if (slot < 0) return slot;
  Toy& t = toys_[slot];
  t.x = x;
  t.y = y;
  t.vx = t.vy = 0;
  float nx, ny;
  contain(t.x, t.y, t.r, nx, ny);
  return slot;
}

}  // namespace sb
