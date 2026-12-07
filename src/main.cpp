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
#include "GfxM5.h"
#include "Synth.h"

#ifdef SB_LAUNCHER
#include "launcher_shim.h"
#endif

using namespace sb;

// ---- 機器の側 ------------------------------------------------------------------------------
class DevicePlatform : public Platform {
 public:
  uint32_t micros() override { return (uint32_t)::micros(); }
  uint32_t random32() override { return esp_random(); }
  // 物理のタスク（core 0）からも呼ばれるので、ここでは頼みを置くだけ。I2C の書き込みは画面のタスクの tick() で行う
  void vibrate(int ms) override {
    if (!board::kHasVibration) return;
    vibReqMs_ = ms;
  }
  void tick() {
    if (vibReqMs_) {
      M5.Power.setVibration(160);
      vibOffAt_ = millis() + vibReqMs_;
      vibReqMs_ = 0;
    }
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
    // 面が 3 つ以上（2026-12-06 から CoreS3 は コンパニオン・SplashBox・ChaosWatch）なので、行き先の名前を出す
    const esp_partition_t* o = otherApp();
    if (!o) return nullptr;
    esp_app_desc_t d;
    if (esp_ota_get_partition_description(o, &d) != ESP_OK || !d.project_name[0]) return "ほかのアプリへ";
    snprintf(backBuf_, sizeof(backBuf_), "%.24s へ", d.project_name);
    return backBuf_;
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
  // CoreS3: 次の面（esp_ota_get_next_update_partition。面が 3 つなら app1 → ota_2 → ota_0 の順）に起動できるアプリがあれば、そこへ移れる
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
  volatile int vibReqMs_ = 0;
  char backBuf_[40] = {0};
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
static float g_ax = 0, g_ay = 0, g_az = 0;  // 傾きの軸を確かめる用（[stat] に出す）

// ---- 物理のタスク（core 0）--------------------------------------------------------------
// 画面のタスクが「今回の小刻みの数」を決めて起こし、物理はその間に描画・転送と並んで進む。
// 世界を変える操作（おもちゃ・水を足す・片付け）は、物理が止まっている間（g_physDone を取った後）に画面のタスクでだけ行う。
static TaskHandle_t g_physTask = nullptr;
static SemaphoreHandle_t g_physDone = nullptr;
static volatile int g_physSteps = 0;

static void physicsTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    g_app.runPhysics(g_physSteps);
    xSemaphoreGive(g_physDone);
  }
}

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
  // StopWatch の IMU は画面に対して 90 度ずれて付いている（実測 2026-12-07: 12 時を上で x=-0.92、3 時を上で y=+0.92）。
  // CoreS3 と同じ「x=画面の右・y=画面の上・z=手前」にそろえる（M5BootLoader docs/app-guide.md 2 章）
  M5.Imu.setAxisOrder(m5::IMU_Class::axis_y_pos, m5::IMU_Class::axis_x_neg, m5::IMU_Class::axis_z_pos);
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

  // 物理を別のコアへ（音のタスク 19・スピーカー 20 より低い 5。音が途切れないことを優先）
  g_physDone = xSemaphoreCreateBinary();
  if (g_app.world().enableView() && g_physDone &&
      xTaskCreatePinnedToCore(physicsTask, "sb_phys", 6144, nullptr, 5, &g_physTask, 0) == pdPASS) {
    g_app.setAsyncPhysics(true);
    xSemaphoreGive(g_physDone);
    Serial.println("[boot] 物理は core 0 のタスクで描画と並べて回す");
  } else {
    Serial.println("[boot] 物理のタスクを作れない。画面のタスクで回す");
  }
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

  // ---- 物理の前の回が終わるのを待つ（ここから下で世界を変えてよい）----
  const uint32_t tw = micros();
  if (g_physTask) xSemaphoreTake(g_physDone, portMAX_DELAY);
  const uint32_t physWaitUs = micros() - tw;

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
    if (M5.Imu.getAccel(&ax, &ay, &az)) {
      g_app.setAccel(ax, ay, az);
      g_ax = ax; g_ay = ay; g_az = az;
    }
  }

  // ---- 進める（物理は別タスクなら小刻みの数を決めるだけ）----
  const uint32_t t0 = micros();
  g_app.update(now, g_frameMs);
  const uint32_t t1 = micros();
  if (g_physTask) {
    g_app.world().publish();  // 描画はこの写しを読む
    g_physSteps = g_app.pendingSubsteps();
    xTaskNotifyGive(g_physTask);
  }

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
    Serial.printf("[stat] %.1f fps, 水 %d/%d, 物理 %.1f ms (物理待ち %u us, update %u us), 転送待ち %u us, 描く %u us, 範囲 %dx%d, 音 最大 %u us, heap %u, 加速度 %+.2f %+.2f %+.2f\n",
                  g_app.fps(), g_app.world().count(), g_app.world().limit(), g_app.physicsMs(), (unsigned)physWaitUs, (unsigned)(t1 - t0),
                  (unsigned)(t2 - t1), (unsigned)(t3 - t2), d.empty() ? 0 : d.x1 - d.x0 + 1, d.empty() ? 0 : d.y1 - d.y0 + 1,
                  (unsigned)g_audio.maxRenderUs(), (unsigned)ESP.getFreeHeap(), g_ax, g_ay, g_az);
  }
}
