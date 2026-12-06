// SplashBox - 遊びの本体（操作・設定・負荷の自動調整・描画）。機器に依存しない。
//
// 操作（論理ボタン）:
//   StopWatch: A（黄）= おもちゃ（長押しで降らせ続ける）、B（青）= 片付け（長押しで水も最初から）、A+B = 設定
//   CoreS3   : 画面の下の帯を 3 つに分ける。左 A = おもちゃ、中 B = 水（長押しで注ぎ続ける）、右 C = 片付け
//              （長押しで最初から）、左と右を同時 = 設定。電源キーの 1 回押しも設定
//   画面（両方）: 軽く触る = その場所におもちゃ、触ったまま = 指から水、なぞる = かき混ぜる
//   設定の中: A/上 = 前、C/下（StopWatch は A）= 次、B/中 = 変える、同時押し = 閉じる。画面の上・中・下を触っても同じ
#pragma once
#include <stdint.h>
#include "Gfx.h"
#include "Synth.h"
#include "World.h"

namespace sb {

struct Layout {
  int w = 320, h = 240;
  bool round = false;
  float scale = 1.0f, fluidScale = 1.0f;
  int capacity = 1400;          // 粒子の領域
  int autoStart = 650;          // 自動の上限の最初の値
  bool hasKeys = false;         // 物理キー（StopWatch）。無ければ画面の下の帯をボタンにする
  bool hasVibration = false;
  uint32_t targetFrameMs = 33;
};

// 機器の側が用意するもの
class Platform {
 public:
  virtual ~Platform() {}
  virtual uint32_t micros() = 0;
  virtual uint32_t random32() = 0;
  virtual void vibrate(int ms) { (void)ms; }
  virtual void setBrightness(int level15) { (void)level15; }
  virtual bool loadSettings(void* data, int n) { (void)data; (void)n; return false; }
  virtual void saveSettings(const void* data, int n) { (void)data; (void)n; }
  virtual const char* backLabel() { return nullptr; }  // 設定の「〜へ戻る」の文字（null なら項目を出さない）
  virtual void goBack() {}
};

struct Settings {
  uint8_t version = 2;
  uint8_t volume = 6;          // 0..10
  uint8_t waterSound = 1;
  uint8_t limitMode = 0;       // 0 自動, 1 少, 2 中, 3 多, 4 最大
  uint8_t waterAmount = 1;     // 0 少, 1 中, 2 多（最初・やり直しの水の量）
  uint8_t toyMax = 1;          // 0..3 → 12, 24, 36, 48
  uint8_t gravity = 1;         // 0..3 → 0.5, 1, 1.5, 2
  uint8_t vibration = 1;
  uint8_t brightness = 3;      // 1..5
  uint8_t showStats = 0;
  uint8_t showNames = 1;
  uint8_t spawnOrder = 0;      // 0 ランダム, 1 順番（図鑑）
  uint8_t tiltRot = 0;         // 0..3（90 度ずつ）
  uint8_t tiltFlip = 0;
  uint8_t nextKind = 0;        // 順番のときの次
  uint8_t pad = 0;
};

class App {
 public:
  void init(const Layout& lay, Platform* pf, Synth* synth);

  // ---- 入力（毎フレーム、update の前に） ----
  void setKeys(bool a, bool b);                              // StopWatch の物理キー（押している間 true）
  void setTouch(int n, int x0, int y0, int x1, int y1);      // 触っている点（0〜2 点、画面の座標）
  void powerClick();                                          // CoreS3 の電源キーの 1 回押し
  void setAccel(float ax, float ay, float az);               // 加速度センサ（g、機器の軸）

  // ---- 進める・描く ----
  void update(uint32_t nowMs, float lastFrameMs);
  // 物理を別のタスク（別のコア）で回すとき: update() は小刻みの数を決めるだけになり、
  // 呼ぶ側が world().publish() のあと、別のタスクで runPhysics() を呼ぶ。描画は publish した写しを読む
  void setAsyncPhysics(bool on) { async_ = on; }
  int pendingSubsteps() const { return pending_; }
  void runPhysics(int n);
  void render(Gfx& g);
  const Rect& dirty() const { return dirty_; }               // 直前の render で描き直した範囲

  // ---- 試験・計測 ----
  World& world() { return world_; }
  const Settings& settings() const { return set_; }
  bool menuOpen() const { return mode_ != Mode::Play; }
  float fps() const { return fps_; }
  float physicsMs() const { return physMs_; }
  void requestFullRedraw() { fullRedraw_ = true; }

 private:
  enum class Mode : uint8_t { Play, Menu, CalibDown, CalibRight };
  enum Btn { BA = 0, BB = 1, BC = 2, BN = 3 };
  struct Button {
    bool down = false, consumed = false, longFired = false;
    uint32_t t0 = 0, lastRepeat = 0;
  };
  struct Fx { bool on = false; float x = 0, y = 0, t = 0; uint16_t c = 0; uint8_t kind = 0; };

  // 入力の処理
  void handleButtons(uint32_t now);
  void onPress(int b, uint32_t now);
  void onTap(int b);
  void onLong(int b);
  void onRepeat(int b, uint32_t now);
  void handleTouch(uint32_t now);
  void tapField(int x, int y);

  // 遊び
  void spawn(bool atPoint, float x, float y);
  void clearToys();
  void resetAll();
  int nextKind();
  void governor(uint32_t now, float frameMs);
  int manualLimit() const;
  void applySettings();
  void toast(const char* s, uint32_t ms);

  // 設定
  enum Item : uint8_t {
    ItVolume, ItWaterSound, ItLimit, ItWaterAmount, ItToyMax, ItGravity, ItVibration, ItBrightness,
    ItSpawnOrder, ItShowNames, ItShowStats, ItCalib, ItTiltRot, ItTiltFlip, ItReset, ItBack, ItClose, ItCount
  };
  void openMenu();
  void closeMenu();
  void menuMove(int d);
  void menuChange(int d);
  void itemText(Item it, char* label, int ln, char* value, int vn) const;
  void calibCapture();

  // 描画
  void drawWorld(Gfx& g, Rect& box);
  void drawToy(Gfx& g, const Toy& t, Rect& box);
  void drawHud(Gfx& g, Rect& box);
  void drawMenu(Gfx& g);
  void drawCalib(Gfx& g);
  void drawButtonsHint(Gfx& g, Rect& box);

  // 重力（機器の軸 → 画面）
  void mapTilt(float ax, float ay, float& gx, float& gy) const;

  Layout lay_;
  Platform* pf_ = nullptr;
  Synth* synth_ = nullptr;
  World world_;
  Settings set_;
  Mode mode_ = Mode::Play;
  bool fullRedraw_ = true;
  Rect dirty_, prevBox_;

  Button btn_[BN];
  bool rawKey_[BN] = {false, false, false};
  bool comboFired_ = false;

  // 触る
  int touchN_ = 0, tx_ = 0, ty_ = 0;
  bool tDown_ = false, tField_ = false, tStir_ = false, tPour_ = false;
  int tx0_ = 0, ty0_ = 0, tLastX_ = 0, tLastY_ = 0;
  uint32_t tStart_ = 0;
  bool zoneDown_[BN] = {false, false, false};

  // 傾き
  float ax_ = 0, ay_ = 0, az_ = -1;
  float gx_ = 0, gy_ = 1;
  float calA_[2] = {0, 0};

  // 時間・負荷
  uint32_t now_ = 0, lastUpdate_ = 0;
  float subAcc_ = 0;
  float fps_ = 0, frameEma_ = 33, physMs_ = 0;
  bool async_ = false;
  int pending_ = 0;
  uint32_t govNext_ = 0;
  int autoLimit_ = 650;
  bool full_ = false;            // 上限に達して水を足せない
  uint32_t fullUntil_ = 0;

  // 表示
  char toast_[48] = {0};
  uint32_t toastUntil_ = 0;
  uint32_t hintUntil_ = 0;       // CoreS3 の帯の文字を出す期限
  Fx fx_[12];
  uint32_t lastVib_ = 0;
  int lastHitKind_ = -1;

  // 設定の画面
  int menuSel_ = 0;
  Item items_[ItCount];
  int itemCount_ = 0;
  bool settingsDirty_ = false;
  int resetArm_ = 0;

  friend void appToyHit(void*, int, float);
  friend void appSplash(void*, float);
  friend void appBubble(void*, float);
};

}  // namespace sb
