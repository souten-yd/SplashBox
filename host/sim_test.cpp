// SplashBox - PC で動かす試験（機器の部品を使わず、物理と音の芯だけを確かめる）。
// 目的と根拠:
//  1. 粒子が入れ物から出ない・NaN にならない（四角・丸の両方）。壊れると画面から水が消える。
//  2. 水より軽いもの（風船）は浮き、重いもの（金属）は沈む（浮力を足さずに押し合いで出ることの確認）。
//  3. 振ると「跳ね」の知らせが出て、静かに置くと流れの値が下がる（ジャバジャバの音の元）。
//  4. 100 種の音がすべて違い、割れず、NaN にならない（種類ごとに違う音にするという要件）。
//  5. 粒子数ごとの 1 小刻みの時間を出す（機器の上限を決める参考。PC と機器の比は README の実測で補う）。
// 使い方: host/run.sh（g++ でビルドして走らせる）。--png で様子の画像を host/build/ に書く。
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <chrono>
#include <set>
#include <string>
#include <vector>

#include "Catalog.h"
#include "Synth.h"
#include "World.h"

using namespace sb;

static int g_fail = 0;
#define CHECK(cond, ...)                         \
  do {                                           \
    if (!(cond)) {                               \
      printf("  NG: " __VA_ARGS__);              \
      printf("\n");                              \
      ++g_fail;                                  \
    }                                            \
  } while (0)

struct Counter {
  int hits = 0, splashes = 0, bubbles = 0;
  float maxSplash = 0;
};
static void onHit(void* c, int, float) { ((Counter*)c)->hits++; }
static void onSplash(void* c, float s) {
  auto* k = (Counter*)c;
  k->splashes++;
  if (s > k->maxSplash) k->maxSplash = s;
}
static void onBubble(void* c, float) { ((Counter*)c)->bubbles++; }

static bool allInside(const World& w) {
  const float* x = w.xs();
  const float* y = w.ys();
  const auto& c = w.config();
  for (int i = 0; i < w.count(); ++i) {
    if (!isfinite(x[i]) || !isfinite(y[i])) return false;
    if (c.round) {
      float dx = x[i] - c.width / 2, dy = y[i] - c.height / 2;
      float R = fminf(c.width, c.height) / 2;
      if (dx * dx + dy * dy > R * R * 1.0001f) return false;
    } else if (x[i] < -0.01f || y[i] < -0.01f || x[i] > c.width + 0.01f || y[i] > c.height + 0.01f) {
      return false;
    }
  }
  return true;
}

// ---- 画像（目で確かめる用） ----------------------------------------------------------------
static void writePpm(const World& w, const char* path) {
  const auto& c = w.config();
  int W = (int)c.width, H = (int)c.height;
  std::vector<uint8_t> img(W * H * 3, 0);
  auto put = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    uint8_t* p = &img[(y * W + x) * 3];
    p[0] = r; p[1] = g; p[2] = b;
  };
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) put(x, y, 10, 14, 30);
  float rr = w.interactionRadius() * 0.45f;
  for (int i = 0; i < w.count(); ++i) {
    float sp = sqrtf(w.vxs()[i] * w.vxs()[i] + w.vys()[i] * w.vys()[i]);
    uint8_t g = (uint8_t)fminf(255, 120 + sp * 40), b = 255, r = (uint8_t)fminf(255, 30 + sp * 50);
    for (int dy = -(int)rr; dy <= (int)rr; ++dy)
      for (int dx = -(int)rr; dx <= (int)rr; ++dx)
        if (dx * dx + dy * dy <= rr * rr) put((int)w.xs()[i] + dx, (int)w.ys()[i] + dy, r, g, b);
  }
  for (int t = 0; t < 64; ++t) {
    const Toy& T = w.toys()[t];
    if (!T.alive) continue;
    uint16_t col = toyKind(T.kind).color;
    uint8_t r = (col >> 11) << 3, g = ((col >> 5) & 63) << 2, b = (col & 31) << 3;
    for (int dy = -(int)T.r; dy <= (int)T.r; ++dy)
      for (int dx = -(int)T.r; dx <= (int)T.r; ++dx)
        if (dx * dx + dy * dy <= T.r * T.r) put((int)T.x + dx, (int)T.y + dy, r, g, b);
  }
  FILE* f = fopen(path, "wb");
  if (!f) return;
  fprintf(f, "P6\n%d %d\n255\n", W, H);
  fwrite(img.data(), 1, img.size(), f);
  fclose(f);
}

static bool g_png = false;

// ---- 1. 2. 3. 物理 ---------------------------------------------------------------------------
static void testContainer(bool round) {
  printf("[%s] 入れ物・浮き沈み・振る\n", round ? "丸 466" : "四角 320x240");
  World w;
  World::Config c;
  if (round) { c.width = c.height = 466; c.round = true; c.scale = 466.0f / 240.0f; c.fluidScale = 1.6f; c.capacity = 2000; }
  else { c.width = 320; c.height = 240; c.scale = 1.0f; c.fluidScale = 1.15f; c.capacity = 1500; }
  CHECK(w.init(c), "init");
  Counter cnt;
  WorldListener L;
  L.ctx = &cnt; L.toyHit = onHit; L.splash = onSplash; L.bubble = onBubble;
  w.setListener(L);
  w.setGravity(0, 1);
  int fill = round ? 650 : 450;
  w.fillWater(fill);
  CHECK(w.count() == fill, "fillWater %d != %d", w.count(), fill);

  // 重い・軽いおもちゃ（金属の玉 = 素材 2 × 形 0、風船のアヒル = 素材 8 × 形 8）
  int metal = (int)Material::Metal * 10 + (int)Shape::Ball;
  int balloon = (int)Material::Balloon * 10 + (int)Shape::Duck;
  int sm = w.spawnToy(metal, 0.3f, 0.5f);
  int sbn = w.spawnToy(balloon, 0.7f, 0.5f);
  for (int s = 0; s < 900; ++s) w.substep();
  CHECK(allInside(w), "粒子が外に出た・NaN");
  // 水面（重力の反対側の端から 3% の粒の高さ）
  std::vector<float> ys(w.ys(), w.ys() + w.count());
  std::sort(ys.begin(), ys.end());
  float surface = ys[ys.size() * 3 / 100];
  const Toy& M = w.toys()[sm];
  const Toy& B = w.toys()[sbn];
  printf("  水面 y=%.1f 金属 y=%.1f 風船 y=%.1f（下が大きい）\n", surface, M.y, B.y);
  // 金属は底（入れ物の壁）に着いている・水面より下
  {
    float tx = M.x, ty = M.y, nx, ny;
    bool onWall = w.contain(tx, ty, M.r + 3.0f, nx, ny);
    (void)onWall;
    CHECK(M.y > surface + M.r && M.y > B.y + 2 * M.r, "金属が沈まない（y=%.1f 水面 %.1f）", M.y, surface);
  }
  CHECK(B.y < surface + 1.0f * B.r, "風船が浮かない");
  CHECK(B.y < M.y, "風船が金属より下");
  if (g_png) writePpm(w, round ? "host/build/round_rest.ppm" : "host/build/rect_rest.ppm");

  // 静かなときの流れと、静かなときに鳴る泡の数（実機で「止まっているのにポヨポヨ鳴る」と言われた 2026-12-06）
  float quiet = w.flow();
  cnt = Counter();
  w.dbgMaxSplash = 0;
  for (int s = 0; s < 120; ++s) w.substep();
  const int quietEv = cnt.bubbles + cnt.splashes;
  printf("  静かに 2 秒: 泡 %d 回・跳ね %d 回（跳ねの値の最大 %.2f）\n", cnt.bubbles, cnt.splashes, w.dbgMaxSplash);
  CHECK(quietEv <= 2, "静かに置いているのに水の音が鳴る（2 秒で %d 回）", quietEv);
  // 振る（左右に 4Hz、2g）
  cnt = Counter();
  w.dbgMaxSplash = 0;
  float maxFlow = 0;
  for (int s = 0; s < 240; ++s) {
    float ph = sinf(s * 6.2831853f * 4.0f / 60.0f);
    w.setGravity(2.0f * ph, 1.0f);
    w.substep();
    maxFlow = fmaxf(maxFlow, w.flow());
  }
  if (g_png) writePpm(w, round ? "host/build/round_shake.ppm" : "host/build/rect_shake.ppm");
  printf("  振ったときの跳ねの値の最大 %.2f\n", w.dbgMaxSplash);
  printf("  静か flow=%.3f / 振る最大 flow=%.3f, 跳ね %d 回（最大 %.2f）, 泡 %d, ぶつかる音 %d\n", quiet, maxFlow,
         cnt.splashes, cnt.maxSplash, cnt.bubbles, cnt.hits);
  CHECK(quiet < 0.15f, "静かなのに流れが大きい %.3f", quiet);
  CHECK(maxFlow > 0.3f, "振っても流れが小さい %.3f", maxFlow);
  CHECK(cnt.splashes + cnt.bubbles >= 3, "振っても跳ねの音が出ない");
  CHECK(allInside(w), "振ったあとに外へ出た");

  // 傾ける（右下へ）と水が寄る
  w.setGravity(0.9f, 0.4f);
  for (int s = 0; s < 400; ++s) w.substep();
  float mx = 0;
  for (int i = 0; i < w.count(); ++i) mx += w.xs()[i];
  mx /= w.count();
  printf("  右へ傾けた後の水の重心 x=%.1f（中央 %.1f）\n", mx, c.width / 2);
  CHECK(mx > c.width * 0.6f, "傾けても水が寄らない");
  // おもちゃを上限まで出しても壊れない
  for (int k = 0; k < 100; ++k) w.spawnToy(k, (k * 37 % 100) / 100.0f, (k * 61 % 100) / 100.0f);
  CHECK(w.toyCount() == w.maxToys(), "おもちゃの上限 %d != %d", w.toyCount(), w.maxToys());
  w.setGravity(0, 1);
  for (int s = 0; s < 300; ++s) w.substep();
  CHECK(allInside(w), "おもちゃを入れて外へ出た");
  for (int t = 0; t < 64; ++t) {
    const Toy& T = w.toys()[t];
    if (T.alive) CHECK(isfinite(T.x) && isfinite(T.y), "おもちゃが NaN");
  }
  if (g_png) writePpm(w, round ? "host/build/round_toys.ppm" : "host/build/rect_toys.ppm");
  // 水が無いところへ落とすと、ぶつかる音が出る
  w.clearWater();
  w.clearToys();
  cnt = Counter();
  for (int k = 0; k < 10; ++k) w.spawnToy(k * 10 + 3, k / 10.0f, 0.5f);
  for (int s = 0; s < 240; ++s) w.substep();
  printf("  水なしで 10 個落とす: ぶつかる音 %d\n", cnt.hits);
  CHECK(cnt.hits >= 10, "落ちても音が出ない");
}

// ---- 5. 負荷 -------------------------------------------------------------------------------
static void benchmark() {
  printf("[負荷] 粒子数ごとの 1 小刻みの時間（この PC。機器は README の実測）\n");
  for (int n : {200, 400, 600, 800, 1000, 1400}) {
    World w;
    World::Config c;
    c.width = 320; c.height = 240; c.capacity = 1500;
    w.init(c);
    w.setGravity(0, 1);
    w.fillWater(n);
    for (int s = 0; s < 120; ++s) w.substep();
    auto t0 = std::chrono::steady_clock::now();
    const int steps = 300;
    for (int s = 0; s < steps; ++s) {
      w.setGravity(sinf(s * 0.2f), 1.0f);
      w.substep();
    }
    double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / steps;
    printf("  %5d 粒: %7.1f us/小刻み（%.3f us/粒）\n", w.count(), us, us / w.count());
  }
}

// ---- 4. 音 ---------------------------------------------------------------------------------
static void testSounds() {
  printf("[音] 100 種の音\n");
  const int sr = 24000;
  std::set<std::string> sigs;
  std::set<std::string> names;
  double worstUs = 0;
  for (int k = 0; k < kToyKinds; ++k) {
    Synth s;
    s.init(sr);
    s.setVolume(1.0f);
    s.setWater(0);
    s.triggerToy(k, 1.0f);
    std::vector<int16_t> buf(sr);  // 1 秒
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < sr; i += 256) s.render(buf.data() + i, std::min(256, sr - i));
    worstUs = std::max(worstUs, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
    double e = 0;
    int zc = 0, peak = 0, last = 0;
    for (int i = 0; i < sr; ++i) {
      int v = buf[i];
      e += (double)v * v;
      if (abs(v) > peak) peak = abs(v);
      if ((v >= 0) != (buf[i > 0 ? i - 1 : 0] >= 0)) ++zc;
      if (abs(v) > 300) last = i;
    }
    // 特徴: 長さ（10ms 刻み）・ゼロ交差（高さの目安・20 刻み）・エネルギー（dB・1 刻み）
    char sig[64];
    snprintf(sig, sizeof sig, "%d/%d/%d", last / 240, zc / 20, (int)(10 * log10(e / sr + 1)));
    sigs.insert(sig);
    names.insert(toyKind(k).name);
    CHECK(peak > 2000, "%d %s が鳴らない (peak %d)", k, toyKind(k).name, peak);
    CHECK(peak < 32767, "%d が割れる", k);
  }
  printf("  特徴の違う音 %zu / 100、名前の違い %zu / 100、1 秒の合成の最大 %.0f us\n", sigs.size(), names.size(), worstUs);
  CHECK(names.size() == 100, "名前が重なる");
  CHECK(sigs.size() >= 95, "似た音が多い（%zu 種）", sigs.size());

  // 水だけ・全部の声が鳴っても NaN・割れない
  Synth s;
  s.init(sr);
  s.setVolume(1.0f);
  s.setWater(1.0f);
  for (int k = 0; k < 30; ++k) s.triggerToy(k * 3, 1.0f);
  s.triggerSplash(1.0f);
  std::vector<int16_t> buf(sr * 2);
  for (int i = 0; i < (int)buf.size(); i += 256) s.render(buf.data() + i, std::min(256, (int)buf.size() - i));
  int peak = 0;
  double e = 0;
  for (auto v : buf) { peak = std::max(peak, abs((int)v)); e += (double)v * v; }
  printf("  全部鳴らす: peak %d, rms %.0f\n", peak, sqrt(e / buf.size()));
  CHECK(peak < 32767 && peak > 1000, "全部鳴らしたときの音量がおかしい");
  // 水の音は流れで大きくなる
  auto waterRms = [&](float flow) {
    Synth w;
    w.init(sr);
    w.setVolume(1.0f);
    w.setWater(flow);
    std::vector<int16_t> b(sr);
    for (int i = 0; i < sr; i += 256) w.render(b.data() + i, std::min(256, sr - i));
    double acc = 0;
    for (int i = sr / 2; i < sr; ++i) acc += (double)b[i] * b[i];
    return sqrt(acc / (sr / 2));
  };
  double w0 = waterRms(0.0f), w3 = waterRms(0.3f), w1 = waterRms(1.0f);
  printf("  水の音 rms: 流れ0=%.0f 0.3=%.0f 1.0=%.0f\n", w0, w3, w1);
  CHECK(w0 < 50 && w3 > w0 && w1 > w3 * 1.5, "水の音が流れについてこない");
}

// 泡の音は短い「ぷちっ」であること（目的: 水の音が「ポヨポヨ」に聞こえないように）。
// 根拠: 2026-12-06 実機で「流体の音がポヨポヨ言っている」。0.1.0 の泡は 0.3 秒ほど鳴っていた。
// 物理の目安（van den Doel 2005）では 1kHz の泡でも時定数 ~11ms。いちばん大きい泡でも 60ms で 1/30 未満へ落ちること。
static void testBubbleShort() {
  printf("[音] 泡の長さ\n");
  const int sr = 32000;
  for (int k = 0; k < 2; ++k) {
    Synth s;
    s.init(sr);
    s.setVolume(1.0f);
    s.setWaterEnabled(false);
    s.triggerBubble(1.0f, k == 0 ? 1.0f : 0.0f);   // いちばん大きい泡・小さい泡
    std::vector<int16_t> buf(sr / 5);
    s.render(buf.data(), (int)buf.size());
    int peak = 0, tail = 0;
    const int cut = sr * 60 / 1000;
    for (int i = 0; i < (int)buf.size(); ++i) {
      int a = abs((int)buf[i]);
      if (i < cut) peak = std::max(peak, a);
      else tail = std::max(tail, a);
    }
    printf("  %s: 最大 %d、60ms 以降の最大 %d\n", k == 0 ? "大きい泡" : "小さい泡", peak, tail);
    CHECK(peak > 300, "泡が鳴らない");
    CHECK(tail * 30 < peak, "泡が長く鳴りすぎる（60ms 以降 %d / 最大 %d）", tail, peak);
  }
}

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i)
    if (!strcmp(argv[i], "--png")) g_png = true;
  testContainer(false);
  testContainer(true);
  testSounds();
  testBubbleShort();
  benchmark();
  printf(g_fail ? "不合格 %d 件\n" : "合格\n", g_fail);
  return g_fail ? 1 : 0;
}
