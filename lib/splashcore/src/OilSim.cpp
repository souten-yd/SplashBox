#include "OilSim.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

namespace sb {

namespace {
// 毎小刻み全体を読み書きするので、機器では内部 RAM を優先する（合わせて 20KB ほど。無ければ PSRAM）
void* fastAlloc(size_t n) {
#if defined(ESP_PLATFORM)
  void* p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (p) return p;
#endif
  return malloc(n);
}
// 1/√x の近似（World.cpp と同じ。ESP32-S3 は sqrt と割り算が遅い）
inline float rsqrtFast(float x) {
  union { float f; uint32_t i; } u;
  u.f = x;
  u.i = 0x5f3759dfu - (u.i >> 1);
  return u.f * (1.5f - 0.5f * x * u.f * u.f);
}
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

constexpr float kPi = 3.14159265f;
constexpr float kD0 = 5.0f;          // 粒の間隔（これより近いと押し合う）
constexpr float kH = 10.0f;          // 引き合い・粘りの届く距離
constexpr float kRp = 2.5f;          // 形に当たる半径
constexpr float kAcc = 0.075f;       // 重力 1g の加速（単位/小刻み²）。終端の速さ = kAcc·keep/(1-keep) ≒ 0.68（1 秒に 40 単位）
constexpr float kVmax = 2.2f;        // 速さの上限（細い板を突き抜けない）
constexpr float kRho0 = 1.6f;        // 休んだときの密度（粒の間隔が kD0 くらいになる値）
constexpr int kMaxNb = 32;
constexpr int kGrid = 36;            // 近くの粒を探す格子（1 ます = kH）
constexpr float kGridOff = 180.0f;
constexpr int kOg = 22;              // 形を絞る格子（1 ます = 16）
constexpr float kOgCell = 16.0f, kOgOff = 176.0f;
constexpr float kOgMargin = 7.0f;    // 形のまわりのこの距離までを「近く」とする（当たり 2.5・絵の影 6）
constexpr float kRailOmega = 0.036f; // らせんの上の速さ（rad/小刻み。1 周 約 2.9 秒）
constexpr float kRailGap = 0.052f;   // らせんの上の粒の間隔（rad）

enum : uint8_t { kOnRail = 1, kContact = 2, kFalling = 4 };
constexpr int kLavaBlobs = 6;

// デザインごとの物理の係数
struct Phys {
  float keep;      // 1 小刻みに残る速さ（小さいほど粘る）
  float pk;        // 密度の押し引きの強さ（大きいほど固く、玉になりやすい）
  float pkn;       // 近すぎる粒を押し返す強さ
  float visc;      // 粘り（近い粒と速さをそろえる）
  bool mix;        // 色の違う粒とも引き合う（false = 混ざらない）
  bool lava;       // 温度で浮き沈み
  uint8_t tint;    // 色合い: 0 = 入れたときのまま、1 = 口を通った時刻で変わる、2 = 口の場所で変わる
};
const Phys kPhys[kOilDesigns] = {
    {0.90f, 0.30f, 0.40f, 0.30f, true, false, 1},   // 0 らせん
    {0.90f, 0.30f, 0.40f, 0.30f, true, false, 1},   // 1 水車
    {0.90f, 0.70f, 0.70f, 0.30f, true, false, 1},   // 2 段々
    {0.90f, 0.30f, 0.40f, 0.30f, true, false, 2},   // 3 雨
    {0.90f, 0.30f, 0.40f, 0.30f, false, false, 0},  // 4 砂時計
    {0.92f, 0.20f, 0.40f, 0.20f, true, false, 1},   // 5 泡
    {0.84f, 0.30f, 0.40f, 0.30f, false, false, 0},  // 6 入れ替わり
    {0.90f, 0.30f, 0.40f, 0.30f, true, false, 2},   // 7 ピン
    {0.87f, 0.30f, 0.50f, 0.40f, false, true, 0},  // 8 ラバランプ
    {0.90f, 0.30f, 0.40f, 0.30f, true, false, 1},   // 9 シーソー
};

const OilDesignInfo kInfo[kOilDesigns] = {
    // 名前               液（上・下）            しずく（3 点）                    板        2 つ目    枠        札・動くもの  見た目
    {"ぐるぐるキャンディ", {0xFFE9F1, 0xFFC9DD}, {0xFF2E7E, 0xFF8A1F, 0x18B7E8}, 0xFF6FA5, 0xFFFFFF, 0xFF8FB8, 0xFF4D8D, 0},
    {"くるくる水車", {0x1560B0, 0x072C66}, {0x6CE9FF, 0xA4FFE6, 0xFFFFFF}, 0x3F97E8, 0xFFD23F, 0x7CCBFF, 0xFFD23F, 0},
    {"だんだん夕やけ滝", {0x34206E, 0xFF8E52}, {0xFFE75A, 0xFFB03A, 0xFF5C9A}, 0x4B2A78, 0xFFC27A, 0xFFB98A, 0xFFE75A, 0},
    {"あめふりネオン", {0x0E1438, 0x1E1258}, {0x3DF5FF, 0xFF4DE1, 0xFFE23D}, 0x5560D0, 0x8F7BFF, 0x7A6FFF, 0x3DF5FF, 2},
    {"ふたいろ砂時計", {0x124846, 0x0A2832}, {0xFF4D6D, 0xFF9A4C, 0xFFD23C}, 0x2C7F78, 0xFFD23C, 0xA6F0DE, 0xFFD23C, 0},
    {"ぷくぷくメロンソーダ", {0x4CE08C, 0x10A468}, {0xF6FFF8, 0xD8FFEA, 0xFFFFFF}, 0x0E8458, 0xFF6B6B, 0xDCFFEA, 0xFF6B6B, 1},
    {"いれかわりいちごミント", {0xFFF3DC, 0xFFDDB4}, {0xFF4F86, 0xB98AA0, 0x25C7A8}, 0x8A5632, 0xFFFFFF, 0xC99560, 0xFF4F86, 0},
    {"ピンピンめいろ", {0x1C0C40, 0x2E105C}, {0xB8FF2E, 0xFFE82E, 0xFF8A2E}, 0x5E44C8, 0xFF4FD8, 0xFF4FD8, 0xB8FF2E, 2},
    {"とろとろラバランプ", {0x2E0A4C, 0x130522}, {0xD81E5B, 0xFF7A1A, 0xFFE55C}, 0x6A4C93, 0xB48CFF, 0xB07CFF, 0xFF7A1A, 0},
    {"かっこんシーソー", {0x246048, 0x0F322C}, {0x9CEBFF, 0xD2F8FF, 0xFFFFFF}, 0x6F9A54, 0xE2CC6E, 0xCDE48E, 0xE2CC6E, 0},
};
}  // namespace

const OilDesignInfo& oilDesign(int d) { return kInfo[d < 0 ? 0 : (d >= kOilDesigns ? kOilDesigns - 1 : d)]; }

// ---- 形 ------------------------------------------------------------------------------------
float OilSim::shapeDistance(const OilShape& s, float x, float y, float& nx, float& ny) {
  auto segPoint = [&](float ax, float ay, float bx, float by, float il, float& qx, float& qy) {
    const float ex = bx - ax, ey = by - ay;
    float t = ((x - ax) * ex + (y - ay) * ey) * il;
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    qx = ax + ex * t;
    qy = ay + ey * t;
  };
  switch (s.type) {
    case OilShapeType::Circle:
    case OilShapeType::Gate: {
      const float dx = x - s.x0, dy = y - s.y0, d = sqrtf(dx * dx + dy * dy);
      if (d > 1e-4f) { nx = dx / d; ny = dy / d; }
      else { nx = 0; ny = -1; }
      return d - s.r;
    }
    case OilShapeType::Capsule: {
      float qx, qy;
      segPoint(s.x0, s.y0, s.x1, s.y1, s.il[0], qx, qy);
      const float dx = x - qx, dy = y - qy, d = sqrtf(dx * dx + dy * dy);
      if (d > 1e-4f) { nx = dx / d; ny = dy / d; }
      else { nx = 0; ny = -1; }
      return d - s.r;
    }
    case OilShapeType::Tri: {
      const float X[3] = {s.x0, s.x1, s.x2}, Y[3] = {s.y0, s.y1, s.y2};
      float best = 1e18f, bx = 0, by = 0;
      int pos = 0, neg = 0;
      for (int e = 0; e < 3; ++e) {
        const int f = e == 2 ? 0 : e + 1;
        const float cr = (X[f] - X[e]) * (y - Y[e]) - (Y[f] - Y[e]) * (x - X[e]);
        if (cr > 0) ++pos; else ++neg;
        float qx, qy;
        segPoint(X[e], Y[e], X[f], Y[f], s.il[e], qx, qy);
        const float d2 = (x - qx) * (x - qx) + (y - qy) * (y - qy);
        if (d2 < best) { best = d2; bx = qx; by = qy; }
      }
      const bool in = pos == 0 || neg == 0;
      const float d = sqrtf(best);
      if (d > 1e-4f) { nx = (x - bx) / d; ny = (y - by) / d; }
      else { nx = 0; ny = -1; }
      if (in) { nx = -nx; ny = -ny; return -d; }
      return d;
    }
  }
  nx = 0; ny = -1;
  return 1e9f;
}

bool OilSim::inside(float x, float y, float margin) const {
  if (round_) {
    const float r = hw_ - margin;
    return r > 0 && x * x + y * y <= r * r;
  }
  return x >= -hw_ + margin && x <= hw_ - margin && y >= -hh_ + margin && y <= hh_ - margin;
}

int OilSim::shapesNear(float x, float y, const uint8_t*& list) const {
  int cx = (int)((x + kOgOff) * (1.0f / kOgCell)), cy = (int)((y + kOgOff) * (1.0f / kOgCell));
  if (cx < 0 || cy < 0 || cx >= kOg || cy >= kOg || !ogStart_) return 0;
  const int c = cy * kOg + cx;
  list = ogItems_ + ogStart_[c];
  return ogStart_[c + 1] - ogStart_[c];
}

void OilSim::buildShapeGrid() {
  // ますの中心から形までの距離が「ますの対角の半分 + 余白」以下なら、そのますの並びへ入れる
  const float half = kOgCell * 0.7072f;
  int total = 0;
  for (int pass = 0; pass < 2; ++pass) {
    total = 0;
    for (int cy = 0; cy < kOg; ++cy)
      for (int cx = 0; cx < kOg; ++cx) {
        const float px = (cx + 0.5f) * kOgCell - kOgOff, py = (cy + 0.5f) * kOgCell - kOgOff;
        if (pass) ogStart_[cy * kOg + cx] = (uint16_t)total;
        for (int i = 0; i < shapeN_; ++i) {
          const OilShape& s = shapes_[i];
          // 先に四角で絞る
          float lo = s.x0, hi = s.x0, lo2 = s.y0, hi2 = s.y0;
          if (s.type == OilShapeType::Capsule || s.type == OilShapeType::Tri) {
            if (s.x1 < lo) lo = s.x1;
            if (s.x1 > hi) hi = s.x1;
            if (s.y1 < lo2) lo2 = s.y1;
            if (s.y1 > hi2) hi2 = s.y1;
          }
          if (s.type == OilShapeType::Tri) {
            if (s.x2 < lo) lo = s.x2;
            if (s.x2 > hi) hi = s.x2;
            if (s.y2 < lo2) lo2 = s.y2;
            if (s.y2 > hi2) hi2 = s.y2;
          }
          const float m = half + kOgMargin + (s.type == OilShapeType::Tri ? 0 : s.r);
          if (px < lo - m || px > hi + m || py < lo2 - m || py > hi2 + m) continue;
          float nx, ny;
          if (shapeDistance(s, px, py, nx, ny) > half + kOgMargin) continue;
          if (pass && total < ogCap_) ogItems_[total] = (uint8_t)i;
          ++total;
        }
      }
    if (!pass) {
      if (total > ogCap_) {
        free(ogItems_);
        ogCap_ = total + 64;
        ogItems_ = (uint8_t*)malloc((size_t)ogCap_);
        if (!ogItems_) { ogCap_ = 0; shapeN_ = 0; total = 0; }
      }
    }
  }
  ogStart_[kOg * kOg] = (uint16_t)total;
}

float OilSim::clearance(float x, float y) const {
  const uint8_t* list = nullptr;
  const int k = shapesNear(x, y, list);
  float best = 1e9f;
  for (int i = 0; i < k; ++i) {
    const OilShape& s = shapes_[list[i]];
    if (!s.solid) continue;
    float nx, ny;
    const float d = shapeDistance(s, x, y, nx, ny);
    if (d < best) best = d;
  }
  for (int m = 0; m < moverN_; ++m) {
    const float dx = x - movers_[m].cx, dy = y - movers_[m].cy;
    const float d = sqrtf(dx * dx + dy * dy) - movers_[m].rad;
    if (d < best) best = d;
  }
  return best;
}

uint32_t OilSim::rnd() {
  seed_ ^= seed_ << 13;
  seed_ ^= seed_ >> 17;
  seed_ ^= seed_ << 5;
  return seed_;
}

// 粒を上（または下）の端から敷き詰める。色合いは横の位置で tint0（左）→ tint1（右）
void OilSim::fill(int species, int count, bool fromTop, float yLimit, float buoy, int tint0, int tint1) {
  const float rowH = kD0 * 0.88f;
  const int first = n_;
  int row = 0;
  for (float yy = hh_ - kRp - 0.4f; yy > -hh_ && n_ - first < count && n_ < kOilMaxParticles; yy -= rowH, ++row) {
    const float y = fromTop ? -yy : yy;
    if (fromTop ? y > yLimit : y < yLimit) break;
    const float off = (row & 1) ? kD0 * 0.5f : 0.0f;
    for (float x = -hw_ + off; x <= hw_ && n_ - first < count && n_ < kOilMaxParticles; x += kD0) {
      if (!inside(x, y, kRp + 0.3f) || clearance(x, y) < kRp + 0.2f) continue;
      const int i = n_++;
      x_[i] = x + ((int)(rnd() & 255) - 128) * 0.002f;
      y_[i] = y + ((int)(rnd() & 255) - 128) * 0.002f;
      vx_[i] = vy_[i] = 0;
      buoy_[i] = buoy;
      species_[i] = (uint8_t)species;
      temp_[i] = 0;
      railT_[i] = 0;
      state_[i] = 0;
      nb_[i] = 0;
      tint_[i] = 0;
    }
  }
  for (int i = first; i < n_; ++i) tint_[i] = (uint8_t)clampf(tint0 + (tint1 - tint0) * (x_[i] + hw_) / (2.0f * hw_), 0, 255);
}

// ---- デザインを組み立てる ---------------------------------------------------------------------
struct OilBuilder {
  OilSim& s;
  bool round;
  float hw, hh;
  OilShape dummy;

  OilShape* add(OilShapeType t, OilStyle st, bool solid) {
    if (s.shapeN_ >= kOilMaxShapes) return &dummy;
    OilShape* p = &s.shapes_[s.shapeN_++];
    *p = OilShape();
    p->type = t;
    p->style = st;
    p->solid = solid;
    return p;
  }
  static void finish(OilShape* p) {
    auto il = [](float ax, float ay, float bx, float by) {
      const float l2 = (bx - ax) * (bx - ax) + (by - ay) * (by - ay);
      return l2 > 1e-6f ? 1.0f / l2 : 0.0f;
    };
    p->il[0] = il(p->x0, p->y0, p->x1, p->y1);
    p->il[1] = il(p->x1, p->y1, p->x2, p->y2);
    p->il[2] = il(p->x2, p->y2, p->x0, p->y0);
  }
  void cap(float x0, float y0, float x1, float y1, float r, OilStyle st = OilStyle::Solid, bool solid = true) {
    OilShape* p = add(OilShapeType::Capsule, st, solid);
    p->x0 = x0; p->y0 = y0; p->x1 = x1; p->y1 = y1; p->r = r;
    finish(p);
  }
  void circ(float x, float y, float r, OilStyle st = OilStyle::Solid2, bool solid = true) {
    OilShape* p = add(OilShapeType::Circle, st, solid);
    p->x0 = x; p->y0 = y; p->r = r;
  }
  void tri(float x0, float y0, float x1, float y1, float x2, float y2, OilStyle st = OilStyle::Solid) {
    OilShape* p = add(OilShapeType::Tri, st, true);
    p->x0 = x0; p->y0 = y0; p->x1 = x1; p->y1 = y1; p->x2 = x2; p->y2 = y2;
    finish(p);
  }
  // しぼりの口。always = false なら、部屋から出ていく向きのときだけ絞る
  void gate(float x, float y, float r, float k, bool always = false) {
    OilShape* p = add(OilShapeType::Gate, OilStyle::None, false);
    p->x0 = x; p->y0 = y; p->r = r; p->k = k;
    p->y1 = always ? 0.0f : 1.0f;
  }
  // ひし形（上と下の面が、左右の端へ向かって下がる・上がる）
  void diamond(float xa, float xb, float y, float th, OilStyle st = OilStyle::Solid) {
    const float xm = (xa + xb) * 0.5f;
    tri(xa, y, xm, y - th, xb, y, st);
    tri(xa, y, xb, y, xm, y + th, st);
  }
  int mark() const { return s.shapeN_; }
  // from から後ろの形を 180 度回した写しを足す
  void sym(int from) {
    const int end = s.shapeN_;
    for (int i = from; i < end && s.shapeN_ < kOilMaxShapes; ++i) {
      OilShape c = s.shapes_[i];
      c.x0 = -c.x0; c.y0 = -c.y0; c.x1 = -c.x1; c.y1 = -c.y1; c.x2 = -c.x2; c.y2 = -c.y2;
      s.shapes_[s.shapeN_++] = c;
    }
  }
  float wallX(float y) const {
    if (!round) return hw;
    const float d = hw * hw - y * y;
    return d > 0 ? sqrtf(d) : 0;
  }
  // 穴の開いた仕切り板。穴と穴の間はひし形、壁ぎわは三角（どちら側の面も穴へ向かって傾く）。穴には「しぼり」を置く
  void plate(float y, const float* holes, int nh, float holeHalf, float gateK, float slope = 0.20f) {
    const float wx = wallX(fabsf(y) - 8.0f) + 6.0f;
    float a = -wx;
    for (int i = 0; i <= nh; ++i) {
      const float b = i < nh ? holes[i] - holeHalf : wx;
      if (b - a > 3.0f) {
        if (i == 0) {
          const float th = clampf(slope * (b - a), 5.0f, 17.0f);
          tri(a, y - th, b, y, a, y + th);
        } else if (i == nh) {
          const float th = clampf(slope * (b - a), 5.0f, 17.0f);
          tri(a, y, b, y - th, b, y + th);
        } else {
          diamond(a, b, y, clampf(slope * (b - a) * 0.5f, 3.0f, 12.0f));
        }
      }
      if (i < nh) {
        gate(holes[i], y, holeHalf + 3.0f, gateK);
        a = holes[i] + holeHalf;
      }
    }
  }
  OilMover* mover(OilMover::Kind kind, float cx, float cy) {
    if (s.moverN_ >= kOilMaxMovers) return nullptr;
    OilMover* m = &s.movers_[s.moverN_++];
    *m = OilMover();
    m->kind = kind;
    m->cx = cx;
    m->cy = cy;
    return m;
  }
  void wheel(float cx, float cy, float R, int spokes, float ang0) {
    OilMover* m = mover(OilMover::Wheel, cx, cy);
    if (!m) return;
    m->rad = R + 1.5f;
    m->spokes = spokes;
    m->ang = ang0;
    m->invI = 1.0f / (2.6f * R * R);
    m->damp = 0.045f;
    for (int k = 0; k < spokes && m->segN < kOilMaxMoverSegs; ++k) {
      const float a = 2 * kPi * k / spokes, c = cosf(a), sn = sinf(a);
      m->seg[m->segN++] = {c * R * 0.22f, sn * R * 0.22f, c * R, sn * R, 1.3f};
      // 羽根の先の受け皿（回る向きの両側へ少し張り出す）
      const float px = -sn * R * 0.20f, py = c * R * 0.20f;
      if (m->segN < kOilMaxMoverSegs) m->seg[m->segN++] = {c * R - px, sn * R - py, c * R + px, sn * R + py, 1.2f};
    }
  }
  // シーソー: 腕（受け皿）が dir の向き、反対側におもり。おもりが下がって腕が上がった所で待ち、しずくがたまると傾いてこぼす
  void seesaw(float cx, float cy, int dir, float L) {
    OilMover* m = mover(OilMover::Seesaw, cx, cy);
    if (!m) return;
    const float d = (float)dir;
    m->rad = L + 3.0f;
    m->lo = -0.40f;
    m->hi = 0.40f;
    m->ang = dir > 0 ? m->lo : m->hi;
    m->cwx = -d * L * 0.52f;
    m->cwm = 6.0f;
    m->invI = 1.0f / 5200.0f;
    m->damp = 0.06f;
    m->seg[m->segN++] = {-d * L * 0.52f, 0, d * L, 0, 1.4f};         // さお
    m->seg[m->segN++] = {d * L, -5.5f, d * L, 5.5f, 1.2f};          // 先のふち
    m->seg[m->segN++] = {d * 7.0f, -5.5f, d * 7.0f, 5.5f, 1.2f};    // 軸のそばのふち
  }
  void railHelix(float y0, float y1, float amp, float turns) {
    OilRail& r = s.rail_;
    r.on = true;
    r.cx = 0;
    r.y0 = y0;
    r.y1 = y1;
    r.amp = amp;
    r.turns = turns;
    r.pole = 4.0f;
    // 絵: 奥の半分（暗い）→ 芯 → 手前の半分。15 度ごとの折れ線
    const int n = (int)(turns * 24.0f);
    for (int pass = 0; pass < 2; ++pass) {
      for (int k = 0; k < n; ++k) {
        const float t0 = (float)k / n, t1 = (float)(k + 1) / n;
        const float a0 = 2 * kPi * turns * t0, a1 = 2 * kPi * turns * t1;
        const bool front = cosf((a0 + a1) * 0.5f) > 0;
        if (front != (pass == 1)) continue;
        cap(amp * sinf(a0), y0 + (y1 - y0) * t0, amp * sinf(a1), y0 + (y1 - y0) * t1, front ? 2.2f : 1.6f,
            front ? OilStyle::Solid2 : OilStyle::Back, false);
      }
      if (pass == 0) cap(0, y0 - 4.0f, 0, y1 + 4.0f, r.pole, OilStyle::Pole, false);
    }
  }
};

void OilSim::setDesign(int d, bool flipped) {
  if (!x_) return;
  if (d < 0) d = 0;
  if (d >= kOilDesigns) d = kOilDesigns - 1;
  design_ = d;
  n_ = 0;
  shapeN_ = 0;
  moverN_ = 0;
  rail_ = OilRail();
  steps_ = 0;
  activity_ = 1.0f;
  dripCool_ = 0;
  seed_ = 0x2545F491u + (uint32_t)d * 7919u;
  const Phys& ph = kPhys[d];
  keep_ = ph.keep;
  pk_ = ph.pk;
  pkn_ = ph.pkn;
  visc_ = ph.visc;
  mix_ = ph.mix;
  lava_ = ph.lava;
  tintMode_ = ph.tint;

  OilBuilder b{*this, round_, hw_, hh_, OilShape()};
  const bool R = round_;
  const float yp = R ? 100.0f : 85.0f;        // 上下の仕切り板の高さ
  const float yFill = -(yp - 4.0f);            // しずくを入れる部屋の下の端
  switch (d) {
    case 0: {  // らせん: 真ん中の穴から落ちて、らせんの坂をぐるぐるすべる
      const int m = b.mark();
      const float holes[1] = {0};
      b.plate(-yp, holes, 1, 4.5f, 0.72f, R ? 0.22f : 0.16f);
      b.sym(m);
      const float ye = yp - 15.0f;
      b.railHelix(-ye, ye, R ? 92.0f : 110.0f, R ? 3.0f : 3.0f);
      buildShapeGrid();
      fill(0, 220, true, yFill, 1.0f, 0, 255);
      break;
    }
    case 1: {  // 水車: 穴から落ちるしずくが水車の片側に当たって回す
      const int m = b.mark();
      if (R) {
        const float holes[3] = {-92, 10, 78};
        b.plate(-yp, holes, 3, 4.5f, 0.45f);
      } else {
        const float holes[3] = {-104, 12, 90};
        b.plate(-yp, holes, 3, 4.5f, 0.45f);
      }
      b.sym(m);
      if (R) {
        b.wheel(-80, -36, 22, 6, 0.3f);
        b.wheel(90, -30, 22, 6, 0.9f);
        b.wheel(-90, 30, 22, 6, 0.1f);
        b.wheel(80, 36, 22, 6, 0.6f);
        b.wheel(0, 0, 32, 8, 0.2f);
      } else {
        b.wheel(-90, -30, 24, 6, 0.3f);
        b.wheel(104, -30, 24, 6, 0.9f);
        b.wheel(-104, 30, 24, 6, 0.1f);
        b.wheel(90, 30, 24, 6, 0.6f);
        b.wheel(0, 0, 30, 8, 0.2f);
      }
      buildShapeGrid();
      fill(0, 230, true, yFill, 1.0f, 0, 150);
      break;
    }
    case 2: {  // 段々: ふちのある受け皿が階段に並ぶ。たまるとふちからあふれて、糸を引いて次の段へ
      const int m = b.mark();
      const float holes[1] = {R ? -64.0f : -70.0f};
      b.plate(-yp, holes, 1, 4.5f, 0.70f);
      b.sym(m);
      const float L = R ? 58.0f : 64.0f, dx = R ? 36.0f : 40.0f, dy = 30.0f, sl = 0.13f;
      for (int i = 0; i < 5; ++i) {
        const float cx = (i - 2) * dx, cy = (i - 2) * dy;
        const float x0 = cx - L * 0.5f, x1 = cx + L * 0.5f, y0 = cy - sl * L * 0.5f, y1 = cy + sl * L * 0.5f;
        b.cap(x0, y0, x1, y1, 2.0f);
        b.cap(x0, y0 - 2.6f, x0, y0 + 2.6f, 1.8f);
        b.cap(x1, y1 - 2.6f, x1, y1 + 2.6f, 1.8f);
      }
      buildShapeGrid();
      fill(0, 220, true, yFill, 1.0f, 0, 255);
      break;
    }
    case 3: {  // 雨: 穴のたくさん開いた板が 4 枚。穴は板ごとに半分ずつずれていて、雨のように降る
      const int m = b.mark();
      float h1[10], h2[10];
      int n1 = 0, n2 = 0;
      const float pitch = R ? 36.0f : 40.0f;
      const float w1 = b.wallX(yp) - 14.0f, w2 = b.wallX(30.0f) - 12.0f;
      for (float x = -3.25f * pitch; x < w1 && n1 < 10; x += pitch)
        if (x > -w1) h1[n1++] = x;
      for (float x = -3.75f * pitch; x < w2 && n2 < 10; x += pitch)
        if (x > -w2) h2[n2++] = x;
      b.plate(-yp, h1, n1, 4.3f, 0.40f, 0.42f);
      b.plate(-30.0f, h2, n2, 4.3f, 0.40f, 0.42f);
      b.sym(m);
      buildShapeGrid();
      fill(0, 250, true, yFill, 1.0f, 0, 255);
      break;
    }
    case 4: {  // 砂時計: 両側の壁から出たくびれを、重さの少し違う 2 色が通る
      // 丸い器では、くびれの板の外の角を器の外まで伸ばす（板と丸い壁の間に、しずくの入るすき間を作らない）
      const float neck = 6.0f, yw = R ? 128.0f : 82.0f, wx = R ? 172.0f : b.wallX(yw) + 8.0f;
      b.tri(-wx, -yw, -neck, 0, -wx, yw, OilStyle::Glass);
      b.tri(wx, yw, neck, 0, wx, -yw, OilStyle::Glass);
      b.gate(0, 0, neck + 5.0f, 0.60f, true);
      buildShapeGrid();
      fill(0, 260, true, 0, 1.0f, 0, 0);
      // 左半分と右半分で色を分ける（右の色は少し軽い）。くびれで 2 色がより合わさって落ちる
      for (int i = 0; i < n_; ++i)
        if (x_[i] > 0) {
          species_[i] = 1;
          buoy_[i] = 0.82f;
          tint_[i] = 255;
        }
      break;
    }
    case 5: {  // 泡: 液より軽い泡が、斜めの板の下をすべって上っていく
      const int m = b.mark();
      float h1[8];
      int n1 = 0;
      const float w1 = b.wallX(yp) - 16.0f;
      for (float x = -2.0f * 46.0f; x < w1 && n1 < 8; x += 46.0f)
        if (x > -w1) h1[n1++] = x + 9.0f;
      b.plate(-yp, h1, n1, 4.3f, 0.35f);
      b.sym(m);
      // 斜めの板（両端があいているので、どちら向きでも閉じ込めない）。段ごとに傾きが逆
      const float lx = 30.0f, ly = 13.0f;
      for (int row = -1; row <= 1; ++row) {
        const float y = row * 50.0f, sgn = row == 0 ? -1.0f : 1.0f;
        const float w = b.wallX(fabsf(y) + ly) - 10.0f;
        const float pitchX = 2 * lx + 14.0f;
        for (float x = (row == 0 ? -1.5f : -2.0f) * pitchX; x < w; x += pitchX) {
          if (x - lx < -w || x + lx > w) continue;
          b.cap(x - lx, y + sgn * ly, x + lx, y - sgn * ly, 1.7f);
        }
      }
      buildShapeGrid();
      fill(0, 210, false, -yFill, -1.0f, 0, 255);
      break;
    }
    case 6: {  // 入れ替わり: 重い色は下へ、軽い色は上へ。ひし形のすき間を、色ごとに 1 つおきの通り道ですれ違う
      const float pitch = 56.0f, half = 21.0f, wgap = 12.0f;
      for (int row = -1; row <= 1; ++row) {
        const float y = row * 32.0f;
        const float w = b.wallX(fabsf(y));
        const float off = row == 0 ? 0.5f * pitch : 0.0f;
        float lo = 1e9f, hi = -1e9f;
        for (float x = -4.0f * pitch + off; x < w; x += pitch) {
          if (x - half < -w + wgap + 6.0f || x + half > w - wgap - 6.0f) continue;
          b.diamond(x - half, x + half, y, 9.0f);
          if (x < lo) lo = x;
          if (x > hi) hi = x;
        }
        // 壁ぎわは、壁が厚いくさび（壁との間にくぼみを作らない。しずくが閉じ込められるため）
        b.tri(-w - 6.0f, y - 9.0f, lo - half - wgap, y, -w - 6.0f, y + 9.0f);
        b.tri(w + 6.0f, y + 9.0f, hi + half + wgap, y, w + 6.0f, y - 9.0f);
        if (row != 0) continue;
        // 真ん中の段のすき間（くさびとの間も）は細い口。1 つおきに、片方の色だけが通れる（見えない栓）。
        // 止められる色には、すき間をまたぐ丸い山になる（谷に残らず、隣の通り道へ流れる）
        int k = 0;
        for (float gx = lo - half - 0.5f * wgap; gx < hi + half + wgap; ++k) {
          const float gr = (gx < lo || gx > hi) ? 0.5f * wgap : 0.5f * pitch - half;
          b.gate(gx, y, gr + 5.0f, 0.5f, true);
          OilShape* q = b.add(OilShapeType::Circle, OilStyle::None, true);
          q->x0 = gx; q->y0 = y; q->r = gr + 16.0f; q->x2 = (float)(1 + (k & 1));
          gx = gx < lo ? lo + 0.5f * pitch : (gx + pitch > hi ? hi + half + 0.5f * wgap : gx + pitch);
          if (k > 12) break;
        }
      }
      buildShapeGrid();
      fill(0, 120, true, -46.0f, 1.0f, 0, 0);
      fill(1, 120, false, 46.0f, -0.9f, 255, 255);
      break;
    }
    case 7: {  // ピン: 互い違いのピンに当たって、パチンコのように散る
      const int m = b.mark();
      if (R) {
        const float holes[3] = {-64, 6, 76};
        b.plate(-yp, holes, 3, 4.5f, 0.40f);
      } else {
        const float holes[5] = {-114, -51, 6, 63, 120};
        b.plate(-yp, holes, 5, 4.5f, 0.32f);
      }
      b.sym(m);
      const float px = R ? 28.0f : 30.0f, py = R ? 21.0f : 18.0f;
      const int rows = R ? 3 : 3;
      for (int row = -rows; row <= rows; ++row) {
        const float y = row * py;
        const float w = b.wallX(fabsf(y)) - 9.0f;
        const float off = (row & 1) ? 0.5f * px : 0.0f;
        for (float x = -6.0f * px + off; x < w; x += px) {
          if (x < -w) continue;
          const bool big = (row == 0) && (fabsf(fabsf(x) - 2.0f * px) < 1.0f);
          b.circ(x, y, big ? 7.5f : 3.4f, big ? OilStyle::Solid : OilStyle::Solid2);
        }
      }
      buildShapeGrid();
      fill(0, 230, true, yFill, 1.0f, 0, 255);
      break;
    }
    case 8: {  // ラバランプ: 下で温まると軽くなって上り、上で冷えると沈む
      buildShapeGrid();
      // 大きさの違うかたまりを、底に並べて置く
      static const uint8_t kSize[kLavaBlobs] = {60, 38, 52, 30, 46, 36};
      const float span = (R ? 0.62f : 0.86f) * hw_;
      for (int k = 0; k < kLavaBlobs; ++k) {
        const float bx = -span + 2.0f * span * (k + 0.5f) / kLavaBlobs;
        const float by = (R ? 0.74f : 1.0f) * hh_ - 16.0f - ((k & 1) ? 30.0f : 0.0f);
        lavaT_[k] = 0;
        int placed = 0;
        for (int ring = 0; placed < kSize[k] && ring < 6; ++ring) {
          const int m = ring == 0 ? 1 : ring * 6;
          for (int j = 0; j < m && placed < kSize[k] && n_ < kOilMaxParticles; ++j, ++placed) {
            const float a = 6.2832f * j / m + ring * 0.4f, rr = ring * kD0 * 0.9f;
            const int i = n_++;
            x_[i] = bx + cosf(a) * rr;
            y_[i] = by + sinf(a) * rr;
            vx_[i] = vy_[i] = 0;
            buoy_[i] = 0.8f;
            species_[i] = (uint8_t)k;
            temp_[i] = 0; railT_[i] = 0; state_[i] = 0; nb_[i] = 0; tint_[i] = 0;
          }
        }
      }
      break;
    }
    default: {  // 9 シーソー: おもりの付いた受け皿。しずくがたまると傾いてこぼし、空になると戻る
      const int m = b.mark();
      const float L = R ? 52.0f : 56.0f;
      const float xa = R ? -92.0f : -120.0f, yb = R ? 34.0f : 30.0f;
      const float xb = xa + 1.5f * L;
      const float holes[2] = {xa + 0.5f * L, -xb + 0.5f * L};
      b.plate(-yp, holes, 2, 4.5f, 0.55f);
      b.sym(m);
      b.seesaw(xa, -yb, +1, L);
      b.seesaw(xb, yb, -1, L);
      b.seesaw(-xb, -yb, +1, L);
      b.seesaw(-xa, yb, -1, L);
      buildShapeGrid();
      fill(0, 220, true, yFill, 1.0f, 0, 200);
      break;
    }
  }
  if (flipped) {
    for (int i = 0; i < n_; ++i) {
      x_[i] = -x_[i];
      y_[i] = -y_[i];
    }
    for (int m = 0; m < moverN_; ++m)
      if (movers_[m].kind == OilMover::Seesaw) movers_[m].ang = -movers_[m].ang;
  }
  publish();
}

// ---- はじめ・片付け ---------------------------------------------------------------------------
bool OilSim::init(bool round) {
  release();
  round_ = round;
  hw_ = round ? kOilRoundR : kOilRectHalfW;
  hh_ = round ? kOilRoundR : kOilRectHalfH;
  const int N = kOilMaxParticles;
  float* f = (float*)fastAlloc(sizeof(float) * N * 9);
  uint8_t* b = (uint8_t*)fastAlloc((size_t)N * 4);
  cellStart_ = (uint16_t*)fastAlloc(sizeof(uint16_t) * (kGrid * kGrid + 1));
  cellOf_ = (uint16_t*)fastAlloc(sizeof(uint16_t) * N * 2);
  shapes_ = (OilShape*)malloc(sizeof(OilShape) * kOilMaxShapes);
  ogStart_ = (uint16_t*)malloc(sizeof(uint16_t) * (kOg * kOg + 1));
  frame_ = (Frame*)malloc(sizeof(Frame));
  if (!f || !b || !cellStart_ || !cellOf_ || !shapes_ || !ogStart_ || !frame_) {
    free(f); free(b);
    release();
    return false;
  }
  x_ = f; y_ = f + N; vx_ = f + 2 * N; vy_ = f + 3 * N; px_ = f + 4 * N; py_ = f + 5 * N;
  buoy_ = f + 6 * N; temp_ = f + 7 * N; railT_ = f + 8 * N;
  tint_ = b; species_ = b + N; nb_ = b + 2 * N; state_ = b + 3 * N;
  sorted_ = cellOf_ + N;
  memset(ogStart_, 0, sizeof(uint16_t) * (kOg * kOg + 1));
  *frame_ = Frame();
  n_ = 0;
  design_ = -1;
  return true;
}

void OilSim::release() {
  free(x_);
  free(tint_);
  free(cellStart_);
  free(cellOf_);
  free(shapes_);
  free(ogStart_);
  free(ogItems_);
  free(frame_);
  x_ = y_ = vx_ = vy_ = px_ = py_ = buoy_ = temp_ = railT_ = nullptr;
  tint_ = species_ = nb_ = state_ = nullptr;
  cellStart_ = cellOf_ = sorted_ = nullptr;
  shapes_ = nullptr;
  ogStart_ = nullptr;
  ogItems_ = nullptr;
  ogCap_ = 0;
  frame_ = nullptr;
  n_ = shapeN_ = moverN_ = 0;
}

int OilSim::railCount() const {
  int k = 0;
  for (int i = 0; i < n_; ++i) k += (state_[i] & kOnRail) ? 1 : 0;
  return k;
}

void OilSim::publish() {
  if (!frame_) return;
  Frame& f = *frame_;
  f.n = n_;
  const float pole = rail_.pole + 1.0f;
  for (int i = 0; i < n_; ++i) {
    f.x[i] = (int16_t)(x_[i] * 16.0f);
    f.y[i] = (int16_t)(y_[i] * 16.0f);
    f.tint[i] = tint_[i];
    // らせんの奥を通っている粒は、芯の向こうにいる間は見えない
    f.show[i] = !((state_[i] & kOnRail) && temp_[i] < 0 && fabsf(x_[i] - rail_.cx) < pole);
  }
  f.moverN = moverN_;
  for (int m = 0; m < moverN_; ++m) f.moverAng[m] = movers_[m].ang;
}

// ---- 指 ------------------------------------------------------------------------------------
void OilSim::stir(float x, float y, float dvx, float dvy, float r) {
  const float r2 = r * r, inv = 1.0f / r2;
  for (int i = 0; i < n_; ++i) {
    if (state_[i] & kOnRail) continue;
    const float dx = x_[i] - x, dy = y_[i] - y, d2 = dx * dx + dy * dy;
    if (d2 >= r2) continue;
    const float w = 1.0f - d2 * inv;
    vx_[i] += dvx * w;
    vy_[i] += dvy * w;
  }
}

void OilSim::poke(float x, float y, float r, float power) {
  const float r2 = r * r, inv = 1.0f / r2;
  for (int i = 0; i < n_; ++i) {
    const float dx = x_[i] - x, dy = y_[i] - y, d2 = dx * dx + dy * dy;
    if (d2 >= r2) continue;
    if (state_[i] & kOnRail) {  // らせんの上の粒は、つつくと坂から落ちる
      state_[i] &= (uint8_t)~kOnRail;
      vx_[i] = vy_[i] = 0;
    }
    const float w = (1.0f - d2 * inv) * power * rsqrtFast(d2 + 1.0f);
    vx_[i] += dx * w;
    vy_[i] += dy * w;
  }
}

// ---- 1 小刻み --------------------------------------------------------------------------------
inline void OilSim::collideShape(const OilShape& s, float& x, float& y, bool& hit, float& gate, float gdir, int sp) const {
  switch (s.type) {
    case OilShapeType::Circle: {
      if (s.x2 != 0 && (int)s.x2 != sp + 1) return;   // 色ごとの通り道: 決まった色だけを止める
      const float dx = x - s.x0, dy = y - s.y0, R = s.r + kRp;
      const float d2 = dx * dx + dy * dy;
      if (d2 >= R * R || d2 < 1e-6f) return;
      const float k = rsqrtFast(d2) * R;
      x = s.x0 + dx * k;
      y = s.y0 + dy * k;
      hit = true;
      return;
    }
    case OilShapeType::Gate: {
      const float dx = x - s.x0, dy = y - s.y0;
      // 部屋から出ていく向きのときだけ絞る（y1 = 0 は、いつも絞る）。入ってくる側の口は素通し
      if (dx * dx + dy * dy < s.r * s.r && (s.y1 == 0 || s.y0 * gdir < 0)) gate = s.k;
      return;
    }
    case OilShapeType::Capsule: {
      if (!s.solid) return;
      const float ex = s.x1 - s.x0, ey = s.y1 - s.y0;
      float t = ((x - s.x0) * ex + (y - s.y0) * ey) * s.il[0];
      t = t < 0 ? 0 : (t > 1 ? 1 : t);
      const float qx = s.x0 + ex * t, qy = s.y0 + ey * t;
      float dx = x - qx, dy = y - qy;
      const float R = s.r + kRp;
      float d2 = dx * dx + dy * dy;
      if (d2 >= R * R) return;
      if (d2 < 1e-6f) { dx = -ey; dy = ex; d2 = dx * dx + dy * dy; }
      const float k = rsqrtFast(d2) * R;
      x = qx + dx * k;
      y = qy + dy * k;
      hit = true;
      return;
    }
    case OilShapeType::Tri: {
      const float X[3] = {s.x0, s.x1, s.x2}, Y[3] = {s.y0, s.y1, s.y2};
      float best = 1e18f, bx = 0, by = 0;
      int pos = 0;
      for (int e = 0; e < 3; ++e) {
        const int f = e == 2 ? 0 : e + 1;
        const float ex = X[f] - X[e], ey = Y[f] - Y[e], px = x - X[e], py = y - Y[e];
        if (ex * py - ey * px > 0) ++pos;
        float t = (px * ex + py * ey) * s.il[e];
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
        const float qx = X[e] + ex * t, qy = Y[e] + ey * t;
        const float d2 = (x - qx) * (x - qx) + (y - qy) * (y - qy);
        if (d2 < best) { best = d2; bx = qx; by = qy; }
      }
      const bool in = pos == 0 || pos == 3;
      if ((!in && best >= kRp * kRp) || best < 1e-6f) return;
      float k = rsqrtFast(best) * kRp;
      if (in) k = -k;
      x = bx + (x - bx) * k;
      y = by + (y - by) * k;
      hit = true;
      return;
    }
  }
}

void OilSim::step() {
  ++steps_;
  const int n = n_;
  if (n <= 0 || !x_) return;
  // 重力（振ったときも 1.5g まで）
  float gxn = gx_, gyn = gy_;
  const float gl2 = gxn * gxn + gyn * gyn;
  if (gl2 > 2.25f) {
    const float k = 1.5f * rsqrtFast(gl2);
    gxn *= k;
    gyn *= k;
  }
  const float gx = gxn * kAcc * gScale_, gy = gyn * kAcc * gScale_;
  const float keep = keep_;

  // 1) 格子（数え上げの並べ替え）と、速さ（重力・浮力・液の抵抗）。前の位置を覚えて、速さの分だけ先へ進める
  const int cells = kGrid * kGrid;
  uint16_t* cs = cellStart_;
  memset(cs, 0, sizeof(uint16_t) * (cells + 1));
  for (int i = 0; i < n; ++i) {
    if (state_[i] & kOnRail) { cellOf_[i] = 0xFFFF; continue; }
    int cx = (int)((x_[i] + kGridOff) * (1.0f / kH)), cy = (int)((y_[i] + kGridOff) * (1.0f / kH));
    cx = cx < 1 ? 1 : (cx > kGrid - 2 ? kGrid - 2 : cx);
    cy = cy < 1 ? 1 : (cy > kGrid - 2 ? kGrid - 2 : cy);
    const int c = cy * kGrid + cx;
    cellOf_[i] = (uint16_t)c;
    ++cs[c];
    const float b = buoy_[i];
    vx_[i] = (vx_[i] + gx * b) * keep;
    vy_[i] = (vy_[i] + gy * b) * keep;
    px_[i] = x_[i];
    py_[i] = y_[i];
    x_[i] += vx_[i];
    y_[i] += vy_[i];
  }
  {
    int sum = 0;
    for (int c = 0; c < cells; ++c) { sum += cs[c]; cs[c] = (uint16_t)sum; }
    cs[cells] = (uint16_t)sum;
    for (int i = 0; i < n; ++i)
      if (cellOf_[i] != 0xFFFF) sorted_[--cs[cellOf_[i]]] = (uint16_t)i;
  }

  // 2) 近い粒どうし: 二重密度の緩和（Clavet 2005。World の水と同じ考え方）。まわりの粒が少ない（密度が低い）と引き合い、
  //    多いと押し合う。これで「つながって玉になる・糸を引く・たまりは平らにならす」が 1 つの式で出る。粘りは速さの差を打ち消す
  {
    const float h2 = kH * kH, invH = 1.0f / kH, dmax = 0.3f * kH;
    const float pk = pk_, pkn = pkn_, rho0 = kRho0, visc = visc_;
    const bool mix = mix_;
    const int nfree = cs[cells];
    int nbi[kMaxNb];
    float nq[kMaxNb], nux[kMaxNb], nuy[kMaxNb];
    for (int s = 0; s < nfree; ++s) {
      const int i = sorted_[s];
      const float xi = x_[i], yi = y_[i];
      const int c0 = cellOf_[i];
      float rho = 0, rhoN = 0;
      int m = 0;
      for (int oy = -kGrid; oy <= kGrid; oy += kGrid) {
        const int row = c0 + oy;
        for (int k = cs[row - 1], e = cs[row + 2]; k < e; ++k) {  // 横に並んだ 3 ますは続いている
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
          if (m < kMaxNb) {
            nbi[m] = j;
            nq[m] = q;
            nux[m] = dx * ir;
            nuy[m] = dy * ir;
            ++m;
          }
        }
      }
      nb_[i] = (uint8_t)m;
      const float P = pk * (rho - rho0), PN = pkn * rhoN;
      const float vxi = vx_[i], vyi = vy_[i];
      const uint8_t si = species_[i];
      float dxi = 0, dyi = 0;
      for (int t = 0; t < m; ++t) {
        const float q = nq[t];
        const int j = nbi[t];
        const float u = (vxi - vx_[j]) * nux[t] + (vyi - vy_[j]) * nuy[t];
        float D = (P * q + PN * q * q) * 0.5f + q * visc * u * 0.5f;
        if (D < 0 && !mix && species_[j] != si) D = 0;   // 色の違う粒とは引き合わない（混ざらない）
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

  // 3) 動かして、形・動くもの・壁から押し出す。動いた分が次の速さになる
  float mc[kOilMaxMovers], ms[kOilMaxMovers];
  for (int m = 0; m < moverN_; ++m) {
    mc[m] = cosf(movers_[m].ang);
    ms[m] = sinf(movers_[m].ang);
    movers_[m].torque = 0;
  }
  const float vt = kAcc * keep / (1.0f - keep);   // 1g での終端の速さ
  const float fall2 = (0.55f * vt) * (0.55f * vt), slow2 = (0.40f * vt) * (0.40f * vt);
  const float wallR = hw_ - kRp, wallR2 = wallR * wallR, wx = hw_ - kRp, wy = hh_ - kRp;
  // 時間で変わる色合い: 0 → 255 → 0 を 44 秒でひと回り
  const uint32_t ph = steps_ % 2640u;
  const uint8_t timeTint = (uint8_t)(ph < 1320u ? ph * 255u / 1320u : (2640u - ph) * 255u / 1320u);
  float act = 0;
  int landed = 0, nfree = 0;
  float landBuoy = 0;
  for (int i = 0; i < n; ++i) {
    const uint8_t st = state_[i];
    if (st & kOnRail) continue;
    ++nfree;
    const float x0 = px_[i], y0 = py_[i];
    float x = x_[i], y = y_[i];
    bool hit = false;
    float gate = 1.0f;
    {
      const int oc = (int)((y + kOgOff) * (1.0f / kOgCell)) * kOg + (int)((x + kOgOff) * (1.0f / kOgCell));
      if ((unsigned)oc < (unsigned)(kOg * kOg))
        for (int k = ogStart_[oc], e = ogStart_[oc + 1]; k < e; ++k) collideShape(shapes_[ogItems_[k]], x, y, hit, gate, gyn * buoy_[i], species_[i]);
    }
    for (int m = 0; m < moverN_; ++m) {
      OilMover& M = movers_[m];
      const float dx = x - M.cx, dy = y - M.cy, RR = M.rad + kRp;
      if (dx * dx + dy * dy >= RR * RR) continue;
      // 動くものの向きへ回して当てる
      float lx = dx * mc[m] + dy * ms[m], ly = -dx * ms[m] + dy * mc[m];
      bool mh = false;
      for (int k = 0; k < M.segN; ++k) {
        const OilMover::Seg& sg = M.seg[k];
        const float ex = sg.x1 - sg.x0, ey = sg.y1 - sg.y0;
        const float l2 = ex * ex + ey * ey;
        float t = ((lx - sg.x0) * ex + (ly - sg.y0) * ey);
        t = t <= 0 ? 0 : (t >= l2 ? 1 : t * rsqrtFast(l2) * rsqrtFast(l2));
        const float qx = sg.x0 + ex * t, qy = sg.y0 + ey * t;
        float ddx = lx - qx, ddy = ly - qy;
        const float R = sg.r + kRp;
        float d2 = ddx * ddx + ddy * ddy;
        if (d2 >= R * R) continue;
        if (d2 < 1e-6f) { ddx = -ey; ddy = ex; d2 = ddx * ddx + ddy * ddy; }
        const float k2 = rsqrtFast(d2) * R;
        const float nxl = qx + ddx * k2, nyl = qy + ddy * k2;
        // 粒を押した分の反作用が、動くものを回す
        M.torque -= lx * (nyl - ly) - ly * (nxl - lx);
        lx = nxl;
        ly = nyl;
        mh = true;
      }
      if (mh) {
        x = M.cx + lx * mc[m] - ly * ms[m];
        y = M.cy + lx * ms[m] + ly * mc[m];
        hit = true;
      }
    }
    if (round_) {
      const float d2 = x * x + y * y;
      if (d2 > wallR2) {
        const float k = rsqrtFast(d2) * wallR;
        x *= k;
        y *= k;
        hit = true;
      }
    } else {
      if (x < -wx) { x = -wx; hit = true; }
      else if (x > wx) { x = wx; hit = true; }
      if (y < -wy) { y = -wy; hit = true; }
      else if (y > wy) { y = wy; hit = true; }
    }
    if (gate != 1.0f) {
      // しぼりの口を通った粒に色を付ける（1 = 時間でゆっくり変わる色、2 = 口の場所ごとの色）
      if (tintMode_ == 1) tint_[i] = timeTint;
      else if (tintMode_ == 2) tint_[i] = (uint8_t)clampf(128.0f + x * (120.0f / hw_), 0, 255);
      // 細い口の中は液が流れにくい: 動きそのものを縮める
      x = x0 + (x - x0) * gate;
      y = y0 + (y - y0) * gate;
    }
    float nvx = x - x0, nvy = y - y0;
    const float s2 = nvx * nvx + nvy * nvy;
    if (s2 > kVmax * kVmax) {
      const float k = kVmax * rsqrtFast(s2);
      nvx *= k;
      nvy *= k;
    }
    x_[i] = x;
    y_[i] = y;
    vx_[i] = nvx;
    vy_[i] = nvy;
    act += fabsf(nvx) + fabsf(nvy);
    // 落ちてきた粒が、板・壁・たまりに着いた（音）
    const bool crowd = nb_[i] >= 5 && s2 < slow2;
    if ((st & kFalling) && (hit || crowd)) {
      ++landed;
      landBuoy += buoy_[i];
    }
    state_[i] = (uint8_t)((hit ? kContact : 0) | ((!hit && !crowd && s2 > fall2) ? kFalling : 0));
  }
  if (nfree > 0) activity_ += (act / nfree - activity_) * 0.05f;

  stepMovers();
  if (rail_.on) stepRail();
  if (lava_) stepLava();

  if (dripCool_ > 0) dripCool_ -= 1.0f;
  if (landed > 0 && dripCool_ <= 0 && listener_.drip) {
    dripCool_ = lava_ ? 70.0f : 14.0f;   // 続けて鳴らさない（1 秒に 4 回まで。ラバランプはごくたまに）
    const float vol = clampf(0.35f + 0.16f * landed, 0, 1);
    // 泡（軽い粒）は低い「ぽこ」、しずくは粒の数が多いほど低い「ぽちゃ」
    const float pitch = landBuoy < 0 ? 0.15f + 0.2f * ((rnd() & 255) / 255.0f) : clampf(0.95f - 0.12f * landed, 0.3f, 1.0f) - 0.2f * ((rnd() & 255) / 255.0f);
    listener_.drip(listener_.ctx, vol, pitch);
  }
}

void OilSim::stepMovers() {
  const float gx = gx_ * kAcc * gScale_, gy = gy_ * kAcc * gScale_;
  for (int m = 0; m < moverN_; ++m) {
    OilMover& M = movers_[m];
    float tq = M.torque;
    if (M.cwm != 0) {
      const float rx = M.cwx * cosf(M.ang), ry = M.cwx * sinf(M.ang);
      tq += M.cwm * (rx * gy - ry * gx);
    }
    M.om = clampf((M.om + tq * M.invI) * (1.0f - M.damp), -0.07f, 0.07f);
    M.ang += M.om;
    if (M.lo <= M.hi) {
      if (M.ang < M.lo || M.ang > M.hi) {
        if (fabsf(M.om) > 0.012f && listener_.tick) listener_.tick(listener_.ctx, 1, clampf(fabsf(M.om) * 22.0f, 0.2f, 1.0f));
        M.ang = M.ang < M.lo ? M.lo : M.hi;
        M.om = 0;
      }
    } else {
      if (M.ang > kPi) M.ang -= 2 * kPi;
      else if (M.ang < -kPi) M.ang += 2 * kPi;
      if (M.spokes > 0) {  // 羽根が 1 枚ぶん回るたびに「カタ」
        const int tick = (int)floorf(M.ang * M.spokes * (1.0f / (2 * kPi)));
        if (tick != M.lastTick) {
          M.lastTick = tick;
          if (listener_.tick && fabsf(M.om) > 0.004f) listener_.tick(listener_.ctx, 0, clampf(fabsf(M.om) * 18.0f, 0.15f, 1.0f));
        }
      }
    }
  }
}

// らせんの坂: 端に着いた粒は道に乗り、重力の向きへ決まった速さですべる。前の粒との間隔を保つ（数珠つなぎ）
void OilSim::stepRail() {
  const OilRail& R = rail_;
  const float gl2 = gx_ * gx_ + gy_ * gy_;
  float dir = gl2 > 1e-4f ? gy_ * rsqrtFast(gl2 > 0.25f ? gl2 : 0.25f) : 0;
  dir = clampf(dir, -1, 1);
  const float span = 2 * kPi * R.turns;
  const float dT = kRailOmega * gScale_ * dir / span, gapT = kRailGap / span;
  const int n = n_;
  const bool open = steps_ % 66u < 24u;
  for (int i = 0; i < n; ++i) {
    if (!(state_[i] & kOnRail)) continue;
    const float t0 = railT_[i], d = dT * (buoy_[i] < 0 ? -1.0f : 1.0f);
    // 入り口では少し待たせて、数粒まとめて送り出す（1 粒ずつだと点に見える。まとまると、しずくに見える）
    if (!open && (t0 == 0.0f || t0 == 1.0f)) continue;
    float t = t0 + d;
    for (int j = 0; j < n; ++j) {
      if (j == i || !(state_[j] & kOnRail)) continue;
      const float tj = railT_[j];
      if (d > 0 && tj > t0 && tj - gapT < t) t = tj - gapT;
      else if (d < 0 && tj < t0 && tj + gapT > t) t = tj + gapT;
      else if (tj == t0 && j < i) t = t0;   // 入り口で重なっている: 番号の小さい方が先に出る
    }
    if (d > 0 ? t < t0 : t > t0) t = t0;
    railT_[i] = t;
    if (t >= 1.0f || t <= 0.0f) {
      const bool out = t >= 1.0f ? d > 0 : d < 0;
      if (out) {  // 道の終わり: 離れて落ちる
        state_[i] &= (uint8_t)~kOnRail;
        x_[i] = R.cx + ((int)(rnd() & 15) - 8) * 0.05f;
        y_[i] = t >= 1.0f ? R.y1 + 1.0f : R.y0 - 1.0f;
        vx_[i] = 0;
        vy_[i] = t >= 1.0f ? 0.3f : -0.3f;
        temp_[i] = 0;
        continue;
      }
      t = t >= 1.0f ? 1.0f : 0.0f;
      railT_[i] = t;
    }
    const float a = span * t;
    x_[i] = R.cx + R.amp * sinf(a);
    y_[i] = R.y0 + (R.y1 - R.y0) * t;
    temp_[i] = cosf(a);   // 手前（正）か奥（負）か
    vx_[i] = vy_[i] = 0;
  }
  // 入り口（重力の上手の端）に来た粒を乗せる
  if (dir > 0.15f || dir < -0.15f) {
    for (int i = 0; i < n; ++i) {
      if (state_[i] & kOnRail) continue;
      const bool down = (buoy_[i] < 0) != (dir > 0);   // この粒が画面の下へ進むか
      const float ey = down ? R.y0 : R.y1;
      const float dx = x_[i] - R.cx, dy = y_[i] - ey;
      if (dx * dx > 49.0f || dy * dy > 30.0f) continue;
      state_[i] |= kOnRail;
      railT_[i] = down ? 0.0f : 1.0f;
      temp_[i] = 1;
      vx_[i] = vy_[i] = 0;
    }
  }
}

// ラバランプ: 大きさの違う 6 つのかたまり。かたまりごとに温度があり、底で温まると軽くなって上り、上の端で冷えると沈む。
//   途中では「温かい・冷たい」のどちらかへ寄っていく（半端な温度で真ん中に止まらない）。
//   粒は自分のかたまりの真ん中へ引かれる（糸にならず、ぷるんとした玉のまま。隣のかたまりとは見た目だけくっつく）。
//   色も温度で変わる
void OilSim::stepLava() {
  float sx[kLavaBlobs] = {0}, sy[kLavaBlobs] = {0};
  int cnt[kLavaBlobs] = {0};
  for (int i = 0; i < n_; ++i) {
    const int k = species_[i];
    sx[k] += x_[i];
    sy[k] += y_[i];
    ++cnt[k];
  }
  const float gl2 = gx_ * gx_ + gy_ * gy_;
  const bool grav = gl2 >= 0.02f;
  const float il = grav ? rsqrtFast(gl2) : 0.0f, ax = gx_ * il, ay = gy_ * il;
  const float inv = 1.0f / (round_ ? hw_ : (fabsf(ay) > fabsf(ax) ? hh_ : hw_));
  float buoy[kLavaBlobs], wob[kLavaBlobs];
  uint8_t tint[kLavaBlobs];
  for (int k = 0; k < kLavaBlobs; ++k) {
    if (cnt[k] > 0) {
      const float ic = 1.0f / cnt[k];   // かたまりは 6 つだけ（毎小刻み 6 回の割り算）
      sx[k] *= ic;
      sy[k] *= ic;
    }
    float t = lavaT_[k];
    if (grav) {
      const float s = (sx[k] * ax + sy[k] * ay) * inv;   // -1 = 上の端、+1 = 下の端
      if (s > 0.58f) t += 0.0022f + 0.0006f * k;          // かたまりごとに温まる速さが違う（そろって動かない）
      else if (s < -0.58f) t -= 0.0030f + 0.0005f * k;
      else t += t > 0.5f ? 0.004f : -0.004f;
      t = clampf(t, 0, 1);
      lavaT_[k] = t;
    }
    buoy[k] = 0.80f - 1.65f * t;
    tint[k] = (uint8_t)(t * 255.0f);
    // ゆっくり左右にゆれる（まっすぐ上り下りしない）
    const uint32_t ph = (steps_ + 311u * k) % 900u;
    wob[k] = ((ph < 450u ? (float)ph : (float)(900u - ph)) * (1.0f / 225.0f) - 1.0f) * 0.010f;
  }
  for (int i = 0; i < n_; ++i) {
    const int k = species_[i];
    buoy_[i] = buoy[k];
    tint_[i] = tint[k];
    vx_[i] += (sx[k] - x_[i]) * 0.0026f + wob[k] * ay;
    vy_[i] += (sy[k] - y_[i]) * 0.0026f - wob[k] * ax;
  }
}

}  // namespace sb
