// SplashBox - 遊びの本体（App）の試験と画面のプレビュー。
// 目的と根拠:
//  1. ボタンの割り当てが要件どおり（生成・片付け・同時押しで設定・長押しの動き）であること。
//     StopWatch（物理キー A/B）と CoreS3（画面の下の帯 3 つ）の両方。実機に書けない間の唯一の確かめ。
//  2. 画面を触る操作（軽く触る＝おもちゃ、触ったまま＝水、なぞる＝かき混ぜる）が動くこと。
//  3. 負荷の自動調整が「遅ければ上限を下げ、速ければ上げる」こと（流体の粒の数を機器に合わせる要件）。
//  4. 部分の描き直しの範囲が画面の外へ出ないこと、メニューは全面を描くこと。
//  5. 実際の画面（遊び・設定・傾き合わせ）を PNG で出す（文字は host/overlay_text.py で重ねる）。
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "App.h"
#include "Png.h"
#include "Catalog.h"
#include "SoftGfx.h"
#include "ToyArt.h"

using namespace sb;

static int g_fail = 0;
#define CHECK(cond, ...)            \
  do {                              \
    if (!(cond)) {                  \
      printf("  NG: " __VA_ARGS__); \
      printf("\n");                 \
      ++g_fail;                     \
    }                               \
  } while (0)

class HostPlatform : public Platform {
 public:
  uint32_t fakeUs = 0;
  uint32_t extraPhysUs = 0;  // 物理が遅い機器のふり（1 回の update ごとに足す）
  uint32_t seed = 12345;
  int vibrations = 0, saves = 0, backs = 0;
  bool hasBack = true;
  uint32_t micros() override { fakeUs += extraPhysUs / 2; return fakeUs; }
  uint32_t random32() override { seed = seed * 1664525u + 1013904223u; return seed >> 4; }
  void vibrate(int) override { ++vibrations; }
  void saveSettings(const void*, int) override { ++saves; }
  const char* backLabel() override { return hasBack ? "ランチャーへ戻る" : nullptr; }
  void goBack() override { ++backs; }
};

struct Rig {
  Layout lay;
  HostPlatform pf;
  Synth synth;
  App app;
  uint32_t now = 1000;
  bool keyA = false, keyB = false;
  int tn = 0, tx = 0, ty = 0, tx2 = 0, ty2 = 0;
  // 画面は 1 つを使い続ける（機器と同じ。おもちゃの絵の作り置きは画面の側に持つので、取り替えると絵が消える）
  SoftGfx* gfx = nullptr;
  ~Rig() { delete gfx; }
  explicit Rig(bool stopwatch) {
    if (stopwatch) {
      lay.w = lay.h = 466; lay.round = true; lay.scale = 466.0f / 240.0f; lay.fluidScale = 1.6f;
      lay.capacity = 1600; lay.autoStart = 650; lay.hasKeys = true; lay.hasVibration = true;
    } else {
      lay.w = 320; lay.h = 240; lay.fluidScale = 1.15f; lay.capacity = 1400; lay.autoStart = 700;
    }
    gfx = new SoftGfx(lay.w, lay.h);
    synth.init(32000);
    app.init(lay, &pf, &synth);
    app.setAccel(0, 1, 0);  // 下の辺が下（既定の軸の前提）
  }
  void frame(float frameMs = 33) {
    now += (uint32_t)frameMs;
    app.setKeys(keyA, keyB);
    app.setTouch(tn, tx, ty, tx2, ty2);
    app.update(now, frameMs);
  }
  void run(int frames, float ms = 33) { for (int i = 0; i < frames; ++i) frame(ms); }
  // CoreS3 の帯: 0 左 / 1 中 / 2 右
  void zone(int z) { tn = 1; tx = lay.w * (2 * z + 1) / 6; ty = lay.h - 10; }
  void zones(int a, int b) { tn = 2; tx = lay.w * (2 * a + 1) / 6; ty = lay.h - 10; tx2 = lay.w * (2 * b + 1) / 6; ty2 = lay.h - 10; }
  void release() { tn = 0; keyA = keyB = false; }
};

static void testStopWatchButtons() {
  printf("[StopWatch] ボタン\n");
  Rig r(true);
  r.run(5);
  int toys0 = r.app.world().toyCount();
  r.keyA = true; r.run(2); r.release(); r.run(2);
  CHECK(r.app.world().toyCount() == toys0 + 1, "A を押してもおもちゃが出ない");
  // A 長押し: 降らせ続ける
  r.keyA = true; r.run(40); r.release(); r.run(1);
  int rained = r.app.world().toyCount() - toys0 - 1;
  printf("  A を 1.3 秒長押し: %d 個\n", rained);
  CHECK(rained >= 4, "長押しで降らない");
  // B: 片付け
  r.keyB = true; r.run(2); r.release(); r.run(2);
  CHECK(r.app.world().toyCount() == 0, "B で片付かない");
  // B 長押し: 最初から（水が初期量へ）
  r.app.world().clearWater();
  r.keyB = true; r.run(25); r.release(); r.run(2);
  CHECK(r.app.world().count() > 100, "B 長押しで水が戻らない");
  // A+B: 設定。おもちゃは出ない
  int before = r.app.world().toyCount();
  r.keyA = true; r.keyB = true; r.run(3); r.release(); r.run(2);
  CHECK(r.app.menuOpen(), "A+B で設定が開かない");
  CHECK(r.app.world().toyCount() == before, "同時押しでおもちゃが出た");
  // 設定の中: A = 次、B = 変える。音量を変えて閉じると保存
  r.keyA = true; r.run(2); r.release(); r.run(1);  // 次（水の音）
  r.keyA = true; r.run(2); r.release(); r.run(1);  // 次（水の粒の上限）
  r.keyB = true; r.run(2); r.release(); r.run(1);  // 変える: 自動 → 少
  CHECK(r.app.settings().limitMode == 1, "B で値が変わらない（%d）", r.app.settings().limitMode);
  r.keyA = true; r.keyB = true; r.run(3); r.release(); r.run(2);
  CHECK(!r.app.menuOpen(), "A+B で閉じない");
  CHECK(r.pf.saves == 1, "閉じたときに保存しない");
  CHECK(r.app.world().limit() == (int)(1600 * 0.30f), "上限が設定どおりでない（%d）", r.app.world().limit());
}

static void testCoreS3Buttons() {
  printf("[CoreS3] 下の帯のボタン\n");
  Rig r(false);
  r.run(5);
  r.zone(0); r.run(2); r.release(); r.run(2);
  CHECK(r.app.world().toyCount() == 1, "左でおもちゃが出ない");
  int w0 = r.app.world().count();
  r.app.world().setLimit(1400);
  r.zone(1); r.run(2); r.release(); r.run(2);
  CHECK(r.app.world().count() > w0, "真ん中で水が出ない");
  r.zone(2); r.run(2); r.release(); r.run(2);
  CHECK(r.app.world().toyCount() == 0, "右で片付かない");
  r.zones(0, 2); r.run(3); r.release(); r.run(2);
  CHECK(r.app.menuOpen(), "左と右の同時で設定が開かない");
  CHECK(r.app.world().toyCount() == 0, "同時押しでおもちゃが出た");
  r.app.powerClick();
  r.run(1);
  CHECK(!r.app.menuOpen(), "電源キーで閉じない");
  r.app.powerClick();
  CHECK(r.app.menuOpen(), "電源キーで開かない");
  r.app.powerClick();
  r.run(1);
}

static void testTouch() {
  printf("[両方] 画面を触る\n");
  for (int sw = 0; sw < 2; ++sw) {
    Rig r(sw == 1);
    r.run(5);
    // 軽く触る → その場所におもちゃ
    r.tn = 1; r.tx = r.lay.w / 2; r.ty = r.lay.h / 3; r.run(2); r.release(); r.run(1);
    CHECK(r.app.world().toyCount() == 1, "%s: 触ってもおもちゃが出ない", sw ? "StopWatch" : "CoreS3");
    // 触ったまま → 水
    r.app.world().setLimit(r.lay.capacity);
    int w0 = r.app.world().count();
    r.tn = 1; r.tx = r.lay.w / 2; r.ty = r.lay.h / 3; r.run(30); r.release(); r.run(1);
    printf("  %s: 1 秒触ったまま → 水 +%d\n", sw ? "StopWatch" : "CoreS3", r.app.world().count() - w0);
    CHECK(r.app.world().count() > w0 + 30, "触ったままでも水が出ない");
    CHECK(r.app.world().toyCount() == 1, "長く触ったのにおもちゃが出た");
    // なぞる → おもちゃは出ない（かき混ぜる）
    r.tn = 1; r.tx = r.lay.w / 4; r.ty = r.lay.h / 2; r.run(1);
    for (int i = 0; i < 10; ++i) { r.tx += r.lay.w / 25; r.run(1); }
    r.release(); r.run(1);
    CHECK(r.app.world().toyCount() == 1, "なぞったらおもちゃが出た");
  }
}

static void testGovernor() {
  printf("[負荷の自動調整]\n");
  Rig r(false);
  r.app.world().setLimit(1400);
  int start = r.app.world().limit();
  // 遅い（50ms/フレーム）が続くと下がる
  r.run(200, 50);
  int slow = r.app.world().limit();
  // 速い（20ms/フレーム）で水が上限近くまであると上がる
  r.app.world().fillWater(slow);
  r.run(300, 20);
  int fast = r.app.world().limit();
  printf("  はじめ %d → 遅いとき %d → 速いとき %d\n", start, slow, fast);
  CHECK(slow < start, "遅いのに上限が下がらない");
  CHECK(slow >= 260, "下がりすぎ（水に見えない）");
  CHECK(fast > slow, "速いのに上限が上がらない");
  CHECK(r.app.world().count() <= r.app.world().limit() + 5, "上限を超えた粒が消えない");
}

static void testDirty() {
  printf("[部分の描き直し]\n");
  for (int sw = 0; sw < 2; ++sw) {
    Rig r(sw == 1);
    SoftGfx& g = *r.gfx;
    for (int i = 0; i < 60; ++i) {
      r.frame();
      if (i % 7 == 0) { r.keyA = !r.lay.hasKeys ? false : true; if (!r.lay.hasKeys) r.zone(0); }
      else r.release();
      r.app.render(g);
      const Rect& d = r.app.dirty();
      CHECK(d.empty() || (d.x0 >= 0 && d.y0 >= 0 && d.x1 < r.lay.w && d.y1 < r.lay.h), "描き直しの範囲が外へ出た");
    }
    r.release();
    r.keyA = r.keyB = r.lay.hasKeys;
    if (!r.lay.hasKeys) r.zones(0, 2);
    r.run(3);
    r.release();
    r.run(1);
    r.app.render(g);
    const Rect& d = r.app.dirty();
    CHECK(r.app.menuOpen() && d.x0 == 0 && d.y0 == 0 && d.x1 == r.lay.w - 1 && d.y1 == r.lay.h - 1, "メニューが全面でない");
  }
}

// ---- プレビュー ----------------------------------------------------------------------------
static void savePreview(Rig& r, const char* name) {
  SoftGfx& g = *r.gfx;
  g.texts.clear();
  r.app.requestFullRedraw();
  r.app.render(g);
  std::vector<uint8_t> rgb;
  g.toRGB(rgb, r.lay.round);
  std::string png = std::string("host/build/") + name + ".png";
  writePng(png.c_str(), r.lay.w, r.lay.h, rgb);
  std::string tj = std::string("host/build/") + name + ".texts.tsv";
  FILE* f = fopen(tj.c_str(), "w");
  for (auto& t : g.texts)
    fprintf(f, "%d\t%d\t%d\t%u\t%d\t%d\t%d\t%d\t%d\t%s\n", t.x, t.y, t.px, t.c, (int)t.a, t.cx0, t.cy0, t.cx1, t.cy1, t.s.c_str());
  fclose(f);
}

static void previews() {
  printf("[プレビュー] host/build/*.png\n");
  for (int sw = 0; sw < 2; ++sw) {
    const char* tag = sw ? "stopwatch" : "cores3";
    Rig r(sw == 1);
    r.app.setAccel(-0.25f, 0.9f, 0.3f);  // 少し右へ傾けて持っている
    r.run(60);
    // おもちゃを 18 個（いろいろな種類）
    for (int i = 0; i < 18; ++i) {
      if (r.lay.hasKeys) r.keyA = true; else r.zone(0);
      r.run(2);
      r.release();
      r.run(6);
    }
    r.run(90);
    if (r.lay.hasKeys) r.keyA = true; else r.zone(0);
    r.run(2); r.release(); r.run(8);  // 名前の表示が出ている所
    char n[64];
    snprintf(n, sizeof n, "%s_play", tag);
    savePreview(r, n);
    // 振る
    for (int i = 0; i < 20; ++i) { r.app.setAccel(i % 2 ? 1.8f : -1.8f, 0.9f, 0.2f); r.run(3); }
    snprintf(n, sizeof n, "%s_shake", tag);
    savePreview(r, n);
    // 設定
    r.app.setAccel(0, 1, 0);
    r.run(30);
    r.keyA = r.keyB = r.lay.hasKeys;
    if (!r.lay.hasKeys) r.zones(0, 2);
    r.run(3); r.release(); r.run(2);
    snprintf(n, sizeof n, "%s_menu", tag);
    savePreview(r, n);
    // 傾き合わせ（設定の「傾きを合わせる」まで送って押す）
    for (int i = 0; i < (r.lay.hasVibration ? 11 : 10); ++i) {  // 振動の項目は StopWatch だけ
      if (r.lay.hasKeys) r.keyA = true; else r.zone(2);
      r.run(2); r.release(); r.run(1);
    }
    if (r.lay.hasKeys) r.keyB = true; else r.zone(1);
    r.run(2); r.release(); r.run(2);
    snprintf(n, sizeof n, "%s_calib", tag);
    savePreview(r, n);
  }
}

// ---- 図鑑（100 種の一覧）--------------------------------------------------------------------
// 目的: 100 種が一目で見分けられるかを、機器と同じ画素（ToyArt の絵をそのまま）で確かめる。
// 横が形 10、縦が素材 10。各ますの上半分は夜空の色、下半分は水の色（どちらの上でも読めるかを見る）。
// zoom > 1 は確かめ用の拡大（最近傍。機器の絵は zoom = 1 の方）。
static void toySheet(const char* name, float scale, int zoom) {
  const int cell = (int)(14.4f * scale * 3.0f) + 8;
  const int left = 4, top = 4;
  const int W = left + cell * 10, H = top + cell * 10;
  SoftGfx g(W, H);
  g.fillRect(0, 0, W, H, rgb565(12, 12, 40));
  for (int m = 0; m < 10; ++m)
    for (int s = 0; s < 10; ++s) {
      const int kind = m * 10 + s;
      const float r = toyKind(kind).radius * scale;
      const int size = toyArtSize(r);
      std::vector<uint16_t> px((size_t)size * size);
      paintToyArt(kind, r, px.data(), size, 0, size);
      const int id = g.createImage(size, size, px.data());
      const int x = left + s * cell, y = top + m * cell;
      g.fillRect(x + 1, y + 1, cell - 2, cell / 2 - 1, rgb565(20, 14, 58));
      g.fillRect(x + 1, y + cell / 2, cell - 2, cell / 2 - 1, rgb565(40, 130, 235));
      g.drawImage(id, x + cell * 0.5f, y + cell * 0.5f, 0, 1, 1);
    }
  std::vector<uint8_t> rgb, big;
  g.toRGB(rgb, false);
  if (zoom > 1) {
    big.resize((size_t)W * zoom * H * zoom * 3);
    for (int y = 0; y < H * zoom; ++y)
      for (int x = 0; x < W * zoom; ++x)
        memcpy(&big[((size_t)y * W * zoom + x) * 3], &rgb[((size_t)(y / zoom) * W + x / zoom) * 3], 3);
    writePng((std::string("host/build/") + name + ".png").c_str(), W * zoom, H * zoom, big);
  } else {
    writePng((std::string("host/build/") + name + ".png").c_str(), W, H, rgb);
  }
}

// ---- 描画の重さ ----------------------------------------------------------------------------
// 目的: 描画の予算（CoreS3 10ms・StopWatch 12ms）に対して、1 フレームの呼び出しの数と画素の数を見積もる。
// 根拠: 機器では呼び出し 1 回に 1〜2µs、PSRAM への書き込みは画素の数に比例する。PC の時間は版どうしの比を見るためだけ。
#include <chrono>
static void benchRender() {
  printf("[描画の重さ] 粒 ~350・おもちゃ 20（実機の実測の条件）と、粒 自動の上限いっぱい・おもちゃ 20\n");
  for (int sw = 0; sw < 2; ++sw) {
    for (int heavy = 0; heavy < 2; ++heavy) {
      Rig r(sw == 1);
      r.app.setAccel(-0.25f, 0.9f, 0.3f);
      r.app.world().clearWater();
      r.app.world().fillWater(heavy ? r.app.world().limit() : 350);
      r.run(30);
      for (int i = 0; i < 20; ++i) {
        if (r.lay.hasKeys) r.keyA = true; else r.zone(0);
        r.run(2); r.release(); r.run(4);
      }
      SoftGfx& g = *r.gfx;
      r.app.render(g);
      g.statCalls = g.statPixels = 0;
      g.texts.clear();
      const int N = 300;
      double us = 0;
      long area = 0, spans = 0;
      for (int i = 0; i < N; ++i) {
        r.app.setAccel(i % 40 < 20 ? -0.6f : 0.6f, 0.8f, 0.2f);  // ゆっくり揺らし続ける
        r.frame();
        auto t0 = std::chrono::steady_clock::now();
        r.app.render(g);
        us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        const Rect& d = r.app.dirty();
        if (!d.empty()) area += (long)(d.x1 - d.x0 + 1) * (d.y1 - d.y0 + 1);
        spans += r.app.waterSpans();
        g.texts.clear();
      }
      printf("  %-9s 粒 %4d: PC %.0f us/フレーム, 呼び出し %ld 回（うち水と背景の区間 %ld）, 画素 %ld, 描き直しの範囲 %ld 画素\n",
             sw ? "StopWatch" : "CoreS3", r.app.world().count(), us / N, g.statCalls / N, spans / N, g.statPixels / N, area / N);
    }
  }
}

int main() {
  testStopWatchButtons();
  testCoreS3Buttons();
  testTouch();
  testGovernor();
  testDirty();
  benchRender();
  previews();
  toySheet("toys_sheet_cores3", 1.0f, 1);
  toySheet("toys_sheet_cores3_x4", 1.0f, 4);
  toySheet("toys_sheet_stopwatch", 466.0f / 240.0f, 1);
  printf(g_fail ? "不合格 %d 件\n" : "合格\n", g_fail);
  return g_fail ? 1 : 0;
}
