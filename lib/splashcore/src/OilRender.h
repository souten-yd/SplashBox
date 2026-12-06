// SplashBox - オイルタイマーの描き方。
//
// 背景（液のグラデーション・ガラスの器・板や坂）は、デザインを替えたときに 1 回だけ、画素ごとに丁寧に描いて覚えておく
//   （形までの距離から、縁のなめらかさ・光の当たる縁・落ちる影を付ける。機器では PSRAM、1 画面ぶん）。
//   描くのに 0.1〜0.5 秒かかるので、数フレームに分けて上から順に描き、できた行から見せる（上から幕が下りる切り替え）。
// しずくはメタボール（WaterRender と同じ考え方）: 粗い格子（CoreS3 4px・StopWatch 6px）へ粒の濃さと色合いを足し込み、
//   画素ごとに格子の間を補間して、しきい値を超えた所をしずくとして塗る。縁は 3 段の半透明でなめらかに、
//   濃さの傾きから「左上が明るく右下が暗い」つやを付ける。2 色の境目・色合いの移り変わりも補間でなめらかになる。
// 毎フレーム描くのは「しずくのある升・前のフレームにあった升・上から何か描いた升」だけ。升の横の並びごとに、
//   覚えておいた背景を写して、しずくを重ね、1 回の転送（Gfx::pushPixels）で出す。全面を塗り直さない。
// 水車・シーソーは、回るたびにその四角だけ背景へ戻して、図形（三角・丸）で描く。
#pragma once
#include <stdint.h>
#include "Gfx.h"
#include "OilSim.h"

namespace sb {

class OilView {
 public:
  OilView() = default;
  ~OilView() { release(); }
  OilView(const OilView&) = delete;
  OilView& operator=(const OilView&) = delete;

  // unit = 1 オイルの単位が何 px か。器の中心は画面の中心
  bool init(int w, int h, bool round, float unit, bool bottomMarks);
  void release();
  bool ok() const { return bg_ != nullptr; }
  float unit() const { return u_; }
  float toUnitX(int px) const { return (px + 0.5f - w_ * 0.5f) / u_; }
  float toUnitY(int py) const { return (py + 0.5f - h_ * 0.5f) / u_; }

  // 背景を作り直す（sim の形を読む。sim は render の間も生きていること）
  void setDesign(const OilSim* sim, int design);
  bool building() const { return built_ < h_; }
  // 背景を rows 行ぶん作る（数フレームに分けて呼ぶ）
  void buildRows(int rows);

  // 上から何か描く範囲（札・帯のボタン・負荷の表示）。このフレームと次のフレームに塗り直す
  void touch(const Rect& r);
  void invalidate() { all_ = true; }               // 次の render で全部を塗り直す
  // 描く。frame が null なら、しずく無し（背景を作っている間）
  void render(Gfx& g, const OilSim::Frame* frame);
  const Rect& dirty() const { return dirty_; }     // 直前の render で描き直した範囲

  // 重さの見積り用（直前の render）
  int lastRuns = 0;       // 転送の回数
  int lastPixels = 0;     // 転送した画素の数
  int lastDropPixels = 0; // そのうち、しずくを重ねた画素の数

 private:
  void paintRow(int y, uint16_t* out) const;
  void stamp(const OilSim::Frame& f);
  void composeRun(Gfx& g, int j, int i0, int i1);
  void drawMover(Gfx& g, const OilMover& m, float ang) const;
  void moverCells(const OilMover& m, int& i0, int& j0, int& i1, int& j1) const;

  int w_ = 0, h_ = 0;
  bool round_ = false, marks_ = false;
  float u_ = 1;
  const OilSim* sim_ = nullptr;
  int design_ = 0;

  uint16_t* bg_ = nullptr;        // 覚えておいた背景（w × h）
  int built_ = 0;                 // 背景のできている行の数
  int shown_ = 0;                 // そのうち、画面へ出した行の数

  // しずくの場
  int c_ = 4, k_ = 2, pad_ = 3, s_ = 6;
  int gw_ = 0, gh_ = 0, stride_ = 0, rows_ = 0;   // gw_ × gh_ = 升の数
  uint16_t* f_ = nullptr;         // 濃さ
  uint16_t* t_ = nullptr;         // 濃さ × 色合い / 256
  uint8_t* stamp_ = nullptr;      // 粒 1 つの足し込みの型（升の中の位置 4×4 通り）
  uint8_t* cur_ = nullptr;        // 升ごと: いま、しずくがある
  uint8_t* prev_ = nullptr;       // 升ごと: 前のフレームに描いた（しずく・上に重ねたもの）
  uint8_t* mark_ = nullptr;       // 升ごと: bit0 = 上から何か描く、bit1 = このフレームだけ塗り直す
  int16_t* rowSpan_ = nullptr;    // 升の行ごと: 画面の中にある升の範囲（丸い画面の外は塗らない）
  uint16_t* line_ = nullptr;      // 転送の前に 1 つの並びを組み立てる所（w × c）
  int32_t* fl_ = nullptr;         // 1 行ぶんの補間（濃さ・色合い）
  int16_t* inner_ = nullptr;      // 画素の行ごと: 器の中の範囲（始まり・終わりの次）
  bool all_ = true;
  Rect dirty_;
  int16_t moverAq_[kOilMaxMovers];   // 最後に描いたときの角度（刻み）

  uint16_t lut_[8][8];            // しずくの色: 色合い 8 段 × 明るさ 8 段
  uint16_t moverCol_[4];
  uint8_t look_ = 0;
};

}  // namespace sb
