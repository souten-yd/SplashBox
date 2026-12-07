// SplashBox - 遊びの本体（App）の試験と画面のプレビュー。
// 目的と根拠:
//  1. ボタンの割り当てが要件どおり（生成・片付け・同時押しで設定・長押しの動き）であること。
//     StopWatch（物理キー A/B）と CoreS3（画面の下の帯 3 つ）の両方。実機に書けない間の唯一の確かめ。
//  2. 画面を触る操作（軽く触る＝おもちゃ、触ったまま＝水、なぞる＝かき混ぜる）が動くこと。
//  3. 負荷の自動調整が「遅ければ上限を下げ、速ければ上げる」こと（流体の粒の数を機器に合わせる要件）。
//  4. 部分の描き直しの範囲が画面の外へ出ないこと、メニューは全面を描くこと。
//  5. 実際の画面（遊び・設定・傾き合わせ）を PNG で出す（文字は host/overlay_text.py で重ねる）。
//  6. オイルタイマーへの切り替え（設定の保存と読み戻し・前の版の保存の読み替え・操作・水の世界が止まること）。
//     オイルタイマーの物理と絵そのものは host/oil_test.cpp。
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
struct Rig;
static void toggleMode(Rig& r);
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
  // 保存の入れ物（機器の NVS と同じく、大きさが合うときだけ読める）
  std::vector<uint8_t> stored;
  bool loadSettings(void* data, int n) override {
    if ((int)stored.size() != n) return false;
    memcpy(data, stored.data(), n);
    return true;
  }
  void saveSettings(const void* d, int n) override { ++saves; stored.assign((const uint8_t*)d, (const uint8_t*)d + n); }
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
  explicit Rig(bool stopwatch, const std::vector<uint8_t>* saved = nullptr) {
    if (saved) pf.stored = *saved;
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
  // 設定の中: A = 次、B = 変える。値を変えて閉じると保存（0.3.0 から、いちばん上は「あそび」）
  r.keyA = true; r.run(2); r.release(); r.run(1);  // 次（音量）
  r.keyA = true; r.run(2); r.release(); r.run(1);  // 次（水の音）
  r.keyA = true; r.run(2); r.release(); r.run(1);  // 次（水の粒の上限）
  r.keyB = true; r.run(2); r.release(); r.run(1);  // 変える: 自動 → 少
  CHECK(r.app.settings().limitMode == 1, "B で値が変わらない（%d）", r.app.settings().limitMode);
  r.keyA = true; r.keyB = true; r.run(3); r.release(); r.run(2);
  CHECK(!r.app.menuOpen(), "A+B で閉じない");
  CHECK(r.pf.saves == 1, "閉じたときに保存しない");
  CHECK(r.app.world().limit() == (int)(1600 * 0.30f), "上限が設定どおりでない（%d）", r.app.world().limit());
}

// 音量はボタン 1 つでも下げられること（目的: 「変える」が上げるだけでも一周して小さくできる）。
// 根拠: 2026-12-06 実機で「音を下げれない」。変えるが +1 だけで 10 で止まっていた。
static void testVolumeCanGoDown() {
  printf("[設定] 音量を下げられる\n");
  Rig r(true);
  r.run(5);
  r.keyA = true; r.keyB = true; r.run(3); r.release(); r.run(2);   // 設定を開く
  r.keyA = true; r.run(2); r.release(); r.run(1);                    // 次（音量）
  const int v0 = r.app.settings().volume;
  int minSeen = v0;
  for (int i = 0; i < 11; ++i) {
    r.keyB = true; r.run(2); r.release(); r.run(1);
    if (r.app.settings().volume < minSeen) minSeen = r.app.settings().volume;
  }
  printf("  はじめ %d、B を 11 回で最小 %d、最後 %d\n", v0, minSeen, r.app.settings().volume);
  CHECK(minSeen == 0, "B を押し続けても音量が 0 まで下がらない");
  CHECK(r.app.settings().volume == v0, "11 回で一周しない");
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

// 目的: 水と背景の塗り（WaterView::paint）が、頼まれた範囲の画素を「ちょうど 1 回ずつ」書くこと。
// 根拠: 行ごとの区間で塗るので、区間の端の計算を間違えると、すき間（前の絵が残る）か重なり（PSRAM への無駄な書き込み）になる。
//       丸い入れ物では円の外を書かない（丸い画面の外）。範囲の外は 1 画素も書かない。
static void testPaintOnce() {
  printf("[水と背景の塗り] 範囲の中をちょうど 1 回ずつ\n");
  for (int sw = 0; sw < 2; ++sw) {
    Rig r(sw == 1);
    r.app.setAccel(-0.5f, 0.8f, 0.2f);
    r.run(40);
    const int W = r.lay.w, H = r.lay.h;
    WaterView wv;
    wv.init(W, H, r.lay.round, r.app.world().interactionRadius(), r.app.world().particleRadius());
    wv.build(r.app.world(), -0.5f, 0.8f, 1234);
    uint32_t seed = 99;
    auto rnd = [&](int n) { seed = seed * 1664525u + 1013904223u; return (int)((seed >> 8) % (uint32_t)n); };
    long bad = 0, outside = 0;
    for (int t = 0; t < 40; ++t) {
      Rect rg;
      if (t == 0) { rg.x0 = rg.y0 = 0; rg.x1 = W - 1; rg.y1 = H - 1; }
      else { rg.x0 = rnd(W); rg.y0 = rnd(H); rg.x1 = rg.x0 + rnd(W - rg.x0); rg.y1 = rg.y0 + rnd(H - rg.y0); }
      SoftGfx g(W, H);
      g.hits.assign((size_t)W * H, 0);
      wv.invalidate();
      wv.paint(g, rg);
      const float cx = W * 0.5f, cy = H * 0.5f, R = W * 0.5f;
      for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
          const int h = g.hits[(size_t)y * W + x];
          const bool in = x >= rg.x0 && x <= rg.x1 && y >= rg.y0 && y <= rg.y1;
          if (!in) { if (h) ++outside; continue; }
          if (r.lay.round) {
            // 円の縁から 3px 以上内側は必ず 1 回、3px 以上外側は 0 回（縁は帯の高さぶんの段がある）
            const float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
            if (d < R - 3 && h != 1) ++bad;
            if (d > R + 3 && h != 0) ++bad;
            if (h > 1) ++bad;
          } else if (h != 1) {
            ++bad;
          }
        }
    }
    CHECK(bad == 0, "%s: 1 回でない画素が %ld", sw ? "StopWatch" : "CoreS3", bad);
    CHECK(outside == 0, "%s: 範囲の外に %ld 画素書いた", sw ? "StopWatch" : "CoreS3", outside);
  }
}

// 目的: 部分の描き直し（前回と今回を囲む四角・背景だけの行は飛ばす）が、毎フレーム全面を描き直した絵と同じになること。
// 根拠: 背景に模様（グラデーション・星・月・丸い縁）を入れたので、「範囲の中だけ正しく描き直す」ことが崩れると
//       前の絵のかけらが残る。同じ操作を 2 台に入れ、片方は毎回全面、片方は部分で描いて、画面の全画素を比べる。
//       星のまたたきは、範囲の外の星を描き直さない作りなので止めて比べる（文字は PC では描かないので比べない）。
static void testPartialEqualsFull() {
  printf("[部分の描き直し = 全面の描き直し]\n");
  for (int sw = 0; sw < 2; ++sw) {
    Rig a(sw == 1), b(sw == 1);
    a.app.setStarTwinkle(false);
    b.app.setStarTwinkle(false);
    long diff = 0;
    int firstBad = -1;
    for (int i = 0; i < 260; ++i) {
      for (Rig* r : {&a, &b}) {
        r->app.setAccel(i < 90 ? -0.2f : (i % 30 < 15 ? -1.2f : 1.2f), i > 200 ? 0.1f : 0.9f, 0.2f);  // 静か → 振る → 平ら
        r->release();
        if (i % 11 == 0 && i < 150) { if (r->lay.hasKeys) r->keyA = true; else r->zone(0); }           // おもちゃ
        if (i == 160) { if (r->lay.hasKeys) r->keyB = true; else r->zone(2); }                          // 片付け
        if (i > 170 && i < 185) { r->tn = 1; r->tx = r->lay.w / 2; r->ty = r->lay.h / 3; }              // 触ったまま＝水
        r->frame();
      }
      b.app.requestFullRedraw();
      a.app.render(*a.gfx);
      b.app.render(*b.gfx);
      const uint16_t* pa = a.gfx->pixels();
      const uint16_t* pb = b.gfx->pixels();
      long d = 0;
      for (int k = 0; k < a.lay.w * a.lay.h; ++k) d += pa[k] != pb[k];
      if (d && firstBad < 0) firstBad = i;
      diff += d;
    }
    CHECK(diff == 0, "%s: 全面の絵と違う画素がのべ %ld（最初はフレーム %d）", sw ? "StopWatch" : "CoreS3", diff, firstBad);
  }
}

// 設定を開いて、いちばん上の「あそび」を切り替えて閉じる
static void toggleMode(Rig& r) {
  r.app.powerClick();            // 開く（電源キーの口。どちらの機種でも通る）
  r.run(1);
  if (r.lay.hasKeys) { r.keyB = true; r.run(2); r.release(); r.run(1); }
  else { r.zone(1); r.run(2); r.release(); r.run(1); }
  r.app.powerClick();
  r.run(1);
}

// 目的: 設定のいちばん上で「オイルタイマー」へ切り替えられ、閉じると保存され、次の起動でオイルタイマーから始まること。
//       0.2.x（版 2・16 バイト）の保存を読むと、前の設定はそのままで、足した項目は既定（水とおもちゃ）になること。
//       オイルタイマーの間は水とおもちゃの世界が止まり、戻ると続きから動くこと。
// 根拠: 設定の入れ物を 16 → 20 バイトに広げた。機器の読み込みは大きさが合わないと失敗するので、何もしないと
//       更新したとたんに音量・傾きの向きなどが初期値へ戻る（傾き合わせをやり直すことになる）。
static void testOilMode() {
  printf("[あそびの切り替えと保存]\n");
  for (int sw = 0; sw < 2; ++sw) {
    const char* dev = sw ? "StopWatch" : "CoreS3";
    std::vector<uint8_t> saved;
    {
      Rig r(sw == 1);
      r.run(20);
      CHECK(!r.app.oilOn() && r.app.settings().mode == 0, "%s: 既定がオイルタイマーになっている", dev);
      const int water = r.app.world().count();
      toggleMode(r);
      CHECK(r.app.oilOn(), "%s: 設定のいちばん上でオイルタイマーにならない", dev);
      CHECK(r.pf.saves == 1 && (int)r.pf.stored.size() == (int)sizeof(Settings), "%s: 閉じたときに保存しない", dev);
      // オイルの間: しずくが動く・水の世界は止まっている
      r.run(40);   // 絵が描き替わるまで（幕が下りる）
      for (int i = 0; i < 40; ++i) { r.frame(); r.app.render(*r.gfx); }
      const uint32_t oilSteps = r.app.oil().steps();
      auto meanX = [&]() { double sx = 0; for (int i = 0; i < r.app.world().count(); ++i) sx += r.app.world().xs()[i]; return (float)(sx / r.app.world().count()); };
      const float wx0 = meanX();
      r.app.setAccel(0.9f, 0.4f, 0);   // 傾ける（水が動いていれば、粒が動く）
      for (int i = 0; i < 30; ++i) { r.frame(); r.app.render(*r.gfx); }
      CHECK(r.app.oil().steps() > oilSteps + 30, "%s: オイルが進まない", dev);
      CHECK(r.app.world().count() == water && meanX() == wx0, "%s: オイルの間に水の世界が動いた", dev);
      CHECK(r.app.pendingSubsteps() == 0, "%s: 同じコアで回しているのに小刻みが残っている", dev);
      saved = r.pf.stored;
      // 戻る: 水が続きから動く
      toggleMode(r);
      CHECK(!r.app.oilOn(), "%s: 水とおもちゃへ戻らない", dev);
      r.run(30);
      CHECK(r.app.world().count() == water && fabsf(meanX() - wx0) > 5.0f, "%s: 戻っても水が動かない", dev);
    }
    {  // 次の起動: 保存したとおりオイルタイマーから
      Rig r(sw == 1, &saved);
      CHECK(r.app.oilOn() && r.app.settings().mode == 1, "%s: 保存したあそびで始まらない", dev);
    }
    {  // 版 2 の保存（16 バイト）: 音量 3・傾きの向き 2・左右反転を覚えている
      std::vector<uint8_t> v2 = {2, 3, 0, 2, 2, 3, 1, 1, 4, 1, 0, 1, 2, 1, 7, 0};
      Rig r(sw == 1, &v2);
      const Settings& s = r.app.settings();
      CHECK(s.version == 4 && s.volume == 3 && s.waterSound == 0 && s.limitMode == 2 && s.brightness == 4 &&
                s.tiltRot == (sw == 1 ? 0 : 2) && s.tiltFlip == (sw == 1 ? 0 : 1) && s.nextKind == 7,
            "%s: 版 2 の設定が引き継がれない（音量 %d・向き %d）", dev, s.volume, s.tiltRot);
      CHECK(s.mode == 0 && s.oilDesign == 0 && s.oilAuto == 1 && !r.app.oilOn(), "%s: 版 2 から読んだとき、足した項目が既定でない", dev);
    }
    {  // 版 3 の保存: StopWatch は本体が IMU を補正するようになったので、手で合わせた傾きの向きを戻す（CoreS3 は残す）
      Settings v3s; v3s.version = 3; v3s.volume = 5; v3s.tiltRot = 3; v3s.tiltFlip = 1;
      std::vector<uint8_t> v3((const uint8_t*)&v3s, (const uint8_t*)&v3s + sizeof(v3s));
      Rig r(sw == 1, &v3);
      const Settings& s = r.app.settings();
      CHECK(s.version == 4 && s.volume == 5 && s.tiltRot == (sw == 1 ? 0 : 3) && s.tiltFlip == (sw == 1 ? 0 : 1),
            "%s: 版 3 の設定の引き継ぎが違う（音量 %d・向き %d・反転 %d）", dev, s.volume, s.tiltRot, s.tiltFlip);
    }
    {  // 知らない版・壊れた値は使わない
      std::vector<uint8_t> bad(sizeof(Settings), 0xEE);
      Rig r(sw == 1, &bad);
      CHECK(r.app.settings().version == 4 && r.app.settings().volume == 6 && !r.app.oilOn(), "%s: 壊れた保存を読んだ", dev);
    }
  }
}

// 目的: オイルタイマーの操作が決めたとおりであること。StopWatch: A = 次の形（長押しで前）、B = ひっくり返す、A+B = 設定。
//       CoreS3: 帯の左 = 前、中 = ひっくり返す、右 = 次、左と右の同時 = 設定。画面を触る・なぞると、しずくが動く。
//       しずくが落ちきったら自動でひっくり返ること（設定で切れる）。水とおもちゃの操作（おもちゃが出る・水が出る）は起きないこと。
// 根拠: 同じボタンを 2 つのあそびで使い分けているので、分かれ道を 1 つでも間違えると、オイルの間におもちゃが出たり、
//       水の世界が変わったりする。実機に書けない間の唯一の確かめ。
static void testOilControls() {
  printf("[オイルタイマーの操作]\n");
  for (int sw = 0; sw < 2; ++sw) {
    const char* dev = sw ? "StopWatch" : "CoreS3";
    Rig r(sw == 1);
    r.run(5);
    toggleMode(r);
    auto settle = [&](int frames) { for (int i = 0; i < frames; ++i) { r.frame(); r.app.render(*r.gfx); } };
    settle(60);
    const int toys = r.app.world().toyCount(), water = r.app.world().count();
    auto next = [&]() { if (sw) { r.keyA = true; r.run(2); } else { r.zone(2); r.run(2); } r.release(); r.run(2); };
    auto prev = [&]() { if (sw) { r.keyA = true; r.run(25); } else { r.zone(0); r.run(2); } r.release(); r.run(2); };
    auto flip = [&]() { if (sw) { r.keyB = true; r.run(2); } else { r.zone(1); r.run(2); } r.release(); r.run(2); };
    CHECK(r.app.settings().oilDesign == 0, "%s: 最初の形が 0 でない", dev);
    next();
    CHECK(r.app.settings().oilDesign == 1 && r.app.oil().design() == 1, "%s: 次の形にならない（%d）", dev, r.app.settings().oilDesign);
    next();
    prev();
    CHECK(r.app.settings().oilDesign == 1, "%s: 前の形に戻らない（%d）", dev, r.app.settings().oilDesign);
    prev(); prev();
    CHECK(r.app.settings().oilDesign == kOilDesigns - 1, "%s: 0 の前が最後の形にならない（%d）", dev, r.app.settings().oilDesign);
    CHECK(r.app.oilSign() == 1, "%s: 形を替えた直後にひっくり返っている", dev);
    flip();
    CHECK(r.app.oilSign() == -1, "%s: ひっくり返らない", dev);
    flip();
    CHECK(r.app.oilSign() == 1, "%s: もう一度で戻らない", dev);
    CHECK(r.app.world().toyCount() == toys && r.app.world().count() == water, "%s: オイルの間に、おもちゃ・水が出た", dev);
    // 形をボタンで替えたら、少しして保存される（次の起動で同じ形）
    const int saves = r.pf.saves;
    r.run(150);
    CHECK(r.pf.saves == saves + 1, "%s: 替えた形が保存されない（保存 %d 回）", dev, r.pf.saves - saves);
    // 触る: つつくと近くのしずくが動く
    next();   // 0 らせん … 上の部屋にしずくがたまっている
    settle(60);
    {
      const OilSim& o = r.app.oil();
      const float ux = o.xs()[10], uy = o.ys()[10];
      const float unit = r.app.oilView().unit();
      r.tn = 1; r.tx = (int)(r.lay.w * 0.5f + ux * unit); r.ty = (int)(r.lay.h * 0.5f + uy * unit) + 3;
      r.run(2); r.release(); r.run(1);
      float sp = 0;
      for (int i = 0; i < o.count(); ++i) sp += fabsf(o.vxs()[i]) + fabsf(o.vys()[i]);
      CHECK(sp > 3.0f, "%s: つついても、しずくが動かない（速さの合計 %.2f）", dev, sp);
      CHECK(r.app.world().toyCount() == toys, "%s: オイルの画面を触ったら、おもちゃが出た", dev);
    }
    // 同時押し = 設定
    if (sw) { r.keyA = true; r.keyB = true; } else r.zones(0, 2);
    r.run(3); r.release(); r.run(2);
    CHECK(r.app.menuOpen(), "%s: オイルの間、同時押しで設定が開かない", dev);
    CHECK(r.app.settings().oilDesign == 0 && r.app.oilSign() == 1, "%s: 同時押しで形・向きが変わった", dev);
    r.app.powerClick(); r.run(1);
    // 落ちきったら自動でひっくり返す（早送り: 砂時計は 1 分ほどで落ちきる）
    for (int k = 0; k < 4; ++k) next();   // 4 砂時計
    CHECK(r.app.settings().oilDesign == 4, "%s: 砂時計にならない", dev);
    int flips = 0, last = r.app.oilSign();
    for (int i = 0; i < 4200 && flips < 2; ++i) {
      r.frame();
      if (i % 30 == 0) r.app.render(*r.gfx);   // 絵を描き替える（描き替わるまで、しずくは待つ）
      if (r.app.oilSign() != last) { last = r.app.oilSign(); ++flips; }
    }
    CHECK(flips == 2, "%s: 落ちきっても自動でひっくり返らない（%d 回）", dev, flips);
  }
}

// 目的: オイルタイマーの上に重ねるもの（形の名前の札・帯のボタン・負荷の表示）が出て消えたあと、跡が残らないこと。
//       部分の描き直しの絵が、毎フレーム全部を描き直した絵と同じであること（App を通して）。
// 根拠: オイルの絵は「変わった升だけ」塗り直す。札は 2 秒で消えるので、札のあった升を塗り直す合図（OilView::touch）を
//       忘れると、札の跡が残り続ける。水の画面でも同じ種類の塗り残しがあった。
static void testOilOverlayRedraw() {
  printf("[オイル: 重ねたものの跡が残らない]\n");
  for (int sw = 0; sw < 2; ++sw) {
    Rig a(sw == 1), b(sw == 1);
    toggleMode(a);
    toggleMode(b);
    long diff = 0;
    int firstBad = -1;
    for (int i = 0; i < 330; ++i) {
      for (Rig* r : {&a, &b}) {
        r->release();
        if (i == 120 || i == 121) { if (r->lay.hasKeys) r->keyA = true; else r->zone(2); }   // 次の形（札が出る・絵が描き替わる）
        if (i == 200 || i == 201) { if (r->lay.hasKeys) r->keyB = true; else r->zone(1); }   // ひっくり返す（短い札）
        if (i > 240 && i < 260) { r->tn = 1; r->tx = r->lay.w / 2 + (i - 250) * 4; r->ty = r->lay.h / 3; }   // なぞる
        r->frame();
      }
      b.app.requestFullRedraw();
      a.app.render(*a.gfx);
      b.app.render(*b.gfx);
      const uint16_t* pa = a.gfx->pixels();
      const uint16_t* pb = b.gfx->pixels();
      long d = 0;
      for (int k = 0; k < a.lay.w * a.lay.h; ++k) d += pa[k] != pb[k];
      if (d && firstBad < 0) firstBad = i;
      diff += d;
      const Rect& dr = a.app.dirty();
      CHECK(dr.empty() || (dr.x0 >= 0 && dr.y0 >= 0 && dr.x1 < a.lay.w && dr.y1 < a.lay.h), "描き直した範囲が画面の外");
    }
    CHECK(a.app.settings().oilDesign == 1, "形が替わっていない");
    CHECK(diff == 0, "%s: 全面の絵と違う画素がのべ %ld（最初はフレーム %d）", sw ? "StopWatch" : "CoreS3", diff, firstBad);
  }
}

// 目的: おもちゃの絵の作り置きを数フレームに分けて描いても、最後には全部の絵がそろい、途中でも描画が壊れないこと。
// 根拠: StopWatch の大きな絵は 1 枚 20〜30ms かかるので、1 フレーム 5ms ずつ進める作りにした。PC の時計は進まないので、
//       時計を読むたびに 2ms 進む機器のふりをして、分けて描く道を通す。
static void testArtSlices() {
  printf("[おもちゃの絵を分けて描く]\n");
  Rig r(true);
  r.pf.extraPhysUs = 4000;  // micros() を読むたびに 2ms 進む
  r.run(5);
  int busyFrames = 0;
  for (int i = 0; i < 6; ++i) {
    r.keyA = true; r.run(2); r.release(); r.run(1);
    for (int k = 0; k < 40; ++k) {
      r.frame();
      r.app.render(*r.gfx);
      if (r.app.artBusy()) ++busyFrames;
    }
  }
  printf("  絵を描いている途中のフレーム: %d\n", busyFrames);
  CHECK(busyFrames > 6, "分けて描く道を通っていない");
  CHECK(!r.app.artBusy(), "絵がそろわない");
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
    // 機器と同じように毎フレーム描く（泡・しぶき・絵の作り置きは描くたびに進む）
    auto go = [&](int n) {
      for (int i = 0; i < n; ++i) {
        r.frame();
        r.app.render(*r.gfx);
      }
    };
    auto shot = [&](const char* what) {
      char n[64];
      snprintf(n, sizeof n, "%s_%s", tag, what);
      savePreview(r, n);
    };
    auto pressA = [&]() {
      if (r.lay.hasKeys) r.keyA = true; else r.zone(0);
      go(2);
      r.release();
    };
    r.app.setAccel(-0.12f, 0.95f, 0.3f);  // 少し右へ傾けて持っている
    go(60);
    // おもちゃを 18 個（いろいろな種類）
    for (int i = 0; i < 18; ++i) {
      pressA();
      go(6);
    }
    go(90);
    pressA();
    go(7);  // 出てきた所: 名前の札・きらきら・ぽんと膨らむ
    shot("play");
    // 帯の文字が消えたあと（CoreS3）・落ち着いた所
    go(300);
    shot("idle");
    // 振る（大きく左右へ。波としぶきの出ている所で止める）
    for (int i = 0; i < 5; ++i) {
      r.app.setAccel(i % 2 ? 1.6f : -1.6f, 0.5f, 0.2f);
      go(i == 4 ? 5 : 9);
    }
    shot("shake");
    // 片付けの演出
    r.app.setAccel(0, 1, 0);
    go(40);
    if (r.lay.hasKeys) r.keyB = true; else r.zone(2);
    go(2);
    r.release();
    go(4);
    shot("clear");
    // 図鑑の順に 12 個（設定は触らず、種類を指定して世界へ直接入れる）
    for (int i = 0; i < 12; ++i) {
      r.app.world().spawnToy((i * 37 + 8) % kToyKinds, (i * 0.618f) - (int)(i * 0.618f), 0.5f);
      go(5);
    }
    go(120);
    shot("toys");
    // 設定
    go(30);
    r.keyA = r.keyB = r.lay.hasKeys;
    if (!r.lay.hasKeys) r.zones(0, 2);
    go(3); r.release(); go(2);
    shot("menu");   // いちばん上 = あそび（水とおもちゃ／オイルタイマー）
    // あり／なしの項目（水の音）
    for (int i = 0; i < 2; ++i) {
      if (r.lay.hasKeys) r.keyA = true; else r.zone(2);
      go(2); r.release(); go(1);
    }
    shot("menu_toggle");
    // 傾き合わせ（設定の「傾きを合わせる」まで送って押す）
    for (int i = 0; i < (r.lay.hasVibration ? 10 : 9); ++i) {  // 振動の項目は StopWatch だけ
      if (r.lay.hasKeys) r.keyA = true; else r.zone(2);
      go(2); r.release(); go(1);
    }
    if (r.lay.hasKeys) r.keyB = true; else r.zone(1);
    go(2); r.release(); go(2);
    shot("calib");
  }
  // オイルタイマー: 切り替えた直後（形の名前の札）→ 流れている途中 → 次の形（CoreS3 は帯のボタンが出ている）→ ひっくり返したあと → 設定
  for (int sw = 0; sw < 2; ++sw) {
    const char* tag = sw ? "stopwatch" : "cores3";
    Rig r(sw == 1);
    auto go = [&](int n) {
      for (int i = 0; i < n; ++i) {
        r.frame();
        r.app.render(*r.gfx);
      }
    };
    auto shot = [&](const char* what) {
      char n[64];
      snprintf(n, sizeof n, "%s_%s", tag, what);
      savePreview(r, n);
    };
    go(10);
    toggleMode(r);
    go(50);
    shot("oil_start");
    go(700);
    shot("oil_play");
    if (r.lay.hasKeys) r.keyA = true; else r.zone(2);
    go(2); r.release();
    go(60);
    shot("oil_next");
    go(500);
    if (r.lay.hasKeys) r.keyB = true; else r.zone(1);   // ひっくり返す
    go(2); r.release();
    go(240);
    shot("oil_flipped");
    r.app.powerClick(); go(2);
    shot("oil_menu");
    if (r.lay.hasKeys) r.keyA = true; else r.zone(2);
    go(2); r.release(); go(1);
    shot("oil_menu_design");
  }
}

// ---- 図鑑（100 種の一覧）--------------------------------------------------------------------
// 目的: 100 種が一目で見分けられるかを、機器と同じ画素（ToyArt の絵をそのまま）で確かめる。
// 横が形 10、縦が素材 10。各ますの上半分は夜空の色、下半分は水の色（どちらの上でも読めるかを見る）。
// zoom > 1 は確かめ用の拡大（最近傍。機器の絵は zoom = 1 の方）。
static void toySheet(const char* name, float scale, int zoom) {
  const int cell = (int)(14.4f * scale * 3.0f) + 8;
  const int left = 46 / zoom + 2, top = 18 / zoom + 2;  // 名前の欄（拡大のあとで 46x18 px くらい）
  const int W = left + cell * 10 + 2, H = top + cell * 10 + 2;
  SoftGfx g(W, H);
  g.fillRect(0, 0, W, H, rgb565(12, 12, 40));
  for (int m = 0; m < 10; ++m)
    for (int s = 0; s < 10; ++s) {
      const int kind = m * 10 + s;
      const float detail = toyArtDetail(scale);  // 機器と同じ: 細かく描いて、縮めて貼る
      const float r = toyKind(kind).radius * scale * detail;
      const int size = toyArtSize(r);
      std::vector<uint16_t> px((size_t)size * size);
      paintToyArt(kind, r, px.data(), size, 0, size, detail);
      const int id = g.createImage(size, size, px.data());
      const int x = left + s * cell, y = top + m * cell;
      g.fillRect(x + 1, y + 1, cell - 2, cell / 2 - 1, rgb565(20, 14, 58));
      g.fillRect(x + 1, y + cell / 2, cell - 2, cell / 2 - 1, rgb565(40, 130, 235));
      g.drawImage(id, x + cell * 0.5f, y + cell * 0.5f, 0, 1 / detail, 1 / detail);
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
  // 名前（overlay_text.py が重ねる）: 上に形、左に素材
  FILE* f = fopen((std::string("host/build/") + name + ".texts.tsv").c_str(), "w");
  const unsigned col = rgb565(236, 240, 248);
  for (int s = 0; s < 10; ++s)
    fprintf(f, "%d\t%d\t%d\t%u\t%d\t%d\t%d\t%d\t%d\t%s\n", (left + s * cell + cell / 2) * zoom, top * zoom / 2, 12, col, 1, 0, 0,
            W * zoom, H * zoom, shapeName((Shape)s));
  for (int m = 0; m < 10; ++m)
    fprintf(f, "%d\t%d\t%d\t%u\t%d\t%d\t%d\t%d\t%d\t%s\n", 3, (top + m * cell + cell / 2) * zoom, 12, col, 0, 0, 0, W * zoom, H * zoom,
            materialName((Material)m));
  fclose(f);
}

// 目的: 回したときの見え方（機器と同じ最近傍の回転）を確かめる。10 種を 8 つの角度で並べる
static void toySpin(const char* name, float scale) {
  const int cell = (int)(14.4f * scale * 3.0f) + 6;
  const int W = cell * 8, H = cell * 10;
  SoftGfx g(W, H);
  g.fillRect(0, 0, W, H, rgb565(40, 130, 235));
  for (int row = 0; row < 10; ++row) {
    const int kind = row * 10 + (row * 3 + 8) % 10;  // 素材ごとに 1 つ、形は順にずらす
    const float detail = toyArtDetail(scale);
    const float r = toyKind(kind).radius * scale * detail;
    const int size = toyArtSize(r);
    std::vector<uint16_t> px((size_t)size * size);
    paintToyArt(kind, r, px.data(), size, 0, size, detail);
    const int id = g.createImage(size, size, px.data());
    for (int a = 0; a < 8; ++a)
      g.drawImage(id, a * cell + cell * 0.5f, row * cell + cell * 0.5f, a * 45.0f + 10.0f, 1 / detail, 1 / detail);
  }
  std::vector<uint8_t> rgb;
  g.toRGB(rgb, false);
  writePng((std::string("host/build/") + name + ".png").c_str(), W, H, rgb);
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
  testVolumeCanGoDown();
  testCoreS3Buttons();
  testTouch();
  testGovernor();
  testDirty();
  testPaintOnce();
  testPartialEqualsFull();
  testOilMode();
  testOilControls();
  testOilOverlayRedraw();
  testArtSlices();
  benchRender();
  previews();
  toySheet("toys_sheet_cores3", 1.0f, 1);
  toySheet("toys_sheet_cores3_x3", 1.0f, 3);
  toySheet("toys_sheet_stopwatch", 466.0f / 240.0f, 1);
  toySheet("toys_sheet_stopwatch_x2", 466.0f / 240.0f, 2);
  toySpin("toys_spin_cores3", 1.0f);
  toySpin("toys_spin_stopwatch", 466.0f / 240.0f);
  printf(g_fail ? "不合格 %d 件\n" : "合格\n", g_fail);
  return g_fail ? 1 : 0;
}
