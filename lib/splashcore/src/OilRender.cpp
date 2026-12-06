#include "OilRender.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

namespace sb {

namespace {
// 毎フレーム全体を読み書きするものは、機器では内部 RAM を優先する（合わせて 40KB ほど。無ければ PSRAM）
void* fastAlloc(size_t n) {
#if defined(ESP_PLATFORM)
  void* p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (p) return p;
#endif
  return malloc(n);
}

// 濃さの単位: 粒 1 つの真ん中が kPeak
constexpr int kPeak = 240;
constexpr int kT0 = 100;       // これ以上がしずく（縁の半透明の始まり）
constexpr int kT1 = 135;       // 縁の半透明の終わり
constexpr int kT2 = 195;       // 縁どりの内側
constexpr int kDeep = 340;     // これより濃い所（たまりの奥）は、つやを付けない（粒のでこぼこを見せない）
constexpr float kStampR = 7.0f;   // 粒 1 つが濃さを足す半径（オイルの単位）
constexpr float kFrame = 6.0f;    // 四角い器の枠の太さ（px）

struct C3 { float r, g, b; };
inline C3 rgb(uint32_t c) { return {(float)((c >> 16) & 255), (float)((c >> 8) & 255), (float)(c & 255)}; }
inline C3 mix(const C3& a, const C3& b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
inline C3 mul(const C3& a, float k) { return {a.r * k, a.g * k, a.b * k}; }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
// 明るさを変える（k > 1 は白へ、k < 1 は黒へ寄せる）
inline C3 lit(const C3& a, float k) {
  if (k <= 1.0f) return mul(a, k < 0 ? 0 : k);
  const float t = k - 1.0f > 1.0f ? 1.0f : k - 1.0f;
  return mix(a, {255, 255, 255}, t);
}
// RGB565 へ。d は 0..1 の網目（段が見えないように散らす）
inline uint16_t to565(const C3& c, float d) {
  int r = (int)(clampf(c.r, 0, 255) * (31.0f / 255.0f) + d);
  int g = (int)(clampf(c.g, 0, 255) * (63.0f / 255.0f) + d);
  int b = (int)(clampf(c.b, 0, 255) * (31.0f / 255.0f) + d);
  if (r > 31) r = 31;
  if (g > 63) g = 63;
  if (b > 31) b = 31;
  uint16_t v = (uint16_t)((r << 11) | (g << 5) | b);
  return v == kImageKey ? (uint16_t)(v ^ 0x0020) : v;
}
const float kBayer[16] = {0 / 16.f, 8 / 16.f, 2 / 16.f, 10 / 16.f, 12 / 16.f, 4 / 16.f, 14 / 16.f, 6 / 16.f,
                          3 / 16.f, 11 / 16.f, 1 / 16.f, 9 / 16.f, 15 / 16.f, 7 / 16.f, 13 / 16.f, 5 / 16.f};

// 2 色の平均（RGB565 のまま）
inline uint16_t avg565(uint16_t a, uint16_t b) { return (uint16_t)(((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1) + (a & b & 0x0821)); }

const uint32_t kMarkCol[3] = {0xFFCE46, 0x60D2FF, 0xFF86B4};   // 帯の 3 つの印（あめ玉の色: App のボタンと同じ）
}  // namespace

void OilView::release() {
  free(bg_); free(f_); free(t_); free(stamp_); free(cur_); free(prev_); free(mark_); free(rowSpan_); free(line_); free(fl_); free(inner_);
  bg_ = nullptr;
  f_ = t_ = nullptr;
  stamp_ = cur_ = prev_ = mark_ = nullptr;
  rowSpan_ = nullptr;
  line_ = nullptr;
  fl_ = nullptr;
  inner_ = nullptr;
}

bool OilView::init(int w, int h, bool round, float unit, bool bottomMarks) {
  release();
  w_ = w;
  h_ = h;
  round_ = round;
  u_ = unit;
  marks_ = bottomMarks;
  const float rk = kStampR * unit;
  c_ = 2 * (int)(unit * 2.0f + 0.5f);        // 升の間隔: 4 単位くらい（CoreS3 4px、StopWatch 6px）
  if (c_ < 4) c_ = 4;
  k_ = (int)ceilf(rk / c_);
  pad_ = k_ + 1;
  s_ = 2 * k_ + 2;
  gw_ = (w + c_ - 1) / c_;
  gh_ = (h + c_ - 1) / c_;
  stride_ = gw_ + 1 + 2 * pad_;
  rows_ = gh_ + 1 + 2 * pad_;
  const size_t nodes = (size_t)stride_ * rows_, cells = (size_t)gw_ * gh_;
  bg_ = (uint16_t*)malloc(sizeof(uint16_t) * (size_t)w * h);
  f_ = (uint16_t*)fastAlloc(nodes * sizeof(uint16_t));
  t_ = (uint16_t*)fastAlloc(nodes * sizeof(uint16_t));
  stamp_ = (uint8_t*)fastAlloc((size_t)16 * s_ * s_);
  cur_ = (uint8_t*)fastAlloc(cells);
  prev_ = (uint8_t*)fastAlloc(cells);
  mark_ = (uint8_t*)fastAlloc(cells);
  rowSpan_ = (int16_t*)malloc(sizeof(int16_t) * gh_ * 2);
  line_ = (uint16_t*)fastAlloc(sizeof(uint16_t) * (size_t)(gw_ * c_) * c_);
  fl_ = (int32_t*)fastAlloc(sizeof(int32_t) * (size_t)(gw_ + 2) * 3);
  inner_ = (int16_t*)malloc(sizeof(int16_t) * (size_t)h * 2);
  if (!bg_ || !f_ || !t_ || !stamp_ || !cur_ || !prev_ || !mark_ || !rowSpan_ || !line_ || !fl_ || !inner_) {
    release();
    return false;
  }
  memset(f_, 0, nodes * sizeof(uint16_t));
  memset(t_, 0, nodes * sizeof(uint16_t));
  memset(cur_, 0, cells);
  memset(prev_, 0, cells);
  memset(mark_, 0, cells);
  // 足し込みの型: 粒が升の中のどこにあるか（4×4 通り）ごとに、まわりの格子点への重み (1 - r²/rk²)²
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
  // 丸い画面: 升の行ごとに、円にかかる升の範囲
  const float cx = w * 0.5f, cy = h * 0.5f, R = w * 0.5f;
  for (int j = 0; j < gh_; ++j) {
    int a = 0, b = gw_ - 1;
    if (round) {
      const float y0 = j * c_ - cy, y1 = (j + 1) * c_ - cy;
      const float dy = (y0 < 0 && y1 > 0) ? 0 : (fabsf(y0) < fabsf(y1) ? fabsf(y0) : fabsf(y1));
      if (dy >= R) { a = 1; b = 0; }
      else {
        const float hx = sqrtf(R * R - dy * dy);
        a = (int)floorf((cx - hx) / c_);
        b = (int)floorf((cx + hx) / c_);
        if (a < 0) a = 0;
        if (b > gw_ - 1) b = gw_ - 1;
      }
    }
    rowSpan_[j * 2] = (int16_t)a;
    rowSpan_[j * 2 + 1] = (int16_t)b;
  }
  // 画素の行ごとに、器の中（しずくを描いてよい所）の範囲。枠の上には描かない
  for (int y = 0; y < h; ++y) {
    int a = 0, b = 0;
    if (round) {
      const float Ri = kOilRoundR * unit - 0.5f, dy = y + 0.5f - cy;
      if (fabsf(dy) < Ri) {
        const float hx = sqrtf(Ri * Ri - dy * dy);
        a = (int)ceilf(cx - hx);
        b = (int)floorf(cx + hx);
      }
    } else {
      const int fx = (int)(w * 0.5f - kOilRectHalfW * unit + 0.5f), fy = (int)(h * 0.5f - kOilRectHalfH * unit + 0.5f);
      if (y >= fy && y < h - fy) { a = fx; b = w - fx; }
    }
    inner_[y * 2] = (int16_t)a;
    inner_[y * 2 + 1] = (int16_t)b;
  }
  for (auto& a : moverAq_) a = 32767;
  built_ = shown_ = 0;
  all_ = true;
  sim_ = nullptr;
  return true;
}

void OilView::setDesign(const OilSim* sim, int design) {
  sim_ = sim;
  design_ = design;
  built_ = shown_ = 0;
  for (auto& a : moverAq_) a = 32767;
  if (!ok()) return;
  const OilDesignInfo& D = oilDesign(design);
  look_ = D.look;
  // しずくの色: 色合い 8 段（3 点の間を補間）× 明るさ 8 段（0 = 濃い縁 … 3 = もとの色 … 7 = ほぼ白のつや）
  static const float kShade[8] = {0.52f, 0.72f, 0.88f, 1.0f, 1.16f, 1.34f, 1.58f, 1.90f};
  for (int q = 0; q < 8; ++q) {
    const float t = q / 7.0f;
    const C3 base = t < 0.5f ? mix(rgb(D.drop[0]), rgb(D.drop[1]), t * 2.0f) : mix(rgb(D.drop[1]), rgb(D.drop[2]), (t - 0.5f) * 2.0f);
    for (int s = 0; s < 8; ++s) lut_[q][s] = to565(lit(base, kShade[s]), 0.5f);
  }
  moverCol_[0] = to565(rgb(D.accent), 0.5f);
  moverCol_[1] = to565(lit(rgb(D.accent), 0.62f), 0.5f);
  moverCol_[2] = to565(lit(rgb(D.accent), 1.5f), 0.5f);
  moverCol_[3] = to565(lit(rgb(D.solid), 0.7f), 0.5f);
}

// ---- 背景（1 行）-----------------------------------------------------------------------------
void OilView::paintRow(int y, uint16_t* out) const {
  const OilDesignInfo& D = oilDesign(design_);
  const float iu = 1.0f / u_, u = u_;
  const float hw = sim_->halfW(), hh = sim_->halfH();
  const float yu = (y + 0.5f - h_ * 0.5f) * iu;
  const C3 liq0 = rgb(D.liquid[0]), liq1 = rgb(D.liquid[1]);
  const C3 solid = rgb(D.solid), solid2 = rgb(D.solid2), frame = rgb(D.frame);
  const C3 liqRow = mix(liq0, liq1, clampf((yu / hh + 1.0f) * 0.5f, 0, 1));
  const float Lx = -0.6f, Ly = -0.8f;   // 光は左上から
  const float Rout = w_ * 0.5f * iu;
  for (int x = 0; x < w_; ++x) {
    const float xu = (x + 0.5f - w_ * 0.5f) * iu;
    const float dz = kBayer[(y & 3) * 4 + (x & 3)];
    // ---- 器の枠 ----
    float wallD;   // 器の内側の壁までの距離（中が正）
    float wnx = 0, wny = 0;   // 壁の向き（外向き）
    if (round_) {
      const float d2 = xu * xu + yu * yu;
      if (d2 > Rout * Rout) { out[x] = 0; continue; }
      if (d2 > (hw - 14.0f) * (hw - 14.0f)) {
        const float d = sqrtf(d2);
        wallD = hw - d;
        wnx = xu / d;
        wny = yu / d;
      } else {
        wallD = 14.0f;
      }
    } else {
      const float dx = hw - fabsf(xu), dy = hh - fabsf(yu);
      if (dx < dy) { wallD = dx; wnx = xu > 0 ? 1.0f : -1.0f; }
      else { wallD = dy; wny = yu > 0 ? 1.0f : -1.0f; }
    }
    if (wallD < 0) {
      const float fd = -wallD * u;   // 枠の中での深さ（px）
      if (!round_) {
        // 外の角を丸める
        const float ox = fabsf(xu) * u - (w_ * 0.5f - 9.0f), oy = fabsf(yu) * u - (h_ * 0.5f - 9.0f);
        if (ox > 0 && oy > 0 && ox * ox + oy * oy > 81.0f) { out[x] = 0; continue; }
        if (marks_ && y >= h_ - 5 && y <= h_ - 2) {   // 帯の 3 つのボタンの場所の印
          bool done = false;
          for (int i = 0; i < 3 && !done; ++i) {
            const int mx = w_ * (2 * i + 1) / 6;
            if (x >= mx - 12 && x < mx + 12) {
              out[x] = to565(rgb(kMarkCol[i]), dz);
              done = true;
            }
          }
          if (done) continue;
        }
      }
      const float l = wnx * Lx + wny * Ly;   // 光の側の枠は明るい
      C3 c = lit(frame, 1.0f + 0.30f * l);
      if (fd < 1.3f) c = mul(c, 0.55f);                                   // 内側の縁
      else if (fd > 2.0f && fd < 3.6f) c = lit(c, 1.35f);                 // 光るすじ
      out[x] = to565(c, dz);
      continue;
    }
    // ---- 液 ----
    C3 col = liqRow;
    {
      // ガラスの映りこみ（斜めの明るい帯が 2 本）
      const float sgl = (xu + yu * 0.55f) / hw;
      float sh = 0;
      const float a = fabsf(sgl + 0.62f), b = fabsf(sgl + 0.40f);
      if (a < 0.10f) sh = (0.10f - a) * 1.3f;
      if (b < 0.035f) sh += (0.035f - b) * 2.4f;
      if (sh > 0) col = mix(col, {255, 255, 255}, sh);
      // 壁ぎわは少し暗い（器の丸み）
      if (wallD < 9.0f) {
        const float v = 1.0f - wallD / 9.0f;
        col = mul(col, 1.0f - 0.26f * v * v);
      }
    }
    // ---- 板・坂 ----
    const uint8_t* list = nullptr;
    const int n = sim_->shapesNear(xu, yu, list);
    if (n > 0) {
      float dBack = 1e9f, dPole = 1e9f, dMain = 1e9f, mnx = 0, mny = -1;
      OilStyle mStyle = OilStyle::Solid;
      for (int i = 0; i < n; ++i) {
        const OilShape& s = sim_->shape(list[i]);
        if (s.style == OilStyle::None) continue;
        float nx, ny;
        const float d = OilSim::shapeDistance(s, xu, yu, nx, ny);
        if (s.style == OilStyle::Back) { if (d < dBack) dBack = d; }
        else if (s.style == OilStyle::Pole) { if (d < dPole) dPole = d; }
        else if (d < dMain) { dMain = d; mnx = nx; mny = ny; mStyle = s.style; }
      }
      // 影（板の右下の液が暗い）
      if (dMain > 0 && dMain < 6.0f) {
        const float sh = -(mnx * Lx + mny * Ly);
        if (sh > 0.2f) col = mul(col, 1.0f - 0.34f * (1.0f - dMain / 6.0f) * clampf((sh - 0.2f) * 2.0f, 0, 1));
      }
      if (dBack * u < 0.5f) {   // らせんの奥: 液ごしに見えるので、液の色に沈める
        const float cov = clampf(0.5f - dBack * u, 0, 1);
        col = mix(col, mix(liqRow, solid, 0.55f), cov);
      }
      if (dPole * u < 0.5f) {   // らせんの芯: しま模様のあめの棒
        const float cov = clampf(0.5f - dPole * u, 0, 1);
        const float ph = (yu - xu * 0.9f) * (1.0f / 11.0f);
        const bool stripe = ph - floorf(ph) < 0.5f;
        C3 c = stripe ? solid : solid2;
        const float side = clampf(xu / 4.0f, -1, 1);          // 丸い棒: 左が明るく右が暗い
        c = lit(c, 1.0f - 0.30f * side - 0.10f * side * side);
        col = mix(col, c, cov);
      }
      if (dMain * u < 0.5f) {
        const float cov = clampf(0.5f - dMain * u, 0, 1);
        const float l = mnx * Lx + mny * Ly;
        const float din = -dMain;
        C3 base = mStyle == OilStyle::Solid2 ? solid2 : (mStyle == OilStyle::Glass ? mix(liqRow, frame, 0.42f) : solid);
        C3 c;
        if (din * u < 1.4f) c = lit(base, l > 0 ? 1.0f + 0.62f * l : 1.0f + 0.50f * l);   // 縁: 光の側は明るく、反対は暗い
        else if (din < 3.4f) c = lit(base, 1.0f + 0.24f * l);
        else c = mul(base, 0.95f);
        if (mStyle == OilStyle::Glass && din * u < 2.2f) c = lit(frame, l > 0 ? 1.25f : 0.8f);  // ガラスの縁どり
        col = mix(col, c, cov);
      }
    }
    out[x] = to565(col, dz);
  }
}

void OilView::buildRows(int rows) {
  if (!ok() || !sim_) return;
  for (int k = 0; k < rows && built_ < h_; ++k, ++built_) paintRow(built_, bg_ + (size_t)built_ * w_);
}

void OilView::touch(const Rect& r) {
  if (!mark_ || r.empty()) return;
  int i0 = r.x0 / c_, i1 = r.x1 / c_, j0 = r.y0 / c_, j1 = r.y1 / c_;
  if (r.x0 < 0) i0 = 0;
  if (r.y0 < 0) j0 = 0;
  if (i1 > gw_ - 1) i1 = gw_ - 1;
  if (j1 > gh_ - 1) j1 = gh_ - 1;
  for (int j = j0; j <= j1; ++j)
    for (int i = i0; i <= i1; ++i) mark_[j * gw_ + i] |= 1;
}

// ---- しずくの場 -------------------------------------------------------------------------------
void OilView::stamp(const OilSim::Frame& f) {
  const float kq = u_ * (4.0f / 16.0f) / c_;       // 単位 ×16 → 升の 1/4
  const float offX = w_ * 0.5f * 4.0f / c_, offY = h_ * 0.5f * 4.0f / c_;
  const int qxMax = gw_ * 4 - 1, qyMax = gh_ * 4 - 1;
  const int S = s_, stride = stride_;
  int minx = qxMax, maxx = 0, miny = qyMax, maxy = 0, any = 0;
  uint16_t* const orgF = f_ + (pad_ - k_) * stride + (pad_ - k_);
  uint16_t* const orgT = t_ + (pad_ - k_) * stride + (pad_ - k_);
  for (int i = 0; i < f.n; ++i) {
    if (!f.show[i]) continue;
    int qx = (int)(f.x[i] * kq + offX), qy = (int)(f.y[i] * kq + offY);
    if (qx < 0) qx = 0; else if (qx > qxMax) qx = qxMax;
    if (qy < 0) qy = 0; else if (qy > qyMax) qy = qyMax;
    if (qx < minx) minx = qx;
    if (qx > maxx) maxx = qx;
    if (qy < miny) miny = qy;
    if (qy > maxy) maxy = qy;
    any = 1;
    const int o = (qy >> 2) * stride + (qx >> 2);
    uint16_t* df = orgF + o;
    uint16_t* dt = orgT + o;
    const uint8_t* st = stamp_ + (size_t)((qy & 3) * 4 + (qx & 3)) * S * S;
    const int tint = f.tint[i];
    for (int r = 0; r < S; ++r) {
      for (int k = 0; k < S; ++k) {
        const int v = st[k];
        df[k] = (uint16_t)(df[k] + v);
        dt[k] = (uint16_t)(dt[k] + ((v * tint) >> 8));
      }
      df += stride;
      dt += stride;
      st += S;
    }
  }
  if (!any) return;
  // しずくのある升（4 つの角のどれかがしきい値以上。補間した値は角の最大を超えないので、これで漏れない）
  int i0 = (minx >> 2) - k_ - 1, i1 = (maxx >> 2) + k_ + 1, j0 = (miny >> 2) - k_ - 1, j1 = (maxy >> 2) + k_ + 1;
  if (i0 < 0) i0 = 0;
  if (j0 < 0) j0 = 0;
  if (i1 > gw_ - 1) i1 = gw_ - 1;
  if (j1 > gh_ - 1) j1 = gh_ - 1;
  for (int j = j0; j <= j1; ++j) {
    const uint16_t* a = f_ + (j + pad_) * stride + pad_;
    const uint16_t* b = a + stride;
    uint8_t* cu = cur_ + j * gw_;
    for (int i = i0; i <= i1; ++i) cu[i] = (a[i] >= kT0 || a[i + 1] >= kT0 || b[i] >= kT0 || b[i + 1] >= kT0) ? 1 : 0;
  }
}

// 升の横の並び 1 つ（行 j の i0..i1）: 背景を写し、しずくを重ねて、1 回で転送する
void OilView::composeRun(Gfx& g, int j, int i0, int i1) {
  const int c = c_, c2 = 2 * c;
  const int x0 = i0 * c, y0 = j * c;
  int x1 = (i1 + 1) * c, rows = c;
  if (x1 > w_) x1 = w_;
  if (y0 + rows > h_) rows = h_ - y0;
  const int wpx = x1 - x0;
  if (wpx <= 0 || rows <= 0) return;
  for (int r = 0; r < rows; ++r) memcpy(line_ + (size_t)r * wpx, bg_ + (size_t)(y0 + r) * w_ + x0, sizeof(uint16_t) * wpx);
  const uint8_t* cu = cur_ + j * gw_;
  bool any = false;
  for (int i = i0; i <= i1 && !any; ++i) any = cu[i] != 0;
  if (any) {
    const uint16_t* fa = f_ + (j + pad_) * stride_ + pad_;
    const uint16_t* fb = fa + stride_;
    const uint16_t* ta = t_ + (j + pad_) * stride_ + pad_;
    const uint16_t* tb = ta + stride_;
    int32_t* FL = fl_;
    int32_t* TL = fl_ + (gw_ + 2);
    // しきい値（補間の値は (2c)² 倍）
    const int sc = c2 * c2;
    const int T0 = kT0 * sc, T1 = kT1 * sc, T2 = kT2 * sc, TD = kDeep * sc;
    const int aaStep = (T1 - T0) / 4 + 1;
    const int lstep = 46 * c2;   // 明るさ 1 段ぶんの傾き
    const uint8_t look = look_;
    int drops = 0;
    for (int r = 0; r < rows; ++r) {
      const int wy = 2 * r + 1;
      for (int i = i0; i <= i1 + 1; ++i) {
        FL[i] = fa[i] * (c2 - wy) + fb[i] * wy;
        TL[i] = ta[i] * (c2 - wy) + tb[i] * wy;
      }
      uint16_t* out = line_ + (size_t)r * wpx;
      const int in0 = inner_[(y0 + r) * 2], in1 = inner_[(y0 + r) * 2 + 1];
      for (int i = i0; i <= i1; ++i, out += c) {
        if (!cu[i]) continue;
        int ka = in0 - i * c, kb = in1 - i * c;   // 器の中だけ
        if (ka < 0) ka = 0;
        if (kb > c) kb = c;
        if (kb <= ka) continue;
        const int f0 = FL[i], f1 = FL[i + 1];
        const int t0 = TL[i], t1 = TL[i + 1];
        // つや: 濃さが右下へ向かって増える所（= しずくの左上の面）が明るい
        const int L = (f1 - f0) + ((fb[i] - fa[i]) + (fb[i + 1] - fa[i + 1])) * c;
        int sh = 3 + (L >= 0 ? (L + lstep / 2) / lstep : -((-L + lstep / 2) / lstep));
        sh = sh < 1 ? 1 : (sh > 7 ? 7 : sh);
        const int df = f1 - f0, dt = t1 - t0;
        int fs = f0 * c2 + df * (2 * ka + 1), ts = t0 * c2 + dt * (2 * ka + 1);   // 画素の真ん中（k + 0.5）
        for (int k = ka; k < kb; ++k, fs += 2 * df, ts += 2 * dt) {
          if (fs < T0) continue;
          // 色合い 8 段: ts/fs を割り算なしで 3 回の比べっこで求める
          const int t8 = ts * 8;
          int q = t8 >= 4 * fs ? 4 : 0;
          if (t8 >= (q + 2) * fs) q += 2;
          if (t8 >= (q + 1) * fs) q += 1;
          const uint16_t* lut = lut_[q];
          uint16_t px;
          if (look == 1) {  // 泡: 縁は白く、中は透ける
            if (fs < T1) {
              const int a = (fs - T0) / aaStep;
              const uint16_t m = avg565(out[k], lut[5]);
              px = a == 0 ? avg565(out[k], m) : (a == 1 ? m : (a == 2 ? avg565(lut[5], m) : lut[5]));
            } else if (fs < T2) {
              px = lut[sh >= 4 ? 6 : 3];
            } else if (sh >= 6 && fs < TD) {
              px = lut[7];
            } else {
              const uint16_t m = avg565(out[k], lut[3]);
              px = sh <= 2 ? m : avg565(out[k], m);
            }
          } else {
            const int rim = look == 2 ? 5 : 1;   // ネオンは縁が光る、ふつうは縁が濃い
            if (fs < T1) {
              const int a = (fs - T0) / aaStep;
              const uint16_t m = avg565(out[k], lut[rim]);
              px = a == 0 ? avg565(out[k], m) : (a == 1 ? m : (a == 2 ? avg565(lut[rim], m) : lut[rim]));
            } else if (fs < T2) {
              px = look == 2 ? lut[sh >= 4 ? 6 : 4] : lut[sh >= 5 ? sh : (sh >= 3 ? 2 : 1)];
            } else if (fs < TD) {
              px = lut[look == 2 ? (sh > 4 ? sh : sh - 1) : sh];
            } else {
              px = lut[look == 2 ? 2 : 3];
            }
          }
          out[k] = px;
          ++drops;
        }
      }
    }
    lastDropPixels += drops;
  }
  g.pushPixels(x0, y0, wpx, rows, line_);
  ++lastRuns;
  lastPixels += wpx * rows;
  if (dirty_.empty()) { dirty_.x0 = x0; dirty_.y0 = y0; dirty_.x1 = x1 - 1; dirty_.y1 = y0 + rows - 1; }
  else {
    if (x0 < dirty_.x0) dirty_.x0 = x0;
    if (x1 - 1 > dirty_.x1) dirty_.x1 = x1 - 1;
    if (y0 < dirty_.y0) dirty_.y0 = y0;
    if (y0 + rows - 1 > dirty_.y1) dirty_.y1 = y0 + rows - 1;
  }
}

// ---- 動くもの --------------------------------------------------------------------------------
void OilView::moverCells(const OilMover& m, int& i0, int& j0, int& i1, int& j1) const {
  const float cx = w_ * 0.5f + m.cx * u_, cy = h_ * 0.5f + m.cy * u_, r = (m.rad + 2.0f) * u_ + 2.0f;
  i0 = (int)floorf((cx - r) / c_);
  i1 = (int)floorf((cx + r) / c_);
  j0 = (int)floorf((cy - r) / c_);
  j1 = (int)floorf((cy + r) / c_);
  if (i0 < 0) i0 = 0;
  if (j0 < 0) j0 = 0;
  if (i1 > gw_ - 1) i1 = gw_ - 1;
  if (j1 > gh_ - 1) j1 = gh_ - 1;
}

void OilView::drawMover(Gfx& g, const OilMover& m, float ang) const {
  const float u = u_, c = cosf(ang), s = sinf(ang);
  const float ox = w_ * 0.5f + m.cx * u, oy = h_ * 0.5f + m.cy * u;
  auto P = [&](float lx, float ly, int& x, int& y) {
    x = (int)floorf(ox + (lx * c - ly * s) * u + 0.5f);
    y = (int)floorf(oy + (lx * s + ly * c) * u + 0.5f);
  };
  // 太さのある線分（四角を三角 2 つで）
  auto bar = [&](float x0, float y0, float x1, float y1, float hwid, uint16_t col) {
    const float ex = x1 - x0, ey = y1 - y0, l = sqrtf(ex * ex + ey * ey);
    if (l < 1e-3f) return;
    const float nx = -ey / l * hwid, ny = ex / l * hwid;
    int ax, ay, bx, by, cx2, cy2, dx, dy;
    P(x0 + nx, y0 + ny, ax, ay);
    P(x1 + nx, y1 + ny, bx, by);
    P(x1 - nx, y1 - ny, cx2, cy2);
    P(x0 - nx, y0 - ny, dx, dy);
    g.fillTriangle(ax, ay, bx, by, cx2, cy2, col);
    g.fillTriangle(ax, ay, cx2, cy2, dx, dy, col);
  };
  int px, py;
  if (m.kind == OilMover::Wheel) {
    const float R = m.rad - 1.5f;
    P(0, 0, px, py);
    const int rr = (int)(R * 0.60f * u);
    g.drawCircle(px, py, rr + 1, moverCol_[1]);     // 輪
    g.drawCircle(px, py, rr, moverCol_[0]);
    for (int k = 0; k < m.segN; ++k) bar(m.seg[k].x0, m.seg[k].y0, m.seg[k].x1, m.seg[k].y1, m.seg[k].r + 0.8f, moverCol_[1]);
    // 羽根 1 枚だけ色が違う（回っているのが分かる）
    for (int k = 0; k < m.segN; ++k) bar(m.seg[k].x0, m.seg[k].y0, m.seg[k].x1, m.seg[k].y1, m.seg[k].r - 0.1f, k < 2 ? moverCol_[2] : moverCol_[0]);
    g.fillCircle(px, py, (int)(R * 0.27f * u), moverCol_[1]);
    g.fillCircle(px, py, (int)(R * 0.17f * u), moverCol_[0]);
    g.fillCircle(px - (int)(R * 0.05f * u), py - (int)(R * 0.05f * u), (int)(R * 0.07f * u) + 1, moverCol_[2]);
  } else {
    for (int k = 0; k < m.segN; ++k) {
      const OilMover::Seg& sg = m.seg[k];
      bar(sg.x0, sg.y0, sg.x1, sg.y1, sg.r + 0.9f, moverCol_[1]);
      bar(sg.x0, sg.y0, sg.x1, sg.y1, sg.r, moverCol_[0]);
    }
    P(m.cwx, 0, px, py);   // おもり
    g.fillCircle(px, py, (int)(6.5f * u), moverCol_[1]);
    g.fillCircle(px, py, (int)(5.0f * u), moverCol_[3]);
    g.fillCircle(px - (int)(1.6f * u), py - (int)(1.8f * u), (int)(1.5f * u), moverCol_[2]);
    P(0, 0, px, py);       // 軸
    g.fillCircle(px, py, (int)(3.6f * u), moverCol_[1]);
    g.fillCircle(px, py, (int)(2.0f * u), moverCol_[2]);
  }
}

// ---- 1 フレーム -------------------------------------------------------------------------------
void OilView::render(Gfx& g, const OilSim::Frame* frame) {
  lastRuns = lastPixels = lastDropPixels = 0;
  dirty_ = Rect();
  if (!ok() || !sim_) return;
  const size_t cells = (size_t)gw_ * gh_;
  memset(f_, 0, (size_t)stride_ * rows_ * sizeof(uint16_t));
  memset(t_, 0, (size_t)stride_ * rows_ * sizeof(uint16_t));
  memset(cur_, 0, cells);
  const bool done = !building();
  if (frame && done) stamp(*frame);

  // 背景のできた行（升の行の単位）。新しくできた行と、全部の塗り直しは、このフレームだけの印を付ける
  const int ready = done ? gh_ : built_ / c_;
  if (all_) shown_ = 0;
  all_ = false;
  for (int j = shown_; j < ready; ++j)
    for (int i = 0; i < gw_; ++i) mark_[j * gw_ + i] |= 2;
  // 動くもの: 回った・その四角のどこかを塗り直す → 四角ごと背景へ戻して描き直す
  bool need[kOilMaxMovers] = {false};
  int16_t aq[kOilMaxMovers];
  const int mn = done && frame ? sim_->moverCount() : 0;
  for (int m = 0; m < mn; ++m) aq[m] = (int16_t)lroundf(frame->moverAng[m] * (512.0f / 3.14159265f));
  for (int pass = 0; pass < 2; ++pass)
    for (int m = 0; m < mn; ++m) {
      if (need[m]) continue;
      int i0, j0, i1, j1;
      moverCells(sim_->mover(m), i0, j0, i1, j1);
      bool nd = aq[m] != moverAq_[m];
      for (int j = j0; j <= j1 && !nd; ++j) {
        const int o = j * gw_;
        for (int i = i0; i <= i1 && !nd; ++i) nd = (cur_[o + i] | prev_[o + i] | mark_[o + i]) != 0;
      }
      if (!nd) continue;
      need[m] = true;
      for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) mark_[j * gw_ + i] |= 2;
    }

  g.clearClip();
  for (int j = 0; j < ready; ++j) {
    const int a = rowSpan_[j * 2], b = rowSpan_[j * 2 + 1];
    const int o = j * gw_;
    int i = a;
    while (i <= b) {
      if (!(cur_[o + i] | prev_[o + i] | mark_[o + i])) { ++i; continue; }
      int e = i;
      while (e + 1 <= b && (cur_[o + e + 1] | prev_[o + e + 1] | mark_[o + e + 1])) ++e;
      composeRun(g, j, i, e);
      i = e + 1;
    }
  }
  for (int m = 0; m < mn; ++m)
    if (need[m]) {
      drawMover(g, sim_->mover(m), aq[m] * (3.14159265f / 512.0f));
      moverAq_[m] = aq[m];
    }
  shown_ = ready;
  if (!done && ready * c_ + 2 <= h_) {   // 幕の端の光るすじ（次のフレームで、できた背景に上書きされる）
    // 塗り直される升の中だけに引く（丸い画面の外側には跡を残さない）
    const int xa = rowSpan_[ready * 2] * c_, xb = (rowSpan_[ready * 2 + 1] + 1) * c_ - 1;
    Rect r;
    r.x0 = xa; r.x1 = xb < w_ - 1 ? xb : w_ - 1; r.y0 = ready * c_; r.y1 = ready * c_ + 1;
    if (r.x1 >= r.x0) g.fillRect(r.x0, r.y0, r.x1 - r.x0 + 1, 2, 0xFFFF);
    dirty_.add(r);
  }
  // 次のフレームに塗り直す升 = いま、しずくがある升と、上から何か描いた升
  for (size_t k = 0; k < cells; ++k) {
    prev_[k] = (uint8_t)(cur_[k] | (mark_[k] & 1));
    mark_[k] = 0;
  }
}

}  // namespace sb
