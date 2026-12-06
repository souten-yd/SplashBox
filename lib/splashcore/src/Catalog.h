// SplashBox - おもちゃの目録（100 種 = 形 10 × 素材 10）。
// 1 つの種類が「形・素材・大きさ・色・重さ（水より軽いか重いか）・跳ね返り・音」をすべて決める。
// 音は素材が音色（ゴムはキュッ、金属はカーン…）、形と大きさが高さと揺れを決めるので、100 種すべて違う音になる。
#pragma once
#include <stdint.h>

namespace sb {

enum class Shape : uint8_t { Ball, Box, Tri, Star, Heart, Diamond, Hex, Ring, Duck, Fish, Count };
enum class Material : uint8_t { Rubber, Wood, Metal, Glass, Plastic, Stone, Jelly, Bell, Balloon, Chip, Count };

// 合成の波形（Synth.cpp が解釈する）
enum class Wave : uint8_t { Sine, Square, Tri, Saw, Noise, Fm, Bubble };

struct SoundSpec {
  Wave wave;
  float freq;        // 始まりの高さ [Hz]
  float sweep;       // 1 秒あたりの高さの倍率（>1 で上がる・<1 で下がる）
  float decay;       // 音量が 1/e になるまでの秒
  float fmRatio;     // FM の比（Fm のとき）
  float fmIndex;     // FM の深さ
  float noise;       // 雑音の混ぜ具合 0..1
  float vibRate;     // 揺れの速さ [Hz]
  float vibDepth;    // 揺れの深さ（比）
  float second;      // 2 つ目の音の比（0 なら無し。和音・金属の鳴り）
};

struct ToyKind {
  uint8_t id;          // 0..99
  Shape shape;
  Material material;
  float radius;        // 当たりの半径（基準の画面 = 短辺 240px での px。機器ごとに倍率をかける）
  float density;       // 水 = 1。小さいほど浮く
  float bounce;        // 跳ね返り 0..1
  float friction;      // 転がり・滑りの摩擦 0..1
  uint16_t color;      // RGB565
  uint16_t accent;     // RGB565（模様・目など）
  SoundSpec sound;
  char name[40];       // 画面に出す名前（UTF-8）
};

constexpr int kToyKinds = 100;

// 目録を返す（初回に決定的に作る。乱数は使わない）
const ToyKind& toyKind(int id);
const char* shapeName(Shape s);
const char* materialName(Material m);

}  // namespace sb
