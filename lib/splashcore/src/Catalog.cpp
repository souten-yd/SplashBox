#include "Catalog.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace sb {

namespace {

struct Rgb { uint8_t r, g, b; };

uint16_t rgb565(Rgb c) { return (uint16_t)(((c.r & 0xF8) << 8) | ((c.g & 0xFC) << 3) | (c.b >> 3)); }
Rgb mix(Rgb a, Rgb b, float t) {
  return {(uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.b + (b.b - a.b) * t)};
}

// 素材ごとの性質と音色の型
struct MaterialSpec {
  const char* name;
  float density, bounce, friction;
  Rgb color;
  SoundSpec sound;  // freq は基準の高さ（形と大きさで動かす）
};

// wave, freq, sweep, decay, fmRatio, fmIndex, noise, vibRate, vibDepth, second
const MaterialSpec kMaterials[(int)Material::Count] = {
    {"ゴム", 0.55f, 0.75f, 0.85f, {255, 214, 40}, {Wave::Tri, 760, 3.2f, 0.13f, 0, 0, 0.00f, 19, 0.045f, 0}},
    {"木", 0.62f, 0.45f, 0.60f, {176, 116, 62}, {Wave::Sine, 620, 0.55f, 0.05f, 0, 0, 0.22f, 0, 0, 2.71f}},
    {"金属", 3.00f, 0.40f, 0.30f, {186, 196, 208}, {Wave::Fm, 520, 1.0f, 0.95f, 1.41f, 3.0f, 0.00f, 0, 0, 2.76f}},
    {"ガラス", 2.30f, 0.50f, 0.20f, {150, 226, 255}, {Wave::Sine, 1850, 1.0f, 0.55f, 0, 0, 0.02f, 0, 0, 2.32f}},
    {"プラ", 0.92f, 0.55f, 0.50f, {255, 96, 128}, {Wave::Square, 900, 0.30f, 0.035f, 0, 0, 0.10f, 0, 0, 0}},
    {"石", 2.70f, 0.20f, 0.90f, {128, 126, 120}, {Wave::Sine, 125, 0.25f, 0.12f, 0, 0, 0.50f, 0, 0, 1.9f}},
    {"ゼリー", 1.05f, 0.85f, 0.70f, {120, 232, 120}, {Wave::Sine, 300, 0.35f, 0.36f, 0, 0, 0.00f, 9, 0.12f, 0}},
    {"鈴", 2.00f, 0.35f, 0.40f, {244, 196, 64}, {Wave::Fm, 1400, 1.0f, 0.62f, 3.5f, 2.0f, 0.00f, 0, 0, 1.5f}},
    {"風船", 0.12f, 0.90f, 0.30f, {255, 84, 84}, {Wave::Tri, 250, 1.8f, 0.22f, 0, 0, 0.55f, 30, 0.08f, 0}},
    {"ピコ", 1.40f, 0.60f, 0.50f, {176, 104, 255}, {Wave::Square, 440, 2.0f, 0.16f, 0, 0, 0.00f, 0, 0, 1.5f}},
};

struct ShapeSpec {
  const char* name;
  float radius;     // 基準の画面（短辺 240px）での当たりの半径
  int semis;        // 高さのずれ（ペンタトニック）
  float decayMul;
  float densityMul;
  Rgb tint;
};

const ShapeSpec kShapes[(int)Shape::Count] = {
    {"ボール", 9.0f, 0, 1.00f, 1.00f, {255, 70, 70}},
    {"箱", 10.0f, 2, 0.80f, 1.10f, {255, 150, 40}},
    {"三角", 10.0f, 4, 0.90f, 1.00f, {250, 240, 80}},
    {"星", 11.0f, 7, 1.25f, 0.95f, {255, 220, 60}},
    {"ハート", 10.0f, 9, 1.00f, 1.00f, {255, 110, 190}},
    {"ひし形", 9.0f, 12, 0.85f, 1.00f, {80, 230, 255}},
    {"六角", 10.0f, 14, 0.90f, 1.05f, {90, 230, 120}},
    {"輪", 11.0f, 16, 1.50f, 0.80f, {90, 140, 255}},
    {"アヒル", 12.0f, 19, 1.10f, 0.80f, {255, 230, 60}},
    {"さかな", 11.0f, 21, 1.00f, 0.95f, {255, 140, 60}},
};

ToyKind g_kinds[kToyKinds];
bool g_built = false;

void build() {
  for (int m = 0; m < (int)Material::Count; ++m) {
    for (int s = 0; s < (int)Shape::Count; ++s) {
      const MaterialSpec& ms = kMaterials[m];
      const ShapeSpec& ss = kShapes[s];
      ToyKind& k = g_kinds[m * (int)Shape::Count + s];
      k.id = (uint8_t)(m * (int)Shape::Count + s);
      k.shape = (Shape)s;
      k.material = (Material)m;
      // 素材でも大きさを少し変える（石は小さく、風船は大きく）
      float sizeMul = 1.0f;
      if (k.material == Material::Stone || k.material == Material::Metal) sizeMul = 0.9f;
      if (k.material == Material::Balloon) sizeMul = 1.2f;
      if (k.material == Material::Bell) sizeMul = 0.85f;
      k.radius = ss.radius * sizeMul;
      k.density = ms.density * ss.densityMul;
      k.bounce = ms.bounce;
      k.friction = ms.friction;
      Rgb c = mix(ms.color, ss.tint, 0.30f);
      k.color = rgb565(c);
      Rgb accent = (c.r + c.g + c.b > 400) ? mix(c, {30, 30, 40}, 0.6f) : mix(c, {255, 255, 255}, 0.6f);
      k.accent = rgb565(accent);

      SoundSpec snd = ms.sound;
      // 高さ: 素材の基準 × 形のペンタトニック × 大きさ（大きいほど低い）
      float semis = (float)ss.semis - 10.0f - (k.radius - 10.0f) * 1.5f;
      snd.freq = ms.sound.freq * powf(2.0f, semis / 12.0f);
      snd.decay = ms.sound.decay * ss.decayMul;
      // 形ごとの味付け（同じ素材の中でも聞き分けられるように）
      switch (k.shape) {
        case Shape::Star: snd.vibRate = snd.vibRate > 0 ? snd.vibRate : 7; snd.vibDepth += 0.02f; break;
        case Shape::Ring: if (snd.second == 0) snd.second = 2.0f; break;
        case Shape::Fish: snd.sweep = snd.sweep * 0.7f; break;
        case Shape::Duck: snd.sweep = snd.sweep * 1.25f + 0.2f; break;
        case Shape::Box: snd.noise = snd.noise + 0.08f; break;
        case Shape::Tri: if (snd.second == 0) snd.second = 3.0f; break;
        case Shape::Heart: snd.vibRate = snd.vibRate > 0 ? snd.vibRate * 0.6f : 5; snd.vibDepth += 0.015f; break;
        case Shape::Hex: snd.fmIndex = snd.fmIndex * 1.3f; break;
        case Shape::Diamond: snd.decay *= 0.9f; snd.freq *= 1.01f; break;
        default: break;
      }
      if (snd.noise > 1.0f) snd.noise = 1.0f;
      k.sound = snd;
      snprintf(k.name, sizeof(k.name), "%sの%s", ms.name, ss.name);
    }
  }
  g_built = true;
}

}  // namespace

const ToyKind& toyKind(int id) {
  if (!g_built) build();
  if (id < 0) id = 0;
  if (id >= kToyKinds) id = kToyKinds - 1;
  return g_kinds[id];
}

const char* shapeName(Shape s) { return kShapes[(int)s].name; }
const char* materialName(Material m) { return kMaterials[(int)m].name; }

}  // namespace sb
