// SplashBox - 水（粒子の流体）とおもちゃ（丸い剛体）の世界。
//
// 流体: Clavet ら（2005）の「二重密度の緩和」による粒子法（位置で解く SPH 風）。粒子どうしは格子で近傍を探す。
//   計算量は粒子数 × 近傍数にほぼ比例するので、粒子の上限（limit）を機器の速さに合わせて上げ下げする（LoadGovernor）。
// おもちゃ: 円の剛体。壁・おもちゃ同士・水の粒子とぶつかる。水との押し合いは質量の比で分けるので、
//   水より軽いものは浮き、重いものは沈む（浮力を別に足さない）。
// 重力: 機器の加速度センサの値をそのまま画面の向きの「見かけの重力」にする（振ると中身が揺れる・ジャバジャバ）。
// 単位: 長さは画面の px、時間は「小刻み（substep）」1 回 = 1/60 秒。
#pragma once
#include <stdint.h>

namespace sb {

struct Toy {
  bool alive = false;
  uint8_t kind = 0;
  float x = 0, y = 0, vx = 0, vy = 0;
  float ang = 0, av = 0;          // 角度 [rad] と角速度 [rad/小刻み]
  float r = 8, invMass = 1;       // 半径 [px]、質量の逆数（水の粒 1 つ = 1）
  float bounce = 0.5f, friction = 0.5f;
  float hitCool = 0;              // 音を続けて鳴らしすぎないための待ち [小刻み]
  float wet = 0;                  // 水に浸かっている度合い 0..1
  float bornFx = 0;               // 出てきたときの光の輪 1→0
  uint32_t born = 0;              // 出てきた順（いっぱいのときは古いものから消す）
};

// 世界から外への知らせ（音・振動）。null のものは呼ばない
struct WorldListener {
  void* ctx = nullptr;
  void (*toyHit)(void* ctx, int kind, float strength01) = nullptr;
  void (*splash)(void* ctx, float strength01) = nullptr;   // 大きな跳ね（ざばっ）
  void (*bubble)(void* ctx, float strength01) = nullptr;   // 小さな跳ね（ぽこっ）
};

class World {
 public:
  struct Config {
    float width = 320, height = 240;
    bool round = false;           // true = 丸い入れ物（StopWatch）。中心は (w/2,h/2)、半径は min(w,h)/2
    float scale = 1.0f;           // 長さの倍率（短辺 240px を 1 とする）。おもちゃの大きさ・重力
    float fluidScale = 1.0f;      // 水の粒の大きさの倍率（細かいほど粒が要る＝重い）
    int capacity = 1200;          // 粒子の最大数（領域を確保する数）
    int maxToys = 40;
  };

  World() = default;
  ~World() { release(); }
  World(const World&) = delete;
  World& operator=(const World&) = delete;

  bool init(const Config& cfg);
  void release();

  // 見かけの重力（加速度センサの値、単位 g、画面の右が +x・下が +y）
  void setGravity(float gx, float gy) { gx_ = gx; gy_ = gy; }
  void setGravityStrength(float k) { gScale_ = k; }
  void setListener(const WorldListener& l) { listener_ = l; }

  // 1 小刻み進める（呼ぶ側が実時間に合わせて回数を決める）
  void substep();

  // 水
  int addWater(float x, float y, int n, float spread);   // 戻り値: 足せた数
  void fillWater(int n);                                   // 下（重力の向き）から n 粒を敷き詰める
  void clearWater() { n_ = 0; }
  void setLimit(int n);                                    // 粒子の上限（超えた分は消す）
  void trim(int n);                                        // 末尾から n 粒消す（上限を下げたとき少しずつ）
  // 指でかき混ぜる: (x,y) の半径 rad の中の水とおもちゃへ (dx,dy) の勢いを足す
  void stir(float x, float y, float dx, float dy, float rad);
  int limit() const { return limit_; }
  int capacity() const { return cap_; }
  int count() const { return n_; }

  // おもちゃ
  int spawnToy(int kind, float rnd01a, float rnd01b);      // 戻り値: 入れた位置（-1 = 入らない）
  int spawnToyAt(int kind, float x, float y, float rnd01); // その場所に出す（触った所）
  void clearToys();
  int toyCount() const;
  int maxToys() const { return maxToys_; }
  void setMaxToys(int n);
  const Toy* toys() const { return view_ ? vToys_ : toys_; }

  // 描画用。enableView() の後は publish() した時点の写しを返す（物理を別のコアで回している間も描ける）
  const float* xs() const { return view_ ? vx0_ : x_; }
  const float* ys() const { return view_ ? vy0_ : y_; }
  const float* vxs() const { return view_ ? vvx_ : vx_; }
  const float* vys() const { return view_ ? vvy_ : vy_; }
  const float* densities() const { return view_ ? vrho_ : rho_; }  // 直近の密度（水面・しぶきほど小さい）
  bool enableView();   // 写しの領域を作る（機器で物理を別タスクにするとき）
  void publish();      // 今の状態を写しへ（物理が止まっている間に呼ぶ）
  float restDensity() const { return rho0_; }
  float particleRadius() const { return pr_; }
  float interactionRadius() const { return h_; }
  const Config& config() const { return cfg_; }

  // 音のための水の様子（直近の小刻み）
  float flow() const { return flow_; }      // 0..1 流れの強さ
  float lastSubstepUs = 0;                  // 計測用（呼ぶ側が書く）
  float dbgMaxSplash = 0;                   // 試験用: 跳ねの値の最大

  // 入れ物の中へ押し戻す（半径 r の円）。当たったら内向きの法線を返す
  bool contain(float& x, float& y, float r, float& nx, float& ny) const;

 public:
  // 流体の係数（試験で調べるために公開）
  float rho0_ = 2.0f, k_ = 0.6f, kNear_ = 0.6f;
  float visc_ = 0.10f, viscQ_ = 0.7f;    // 粘り（線形・二乗。速さ/h に対して）

 private:
  void buildGrid();
  void relax();
  void collideToysWater();
  void collideToys();
  void toyWalls(Toy& t);

  Config cfg_;
  float h_ = 12, pr_ = 4;
  float g0_ = 0.25f, gScale_ = 1.0f;
  float gx_ = 0, gy_ = 1;
  float vmax_ = 5;

  int cap_ = 0, n_ = 0, limit_ = 0;
  float *x_ = nullptr, *y_ = nullptr, *px_ = nullptr, *py_ = nullptr, *vx_ = nullptr, *vy_ = nullptr, *rho_ = nullptr;

  // 格子（数え上げの並べ替え）
  int gw_ = 0, gh_ = 0;
  uint16_t* cellStart_ = nullptr;   // gw*gh+1
  uint16_t* cellOf_ = nullptr;      // 粒子ごとの格子番号
  uint16_t* sorted_ = nullptr;      // 格子順の粒子番号

  Toy* toys_ = nullptr;
  bool view_ = false;
  float *vx0_ = nullptr, *vy0_ = nullptr, *vvx_ = nullptr, *vvy_ = nullptr, *vrho_ = nullptr;
  Toy* vToys_ = nullptr;
  int maxToys_ = 0, toyCap_ = 0;

  WorldListener listener_;
  float flow_ = 0;
  float splashCool_ = 0, bubbleCool_ = 0;
  uint32_t bornSerial_ = 0;
};

}  // namespace sb
