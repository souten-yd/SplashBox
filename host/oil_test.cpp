// SplashBox - オイルタイマー（OilSim・OilView）の試験と重さの計測と、10 種の画面の一覧。
// 使い方: host/run.sh（--png で host/build/oil_*.png と一覧 oil_sheet_*.view.png を書く）。
//   host/build/oil_test --shot <デザイン> <0 四角 | 1 丸> <小刻みの数> [ひっくり返す小刻み] … 1 枚だけ描く（磨くとき用）
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>
#include <string>
#include <vector>

#include "OilRender.h"
#include "OilSim.h"
#include "Png.h"
#include "SoftGfx.h"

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

static double nowUs() {
  return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// 機器と同じ大きさの 1 台（物理 + 描画）
struct OilRig {
  bool round;
  int w, h;
  float unit;
  OilSim sim;
  OilView view;
  SoftGfx gfx;
  int drips = 0, ticks[2] = {0, 0};
  explicit OilRig(bool rnd) : round(rnd), w(rnd ? 466 : 320), h(rnd ? 466 : 240), unit(rnd ? 1.5f : 1.0f), gfx(w, h) {
    sim.init(rnd);
    view.init(w, h, rnd, unit, !rnd);
    OilListener L;
    L.ctx = this;
    L.drip = [](void* c, float, float) { ++((OilRig*)c)->drips; };
    L.tick = [](void* c, int k, float) { ++((OilRig*)c)->ticks[k & 1]; };
    sim.setListener(L);
    sim.setGravity(0, 1);
  }
  void design(int d, bool flipped = false) {
    sim.setGravity(0, flipped ? -1.0f : 1.0f);
    sim.setDesign(d, flipped);
    view.setDesign(&sim, d);
    view.buildRows(h);
    drips = ticks[0] = ticks[1] = 0;
  }
  void steps(int n) {
    for (int i = 0; i < n; ++i) sim.step();
  }
  void draw() {
    sim.publish();
    view.render(gfx, &sim.frame());
  }
  void save(const char* path) {
    std::vector<uint8_t> rgb;
    gfx.toRGB(rgb, round);
    writePng(path, w, h, rgb);
  }
  // 流れの進み具合: 粒が「自分の落ちる先」へどれだけ寄ったか（-1 = 全部が出発の側、+1 = 全部が行き先の側。重力は画面の下向きとして）
  float progress() const {
    float s = 0;
    for (int i = 0; i < sim.count(); ++i) s += sim.ys()[i] * (sim.buoys()[i] < 0 ? -1.0f : 1.0f);
    return sim.count() ? s / (sim.count() * sim.halfH()) : 0;
  }
  // 器の外へ出た粒・数でなくなった粒の数
  int broken() const {
    int bad = 0;
    for (int i = 0; i < sim.count(); ++i) {
      const float x = sim.xs()[i], y = sim.ys()[i];
      if (!(x == x) || !(y == y) || !(sim.vxs()[i] == sim.vxs()[i]) || !sim.inside(x, y, -0.5f)) ++bad;
    }
    return bad;
  }
};

static const char* devName(int sw) { return sw ? "StopWatch" : "CoreS3"; }

// 目的: 10 種のどれでも、何千小刻み回しても（途中で何度もひっくり返し、傾け、指でかき回しても）、粒が器の中にいて、
//       値が壊れない（NaN にならない）こと。
// 根拠: 位置を直接動かす解き方（二重密度の緩和）は、粒が重なったときや、動く水車に挟まれたときに大きく飛ぶことがある。
//       器の外へ出た粒は二度と戻らず、NaN は近くの粒へうつって全部が消える。子どもは振り回すので、必ず通る道。
static void testContained() {
  printf("[10 種とも、粒が器の中にいる・壊れない]\n");
  for (int sw = 0; sw < 2; ++sw)
    for (int d = 0; d < kOilDesigns; ++d) {
      OilRig r(sw == 1);
      r.design(d);
      CHECK(r.sim.count() >= 120 && r.sim.count() <= kOilMaxParticles, "%s %d: 粒の数 %d", devName(sw), d, r.sim.count());
      int bad = 0;
      for (int k = 0; k < 4200; ++k) {
        if (k % 700 == 699) r.sim.setGravity(0, (k / 700) % 2 ? 1.0f : -1.0f);                 // ひっくり返す
        if (k > 2800 && k < 3300) r.sim.setGravity(1.4f * sinf(k * 0.21f), 1.4f * cosf(k * 0.13f));   // 振り回す
        if (k % 97 == 0) r.sim.poke(30.0f * sinf(k * 0.7f), 40.0f * cosf(k * 0.3f), 30.0f, 1.2f);    // 指でつつく
        if (k % 131 == 0) r.sim.stir(-20.0f, 10.0f, 1.5f, -1.0f, 28.0f);                              // 指でなぞる
        r.sim.step();
        if (k % 50 == 0) bad += r.broken();
      }
      bad += r.broken();
      CHECK(bad == 0, "%s %d（%s）: 器の外・NaN の粒がのべ %d", devName(sw), d, oilDesign(d).name, bad);
      for (int m = 0; m < r.sim.moverCount(); ++m) CHECK(r.sim.mover(m).ang == r.sim.mover(m).ang, "%s %d: 動くものの角度が NaN", devName(sw), d);
    }
}

// 目的: ひっくり返すと流れの向きが変わること（しずくが行き先へ進み、ひっくり返すと戻っていく）。
//       そして、行って帰ってきたときに、ほとんどのしずくが元の部屋へ戻ること（途中に閉じ込められない）。
// 根拠: 形は点対称に作ってあるが、「壁から出た薄い坂」「受け皿のふち」「ひし形と壁の間」に、逆向きのときだけしずくが
//       たまるくぼみができたことがあった（作っている途中で 3 回）。くぼみに残ると、ひっくり返すたびにしずくが減っていく。
//       ラバランプは向きによらず上り下りするので、ここでは見ない（下の「ラバランプが上り下りする」で見る）。
static void testFlip() {
  printf("[ひっくり返すと、流れの向きが変わる]\n");
  for (int sw = 0; sw < 2; ++sw)
    for (int d = 0; d < kOilDesigns; ++d) {
      if (d == 8) continue;
      OilRig r(sw == 1);
      r.design(d);
      const float p0 = r.progress();
      r.steps(1500);
      const float p1 = r.progress();
      r.sim.setGravity(0, -1);
      r.steps(1500);
      // 重力が逆なので、「行き先」も逆になる。同じ物差し（画面の下向き）で測ると、進み具合は減る
      const float p2 = r.progress();
      CHECK(p1 > p0 + 0.08f, "%s %d（%s）: 流れない（進み具合 %.2f → %.2f）", devName(sw), d, oilDesign(d).name, p0, p1);
      CHECK(p2 < p1 - 0.08f, "%s %d（%s）: ひっくり返しても戻らない（%.2f → %.2f）", devName(sw), d, oilDesign(d).name, p1, p2);
      // 最後まで戻す: 元の部屋（進み具合が出発のときに近い）へ、ほとんどが帰る
      r.steps(9000);
      int back = 0;
      for (int i = 0; i < r.sim.count(); ++i) {
        const float y = r.sim.ys()[i] * (r.sim.buoys()[i] < 0 ? -1.0f : 1.0f);
        if (y < -0.30f * r.sim.halfH()) ++back;
      }
      const float frac = (float)back / r.sim.count();
      printf("  %-9s %d %s: 進み具合 %.2f → %.2f → %.2f、帰った粒 %.0f%%\n", devName(sw), d, oilDesign(d).name, p0, p1, p2, frac * 100);
      CHECK(frac >= 0.85f, "%s %d（%s）: 帰ってこない粒が多い（帰った %.0f%%）", devName(sw), d, oilDesign(d).name, frac * 100);
    }
}

// 目的: どの形も、しずくが 20 秒より長く流れ続け、3 分以内に落ちきって止まること（ラバランプは止まらないこと）。
// 根拠: App は「粒の速さの平均が 0.012 より小さいのが 4 秒続いたら、自動でひっくり返す」。流れている途中でこの値を
//       下回る形があると、途中でひっくり返ってしまう。落ちきっても下回らない形があると、置いたままでは止まったきりになる
//       （丸い器は底が丸く、たまりがいつまでも少し動くので、四角より値が大きい）。穴のしぼりを変えたら、ここで分かる。
static void testSettles() {
  printf("[落ちきるまでの時間]\n");
  for (int sw = 0; sw < 2; ++sw)
    for (int d = 0; d < kOilDesigns; ++d) {
      OilRig r(sw == 1);
      r.design(d);
      int still = 0, at = -1;
      for (int k = 0; k < 10800 && at < 0; ++k) {
        r.sim.step();
        if (r.sim.activity() < 0.012f) { if (++still >= 240) at = k; }
        else still = 0;
      }
      if (d == 8) {
        CHECK(at < 0, "%s ラバランプが止まった（%d 小刻み）", devName(sw), at);
        continue;
      }
      printf("  %-9s %d %s: %d 秒\n", devName(sw), d, oilDesign(d).name, at / 60);
      CHECK(at >= 1200 && r.progress() > 0.5f, "%s %d（%s）: 落ちきる前に止まった・落ちきらない（%d 小刻み・進み具合 %.2f）", devName(sw), d,
            oilDesign(d).name, at, r.progress());
    }
}

// 目的: 水車が回ること・シーソーが傾いて戻ること・らせんの坂をしずくがすべること・ラバランプのかたまりが上り下りすること。
// 根拠: 動くものは「粒を押し返した分の反作用」で回る。抵抗や重さの値しだいで、止まったまま（飾り）になったり、
//       回りすぎたりする。見た目の主役なので、動いていることを数で確かめる。
static void testMovers() {
  printf("[動くものが動く]\n");
  for (int sw = 0; sw < 2; ++sw) {
    {  // 水車
      OilRig r(sw == 1);
      r.design(1);
      // 角度は ±π で折り返すので、1 小刻みごとの回った分を足していく
      std::vector<float> last, total(r.sim.moverCount(), 0.0f);
      for (int m = 0; m < r.sim.moverCount(); ++m) last.push_back(r.sim.mover(m).ang);
      for (int k = 0; k < 1800; ++k) {
        r.sim.step();
        for (int m = 0; m < r.sim.moverCount(); ++m) {
          float da = r.sim.mover(m).ang - last[m];
          if (da > 3.14159f) da -= 6.28318f;
          if (da < -3.14159f) da += 6.28318f;
          total[m] += fabsf(da);
          last[m] = r.sim.mover(m).ang;
        }
      }
      int turned = 0;
      for (int m = 0; m < r.sim.moverCount(); ++m)
        if (total[m] > 3.0f) ++turned;   // 30 秒で半回りより多く
      CHECK(r.sim.moverCount() >= 3 && turned >= r.sim.moverCount() - 1, "%s: 水車 %d のうち、回ったのは %d", devName(sw), r.sim.moverCount(), turned);
      CHECK(r.ticks[0] >= 5, "%s: 水車のカタカタが少ない（%d 回）", devName(sw), r.ticks[0]);
    }
    {  // シーソー: 傾きが両方の向きへ行き来する
      OilRig r(sw == 1);
      r.design(9);
      float lo = 9, hi = -9;
      int tipped = 0;
      for (int k = 0; k < 3000; ++k) {
        r.sim.step();
        const float a = r.sim.mover(0).ang;
        if (a < lo) lo = a;
        if (a > hi) hi = a;
      }
      for (int m = 0; m < r.sim.moverCount(); ++m)
        if (r.ticks[1] > 0) ++tipped;
      CHECK(hi - lo > 0.25f, "%s: シーソーが傾かない（角度の幅 %.2f）", devName(sw), hi - lo);
      CHECK(r.ticks[1] >= 1, "%s: シーソーのカコンが鳴らない", devName(sw));
      (void)tipped;
    }
    {  // らせん
      OilRig r(sw == 1);
      r.design(0);
      int most = 0;
      for (int k = 0; k < 1500; ++k) {
        r.sim.step();
        if (r.sim.railCount() > most) most = r.sim.railCount();
      }
      CHECK(most >= 8, "%s: らせんの上のしずくが少ない（最大 %d）", devName(sw), most);
    }
    {  // ラバランプ: 上の方にも下の方にも行く
      OilRig r(sw == 1);
      r.design(8);
      int up = 0, down = 0;
      for (int k = 0; k < 4000; ++k) {
        r.sim.step();
        if (k % 20) continue;
        int u = 0, dn = 0;
        for (int i = 0; i < r.sim.count(); ++i) {
          if (r.sim.ys()[i] < -0.4f * r.sim.halfH()) ++u;
          if (r.sim.ys()[i] > 0.4f * r.sim.halfH()) ++dn;
        }
        if (u > 20) ++up;
        if (dn > 20) ++down;
      }
      CHECK(up > 20 && down > 20, "%s: ラバランプが上り下りしない（上にいた回数 %d・下 %d）", devName(sw), up, down);
    }
  }
}

// 目的: 「変わった升だけ描き直す」絵が、毎フレーム全部を描き直した絵と、1 画素も違わないこと（10 種・2 機種）。
// 根拠: しずくの升・前のフレームの升・水車の四角だけを塗り直している。塗り残すと、しずくの跡や水車の羽根の跡が残る。
//       水の画面（WaterView）でも同じ試験で塗り残しを見つけた。上から重ねるもの（札）の分は App の試験で見る。
static void testPartialEqualsFull() {
  printf("[オイル: 部分の描き直し = 全面の描き直し]\n");
  for (int sw = 0; sw < 2; ++sw)
    for (int d = 0; d < kOilDesigns; ++d) {
      OilRig a(sw == 1), b(sw == 1);
      a.design(d);
      b.design(d);
      long diff = 0;
      int firstBad = -1;
      for (int i = 0; i < 240; ++i) {
        for (OilRig* r : {&a, &b}) {
          if (i == 120) r->sim.setGravity(0, -1);
          if (i == 60) r->sim.poke(0, 0, 40, 1.5f);
          r->steps(i < 20 ? 30 : 2);   // はじめは早送りして、流れている所から
        }
        b.view.invalidate();
        a.draw();
        b.draw();
        const uint16_t* pa = a.gfx.pixels();
        const uint16_t* pb = b.gfx.pixels();
        long dd = 0;
        for (int k = 0; k < a.w * a.h; ++k) dd += pa[k] != pb[k];
        if (dd && firstBad < 0) firstBad = i;
        diff += dd;
      }
      CHECK(diff == 0, "%s %d（%s）: 全面の絵と違う画素がのべ %ld（最初はフレーム %d）", devName(sw), d, oilDesign(d).name, diff, firstBad);
    }
}

// 目的: 背景を数フレームに分けて作っても（上から幕が下りる切り替え）、でき上がりが 1 回で作った絵と同じこと。
// 根拠: 背景は 1 画面ぶん画素ごとに描くので、機器では 0.2〜0.6 秒かかる。1 フレームに少しずつ作る道を通す。
static void testBuildSlices() {
  printf("[オイル: 背景を分けて作る]\n");
  for (int sw = 0; sw < 2; ++sw) {
    OilRig a(sw == 1), b(sw == 1);
    a.design(3);
    a.draw();
    b.sim.setDesign(3, false);
    b.view.setDesign(&b.sim, 3);
    int frames = 0;
    while (b.view.building() && frames < 200) {
      b.view.buildRows(17);
      b.draw();
      ++frames;
    }
    b.draw();
    long dd = 0;
    for (int k = 0; k < a.w * a.h; ++k) dd += a.gfx.pixels()[k] != b.gfx.pixels()[k];
    CHECK(frames > 5 && dd == 0, "%s: 分けて作った絵が違う（%d フレーム・違う画素 %ld）", devName(sw), frames, dd);
  }
}

// 重さの計測（流れている途中の 600 フレーム。物理は 1 フレーム 2 小刻み）
static void bench() {
  printf("[オイルの重さ]（PC の値。機器はおよそ 50 倍。目安: 物理 120µs・描画 CoreS3 200µs / StopWatch 240µs 以下）\n");
  for (int sw = 0; sw < 2; ++sw)
    for (int d = 0; d < kOilDesigns; ++d) {
      OilRig r(sw == 1);
      r.design(d);
      r.steps(500);
      r.draw();
      double phys = 0, rend = 0;
      long calls = 0, pix = 0, runs = 0;
      const int frames = 600;
      for (int f = 0; f < frames; ++f) {
        double t0 = nowUs();
        r.sim.step();
        r.sim.step();
        double t1 = nowUs();
        r.sim.publish();
        const long c0 = r.gfx.statCalls, p0 = r.gfx.statPixels;
        double t2 = nowUs();
        r.view.render(r.gfx, &r.sim.frame());
        double t3 = nowUs();
        phys += t1 - t0;
        rend += t3 - t2;
        calls += r.gfx.statCalls - c0;
        pix += r.gfx.statPixels - p0;
        runs += r.view.lastRuns;
      }
      const double pu = phys / frames, ru = rend / frames;
      printf("  %-9s %d %-12s 粒 %3d  物理 %5.1fµs/フレーム（機器 約 %.1fms）  描画 %5.1fµs（約 %.1fms）  呼び出し %4ld 回（うち転送 %ld）・%6ld 画素\n",
             devName(sw), d, oilDesign(d).name, r.sim.count(), pu, pu * 0.05, ru, ru * 0.05, calls / frames, runs / frames, pix / frames);
      CHECK(pu < 240.0, "%s %d: 物理が重い（%.0fµs）", devName(sw), d, pu);
      CHECK(ru < 600.0, "%s %d: 描画が重い（%.0fµs）", devName(sw), d, ru);
    }
}

// 一覧に出す場面（流れている途中）の小刻みの数
static const int kShotSteps[kOilDesigns] = {1500, 1100, 2100, 1300, 700, 1300, 700, 1300, 2700, 1500};

static void previews() {
  for (int sw = 0; sw < 2; ++sw) {
    OilRig r(sw == 1);
    const int cols = 5, rows = 2, gap = 8, label = sw ? 34 : 26;
    const int W = cols * (r.w + gap) + gap, H = rows * (r.h + gap + label) + gap;
    std::vector<uint8_t> sheet((size_t)W * H * 3, 24);
    const std::string base = std::string("host/build/oil_sheet_") + (sw ? "stopwatch" : "cores3");
    FILE* tf = fopen((base + ".texts.tsv").c_str(), "w");
    for (int d = 0; d < kOilDesigns; ++d) {
      r.design(d);
      for (int k = 0; k < kShotSteps[d]; ++k) {
        r.sim.step();
        if (k % 2 == 0) r.draw();
      }
      r.draw();
      char path[160];
      snprintf(path, sizeof path, "host/build/oil_%s_%d.png", sw ? "stopwatch" : "cores3", d);
      r.save(path);
      std::vector<uint8_t> rgb;
      r.gfx.toRGB(rgb, r.round);
      const int ox = gap + (d % cols) * (r.w + gap), oy = gap + (d / cols) * (r.h + gap + label);
      for (int y = 0; y < r.h; ++y) memcpy(&sheet[((size_t)(oy + y) * W + ox) * 3], &rgb[(size_t)y * r.w * 3], (size_t)r.w * 3);
      if (tf) fprintf(tf, "%d\t%d\t%d\t%d\t1\t0\t0\t%d\t%d\t%d %s\n", ox + r.w / 2, oy + r.h + label / 2, sw ? 24 : 18, 0xFFFF, W - 1, H - 1, d + 1, oilDesign(d).name);
    }
    if (tf) fclose(tf);
    writePng((base + ".png").c_str(), W, H, sheet);
  }
  printf("オイルの一覧: host/build/oil_sheet_cores3.png, oil_sheet_stopwatch.png（文字入りは *.view.png）\n");
}

static int shot(int argc, char** argv) {
  const int d = atoi(argv[2]);
  const bool round = atoi(argv[3]) != 0;
  const int n = atoi(argv[4]);
  const int flipAt = argc > 5 ? atoi(argv[5]) : -1;
  OilRig r(round);
  r.design(d);
  for (int k = 0; k < n; ++k) {
    if (k == flipAt) r.sim.setGravity(0, -1);
    r.sim.step();
    if (k % 2 == 0) r.draw();   // 機器と同じように毎フレーム描く（部分の描き直しの道を通す）
  }
  r.draw();
  char path[160];
  snprintf(path, sizeof path, "host/build/dev/oil%d_%s_%05d.png", d, round ? "sw" : "cs", n);
  r.save(path);
  int up = 0, down = 0;
  for (int i = 0; i < r.sim.count(); ++i) {
    if (r.sim.ys()[i] > 60) ++down;
    if (r.sim.ys()[i] < -60) ++up;
  }
  printf("%s  粒 %d（上 %d・下 %d）動き %.3f らせん %d 音 %d/%d/%d  転送 %d 回・%d 画素\n", path, r.sim.count(), up, down, r.sim.activity(),
         r.sim.railCount(), r.drips, r.ticks[0], r.ticks[1], r.view.lastRuns, r.view.lastPixels);
  return 0;
}

int main(int argc, char** argv) {
  if (argc > 4 && !strcmp(argv[1], "--shot")) return shot(argc, argv);
  const bool png = argc > 1 && !strcmp(argv[1], "--png");
  testContained();
  testFlip();
  testSettles();
  testMovers();
  testPartialEqualsFull();
  testBuildSlices();
  bench();
  if (png) previews();
  printf(g_fail ? "不合格 %d 件\n" : "合格\n", g_fail);
  return g_fail ? 1 : 0;
}
