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

// 絵を画面の何倍の細かさで描くか。回して貼るのは最近傍（画素を 1 つ拾うだけ）なので、絵が画面と同じ細かさだと
// 輪郭の 1 画素の線が欠けたり毛羽立ったりする。細かく描いておき、縮めて貼ると、回しても輪郭がつながる。
// CoreS3（小さい絵）は 2 倍、StopWatch（大きい絵）は 1.5 倍。絵の置き場は PSRAM（100 種で 1〜2MB）
inline float toyArtDetail(float layoutScale) { return layoutScale < 1.5f ? 2.0f : 1.5f; }

// 画像の一辺（px、奇数）。radiusPx は絵の中での当たりの半径（= 画面での半径 × 細かさ）
int toyArtSize(float radiusPx);

// y0 以上 y1 未満の行を描く（RGB565、透過は kImageKey）。行ごとに独立なので、数フレームに分けて描ける
// （StopWatch の大きな絵は 1 枚に 20〜30ms かかるため、App が 1 フレームの持ち時間ずつ進める）
// detail = 絵の細かさ（toyArtDetail）。線や目の太さは「画面の 1 画素より細くしない」ので、これが要る
void paintToyArt(int kind, float radiusPx, uint16_t* out, int size, int y0, int y1, float detail = 1.0f);

// 風船の結び目の先（ひもを付ける点）。当たりの半径を 1 とした単位、絵の座標（回す前）
void toyArtKnot(int kind, float& u, float& v);

}  // namespace sb
