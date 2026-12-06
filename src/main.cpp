// SplashBox - 機器の入口（M5Unified）。遊びの中身は lib/splashcore（App）にあり、ここは機器との橋渡しだけ。
//
// タスク:
//   core 1  loopTask : 入力 → App::update（物理）→ App::render → 画面へ送る
//   core 0  sb_audio : Synth::render → M5.Speaker.playRaw（AudioOut）
//
// 画面の送り方:
//   StopWatch: M5.Display は PSRAM のフレームバッファ（Panel_AMOLED_Framebuffer、autoDisplay）。そこへ直接描き、
//              外側の endWrite() で「書いた範囲」だけがパネルへ送られる（ChaosWatch の実測: 写しをやめて 27ms 減）。
//   CoreS3   : 内部 RAM の画面の写し（320x240x2 = 150KB）へ描き、描き直した行だけ DMA で送る。
//              送っている間に次のフレームの物理を計算する（写しへは描かない）。
#include <Arduino.h>
#include <M5Unified.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_random.h>

#include "App.h"
#include "AudioOut.h"
#include "Board.h"
#include "Synth.h"

#ifdef SB_LAUNCHER
#include "launcher_shim.h"
#endif

using namespace sb;

// ---- 描画の口（M5GFX） ----------------------------------------------------------------------
class GfxM5 : public Gfx {
 public:
  void bind(lgfx::LovyanGFX* d, int ox, int oy, int w, int h) { d_ = d; ox_ = ox; oy_ = oy; w_ = w; h_ = h; }
  int width() const override { return w_; }
  int height() const override { return h_; }
  void fillRect(int x, int y, int w, int h, uint16_t c) override { d_->fillRect(x + ox_, y + oy_, w, h, c); }
  void drawCircle(int x, int y, int r, uint16_t c) override { d_->drawCircle(x + ox_, y + oy_, r, c); }
  void fillCircle(int x, int y, int r, uint16_t c) override { d_->fillCircle(x + ox_, y + oy_, r, c); }
  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) override {
    d_->fillTriangle(x0 + ox_, y0 + oy_, x1 + ox_, y1 + oy_, x2 + ox_, y2 + oy_, c);
  }
  void fillArc(int x, int y, int r0, int r1, float a0, float a1, uint16_t c) override {
    d_->fillArc(x + ox_, y + oy_, r0, r1, a0, a1, c);
  }
  void drawLine(int x0, int y0, int x1, int y1, uint16_t c) override { d_->drawLine(x0 + ox_, y0 + oy_, x1 + ox_, y1 + oy_, c); }
  void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) override { d_->fillRoundRect(x + ox_, y + oy_, w, h, r, c); }
  void drawText(int x, int y, const char* s, int px, uint16_t c, Align a) override {
    // 近い大きさの日本語フォント（M5GFX 同梱の IPA ゴシック由来）
    const lgfx::IFont* f = &fonts::lgfxJapanGothic_16;
    if (px <= 13) f = &fonts::lgfxJapanGothic_12;
    else if (px <= 17) f = &fonts::lgfxJapanGothic_16;
    else if (px <= 22) f = &fonts::lgfxJapanGothic_20;
    else if (px <= 26) f = &fonts::lgfxJapanGothic_24;
    else if (px <= 30) f = &fonts::lgfxJapanGothic_28;
    else f = &fonts::lgfxJapanGothic_32;
    d_->setFont(f);
    d_->setTextColor(c);
    d_->setTextDatum(a == Align::Left ? middle_left : (a == Align::Right ? middle_right : middle_center));
    d_->drawString(s, x + ox_, y + oy_);
  }
  void setClip(int x, int y, int w, int h) override { d_->setClipRect(x + ox_, y + oy_, w, h); }
  void clearClip() override { d_->clearClipRect(); }

 private:
  lgfx::LovyanGFX* d_ = nullptr;
  int ox_ = 0, oy_ = 0, w_ = 0, h_ = 0;
};

// ---- 機器の側 ------------------------------------------------------------------------------
class DevicePlatform : public Platform {
 public:
  uint32_t micros() override { return (uint32_t)::micros(); }
  uint32_t random32() override { return esp_random(); }
  void vibrate(int ms) override {
    if (!board::kHasVibration) return;
    M5.Power.setVibration(160);
    vibOffAt_ = millis() + ms;
  }
  void tick() {
    if (vibOffAt_ && (int32_t)(millis() - vibOffAt_) >= 0) {
      M5.Power.setVibration(0);
      vibOffAt_ = 0;
    }
  }
  void setBrightness(int level) override {
    static const uint8_t kLevels[6] = {0, 40, 80, 130, 190, 255};
    M5.Display.setBrightness(kLevels[level < 1 ? 1 : (level > 5 ? 5 : level)]);
  }
  bool loadSettings(void* data, int n) override {
    Preferences p;
    if (!p.begin("splashbox", true)) return false;
    size_t got = p.getBytes("set", data, n);
    p.end();
    return (int)got == n;
  }
  void saveSettings(const void* data, int n) override {
    Preferences p;
    if (!p.begin("splashbox", false)) return;
    p.putBytes("set", data, n);
    p.end();
  }
  const char* backLabel() override {
#ifdef SB_LAUNCHER
    return "ランチャーへ戻る";
#else
    return otherApp() ? "もとのアプリへ" : nullptr;
#endif
  }
  void goBack() override {
    M5.Speaker.stop();
#ifdef SB_LAUNCHER
    launcher::back();
#else
    const esp_partition_t* o = otherApp();
    if (o && esp_ota_set_boot_partition(o) == ESP_OK) esp_restart();
#endif
  }

 private:
#ifndef SB_LAUNCHER
  // CoreS3: もう 1 つの面（出荷時の区画表の app0/app1）に起動できるアプリがあれば、そこへ戻れる
  static const esp_partition_t* otherApp() {
    const esp_partition_t* run = esp_ota_get_running_partition();
    const esp_partition_t* o = esp_ota_get_next_update_partition(nullptr);
    if (!run || !o || o == run) return nullptr;
    esp_app_desc_t desc;
    if (esp_ota_get_partition_description(o, &desc) != ESP_OK) return nullptr;
    return o;
  }
#endif
  uint32_t vibOffAt_ = 0;
};

static Synth g_synth;
static AudioOut g_audio;
static App g_app;
static DevicePlatform g_pf;
static GfxM5 g_gfx;
static M5Canvas g_canvas(&M5.Display);  // CoreS3 だけ使う
static int g_ox = 0, g_oy = 0;
static bool g_dmaBusy = false;
static uint32_t g_lastFrame = 0, g_nextLog = 0;
static float g_frameMs = 33;

static void beginDisplay() {
  M5.Display.fillScreen(TFT_BLACK);
  g_ox = (M5.Display.width() - board::kW) / 2;
  g_oy = (M5.Display.height() - board::kH) / 2;
  if (g_ox < 0) g_ox = 0;
  if (g_oy < 0) g_oy = 0;
  if (board::kDrawDirect) {
    g_gfx.bind(&M5.Display, g_ox, g_oy, board::kW, board::kH);
    return;
  }
  g_canvas.setColorDepth(16);
  g_canvas.setPsram(false);  // 内部 RAM（DMA で送れる・描くのも速い）
  if (!g_canvas.createSprite(board::kW, board::kH)) {
    Serial.println("[disp] 内部 RAM に画面の写しを作れない。PSRAM に作る");
    g_canvas.setPsram(true);
    g_canvas.createSprite(board::kW, board::kH);
  }
  g_gfx.bind(&g_canvas, 0, 0, board::kW, board::kH);
}

// 描き直した範囲を画面へ
static void present(const Rect& r) {
  if (r.empty()) return;
  if (board::kDrawDirect) return;  // StopWatch: render を startWrite/endWrite で囲んだので、endWrite で送られている
  // CoreS3: 描き直した行（横は全部）を DMA で送る。行が続いているので写しの中でも連続
  const int y0 = r.y0, h = r.y1 - r.y0 + 1;
  auto* buf = (uint16_t*)g_canvas.getBuffer();
  M5.Display.startWrite();
  M5.Display.pushImageDMA(g_ox, g_oy + y0, board::kW, h, (lgfx::swap565_t*)(buf + (size_t)y0 * board::kW));
  g_dmaBusy = true;
}

static void waitPresent() {
  if (!g_dmaBusy) return;
  M5.Display.waitDMA();
  M5.Display.endWrite();
  g_dmaBusy = false;
}

void setup() {
#ifdef SB_LAUNCHER
  launcher::begin("splashbox", SB_VERSION);  // 1 回きりの起動: 以後のリセットはランチャーへ戻る
#endif
  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;
  cfg.clear_display = true;
  cfg.internal_imu = true;
  cfg.internal_spk = true;
  cfg.internal_mic = false;
  cfg.pmic_button = true;
  M5.begin(cfg);
#if defined(SB_BOARD_STOPWATCH)
  M5.Power.M5pm1.setLedEnLevel(false);  // 電源の横の緑のライトを消す（コンパニオン・ChaosWatch と同じ）
#endif
  Serial.printf("\n%s %s (%s)\n", board::kName, SB_VERSION, board::kRound ? "StopWatch" : "CoreS3");
  Serial.printf("[boot] heap %u, psram %u, imu %s, touch %s\n", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram(),
                M5.Imu.isEnabled() ? "ok" : "なし", M5.Touch.isEnabled() ? "ok" : "なし");

  beginDisplay();
  g_synth.init(board::kSampleRate);

  Layout lay;
  lay.w = board::kW;
  lay.h = board::kH;
  lay.round = board::kRound;
  lay.scale = board::kScale;
  lay.fluidScale = board::kFluidScale;
  lay.capacity = board::kCapacity;
  lay.autoStart = board::kAutoStart;
  lay.hasKeys = board::kHasKeys;
  lay.hasVibration = board::kHasVibration;
  lay.targetFrameMs = board::kTargetFrameMs;
  g_app.init(lay, &g_pf, &g_synth);
  Serial.printf("[boot] 水の粒の領域 %d、はじめ %d 粒、heap %u\n", board::kCapacity, g_app.world().count(),
                (unsigned)ESP.getFreeHeap());

  g_audio.begin(&g_synth, board::kSampleRate, board::kAudioBlock);
  g_lastFrame = millis();
  g_nextLog = g_lastFrame + 5000;
}

void loop() {
#ifdef SB_LAUNCHER
  static bool confirmed = false;
  if (!confirmed && millis() > 30000) {
    confirmed = true;
    launcher::confirm();  // 30 秒動いた＝正常に起動できたとランチャーへ知らせる
  }
#endif
  // 30fps を上限にし、少なくとも 1 tick は譲る
  uint32_t now = millis();
  const uint32_t since = now - g_lastFrame;
  if (since < 28) vTaskDelay(pdMS_TO_TICKS(28 - since));
  else vTaskDelay(1);
  now = millis();
  g_frameMs = (float)(now - g_lastFrame);
  g_lastFrame = now;

  // ---- 入力 ----
  M5.update();
  g_pf.tick();
  if (board::kHasKeys) g_app.setKeys(M5.BtnA.isPressed(), M5.BtnB.isPressed());
#if defined(SB_BOARD_CORES3)
  if (M5.BtnPWR.wasClicked()) g_app.powerClick();
#endif
  {
    const int n = M5.Touch.getCount();
    int x[2] = {0, 0}, y[2] = {0, 0};
    for (int i = 0; i < n && i < 2; ++i) {
      const auto& d = M5.Touch.getDetail(i);
      x[i] = d.x - g_ox;
      y[i] = d.y - g_oy;
    }
    g_app.setTouch(n > 2 ? 2 : n, x[0], y[0], x[1], y[1]);
  }
  if (M5.Imu.isEnabled()) {
    float ax, ay, az;
    if (M5.Imu.getAccel(&ax, &ay, &az)) g_app.setAccel(ax, ay, az);
  }

  // ---- 物理（CoreS3 は前のフレームの DMA と並べて動く）----
  const uint32_t t0 = micros();
  g_app.update(now, g_frameMs);
  const uint32_t t1 = micros();

  // ---- 描く・送る ----
  waitPresent();
  const uint32_t t2 = micros();
  if (board::kDrawDirect) M5.Display.startWrite();
  g_app.render(g_gfx);
  if (board::kDrawDirect) M5.Display.endWrite();  // 書いた範囲だけパネルへ（同期）
  const uint32_t t3 = micros();
  present(g_app.dirty());

  if ((int32_t)(now - g_nextLog) >= 0) {
    g_nextLog = now + 5000;
    const Rect& d = g_app.dirty();
    Serial.printf("[stat] %.1f fps, 水 %d/%d, 物理 %.1f ms (update %u us), 待ち %u us, 描く %u us, 範囲 %dx%d, 音 最大 %u us, heap %u\n",
                  g_app.fps(), g_app.world().count(), g_app.world().limit(), g_app.physicsMs(), (unsigned)(t1 - t0),
                  (unsigned)(t2 - t1), (unsigned)(t3 - t2), d.empty() ? 0 : d.x1 - d.x0 + 1, d.empty() ? 0 : d.y1 - d.y0 + 1,
                  (unsigned)g_audio.maxRenderUs(), (unsigned)ESP.getFreeHeap());
  }
}
