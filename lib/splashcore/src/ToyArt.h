// SplashBox - おもちゃ 100 種の絵（形 10 × 素材 10）。
//
// 絵は「画素ごとに形の距離（SDF）と素材の質感を計算する」ソフトの描画で、種類ごとに 1 回だけ小さな画像へ描く。
// フレームでは Gfx::drawImage で回して貼るだけなので、絵をどれだけ凝っても 1 フレームの重さは変わらない。
// 機器と PC で同じコードが同じ画素を出す（PC の図鑑の画像 = 実機の絵）。
//
// 座標: 画像は一辺 size の正方形、中心は ((size-1)/2, (size-1)/2)。当たりの半径 radiusPx を 1 とした単位で、
// 絵は中心から 1.5 以内に収まる（星の先・アヒルのくちばし・風船の結び目）。
#pragma once
#include <stdint.h>

namespace sb {

// 画像の一辺（px、奇数）
int toyArtSize(float radiusPx);

// y0 以上 y1 未満の行を描く（RGB565、透過は kImageKey）。行ごとに独立なので、数フレームに分けて描ける
// （StopWatch の大きな絵は 1 枚に 20〜30ms かかるため、App が 1 フレームの持ち時間ずつ進める）
void paintToyArt(int kind, float radiusPx, uint16_t* out, int size, int y0, int y1);

// 風船の結び目の先（ひもを付ける点）。当たりの半径を 1 とした単位、絵の座標（回す前）
void toyArtKnot(int kind, float& u, float& v);

}  // namespace sb
