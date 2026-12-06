// SplashBox - オイルタイマー（粘る液の中を、色の付いた油のしずくがゆっくり落ちるおもちゃ）の物理。
//
// しずく = 小さな粒の集まり。粘る液の中なので強い抵抗がかかり（終端の速さが遅い）、近い粒どうしは引き合って玉になる。
//   坂の端では糸を引いてから「ぽたっ」と落ちる。動かない障害物（太さのある線分・丸・三角）と、しずくが当たると回る
//   水車・たまると傾くシーソー、らせんの坂（1 本の道の上をすべる）、泡（液より軽い）、色ごとの通り道（片方の色だけを止める
//   見えない栓）、温度で浮き沈みするラバランプ（6 つのかたまり。粒は自分のかたまりの真ん中へ引かれる）がある。
// 形はどれも点対称（180 度回すと同じ）。ひっくり返す（重力が逆になる）と、たまったしずくが同じ道を逆向きに流れる。
//   壁から出る坂は「三角（壁ぎわが厚い）」にしてある。薄い板だと、逆向きのときに壁との角へしずくが閉じ込められるため。
//
// 単位: 長さは「オイルの単位」。器の中が 四角 = 横 308 × 縦 228、丸 = 半径 150.7 になるように機器ごとの倍率（px/単位）を
//   App が決める（CoreS3 は 1 単位 = 1px、StopWatch は 1.5px）。物理は機器によらず同じ値で動く。原点は器の中心。
//   時間は小刻み 1 回 = 1/60 秒。
// 重さ: 粒は 300 以下。近くの粒は格子で探し、障害物も格子で絞る。毎小刻み通る所に sqrt と割り算は無い（rsqrt の近似だけ）。
#pragma once
#include <stdint.h>

namespace sb {

constexpr int kOilDesigns = 10;
constexpr int kOilMaxParticles = 300;
constexpr int kOilMaxShapes = 220;
constexpr int kOilMaxMovers = 6;
constexpr int kOilMaxMoverSegs = 16;

// 器の中の大きさ（オイルの単位）
constexpr float kOilRectHalfW = 154.0f, kOilRectHalfH = 114.0f, kOilRoundR = 150.67f;

enum class OilShapeType : uint8_t { Capsule, Circle, Tri, Gate };
// 絵の描き分け
enum class OilStyle : uint8_t {
  Solid,    // 板・坂（当たる）
  Solid2,   // 2 つ目の色（ピン・らせんの手前）
  Back,     // らせんの奥（暗い。当たらない）
  Pole,     // らせんの芯（当たらない）
  Glass,    // 器と同じガラス（砂時計のくびれ）
  None,     // 描かない（しぼりの口）
};

struct OilShape {
  OilShapeType type = OilShapeType::Capsule;
  OilStyle style = OilStyle::Solid;
  bool solid = true;                 // 粒が当たるか
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0, x2 = 0, y2 = 0;
  float r = 0;                       // 太さの半分（Capsule）・半径（Circle・Gate）
  float k = 1;                       // Gate: 速さに掛ける値（口のしぼり）
  float il[3] = {0, 0, 0};           // 辺の長さの 2 乗の逆数（先に求めておく）
};

// 動くもの（水車・シーソー）。中心は動かず、角度だけが変わる
struct OilMover {
  enum Kind : uint8_t { Wheel, Seesaw };
  struct Seg { float x0, y0, x1, y1, r; };
  Kind kind = Wheel;
  float cx = 0, cy = 0, rad = 0;     // 中心と、当たりうる半径
  float ang = 0, om = 0;             // 角度 [rad、時計回りが正] と角速度 [rad/小刻み]
  float invI = 0, damp = 0.04f;
  float lo = 1, hi = -1;             // 角度の止まり（lo > hi なら無し）
  float cwx = 0, cwm = 0;            // おもり（シーソー）: 位置（腕の向き）と重さ
  int spokes = 0;                    // 羽根の数（水車。カタカタの音の刻み）
  int segN = 0;
  Seg seg[kOilMaxMoverSegs];
  float torque = 0;                  // この小刻みに粒から受けた力（内部）
  int lastTick = 0;
};

// らせんの坂（1 本の道）。x = cx + amp·sin(2π·turns·t)、y = y0 + (y1 - y0)·t
struct OilRail {
  bool on = false;
  float cx = 0, y0 = 0, y1 = 0, amp = 0, turns = 3, pole = 4;
};

// 見た目の決まり（色は 0xRRGGBB）
struct OilDesignInfo {
  const char* name;          // 札に出す名前
  uint32_t liquid[2];        // 液の色（上・下）
  uint32_t drop[3];          // しずくの色（粒ごとの色合い 0 → 255 の 3 点）
  uint32_t solid, solid2;    // 板・坂の色、2 つ目の色
  uint32_t frame;            // ガラスの器の枠
  uint32_t accent;           // 名前の札の縁・動くものの色
  uint8_t look;              // 0 = つやのある玉、1 = 泡（中が透ける）、2 = ネオン（縁が光る）
};
const OilDesignInfo& oilDesign(int d);

// 外への知らせ（音）
struct OilListener {
  void* ctx = nullptr;
  void (*drip)(void* ctx, float vol01, float pitch01) = nullptr;   // しずくが落ちて当たった（ぽちゃ・ぷつ）。泡は pitch を低く
  void (*tick)(void* ctx, int kind, float vol01) = nullptr;        // 0 = 水車のカタカタ、1 = シーソーのカコン
};

class OilSim {
 public:
  // 描画が読む写し（物理を別のコアで回している間も描ける）
  struct Frame {
    int n = 0;
    int16_t x[kOilMaxParticles], y[kOilMaxParticles];   // 単位 × 16
    uint8_t tint[kOilMaxParticles];                     // 色合い 0..255
    uint8_t show[kOilMaxParticles];                     // 0 = 隠れている（らせんの芯の向こう）
    int moverN = 0;
    float moverAng[kOilMaxMovers];
  };

  OilSim() = default;
  ~OilSim() { release(); }
  OilSim(const OilSim&) = delete;
  OilSim& operator=(const OilSim&) = delete;

  bool init(bool round);
  void release();
  bool ok() const { return x_ != nullptr; }
  void setListener(const OilListener& l) { listener_ = l; }

  // デザインを組み立て、しずくを「上」（重力の反対側）の部屋に入れる。flipped = 重力が画面の上向き
  void setDesign(int d, bool flipped);
  int design() const { return design_; }
  // 重力（画面の向き、単位 g）と強さの倍率
  void setGravity(float gx, float gy) { gx_ = gx; gy_ = gy; }
  void setGravityStrength(float k) { gScale_ = k; }
  void step();                                  // 1 小刻み
  // 指: (x,y) の半径 r の中の粒へ勢い (dvx,dvy) を足す／外へ押しのける
  void stir(float x, float y, float dvx, float dvy, float r);
  void poke(float x, float y, float r, float power);

  void publish();                               // 今の状態を写しへ（物理が止まっている間に呼ぶ）
  const Frame& frame() const { return *frame_; }

  // 形（絵を描く側・試験が読む）
  bool round() const { return round_; }
  float halfW() const { return hw_; }
  float halfH() const { return hh_; }
  int shapeCount() const { return shapeN_; }
  const OilShape& shape(int i) const { return shapes_[i]; }
  int moverCount() const { return moverN_; }
  const OilMover& mover(int i) const { return movers_[i]; }
  const OilRail& rail() const { return rail_; }
  // (x,y) の近くの形の番号の並び（絵を塗るときに絞る）。戻り値は数
  int shapesNear(float x, float y, const uint8_t*& list) const;
  // 形からの距離（中は負）と、外向きの法線
  static float shapeDistance(const OilShape& s, float x, float y, float& nx, float& ny);
  bool inside(float x, float y, float margin) const;   // 器の中か（壁から margin 以上）

  // 試験・計測
  int count() const { return n_; }
  const float* xs() const { return x_; }
  const float* ys() const { return y_; }
  const float* vxs() const { return vx_; }
  const float* vys() const { return vy_; }
  const float* buoys() const { return buoy_; }
  float activity() const { return activity_; }   // 粒の速さの平均（単位/小刻み）。止まると 0 に近い
  int railCount() const;                         // らせんの上にいる粒
  uint32_t steps() const { return steps_; }

 private:
  friend struct OilBuilder;
  void buildShapeGrid();
  void collideShape(const OilShape& s, float& x, float& y, bool& hit, float& gate, float gdir, int sp) const;
  void stepMovers();
  void stepRail();
  void stepLava();
  float clearance(float x, float y) const;       // いちばん近い形までの距離（置くとき）
  void fill(int species, int count, bool fromTop, float yLimit, float buoy, int tint0, int tint1);
  uint32_t rnd();

  bool round_ = false;
  float hw_ = kOilRectHalfW, hh_ = kOilRectHalfH;
  int design_ = -1;
  float gx_ = 0, gy_ = 1, gScale_ = 1;

  // 粒
  int n_ = 0;
  float *x_ = nullptr, *y_ = nullptr, *vx_ = nullptr, *vy_ = nullptr, *px_ = nullptr, *py_ = nullptr;
  float *buoy_ = nullptr, *temp_ = nullptr, *railT_ = nullptr;
  uint8_t *tint_ = nullptr, *species_ = nullptr, *nb_ = nullptr, *state_ = nullptr;
  uint16_t *cellStart_ = nullptr, *cellOf_ = nullptr, *sorted_ = nullptr;

  // 形
  OilShape* shapes_ = nullptr;
  int shapeN_ = 0;
  uint16_t* ogStart_ = nullptr;
  uint8_t* ogItems_ = nullptr;
  int ogCap_ = 0;
  OilMover movers_[kOilMaxMovers];
  int moverN_ = 0;
  OilRail rail_;

  // デザインごとの係数
  float keep_ = 0.9f, pk_ = 0.3f, pkn_ = 0.4f, visc_ = 0.3f;
  bool mix_ = true;          // 色の違う粒どうしも引き合うか
  bool lava_ = false;
  float lavaT_[8] = {0, 0, 0, 0, 0, 0, 0, 0};   // ラバランプ: かたまりごとの温度
  uint8_t tintMode_ = 0;

  Frame* frame_ = nullptr;
  OilListener listener_;
  float activity_ = 0;
  float dripCool_ = 0;
  uint32_t steps_ = 0, seed_ = 0x2545F491u;
};

}  // namespace sb
