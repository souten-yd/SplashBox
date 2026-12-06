// SplashBox - 水と背景の描き方（メタボール）。
//
// 粒を 1 つずつ丸で描くのをやめ、粗い格子（CoreS3 は 4px、StopWatch は 6px）へ粒の「濃さ」を足し込み、
// しきい値を超えた所を水として塗る。となりの粒とつながって 1 つの水のかたまりに見える。
//   - 縁はしきい値をまたぐ位置を格子の間で直線補間するので、格子が粗くても画素の細かさでなめらか。
//   - 色: 水面の縁は白〜水色（上を向いた面は明るく、ときどききらめく）、その内側に明るい帯、
//     奥は「空気からの距離」（格子 2 回の走査で求める）で濃い青へ。重力の向きがどちらでも同じ見え方になる。
//   - 背景（夜空のグラデーション・星・月）と丸い縁の輪も同じ走査で塗る。1 画素を 1 回しか書かないので、
//     「背景で消してから水を重ねる」より PSRAM への書き込みが半分で済み、描き直しの範囲の中だけを正しく塗れる。
//   - 描画の呼び出しは行（2〜3px の帯）ごとの同じ色の区間 1 つにつき 1 回。画素ごとの計算も sqrt も割り算（小数）も無い。
// 出どころ: メタボールのしきい値塗りは Web の 2D 流体の定番（Sebastian Lague "Fluid-Sim"、gamedev.net の
// "Exploring Metaballs and Isosurfaces in 2D"）。物理（Clavet 法）は World のまま。
#pragma once
#include <stdint.h>
#include "Gfx.h"
#include "World.h"

namespace sb {

class WaterView {
 public:
  WaterView() = default;
  ~WaterView() { release(); }
  WaterView(const WaterView&) = delete;
  WaterView& operator=(const WaterView&) = delete;

  bool init(int w, int h, bool round, float interactionRadius, float particleRadius);
  void release();
  bool ok() const { return f_ != nullptr; }

  // 粒から濃さの場を作る。(gx,gy) は重力（上を向いた水面を明るくするため）
  void build(const World& w, float gx, float gy, uint32_t nowMs);
  // 水なしにする（設定の画面の背景だけを塗るとき）
  void clear(uint32_t nowMs);
  // 水が描かれうる範囲（px）
  const Rect& box() const { return box_; }

  // region の中の背景・水・丸い縁をすべて塗る。region は画面の中に収まっていること
  void paint(Gfx& g, const Rect& region);

  // 背景だけの行を塗り直さないための印（PSRAM へ書く量を減らす。StopWatch で効く）。
  // 決まり: 「水の無い行（帯）を背景で塗ったあと、その行に何も描いていなければ、次のフレームはその行を飛ばす」。
  // App は、水と背景のほかに描いたもの（おもちゃ・しぶき・演出・文字）の縦の範囲を touch で知らせる。
  // 画面の全部を描き直すとき・この部品を通さずに描いたとき（設定の文字）は invalidate を呼ぶ。
  void touch(int y0, int y1);
  void invalidate();
  void setTwinkle(bool on) { twinkleOn_ = on; }   // 試験用: 星のまたたきを止める

  // その場所の水: 0 = 空気、1 = 水面の近く、2 = 水の中
  int waterAt(int x, int y) const;

  // 速く流れている粒の位置（白いあわの点を打つ）。x,y の組
  int foamCount() const { return foamN_; }
  const int16_t* foam() const { return foam_; }

  // 重さの見積り用: 直前の paint が出した区間の数
  int lastSpans = 0;
  // 月を描くか（設定の画面では文字と重なるので消す。星は残す）
  bool showMoon = true;

 private:
  struct Decor { int16_t x0, x1; uint8_t pal; };
  void addDecor(int band, int x0, int x1, int pal);
  void twinkle(uint32_t nowMs);

  int w_ = 0, h_ = 0;
  bool round_ = false;
  int c_ = 4, rh_ = 2;            // 格子の間隔と、塗る帯の高さ（= c/2）
  int k_ = 3, pad_ = 4, s_ = 8;   // 足し込みの半径（格子）・余白・型の一辺
  int gw_ = 0, gh_ = 0, stride_ = 0, rows_ = 0;
  uint16_t* f_ = nullptr;         // 濃さ
  uint8_t* d_ = nullptr;          // 空気からの距離（半格子の単位、壁は最大）
  uint8_t* gain_ = nullptr;       // 壁ぎわの補正（32 = 1 倍。最上位ビット = 入れ物の外）
  uint8_t* stamp_ = nullptr;      // 粒 1 つの足し込みの型（格子の中の位置 4×4 通り）
  int bx0_ = 0, by0_ = 0, bx1_ = -1, by1_ = -1;  // 前回、場に値を入れた格子の範囲
  Rect box_;
  int upX_ = 0, upY_ = -1;        // 上（重力の反対）のとなりの格子
  uint32_t tick_ = 0, palTick_ = 0, paintedPal_ = 0xFFFFFFFFu;
  bool twinkleOn_ = true;
  uint8_t* clean_ = nullptr;      // 帯ごと: 1 = いま画面のその行は背景だけ
  uint8_t* touched_ = nullptr;    // 帯ごと: 1 = このフレームに上から何か描いた

  // 行（帯）ごとの表
  int bands_ = 0;
  uint16_t* bg_ = nullptr;        // 背景の色
  int16_t* chord_ = nullptr;      // 丸い入れ物: 外の左・内の左・内の右・外の右（帯ごとに 4 つ）
  uint16_t* ring_ = nullptr;      // 丸い縁の色
  uint16_t* decorAt_ = nullptr;   // 帯ごとの飾りの始まり（bands_+1）
  Decor decor_[320];
  int decorN_ = 0;
  uint16_t pal_[12];              // 飾りの色（星のまたたき 8 段・月）
  uint16_t body_[64];             // 水の奥の色（空気からの距離 → 色。8 段に丸めて、同じ色の区間を長くする）
  uint16_t rim_[3];               // 水面の縁（上向き・きらめき・横や下）
  uint16_t shallow_ = 0;

  int16_t foam_[2 * 48];
  int foamN_ = 0;
};

}  // namespace sb
