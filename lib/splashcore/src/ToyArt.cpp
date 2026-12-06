#include "ToyArt.h"
#include <math.h>
#include "Catalog.h"
#include "Gfx.h"

// 絵の作り方（1 画素ごと）:
//   1. 形の距離 sil()（内側が負）で、外なら透過。
//   2. 部分ごとの地の色 baseAt()（輪のしま・さかなの帯とひれ・アヒルのくちばし）。
//   3. 素材の質感 material()（木目・金属の映り込み・ガラスの透け・石の粒・ゼリーの泡・鈴の割れ目・風船のつや・ピコの配線）。
//   4. 形のキャラクター decor()（顔・目・ほっぺ・宝石の面・内側の枠）。
//   5. 輪郭（素材ごとの色。暗い水の上でも明るい水の上でも形が読めるように必ず付ける）。
// 光の向きに頼る強い陰は焼き込まない（絵は回るので）。強いつやは App が回さずに上から足す。
// 種類ごとに 1 回しか走らないので sqrt や割り算を使ってよい（フレームの描画では使わない）。

namespace sb {
namespace {

struct Col { float r, g, b; };

inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline float minf(float a, float b) { return a < b ? a : b; }
inline float maxf(float a, float b) { return a > b ? a : b; }
inline float len(float x, float y) { return sqrtf(x * x + y * y); }
inline float sstep(float a, float b, float x) {  // x が a→b で 0→1（a > b なら逆向き）
  const float t = clamp01((x - a) / (b - a));
  return t * t * (3.0f - 2.0f * t);
}
inline Col mixc(Col a, Col b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
inline Col scale(Col a, float k) { return {a.r * k, a.g * k, a.b * k}; }
inline Col from565(uint16_t c) {
  return {(float)(((c >> 11) & 31) * 255 / 31), (float)(((c >> 5) & 63) * 255 / 63), (float)((c & 31) * 255 / 31)};
}
inline uint16_t to565(Col c) {
  const int r = c.r < 0 ? 0 : (c.r > 255 ? 255 : (int)c.r);
  const int g = c.g < 0 ? 0 : (c.g > 255 ? 255 : (int)c.g);
  const int b = c.b < 0 ? 0 : (c.b > 255 ? 255 : (int)c.b);
  uint16_t v = rgb565((uint8_t)r, (uint8_t)g, (uint8_t)b);
  if (v == kImageKey) v ^= 0x0020;  // 透過色とぶつかったら緑を 1 段ずらす
  return v;
}
inline float tri(float x) {  // 0→1→0 の三角波（周期 1）
  x -= floorf(x);
  return x < 0.5f ? 2.0f * x : 2.0f - 2.0f * x;
}
inline uint32_t hashi(int x, int y, uint32_t s) {
  uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + s * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
// 距離 d（内側が負）の形が画素を覆う割合。px = 1 画素の長さ
inline float cov(float d, float px) { return clamp01(0.5f - d / px); }

// ---- 形の距離（Inigo Quilez の 2D SDF を写した。y は上向きの式なので、呼ぶ側で v の符号を返す）----
float sdRoundBox(float x, float y, float bx, float by, float r) {
  const float qx = fabsf(x) - bx + r, qy = fabsf(y) - by + r;
  return len(maxf(qx, 0), maxf(qy, 0)) + minf(maxf(qx, qy), 0) - r;
}
float sdEllipse(float x, float y, float a, float b) {  // 近似（輪郭の近くで正しい）
  const float k1 = len(x / a, y / b);
  const float k2 = len(x / (a * a), y / (b * b));
  return k2 > 1e-5f ? k1 * (k1 - 1.0f) / k2 : -minf(a, b);
}
float sdSeg(float x, float y, float ax, float ay, float bx, float by) {
  const float pax = x - ax, pay = y - ay, bax = bx - ax, bay = by - ay;
  const float h = clamp01((pax * bax + pay * bay) / (bax * bax + bay * bay));
  return len(pax - bax * h, pay - bay * h);
}
float sdTri(float x, float y, float r) {  // 正三角形（重心が原点、上向き）
  const float k = 1.7320508f;
  x = fabsf(x) - r;
  y = y + r / k;
  if (x + k * y > 0) {
    const float nx = (x - k * y) * 0.5f, ny = (-k * x - y) * 0.5f;
    x = nx;
    y = ny;
  }
  x -= x < -2.0f * r ? -2.0f * r : (x > 0 ? 0 : x);
  return -len(x, y) * (y < 0 ? -1.0f : 1.0f);
}
float sdStar5(float x, float y, float r, float rf) {
  const float k1x = 0.809016994f, k1y = -0.587785252f;
  x = fabsf(x);
  float d = maxf(k1x * x + k1y * y, 0);
  x -= 2.0f * d * k1x;
  y -= 2.0f * d * k1y;
  d = maxf(-k1x * x + k1y * y, 0);
  x -= 2.0f * d * -k1x;
  y -= 2.0f * d * k1y;
  x = fabsf(x);
  y -= r;
  const float bax = rf * -k1y, bay = rf * k1x - 1.0f;
  float h = (x * bax + y * bay) / (bax * bax + bay * bay);
  h = h < 0 ? 0 : (h > r ? r : h);
  return len(x - bax * h, y - bay * h) * ((y * bax - x * bay) < 0 ? -1.0f : 1.0f);
}
float sdHeart(float x, float y) {  // 下の先が原点、高さ約 1
  x = fabsf(x);
  if (y + x > 1.0f) return len(x - 0.25f, y - 0.75f) - 0.35355339f;
  const float m = 0.5f * maxf(x + y, 0);
  const float d1 = x * x + (y - 1.0f) * (y - 1.0f), d2 = (x - m) * (x - m) + (y - m) * (y - m);
  return sqrtf(minf(d1, d2)) * (x - y < 0 ? -1.0f : 1.0f);
}
float sdRhombus(float x, float y, float bx, float by) {
  x = fabsf(x);
  y = fabsf(y);
  float h = ((bx - 2.0f * x) * bx - (by - 2.0f * y) * by) / (bx * bx + by * by);
  h = h < -1 ? -1 : (h > 1 ? 1 : h);
  const float d = len(x - 0.5f * bx * (1.0f - h), y - 0.5f * by * (1.0f + h));
  return d * ((x * by + y * bx - bx * by) < 0 ? -1.0f : 1.0f);
}
float sdHexagon(float x, float y, float r) {  // 上下が平ら
  const float kx = -0.866025404f, ky = 0.5f, kz = 0.577350269f;
  x = fabsf(x);
  y = fabsf(y);
  const float d = 2.0f * minf(kx * x + ky * y, 0);
  x -= d * kx;
  y -= d * ky;
  const float cx = x < -kz * r ? -kz * r : (x > kz * r ? kz * r : x);
  x -= cx;
  y -= r;
  return len(x, y) * (y < 0 ? -1.0f : 1.0f);
}
inline float smin(float a, float b, float k) {  // なめらかにつなぐ
  const float h = clamp01(0.5f + 0.5f * (b - a) / k);
  return b + (a - b) * h - k * h * (1.0f - h);
}

// ---- アヒルとさかなの部分 ----
inline float duckBeak(float u, float v) { return sdEllipse(u + 0.96f, v + 0.36f, 0.30f, 0.16f); }
inline float duckBody(float u, float v) {
  const float body = sdEllipse(u - 0.14f, v - 0.28f, 0.86f, 0.64f);
  const float head = len(u + 0.40f, v + 0.46f) - 0.52f;
  const float tail = len(u - 0.88f, v + 0.06f) - 0.22f;
  return smin(smin(body, head, 0.14f), tail, 0.22f);
}
inline float fishTail(float u, float v) {
  const float tx = -(u + 0.60f);  // 左へ伸びる
  const float d = maxf(maxf(-tx, tx - 0.60f), (fabsf(v) - (0.10f + tx * 0.98f)) * 0.72f);
  return maxf(d, -(len(u + 1.42f, v) - 0.36f));  // 切れ込み
}
inline float fishFins(float u, float v) {
  return minf(len(u - 0.02f, v + 0.50f) - 0.30f, len(u - 0.12f, v - 0.50f) - 0.22f);
}
inline float fishBody(float u, float v) { return sdEllipse(u - 0.14f, v, 0.80f, 0.60f); }

float sil(Shape s, float u, float v) {
  switch (s) {
    case Shape::Ball: return len(u, v) - 1.0f;
    case Shape::Box: return sdRoundBox(u, v, 0.88f, 0.88f, 0.24f);
    case Shape::Tri: return sdTri(u, -(v - 0.10f), 0.80f) - 0.20f;
    case Shape::Star: return sdStar5(u, -(v - 0.04f), 0.98f, 0.50f) - 0.15f;
    case Shape::Heart: return sdHeart(u / 1.72f, -v / 1.72f + 0.56f) * 1.72f - 0.05f;
    case Shape::Diamond: return sdRhombus(u, v, 0.84f, 1.16f) - 0.08f;
    case Shape::Hex: return sdHexagon(u, v, 0.90f) - 0.10f;
    case Shape::Ring: return fabsf(len(u, v) - 0.74f) - 0.30f;
    case Shape::Duck: return minf(duckBody(u, v), duckBeak(u, v));
    case Shape::Fish: return minf(minf(smin(fishBody(u, v), fishFins(u, v), 0.06f), fishTail(u, v)), 1e9f) - 0.03f;
    default: return len(u, v) - 1.0f;
  }
}

struct Art {
  Shape shape;
  Material mat;
  Col base, ink, outline, neon, cheek;
  float px;   // 絵の 1 画素の長さ（当たりの半径 = 1）。縁をなめらかにする幅
  float fp;   // 画面の 1 画素の長さ。線・目・輪郭の「これより細くしない」太さ（絵は画面より細かく描くことがある）
  float ow;   // 輪郭の太さ
  float lw;   // 細い線の太さの半分
  float knotU, knotV;
  uint32_t seed;
};

// ピコ（電子）の光る線の色。形ごとに色相を変える（同じ素材の 10 種を色でも見分ける）
const Col kNeon[(int)Shape::Count] = {
    {255, 80, 150}, {255, 150, 40}, {250, 240, 60}, {255, 210, 60}, {255, 100, 220},
    {60, 235, 255}, {80, 255, 130}, {90, 150, 255}, {190, 255, 60}, {60, 255, 210},
};

// ---- 2. 部分ごとの地の色 ----
Col baseAt(const Art& a, float u, float v) {
  const Col b = a.base;
  switch (a.shape) {
    case Shape::Ring: {  // 浮き輪のしま（上下左右の 4 か所）
      const float au = fabsf(u), av = fabsf(v);
      const float k = (au > av ? av / (au + 1e-4f) : au / (av + 1e-4f));  // 0（軸の上）〜1（斜め）
      return mixc(mixc(b, {255, 255, 255}, 0.78f), b, sstep(0.36f, 0.36f + 2.0f * a.fp, k));
    }
    case Shape::Fish: {
      if (fishBody(u, v) > 0.02f) return mixc(scale(b, 0.80f), a.neon, 0.25f);  // 尾とひれは濃い色
      const float s1 = fabsf(u - 0.12f + 0.20f * v * v) - 0.105f;                 // クマノミの帯
      const float s2 = fabsf(u + 0.44f + 0.15f * v * v) - 0.075f;
      return mixc(b, {255, 255, 255}, 0.82f * cov(minf(s1, s2), a.px));
    }
    case Shape::Duck: {
      if (duckBeak(u, v) < 0 && duckBody(u, v) > -0.02f) return {255, 146, 30};  // くちばし
      return b;
    }
    default: return b;
  }
}

// ---- 3. 素材の質感 ----
// t = 輪郭からの深さ（0 = 縁）。clear = true にすると、その画素は透ける（ガラスの中）
Col material(const Art& a, Col b, float u, float v, float t, bool& clear) {
  const float e = sstep(0.0f, 0.5f, t);  // 縁 0 → 中 1
  const Col white = {255, 255, 255};
  switch (a.mat) {
    case Material::Rubber: {  // つや消しでぽってり。縁をしっかり暗く、広くて弱い明るみ
      Col c = scale(b, 0.70f + 0.34f * e);
      c = mixc(c, white, 0.26f * sstep(0.62f, 0.10f, len(u + 0.30f, v + 0.36f)));
      return c;
    }
    case Material::Wood: {  // 木目（ゆらいだ年輪の線）と節
      Col c = scale(b, 0.84f + 0.20f * e);
      const float w = tri(v * 3.1f + 0.28f * tri(u * 1.6f + 0.2f) + (a.seed & 7) * 0.13f);
      c = scale(c, 1.0f - 0.34f * sstep(0.20f, 0.06f, w));          // 濃い筋
      c = mixc(c, {255, 236, 190}, 0.16f * sstep(0.70f, 1.0f, w));  // 明るい筋
      const float dk = len(u - 0.30f, (v + 0.22f) * 1.35f);         // 節
      if (dk < 0.36f) c = scale(c, 1.0f - 0.30f * sstep(0.34f, 0.10f, tri(dk * 7.0f)) - 0.25f * sstep(0.10f, 0.04f, dk));
      return c;
    }
    case Material::Metal: {  // 磨いた金属: 上は空の明るさ、地平線の暗い帯、下は床の照り返し
      // 地平線（暗い帯の始まり）は顔より下に置く（顔は明るい側に乗せて読めるようにする）
      const float s = v * 0.85f - (1.0f - e) * 0.30f + u * 0.12f - 0.36f;
      float L;
      if (s < -0.06f) L = 1.26f - 0.30f * sstep(-1.25f, -0.06f, s);
      else L = 0.46f + 0.56f * sstep(0.02f, 0.50f, s);
      L = L * (1.0f - cov(fabsf(s + 0.02f) - 0.045f, a.px) * 0.25f);
      Col c = scale(mixc(b, {200, 214, 236}, 0.35f), L);
      if (s >= -0.06f && s < 0.22f) c = mixc(c, {50, 70, 130}, 0.34f);  // 暗い帯は青く
      return scale(c, 0.80f + 0.20f * sstep(0.0f, 0.16f, t));
    }
    case Material::Glass: {  // 透ける: 縁の明るい帯と映り込みだけを描き、中は後ろの水が見える
      const float band = maxf(0.20f, 2.2f * a.fp);
      if (t < band) return mixc(white, b, 0.25f + 0.60f * sstep(0.0f, band, t));
      const float q = (u + v) * 0.7071f, r = (v - u) * 0.7071f;
      if (fabsf(q + 0.40f) < maxf(0.07f, 0.6f * a.fp) && fabsf(r) < 0.46f) return white;                 // 太い映り込み
      if (fabsf(q + 0.18f) < maxf(0.03f, 0.5f * a.fp) && fabsf(r + 0.05f) < 0.30f) return mixc(white, b, 0.25f);
      if (t < band + 0.16f && q > 0.42f) return mixc(b, white, 0.30f);                                   // 下の縁の照り返し
      clear = true;
      return b;
    }
    case Material::Plastic: {  // つやつや: 平らな明るい色、はっきりした陰、縁に沿った白いつや
      Col c = mixc(b, scale(b, 0.70f), 0.85f * sstep(0.22f, 0.36f, u * 0.55f + v * 0.75f + (0.45f - t) * 0.55f));
      if (a.shape == Shape::Duck || a.shape == Shape::Fish) {
        // 頭の周りに白い輪ができると大きな目に見えるので、体の上の小さな楕円にする
        const float hx = a.shape == Shape::Duck ? u - 0.20f : u - 0.02f, hy = a.shape == Shape::Duck ? v - 0.02f : v + 0.34f;
        c = mixc(c, white, 0.85f * cov(sdEllipse(hx, hy, 0.26f, 0.085f), a.px));
      } else {
        const float g = fabsf(t - maxf(0.21f, a.ow + 1.6f * a.fp)) - maxf(0.055f, 0.6f * a.fp);
        const float dir = -(u + v) * 0.7071f;
        c = mixc(c, white, 0.88f * cov(g, a.px) * sstep(0.22f, 0.36f, dir));
      }
      return c;
    }
    case Material::Stone: {  // 粒と割れ目とコケ
      const int hx = (int)floorf(u * 6.5f + 40.0f), hy = (int)floorf(v * 6.5f + 40.0f);
      const uint32_t h = hashi(hx, hy, a.seed);
      const float n = (h & 255) / 255.0f;
      float L = 0.84f + 0.26f * n;
      if (n < 0.05f) L = 0.66f;
      else if (n > 0.93f) L = 1.30f;
      Col c = scale(b, L * (0.74f + 0.30f * e));
      const float crack = minf(minf(sdSeg(u, v, 0.90f, -0.10f, 0.56f, 0.30f), sdSeg(u, v, 0.56f, 0.30f, 0.62f, 0.80f)),
                               sdSeg(u, v, 0.56f, 0.30f, 0.20f, 0.52f));  // 顔（真ん中）を避けて右下に
      c = scale(c, 1.0f - 0.55f * cov(crack - a.lw, a.px));
      const float moss = minf(len(u + 0.30f, v + 0.50f) - 0.30f, len(u - 0.10f, v + 0.66f) - 0.20f);
      if (moss < 0 && t > 0.5f * a.ow) {
        const Col green = (hashi(hx * 2 + 1, hy * 2, a.seed) & 3) ? Col{112, 178, 70} : Col{76, 140, 56};
        c = mixc(c, green, 0.9f * cov(moss, a.px));
      }
      return c;
    }
    case Material::Jelly: {  // ぷるぷる: 縁は濃く中は光がこもる。中に泡、上に大きなつや
      Col c = mixc(scale(b, 0.80f), mixc(b, white, 0.50f), sstep(0.0f, 0.62f, t));
      c = mixc(c, white, 0.22f * sstep(0.2f, 0.9f, (u + v) * 0.6f) * e);
      static const float kBub[3][3] = {{0.34f, 0.30f, 0.14f}, {-0.30f, 0.42f, 0.10f}, {0.12f, -0.28f, 0.08f}};
      for (const auto& bb : kBub) {
        const float d = len(u - bb[0], v - bb[1]) - bb[2];
        if (d < a.fp) {
          c = mixc(c, white, 0.22f * cov(d, a.px));
          c = mixc(c, white, 0.60f * cov(fabsf(d + 0.5f * a.fp) - 0.5f * a.fp, a.px));
        }
      }
      const float hl = sdEllipse(u + 0.24f, v + 0.46f, 0.36f, 0.17f);
      if (t > a.ow) c = mixc(c, white, 0.72f * sstep(0.03f, -0.06f, hl));
      return c;
    }
    case Material::Bell: {  // 鈴: 金の照り、真ん中の帯、下の割れ目と両端の穴
      Col c = scale(b, 0.70f + 0.46f * e);
      c = mixc(c, {150, 84, 20}, 0.50f * sstep(-0.15f, 1.0f, v + 0.3f * u));  // 下は深い真鍮の色
      c = mixc(c, {255, 252, 220}, 0.62f * sstep(0.62f, 0.10f, len(u + 0.30f, v + 0.40f)));
      const float band = fabsf(fabsf(v + 0.04f) - 0.075f) - a.lw;
      c = scale(c, 1.0f - 0.42f * cov(band, a.px));
      const float slit = minf(sdSeg(u, v, -0.40f, 0.50f, 0.40f, 0.50f) - maxf(0.05f, 0.55f * a.fp),
                              minf(len(u + 0.40f, v - 0.50f), len(u - 0.40f, v - 0.50f)) - maxf(0.13f, 1.1f * a.fp));
      c = mixc(c, {44, 26, 10}, cov(slit, a.px));
      return c;
    }
    case Material::Balloon: {  // ぱんぱんでつやつや: 大きな楕円のつや、下は濃い色
      Col c = scale(b, 0.86f + 0.20f * e);
      c = mixc(c, scale(b, 0.66f), 0.75f * sstep(0.30f, 1.0f, u * 0.55f + v * 0.80f));
      const float x = u + 0.36f, y = v + 0.40f;
      const float hl = sdEllipse(x * 0.82f + y * 0.57f, -x * 0.57f + y * 0.82f, 0.15f, 0.30f);
      if (t > a.ow + a.fp) c = mixc(c, white, 0.85f * cov(hl, a.px));
      return c;
    }
    case Material::Chip:
    default: {  // ピコ: 暗い基板に光る配線とはんだの点
      Col c = mixc({10, 12, 34}, {30, 34, 78}, e);
      const float glow = fabsf(t - (a.ow + 1.6f * a.fp)) - 0.5f * a.fp;  // 輪郭の内側の光の線
      c = mixc(c, scale(a.neon, 0.55f), cov(glow, a.px));
      const float cs = 0.46f;
      const float gu = u / cs + 8.5f, gv = v / cs + 8.5f;
      const int ix = (int)floorf(gu), iy = (int)floorf(gv);
      const float fu = (gu - ix - 0.5f) * cs, fv = (gv - iy - 0.5f) * cs;  // 升目の中心からのずれ
      const uint32_t h = hashi(ix, iy, a.seed);
      const float lw = maxf(0.035f, 0.5f * a.fp);
      float d = 1e9f;
      switch (h & 3) {
        case 0: d = fabsf(fv); break;
        case 1: d = fabsf(fu); break;
        case 2: d = minf(fu > 0 ? fabsf(fv) : 1e9f, fv > 0 ? fabsf(fu) : 1e9f); break;
        default: break;
      }
      if (t > a.ow + 3.0f * a.fp) {
        c = mixc(c, scale(a.neon, 0.80f), cov(d - lw, a.px));
        if ((h & 3) >= 2) {
          const float node = len(fu, fv) - maxf(0.085f, 1.0f * a.fp);
          c = mixc(c, mixc(a.neon, white, 0.5f), cov(node, a.px));
        }
      }
      return c;
    }
  }
}

// ---- 4. 顔 ----
// style: 0 にっこり、1 まっすぐ、2 あけた口、3 ちいさな口、4 ねむい
void face(const Art& a, float u, float v, float cx, float cy, float s, int style, bool cheeks, Col& c, bool& clear) {
  const float x = u - cx, y = v - cy;
  if (x * x + y * y > 0.55f * s * s) return;
  const float ax = fabsf(x);
  const Col white = {255, 255, 255};
  if (cheeks) {
    const float m = 0.62f * cov(sdEllipse(ax - 0.50f * s, y - 0.15f * s, 0.15f * s, 0.095f * s), a.px);
    if (m > 0) {
      c = mixc(c, a.cheek, m);
      if (m > 0.3f) clear = false;
    }
  }
  const float er = maxf(0.115f * s, 0.95f * a.fp);
  const float ex = maxf(0.30f * s, er + 1.0f * a.fp);
  const float ey = -0.07f * s;
  float m;
  if (style == 4) m = cov(sdSeg(ax, y, ex - er, ey, ex + er, ey) - maxf(0.04f * s, 0.5f * a.fp), a.px);
  else m = cov(len(ax - ex, y - ey) - er, a.px);
  if (m > 0) {
    c = mixc(c, a.ink, m);
    if (m > 0.3f) clear = false;
    if (style != 4 && er > 1.7f * a.fp) {  // 目の光
      const float sx = x < 0 ? -ex : ex;
      c = mixc(c, white, cov(len(x - sx + 0.34f * er, y - ey + 0.34f * er) - 0.36f * er, a.px));
    }
  }
  const float lw = maxf(0.042f * s, 0.5f * a.fp);
  float d;
  switch (style) {
    case 0: d = y > 0.12f * s ? fabsf(len(x, y - 0.10f * s) - 0.16f * s) - lw : 1e9f; break;
    case 1: d = sdSeg(x, y, -0.10f * s, 0.20f * s, 0.10f * s, 0.20f * s) - lw; break;
    case 2: d = maxf(len(x, y - 0.11f * s) - 0.17f * s, -(y - 0.11f * s)); break;
    case 3: d = y > 0.13f * s ? fabsf(len(x, y - 0.12f * s) - 0.09f * s) - lw : 1e9f; break;
    default: d = fabsf(len(x, y - 0.22f * s) - 0.06f * s) - lw; break;
  }
  m = cov(d, a.px);
  if (m > 0) {
    c = mixc(c, a.ink, m);
    if (m > 0.3f) clear = false;
  }
}

void decor(const Art& a, float u, float v, float t, Col& c, bool& clear) {
  const Col white = {255, 255, 255};
  const bool cheeks = a.mat != Material::Chip && a.mat != Material::Stone && a.mat != Material::Metal;
  // 鈴は下に割れ目があるので顔を上へ寄せる
  const float up = a.mat == Material::Bell ? -0.20f : 0.0f;
  const float fs = a.mat == Material::Bell ? 0.85f : 1.0f;
  auto engrave = [&](float d) {  // 彫った線
    const float m = cov(fabsf(d) - a.lw, a.px);
    if (m > 0 && !clear) c = mixc(c, a.mat == Material::Chip ? a.neon : scale(c, 0.62f), 0.8f * m);
  };
  switch (a.shape) {
    case Shape::Ball: face(a, u, v, 0, 0.06f + up, 1.0f * fs, 0, cheeks, c, clear); break;
    case Shape::Box:
      engrave(sdRoundBox(u, v, 0.64f, 0.64f, 0.14f));
      face(a, u, v, 0, 0.02f + up * 0.6f, 0.82f * fs, 1, cheeks, c, clear);
      break;
    case Shape::Tri: face(a, u, v, 0, 0.26f + up * 0.5f, 0.72f * fs, 3, cheeks, c, clear); break;
    case Shape::Star: face(a, u, v, 0, 0.06f + up * 0.4f, 0.70f * fs, 2, cheeks, c, clear); break;
    case Shape::Heart: face(a, u, v, 0, -0.10f + up * 0.5f, 0.80f * fs, 0, cheeks, c, clear); break;
    case Shape::Diamond: {  // 宝石の面
      const float di = sdRhombus(u, v, 0.42f, 0.58f);
      if (!clear) {
        if (di < 0) c = mixc(c, white, 0.30f);
        else c = mixc(c, (u < 0) == (v < 0) ? (u < 0 ? white : Col{0, 0, 30}) : c, u < 0 ? 0.20f : 0.24f);
      }
      float line = fabsf(di) - a.lw;
      if (di > 0) line = minf(line, minf(fabsf(u), fabsf(v)) - a.lw);
      const float m = cov(line, a.px);
      if (m > 0 && t > a.ow) {
        c = mixc(c, a.mat == Material::Chip ? a.neon : mixc(c, white, 0.75f), m);
        if (m > 0.4f) clear = false;
      }
      break;
    }
    case Shape::Hex:
      engrave(sdHexagon(u, v, 0.66f) - 0.06f);
      face(a, u, v, 0, 0.04f + up * 0.6f, 0.76f * fs, 4, cheeks, c, clear);
      break;
    case Shape::Ring: break;
    case Shape::Duck: {
      // 羽（下半分の弧）
      const float wing = sdEllipse(u - 0.30f, v - 0.26f, 0.40f, 0.27f);
      if (v > 0.22f) engrave(wing);
      // くちばしの合わせ目
      if (u < -0.84f && duckBeak(u, v) < -a.lw) {
        const float m = cov(fabsf(v + 0.35f) - a.lw * 0.8f, a.px);
        if (m > 0) { c = mixc(c, {150, 70, 10}, 0.8f * m); clear = false; }
      }
      // ほっぺ
      if (cheeks) {
        const float m = 0.60f * cov(sdEllipse(u + 0.30f, v + 0.30f, 0.15f, 0.10f), a.px);
        if (m > 0) { c = mixc(c, a.cheek, m); if (m > 0.3f) clear = false; }
      }
      // 目（黒目に光）
      const float er = maxf(0.125f, 1.05f * a.fp);
      const float m = cov(len(u + 0.50f, v + 0.58f) - er, a.px);
      if (m > 0) {
        c = mixc(c, a.ink, m);
        if (m > 0.3f) clear = false;
        if (er > 1.5f * a.fp) c = mixc(c, white, cov(len(u + 0.50f + 0.36f * er, v + 0.58f + 0.36f * er) - 0.40f * er, a.px));
      }
      break;
    }
    case Shape::Fish: {
      if (fishBody(u, v) < 0) {
        // えら
        if (u < 0.36f && fabsf(v) < 0.34f) engrave(len(u - 0.62f, v) - 0.40f);
        // ほっぺ
        if (cheeks) {
          const float m = 0.60f * cov(sdEllipse(u - 0.50f, v - 0.22f, 0.13f, 0.085f), a.px);
          if (m > 0) { c = mixc(c, a.cheek, m); if (m > 0.3f) clear = false; }
        }
        // 口
        if (u > 0.74f) {
          const float m = cov(fabsf(len(u - 0.90f, v - 0.10f) - 0.12f) - a.lw, a.px);
          if (m > 0 && v > 0.12f) { c = mixc(c, a.ink, m); if (m > 0.3f) clear = false; }
        }
      }
      // 目（白目と黒目と光）
      const float er = maxf(0.20f, 1.9f * a.fp);
      const float dEye = len(u - 0.50f, v + 0.14f) - er;
      if (dEye < a.fp) {
        float m = cov(dEye, a.px);
        c = mixc(c, a.ink, m);
        m = cov(dEye + maxf(0.05f, 0.8f * a.fp), a.px);
        c = mixc(c, a.mat == Material::Chip ? Col{10, 12, 34} : white, m);
        const float pr = er * 0.54f;
        c = mixc(c, a.mat == Material::Chip ? a.neon : a.ink, cov(len(u - 0.54f, v + 0.13f) - pr, a.px));
        if (pr > 1.3f * a.fp) c = mixc(c, white, cov(len(u - 0.54f + 0.4f * pr, v + 0.13f + 0.4f * pr) - 0.42f * pr, a.px));
        clear = false;
      }
      break;
    }
    default: break;
  }
}

void setup(Art& a, int kind, float radiusPx, float detail) {
  const ToyKind& k = toyKind(kind);
  a.shape = k.shape;
  a.mat = k.material;
  a.base = from565(k.color);
  a.px = 1.0f / radiusPx;
  a.fp = detail / radiusPx;
  a.ow = maxf(0.085f, 1.05f * a.fp);
  a.lw = maxf(0.028f, 0.5f * a.fp);
  a.seed = (uint32_t)kind * 2654435761u + 17u;
  a.cheek = {255, 124, 150};
  a.neon = mixc(a.base, kNeon[(int)k.shape], 0.75f);
  const float lum = (0.30f * a.base.r + 0.59f * a.base.g + 0.11f * a.base.b) / 255.0f;
  a.ink = lum > 0.36f ? Col{36, 26, 50} : Col{250, 250, 255};
  a.outline = mixc(scale(a.base, 0.30f), {20, 14, 44}, 0.45f);
  switch (a.mat) {
    case Material::Jelly: a.outline = scale(a.base, 0.50f); break;
    case Material::Glass: a.outline = scale(a.base, 0.52f); a.ink = scale(a.base, 0.30f); break;
    case Material::Balloon: a.outline = scale(a.base, 0.42f); break;
    case Material::Metal: a.outline = {30, 34, 56}; break;
    case Material::Chip: a.outline = a.neon; a.ink = mixc(a.neon, {255, 255, 255}, 0.55f); break;
    default: break;
  }
  // 風船の結び目: 形のいちばん下
  a.knotU = (a.shape == Shape::Duck || a.shape == Shape::Fish) ? 0.14f : 0.0f;
  a.knotV = 1.25f;
  for (float v = 1.30f; v > 0; v -= 0.02f)
    if (sil(a.shape, a.knotU, v) <= 0) { a.knotV = v; break; }
}

// 1 画素。透けるなら false
bool shade(const Art& a, float u, float v, Col& out) {
  const float d = sil(a.shape, u, v);
  if (d > -0.2f * a.px) {  // ちょうど縁に乗る 1 画素（丸の上下左右の出っ張り）は外にする
    if (a.mat == Material::Balloon && d > 0) {  // 結び目（輪郭の外に出る小さな三角）
      const float y = v - a.knotV;
      if (y > -0.06f && y < 0.20f && fabsf(u - a.knotU) < 0.03f + (y + 0.06f) * 0.62f) {
        out = scale(a.base, y > 0.13f ? 0.50f : 0.74f);
        return true;
      }
    }
    return false;
  }
  const float t = -d;
  bool clear = false;
  Col c = material(a, baseAt(a, u, v), u, v, t, clear);
  decor(a, u, v, t, c, clear);
  const float inner = clamp01((t - a.ow) / a.px + 0.5f);  // 輪郭の帯 0 → 中 1
  if (inner < 1.0f) {
    if (clear && inner > 0.5f) return false;
    out = mixc(a.outline, c, clear ? 0.0f : inner);
    return true;
  }
  if (clear) return false;
  out = c;
  return true;
}

}  // namespace

int toyArtSize(float radiusPx) { return 2 * (int)ceilf(radiusPx * 1.5f) + 3; }

void toyArtKnot(int kind, float& u, float& v) {
  Art a;
  setup(a, kind, 10.0f, 1.0f);
  u = a.knotU;
  v = a.knotV + 0.20f;
}

void paintToyArt(int kind, float radiusPx, uint16_t* out, int size, int y0, int y1, float detail) {
  Art a;
  setup(a, kind, radiusPx, detail);
  const float c = (size - 1) * 0.5f;
  for (int y = y0; y < y1; ++y) {
    const float v = (y - c) * a.px;
    uint16_t* row = out + (size_t)y * size;
    for (int x = 0; x < size; ++x) {
      const float u = (x - c) * a.px;
      Col col;
      row[x] = shade(a, u, v, col) ? to565(col) : kImageKey;
    }
  }
}

}  // namespace sb
