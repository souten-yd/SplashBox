#include "App.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Catalog.h"
#include "ToyArt.h"

namespace sb {

namespace {
constexpr uint32_t kLongMs = 600;        // 長押し
constexpr uint32_t kTapMs = 250;         // 触ってすぐ離す＝おもちゃ、これより長い＝水
constexpr uint32_t kRainMs = 140;        // 長押しでおもちゃを降らせる間隔
constexpr uint32_t kPourMs = 50;         // 長押しで水を注ぐ間隔
constexpr int kMinAutoLimit = 260;       // 自動でもこれより減らさない（水に見えなくなる）
constexpr int kZoneH = 38;               // CoreS3 の下の帯の高さ
// オイル: 粒の速さの平均 [単位/小刻み] がこれより小さいのが 4 秒続けば「落ちきった」。
//   流れている間は 0.03〜0.3、落ちきると 0.000〜0.008（丸い器は底が丸いので、たまりが少し動き続ける）
constexpr float kOilStill = 0.012f;

const uint16_t kBg = rgb565(8, 12, 28);
const uint16_t kRim = rgb565(28, 40, 72);
const uint16_t kWater[6] = {rgb565(22, 74, 196), rgb565(32, 108, 226), rgb565(52, 146, 244),
                            rgb565(92, 188, 255), rgb565(164, 226, 255), rgb565(236, 250, 255)};
const uint16_t kText = rgb565(236, 240, 248);
const uint16_t kDim = rgb565(120, 132, 160);
const uint16_t kAccent = rgb565(90, 190, 255);

const int kToyMax[4] = {12, 24, 36, 48};
const float kGravity[4] = {0.5f, 1.0f, 1.5f, 2.0f};
// 最初・やり直しの水の量（上限に対する割合）。12/06 利用者「水はちょっとずつ増やしたい。初めから上限っぽい」で下げた
const float kWaterAmount[3] = {0.20f, 0.32f, 0.45f};
const float kManual[5] = {0.0f, 0.30f, 0.50f, 0.75f, 1.0f};
const char* const kLimitName[5] = {"自動", "少", "中", "多", "最大"};
const char* const kAmountName[3] = {"少", "中", "多"};

int utf8Len(const char* s) {
  int n = 0, ascii = 0;
  for (; *s; ++s) {
    unsigned char c = (unsigned char)*s;
    if ((c & 0xC0) != 0x80) {
      ++n;
      if (c < 0x80) ++ascii;
    }
  }
  return n * 2 - ascii;  // 半角を 1、全角を 2 と数える
}
int textW(const char* s, int px) { return utf8Len(s) * px / 2 + 4; }

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
}  // namespace

// ---- 世界からの知らせ ----------------------------------------------------------------------
void appToyHit(void* ctx, int kind, float s) {
  App* a = (App*)ctx;
  // おもちゃの音は全体で 1 秒に約 8 回まで（12/06 利用者「オモチャの音がうるさい」）。
  // 弱い当たり（転がって触れ合う程度）は鳴らさない。強い当たりは数の枠を少し越えても鳴らす
  if (s < 0.12f) return;
  const uint32_t now = a->now_;
  a->hitTokens_ += (now - a->hitTokAt_) * (8.0f / 1000.0f);
  a->hitTokAt_ = now;
  if (a->hitTokens_ > 3.0f) a->hitTokens_ = 3.0f;
  if (a->hitTokens_ < 1.0f && s < 0.6f) return;
  a->hitTokens_ -= 1.0f;
  a->synth_->triggerToy(kind, s);
  const Material m = toyKind(kind).material;
  const bool heavy = m == Material::Metal || m == Material::Stone || m == Material::Bell || m == Material::Glass;
  if (a->lay_.hasVibration && a->set_.vibration && heavy && s > 0.5f && a->now_ - a->lastVib_ > 150) {
    a->pf_->vibrate(15 + (int)(25 * s));
    a->lastVib_ = a->now_;
  }
}
void appSplash(void* ctx, float s) {
  App* a = (App*)ctx;
  a->synth_->triggerSplash(s);
  if (a->lay_.hasVibration && a->set_.vibration && s > 0.6f && a->now_ - a->lastVib_ > 200) {
    a->pf_->vibrate(20);
    a->lastVib_ = a->now_;
  }
}
void appBubble(void* ctx, float s) {
  App* a = (App*)ctx;
  a->synth_->triggerBubble(s, (a->pf_->random32() & 1023) / 1023.0f);
}

// オイルタイマーの音（物理のタスクから呼ばれる。鳴らす回数は OilSim が絞っている）
void appOilDrip(void* ctx, float vol, float pitch) { ((App*)ctx)->synth_->triggerDrip(vol, pitch); }
void appOilTick(void* ctx, int kind, float vol) { ((App*)ctx)->synth_->triggerTick(kind, vol); }

// ---- はじめ --------------------------------------------------------------------------------
void App::init(const Layout& lay, Platform* pf, Synth* synth) {
  lay_ = lay;
  pf_ = pf;
  synth_ = synth;
  World::Config c;
  c.width = (float)lay.w;
  c.height = (float)lay.h;
  c.round = lay.round;
  c.scale = lay.scale;
  c.fluidScale = lay.fluidScale;
  c.capacity = lay.capacity;
  c.maxToys = 48;
  world_.init(c);
  WorldListener L;
  L.ctx = this;
  L.toyHit = appToyHit;
  L.splash = appSplash;
  L.bubble = appBubble;
  world_.setListener(L);
  water_.init(lay.w, lay.h, lay.round, world_.interactionRadius(), world_.particleRadius());
  for (int i = 0; i < kToyKinds; ++i) {
    toyImg_[i] = -1;
    knot_[i][0] = 0;
    knot_[i][1] = 80;
  }

  Settings loaded;
  if (pf_->loadSettings(&loaded, sizeof(loaded)) && loaded.version == set_.version) {
    set_ = loaded;
  } else if (pf_->loadSettings(&loaded, sizeof(loaded)) && loaded.version == 3) {
    // 版 3: 並びは同じ。StopWatch は本体が IMU の向きを補正するようになったので、手で合わせた傾きの向きを戻す
    const uint8_t ver = set_.version;
    set_ = loaded;
    set_.version = ver;
    if (lay.round) { set_.tiltRot = 0; set_.tiltFlip = 0; }
    settingsDirty_ = true;
  } else {
    // 版 2（0.2.x）の保存: 先頭の 15 バイトは同じ並び。足した項目（あそび・オイルの形）は既定のまま
    uint8_t old[kSettingsV2Bytes];
    if (pf_->loadSettings(old, sizeof(old)) && old[0] == 2) {
      const uint8_t ver = set_.version;
      memcpy((void*)&set_, old, kSettingsV2Bytes - 1);
      set_.version = ver;
      if (lay.round) { set_.tiltRot = 0; set_.tiltFlip = 0; }   // 版 3 と同じ（StopWatch は本体で補正）
      settingsDirty_ = true;
    }
  }
  set_.mode &= 1;
  if (set_.oilDesign >= kOilDesigns) set_.oilDesign = 0;
  if (!lay_.hasVibration) set_.vibration = 0;
  autoLimit_ = lay.autoStart;
  applySettings();
  world_.setGravity(0, 1);
  world_.fillWater((int)(world_.limit() * kWaterAmount[set_.waterAmount % 3]));
  hintUntil_ = 8000;
  fullRedraw_ = true;
  if (set_.mode == 1) applyMode();
}

int App::manualLimit() const {
  if (set_.limitMode == 0) return autoLimit_;
  return (int)(lay_.capacity * kManual[set_.limitMode % 5]);
}

void App::applySettings() {
  const float v = set_.volume / 10.0f;
  synth_->setVolume(v * sqrtf(v));  // 耳の感じ方に合わせて小さい側を細かく
  synth_->setWaterEnabled(set_.waterSound != 0);
  world_.setMaxToys(kToyMax[set_.toyMax & 3]);
  world_.setGravityStrength(kGravity[set_.gravity & 3]);
  world_.setLimit(manualLimit());
  if (oil_.ok()) oil_.setGravityStrength(kGravity[set_.gravity & 3]);
  pf_->setBrightness(set_.brightness);
}

void App::toast(const char* s, uint32_t ms) {
  snprintf(toast_, sizeof(toast_), "%s", s);
  toastKind_ = -1;
  toastStart_ = now_;
  toastUntil_ = now_ + ms;
}

// ---- 入力 ----------------------------------------------------------------------------------
void App::setKeys(bool a, bool b) {
  if (!lay_.hasKeys) return;
  rawKey_[BA] = a;
  rawKey_[BB] = b;
  rawKey_[BC] = false;
}

void App::setTouch(int n, int x0, int y0, int x1, int y1) {
  // 下の帯（CoreS3）と画面の操作に分ける
  int px[2] = {x0, x1}, py[2] = {y0, y1};
  bool zone[BN] = {false, false, false};
  touchN_ = 0;
  for (int i = 0; i < n && i < 2; ++i) {
    const bool inZone = !lay_.hasKeys && mode_ != Mode::CalibDown && mode_ != Mode::CalibRight && py[i] >= lay_.h - kZoneH;
    if (inZone && !(tDown_ && i == 0 && tField_)) {
      int z = px[i] * 3 / lay_.w;
      zone[z < 0 ? 0 : (z > 2 ? 2 : z)] = true;
    } else if (touchN_ == 0) {
      tx_ = px[i];
      ty_ = py[i];
      touchN_ = 1;
    }
  }
  if (!lay_.hasKeys)
    for (int b = 0; b < BN; ++b) rawKey_[b] = zone[b];
}

void App::powerClick() {
  if (mode_ == Mode::Play) openMenu();
  else closeMenu();
}

void App::setAccel(float ax, float ay, float az) {
  ax_ = ax;
  ay_ = ay;
  az_ = az;
}

void App::mapTilt(float ax, float ay, float& gx, float& gy) const {
  // 既定: 加速度センサの x が画面の右、y が画面の上を向く前提（静止時はセンサは重力と逆向きに 1g を読む）
  float x = -ax, y = ay;
  if (set_.tiltFlip) x = -x;
  for (int r = 0; r < (set_.tiltRot & 3); ++r) {  // 90 度ずつ回す
    float t = x;
    x = -y;
    y = t;
  }
  gx = x;
  gy = y;
}

void App::handleButtons(uint32_t now) {
  const int other = lay_.hasKeys ? BB : BC;  // 同時押しの相手（StopWatch: A+B、CoreS3: 左+右）
  for (int b = 0; b < BN; ++b) {
    Button& k = btn_[b];
    if (rawKey_[b] && !k.down) {
      k = Button();
      k.down = true;
      k.t0 = now;
      onPress(b, now);
    } else if (!rawKey_[b] && k.down) {
      k.down = false;
      if (!k.consumed && !k.longFired) onTap(b);
    }
  }
  // 同時押し
  if (btn_[BA].down && btn_[other].down) {
    if (!comboFired_) {
      comboFired_ = true;
      btn_[BA].consumed = btn_[other].consumed = true;
      if (mode_ == Mode::Play) openMenu();
      else closeMenu();
    }
  } else if (!btn_[BA].down && !btn_[other].down) {
    comboFired_ = false;
  }
  for (int b = 0; b < BN; ++b) {
    Button& k = btn_[b];
    if (!k.down || k.consumed) continue;
    // 同時押しの最初の一瞬では長押しにしない
    if (!k.longFired && now - k.t0 >= kLongMs) {
      k.longFired = true;
      k.lastRepeat = now;
      onLong(b);
    } else if (k.longFired) {
      onRepeat(b, now);
    }
  }
}

void App::onPress(int b, uint32_t now) {
  (void)now;
  if (!lay_.hasKeys) hintUntil_ = now_ + 4000;
  (void)b;
}

void App::onTap(int b) {
  if (mode_ == Mode::CalibDown || mode_ == Mode::CalibRight) {
    calibCapture();
    return;
  }
  if (mode_ == Mode::Menu) {
    if (lay_.hasKeys) {
      if (b == BA) menuMove(+1);
      else menuChange(+1);
    } else {
      if (b == BA) menuMove(-1);
      else if (b == BC) menuMove(+1);
      else menuChange(+1);
    }
    return;
  }
  if (oilOn()) {  // オイルタイマー: 形を替える・ひっくり返す
    if (b == BB) oilFlip(true);
    else if (lay_.hasKeys) oilNext(+1);
    else oilNext(b == BA ? -1 : +1);
    return;
  }
  // 遊び
  if (b == BA) spawn(false, 0, 0);
  else if (lay_.hasKeys ? b == BB : b == BC) clearToys();
  else if (b == BB) {  // CoreS3 の真ん中: 上から水をひとかたまり
    float cx = lay_.w * 0.5f, cy = lay_.h * 0.5f;
    float upx = -gx_, upy = -gy_;
    float l = sqrtf(upx * upx + upy * upy);
    if (l < 0.2f) { upx = 0; upy = -1; l = 1; }
    const float ext = (lay_.w < lay_.h ? lay_.w : lay_.h) * 0.38f;
    int added = world_.addWater(cx + upx / l * ext, cy + upy / l * ext, 25, world_.interactionRadius() * 1.3f);
    synth_->triggerSplash(0.5f);
    if (added == 0) toast("水がいっぱい", 1200);
  }
}

void App::onLong(int b) {
  if (mode_ == Mode::Menu) {
    if (lay_.hasKeys) {
      if (b == BA) menuMove(-1);
      else menuChange(-1);
    } else {
      if (b == BA) menuMove(-1);
      else if (b == BC) menuMove(+1);
      else menuChange(-1);
    }
    return;
  }
  if (mode_ != Mode::Play) return;
  if (oilOn()) {
    if (lay_.hasKeys && b == BA) oilNext(-1);   // StopWatch: A の長押し = 前の形
    return;
  }
  if (b == BA) spawn(false, 0, 0);                       // 降らせ始め
  else if (lay_.hasKeys ? b == BB : b == BC) resetAll();  // 最初から
  else if (b == BB) onTap(BB);                            // 注ぎ始め
}

void App::onRepeat(int b, uint32_t now) {
  Button& k = btn_[b];
  if (mode_ == Mode::Menu) {
    if (b != BB && now - k.lastRepeat >= 220) {  // 長押しで続けて動く
      k.lastRepeat = now;
      if (lay_.hasKeys) menuMove(-1);
      else menuMove(b == BA ? -1 : +1);
    }
    return;
  }
  if (mode_ != Mode::Play || oilOn()) return;
  if (b == BA && now - k.lastRepeat >= kRainMs) {
    k.lastRepeat = now;
    spawn(false, 0, 0);
  } else if (!lay_.hasKeys && b == BB && now - k.lastRepeat >= kPourMs) {
    k.lastRepeat = now;
    float cx = lay_.w * 0.5f, cy = lay_.h * 0.5f;
    float upx = -gx_, upy = -gy_;
    float l = sqrtf(upx * upx + upy * upy);
    if (l < 0.2f) { upx = 0; upy = -1; l = 1; }
    const float ext = (lay_.w < lay_.h ? lay_.w : lay_.h) * 0.40f;
    if (world_.addWater(cx + upx / l * ext, cy + upy / l * ext, 6, world_.interactionRadius() * 0.6f) == 0 &&
        now_ > fullUntil_) {
      toast("水がいっぱい", 1200);
      fullUntil_ = now_ + 1500;
    }
  }
}

void App::handleTouch(uint32_t now) {
  const bool present = touchN_ > 0;
  const float s = lay_.scale;
  if (present && !tDown_) {
    tDown_ = true;
    tField_ = true;
    tStart_ = now;
    tx0_ = tLastX_ = tx_;
    ty0_ = tLastY_ = ty_;
    tStir_ = tPour_ = false;
    return;
  }
  if (present && tDown_) {
    const int dx = tx_ - tx0_, dy = ty_ - ty0_;
    const float moved = sqrtf((float)(dx * dx + dy * dy));
    if (mode_ == Mode::Play && oilOn()) {
      // オイルタイマー: なぞるとかき回す（水は出ない）
      if (moved > 10 * s) tStir_ = true;
      if (tStir_) {
        const float iu = 1.0f / oilView_.unit();
        oil_.stir(oilView_.toUnitX(tx_), oilView_.toUnitY(ty_), clampf((tx_ - tLastX_) * iu * 0.3f, -2.0f, 2.0f),
                  clampf((ty_ - tLastY_) * iu * 0.3f, -2.0f, 2.0f), 26.0f);
        oilStill_ = 0;
      }
    } else if (mode_ == Mode::Play) {
      if (!tPour_ && moved > 10 * s) tStir_ = true;
      if (tStir_) {
        // 指の動き（1 フレーム）を勢いにする
        world_.stir((float)tx_, (float)ty_, (tx_ - tLastX_) * 0.5f, (ty_ - tLastY_) * 0.5f, 30 * s);
      } else if (now - tStart_ > kTapMs) {
        tPour_ = true;
        if (world_.addWater((float)tx_, (float)ty_, 3, world_.interactionRadius() * 0.5f) == 0 && now_ > fullUntil_) {
          toast("水がいっぱい", 1200);
          fullUntil_ = now_ + 1500;
        }
      }
    } else if (mode_ == Mode::Menu) {
      // 縦になぞって選ぶ（40px ごとに 1 つ）
      const int step = (int)(40 * s);
      if (abs(ty_ - ty0_) >= step) {
        menuMove(ty_ > ty0_ ? -1 : +1);
        ty0_ = ty_;
        tStir_ = true;  // なぞった＝離したときに押したことにしない
      }
    }
    tLastX_ = tx_;
    tLastY_ = ty_;
    return;
  }
  if (!present && tDown_) {
    tDown_ = false;
    const bool quick = now - tStart_ < kTapMs + 150;
    if (tStir_ || tPour_) return;
    if (mode_ == Mode::Play) {
      if (now - tStart_ < kTapMs) tapField(tLastX_, tLastY_);
    } else if (mode_ == Mode::Menu && quick) {
      if (tLastY_ < lay_.h * 0.33f) menuMove(-1);
      else if (tLastY_ > lay_.h * 0.67f) menuMove(+1);
      else menuChange(tLastX_ < lay_.w / 2 ? -1 : +1);   // 真ん中の段: 左半分で下げる・右半分で上げる
    } else if (mode_ == Mode::CalibDown || mode_ == Mode::CalibRight) {
      calibCapture();
    }
  }
}

void App::tapField(int x, int y) {
  if (oilOn()) {  // オイルタイマー: つつくと、しずくが指から逃げる
    oil_.poke(oilView_.toUnitX(x), oilView_.toUnitY(y), 34.0f, 1.3f);
    oilStill_ = 0;
    return;
  }
  spawn(true, (float)x, (float)y);
}

// ---- 遊び ----------------------------------------------------------------------------------
int App::nextKind() {
  if (set_.spawnOrder == 1) {
    int k = set_.nextKind % kToyKinds;
    set_.nextKind = (uint8_t)((k + 1) % kToyKinds);
    return k;
  }
  return (int)(pf_->random32() % kToyKinds);
}

void App::spawn(bool atPoint, float x, float y) {
  const int kind = nextKind();
  const float a = (pf_->random32() & 0xFFFF) / 65535.0f, b = (pf_->random32() & 0xFFFF) / 65535.0f;
  int slot = atPoint ? world_.spawnToyAt(kind, x, y, a) : world_.spawnToy(kind, a, b);
  if (slot < 0) return;
  synth_->triggerSpawn(kind);
  const Toy& t = world_.toys()[slot];
  addFx(1, t.x, t.y, toyKind(kind).color);
  if (set_.showNames) {
    toast(toyKind(kind).name, 1600);
    snprintf(toastNo_, sizeof(toastNo_), "No.%d", kind + 1);
    toastKind_ = kind;
  }
}

void App::clearToys() {
  const Toy* t = world_.toys();
  for (int i = 0; i < 64; ++i)
    if (t[i].alive) addFx(0, t[i].x, t[i].y, toyKind(t[i].kind).color);
  world_.clearToys();
  synth_->triggerClear();
  toast("おかたづけ", 900);
}

void App::resetAll() {
  world_.clearToys();
  world_.setGravity(gx_, gy_);
  world_.fillWater((int)(world_.limit() * kWaterAmount[set_.waterAmount % 3]));
  synth_->triggerSplash(1.0f);
  toast("さいしょから", 1000);
  fullRedraw_ = true;
}

void App::runPhysics(int n) {
  const uint32_t t0 = pf_->micros();
  if (physOil_) {
    for (int i = 0; i < n; ++i) oil_.step();
  } else {
    for (int i = 0; i < n; ++i) world_.substep();
  }
  const float ms = (pf_->micros() - t0) / 1000.0f;
  physMs_ += (ms - physMs_) * 0.1f;
  pending_ = 0;
}

void App::governor(uint32_t now, float frameMs) {
  if (frameMs > 0.5f && frameMs < 1000.0f) {
    frameEma_ += (frameMs - frameEma_) * 0.1f;
    fps_ += (1000.0f / frameMs - fps_) * 0.1f;
  }
  if (now < govNext_) return;
  govNext_ = now + 1000;
  if (set_.limitMode != 0 || mode_ != Mode::Play || oilOn()) return;   // オイルタイマーは粒の数が決まっている
  const float target = (float)lay_.targetFrameMs;
  // 物理を別のコアで回すときは、物理が 1 フレームの 85% を超えると追いつかなくなる（ゆっくりになる）ので、それも重さに数える
  const float eff = async_ ? (frameEma_ > physMs_ / 0.85f ? frameEma_ : physMs_ / 0.85f) : frameEma_;
  if (eff > target * 1.12f) {
    autoLimit_ = (int)(autoLimit_ * 0.92f);
    if (autoLimit_ < kMinAutoLimit) autoLimit_ = kMinAutoLimit;
  } else if (eff < target * 0.85f && world_.count() >= autoLimit_ * 0.9f) {
    autoLimit_ = (int)(autoLimit_ * 1.05f) + 5;
    if (autoLimit_ > lay_.capacity) autoLimit_ = lay_.capacity;
  }
  world_.setLimit(autoLimit_);
}

void App::update(uint32_t nowMs, float lastFrameMs) {
  uint32_t dt = lastUpdate_ ? nowMs - lastUpdate_ : 16;
  if (dt > 200) dt = 200;
  lastUpdate_ = nowMs;
  now_ = nowMs;
  handleButtons(nowMs);
  handleTouch(nowMs);
  governor(nowMs, lastFrameMs);

  for (auto& f : fx_)
    if (f.on && (f.t += dt / 450.0f) >= 1.0f) f.on = false;

  if (mode_ != Mode::Play) {
    synth_->setWater(0);
    return;
  }
  float gx, gy;
  mapTilt(ax_, ay_, gx, gy);
  // 机に平らに置くと画面の面の重力が 0 になり、水が宙に浮いて広がるだけになる。
  // 面の重力が弱いときは、画面の下向きを少し足して「横から見た箱」のままにする（実機 CoreS3 を机に置いて 0.02g だった）
  {
    const float g2 = gx * gx + gy * gy;
    const float gl = g2 > 1e-6f ? sqrtf(g2) : 0.0f;
    if (gl < 0.7f) gy += 0.7f - gl;
  }
  gx_ = gx;
  gy_ = gy;
  if (oilOn()) {  // オイルタイマーの間、水とおもちゃの世界は止めておく（戻ると続きから）
    updateOil(dt);
    return;
  }
  physOil_ = false;
  world_.setGravity(gx, gy);

  subAcc_ += dt * (60.0f / 1000.0f);
  int n = (int)subAcc_;
  if (n > 3) { n = 3; subAcc_ = 3; }
  subAcc_ -= n;
  if (async_) pending_ = n;
  else runPhysics(n);
  frameSub_ = n;
  stepVisuals(n);   // しぶき・泡の見た目（物理が止まっている間に、直前の状態から）
  // 上限を下げたときは少しずつ消す
  const int over = world_.count() - world_.limit();
  if (over > 0) world_.trim(over / 20 + 1);
  synth_->setWater(clampf(world_.flow() * 1.3f, 0, 1));
}

// ---- オイルタイマー ------------------------------------------------------------------------
// あそびを切り替える。オイルの器と絵は、初めて切り替えたときに用意する（StopWatch で約 0.6MB）。水とおもちゃへ戻るときは絵を返す
void App::applyMode() {
  if (set_.mode == 1) {
    bool ok = oil_.ok() || oil_.init(lay_.round);
    if (ok && !oilView_.ok()) {
      // 器の中が 四角 = 308×228、丸 = 直径 301 単位。CoreS3 は 1 単位 = 1px、StopWatch は 1.5px
      const float unit = lay_.round ? lay_.w / 310.67f : lay_.w / 320.0f;
      ok = oilView_.init(lay_.w, lay_.h, lay_.round, unit, !lay_.hasKeys);
    }
    if (!ok) {  // メモリが足りない: 水とおもちゃのまま
      oilView_.release();
      set_.mode = 0;
      toast("メモリが足りません", 2000);
    } else {
      OilListener L;
      L.ctx = this;
      L.drip = appOilDrip;
      L.tick = appOilTick;
      oil_.setListener(L);
      oil_.setGravityStrength(kGravity[set_.gravity & 3]);
      oilSetDesign(set_.oilDesign, true);
    }
  } else {
    oilView_.release();
  }
  physOil_ = false;
  pending_ = 0;
  fullRedraw_ = true;
  lastUpdate_ = 0;
}

// 形を替える。しずくは「上」（いまの重力の反対側）の部屋から始まる。絵は数フレームかけて上から描き替わる
void App::oilSetDesign(int d, bool announce) {
  d = ((d % kOilDesigns) + kOilDesigns) % kOilDesigns;
  set_.oilDesign = (uint8_t)d;
  oilSign_ = 1;
  oilStill_ = 0;
  oil_.setGravity(gx_, gy_);
  oil_.setDesign(d, gy_ < 0);
  oilView_.setDesign(&oil_, d);
  if (announce) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%d %s", d + 1, oilDesign(d).name);
    toast(buf, 2200);
  }
}

void App::oilNext(int d) {
  oilSetDesign(set_.oilDesign + d, true);
  synth_->triggerUi(d > 0 ? 0 : 1);
  oilSaveAt_ = now_ + 4000;   // 続けて替える間は保存しない（書き込みの回数を減らす）
}

// ひっくり返す: 重力の向きを逆にする（机に置いたままでも、手に持っていても、しずくが逆へ流れる）
void App::oilFlip(bool byUser) {
  oilSign_ = -oilSign_;
  oilStill_ = 0;
  if (byUser) {
    synth_->triggerUi(0);
    toast("くるっ", 600);
  }
}

void App::updateOil(uint32_t dt) {
  synth_->setWater(0);
  oil_.setGravity(gx_ * oilSign_, gy_ * oilSign_);
  subAcc_ += dt * (60.0f / 1000.0f);
  int n = (int)subAcc_;
  if (n > 3) { n = 3; subAcc_ = 3; }
  subAcc_ -= n;
  if (oilView_.building()) n = 0;   // 絵が描き替わるまで、しずくは待つ
  frameSub_ = n;
  // しずくが落ちきって止まったら、自動でひっくり返す（置いたままでも、ずっと動いている）
  if (n > 0) {
    if (oil_.activity() < kOilStill) oilStill_ += dt;
    else oilStill_ = 0;
    if (set_.oilAuto && oilStill_ > 4000) oilFlip(false);
  }
  if (oilSaveAt_ && now_ >= oilSaveAt_) {
    pf_->saveSettings(&set_, sizeof(set_));
    oilSaveAt_ = 0;
  }
  physOil_ = true;
  if (async_) {   // 別のコアで回す: 直前までの状態を写してから、このフレームの分を頼む
    oil_.publish();
    pending_ = n;
  } else {
    runPhysics(n);
    oil_.publish();
  }
}

void App::renderOil(Gfx& g) {
  const int W = lay_.w, H = lay_.h;
  if (fullRedraw_) {
    oilView_.invalidate();
    fullRedraw_ = false;
  }
  if (oilView_.building()) {
    // 背景を作る: 1 フレームに 6ms まで。速い機械でも 8 フレームはかけて、上から幕が下りるように見せる
    const uint32_t t0 = pf_->micros();
    const int maxRows = H / 8 + 1;
    int rows = 0;
    do {
      oilView_.buildRows(4);
      rows += 4;
    } while (oilView_.building() && rows < maxRows && pf_->micros() - t0 < 6000);
  }
  // 上に重ねるもの（札・負荷の表示・帯のボタン）の範囲を知らせる（その升は、消えたあとも 1 回塗り直される）
  Rect extra;
  if (now_ < toastUntil_) {
    int x, y, w, h, px;
    toastRect(x, y, w, h, px);
    Rect r;
    r.x0 = x - 2; r.x1 = x + w + 2; r.y0 = y - (int)(10 * lay_.scale) - 2; r.y1 = y + h + 2;
    extra.add(r);
  }
  if (set_.showStats) {
    const int sy = lay_.round ? (int)(H * 0.82f) : H - (lay_.hasKeys ? 10 : kZoneH + 10);
    Rect r;
    r.x0 = lay_.round ? W / 2 - 170 : 0;
    r.x1 = lay_.round ? W / 2 + 170 : W - 1;
    r.y0 = sy - 16;
    r.y1 = sy + 16;
    extra.add(r);
  }
  const bool strip = !lay_.hasKeys && now_ < hintUntil_;   // 消えている間の場所の印は、背景に描き込んである
  if (strip) {
    Rect r;
    r.x0 = 0; r.x1 = W - 1; r.y0 = H - kZoneH; r.y1 = H - 1;
    extra.add(r);
  }
  extra.clamp(W, H);
  if (!extra.empty()) oilView_.touch(extra);
  oilView_.render(g, oilView_.building() ? nullptr : &oil_.frame());
  g.clearClip();
  drawHud(g);
  if (strip) {
    static const char* const kLabels[3] = {"まえ", "くるっ", "つぎ"};
    drawButtons(g, kLabels, true, 2);
  }
  dirty_ = oilView_.dirty();
  dirty_.add(extra);
  dirty_.clamp(W, H);
  prevBox_ = dirty_;
}

// ---- 設定 ----------------------------------------------------------------------------------
// 設定に並べる項目。普段使うものだけ: あそびに関係の無い項目は出さない
void App::buildItems() {
  const bool oil = set_.mode == 1;
  itemCount_ = 0;
  for (int i = 0; i < ItCount; ++i) {
    Item it = (Item)i;
    if (it == ItVibration && (!lay_.hasVibration || oil)) continue;
    if (it == ItBack && !pf_->backLabel()) continue;
    if (oil && (it == ItWaterSound || it == ItLimit || it == ItWaterAmount || it == ItToyMax || it == ItSpawnOrder || it == ItShowNames)) continue;
    if (!oil && (it == ItOilDesign || it == ItOilAuto)) continue;
    items_[itemCount_++] = it;
  }
  if (menuSel_ >= itemCount_) menuSel_ = 0;
}

void App::openMenu() {
  buildItems();
  mode_ = Mode::Menu;
  resetArm_ = 0;
  synth_->triggerUi(2);
  fullRedraw_ = true;
  menuSig_ = 0;
}

void App::closeMenu() {
  if (settingsDirty_) {
    pf_->saveSettings(&set_, sizeof(set_));
    settingsDirty_ = false;
  }
  mode_ = Mode::Play;
  synth_->triggerUi(3);
  fullRedraw_ = true;
  lastUpdate_ = 0;
  oilSaveAt_ = 0;
  if (oilOn()) {  // いまの形の名前をもう一度見せる
    char buf[64];
    snprintf(buf, sizeof(buf), "%d %s", set_.oilDesign + 1, oilDesign(set_.oilDesign).name);
    toast(buf, 1600);
  }
}

void App::menuMove(int d) {
  menuSel_ = (menuSel_ + d + itemCount_) % itemCount_;
  resetArm_ = 0;
  synth_->triggerUi(0);
}

void App::menuChange(int d) {
  const Item it = items_[menuSel_];
  auto cyc = [d](uint8_t& v, int n) { v = (uint8_t)((v + d + n) % n); };
  switch (it) {
    case ItMode:
      set_.mode ^= 1;
      applyMode();
      buildItems();
      menuSel_ = 0;   // 「あそび」はいちばん上
      break;
    case ItOilDesign:
      cyc(set_.oilDesign, kOilDesigns);
      oilSetDesign(set_.oilDesign, false);
      break;
    case ItOilAuto: set_.oilAuto ^= 1; break;
    // 段の項目は端で一周する（12/06 利用者「音を下げれない」: 変えるが +1 だけで 10 で止まり、下げる長押しは見えなかった）
    case ItVolume: set_.volume = (uint8_t)((set_.volume + d + 11) % 11); break;
    case ItWaterSound: set_.waterSound ^= 1; break;
    case ItLimit: cyc(set_.limitMode, 5); break;
    case ItWaterAmount: cyc(set_.waterAmount, 3); break;
    case ItToyMax: cyc(set_.toyMax, 4); break;
    case ItGravity: cyc(set_.gravity, 4); break;
    case ItVibration: set_.vibration ^= 1; if (set_.vibration) pf_->vibrate(40); break;
    case ItBrightness: set_.brightness = (uint8_t)((set_.brightness - 1 + d + 5) % 5 + 1); break;
    case ItSpawnOrder: set_.spawnOrder ^= 1; break;
    case ItShowNames: set_.showNames ^= 1; break;
    case ItShowStats: set_.showStats ^= 1; break;
    case ItTiltRot: cyc(set_.tiltRot, 4); break;
    case ItTiltFlip: set_.tiltFlip ^= 1; break;
    case ItCalib:
      mode_ = Mode::CalibDown;
      synth_->triggerUi(2);
      return;
    case ItReset:
      if (++resetArm_ < 2) { synth_->triggerUi(1); return; }
      {
        Settings def;
        def.vibration = lay_.hasVibration ? 1 : 0;
        const bool modeChanged = set_.mode != def.mode;
        set_ = def;
        resetArm_ = 0;
        if (modeChanged) {  // あそびも初期値（水とおもちゃ）へ。並べる項目が変わるので、同じ項目を選び直す
          applyMode();
          buildItems();
          for (int i = 0; i < itemCount_; ++i)
            if (items_[i] == ItReset) menuSel_ = i;
        }
      }
      break;
    case ItBack:
      if (settingsDirty_) pf_->saveSettings(&set_, sizeof(set_));
      pf_->goBack();
      return;
    case ItClose: closeMenu(); return;
    default: break;
  }
  settingsDirty_ = true;
  applySettings();
  synth_->triggerUi(1);
}

void App::itemText(Item it, char* l, int ln, char* v, int vn) const {
  v[0] = 0;
  switch (it) {
    case ItMode: snprintf(l, ln, "あそび"); snprintf(v, vn, "%s", set_.mode ? "オイルタイマー" : "水とおもちゃ"); break;
    case ItOilDesign: snprintf(l, ln, "オイルの形"); snprintf(v, vn, "%s", oilDesign(set_.oilDesign).name); break;
    case ItOilAuto: snprintf(l, ln, "自動でひっくり返す"); snprintf(v, vn, "%s", set_.oilAuto ? "あり" : "なし"); break;
    case ItVolume: snprintf(l, ln, "音量"); snprintf(v, vn, "%d", set_.volume); break;
    case ItWaterSound: snprintf(l, ln, "水の音"); snprintf(v, vn, "%s", set_.waterSound ? "あり" : "なし"); break;
    case ItLimit:
      snprintf(l, ln, "水の粒の上限");
      snprintf(v, vn, "%s（%d）", kLimitName[set_.limitMode % 5], manualLimit());
      break;
    case ItWaterAmount: snprintf(l, ln, "はじめの水"); snprintf(v, vn, "%s", kAmountName[set_.waterAmount % 3]); break;
    case ItToyMax: snprintf(l, ln, "おもちゃの数"); snprintf(v, vn, "%d", kToyMax[set_.toyMax & 3]); break;
    case ItGravity: snprintf(l, ln, "重力"); snprintf(v, vn, "×%.1f", kGravity[set_.gravity & 3]); break;
    case ItVibration: snprintf(l, ln, "振動"); snprintf(v, vn, "%s", set_.vibration ? "あり" : "なし"); break;
    case ItBrightness: snprintf(l, ln, "明るさ"); snprintf(v, vn, "%d", set_.brightness); break;
    case ItSpawnOrder: snprintf(l, ln, "出し方"); snprintf(v, vn, "%s", set_.spawnOrder ? "順番（図鑑）" : "ランダム"); break;
    case ItShowNames: snprintf(l, ln, "名前の表示"); snprintf(v, vn, "%s", set_.showNames ? "あり" : "なし"); break;
    case ItShowStats: snprintf(l, ln, "負荷の表示"); snprintf(v, vn, "%s", set_.showStats ? "あり" : "なし"); break;
    case ItCalib: snprintf(l, ln, "傾きを合わせる"); snprintf(v, vn, "始める"); break;
    case ItTiltRot: snprintf(l, ln, "傾きの向き"); snprintf(v, vn, "%d°", (set_.tiltRot & 3) * 90); break;
    case ItTiltFlip: snprintf(l, ln, "傾きの左右"); snprintf(v, vn, "%s", set_.tiltFlip ? "反転" : "そのまま"); break;
    case ItReset: snprintf(l, ln, "設定を初期値に"); snprintf(v, vn, "%s", resetArm_ ? "もう一度押す" : "戻す"); break;
    case ItBack: snprintf(l, ln, "%s", pf_->backLabel() ? pf_->backLabel() : ""); snprintf(v, vn, "移る"); break;
    case ItClose: snprintf(l, ln, "閉じる"); snprintf(v, vn, "遊びに戻る"); break;
    default: l[0] = 0; break;
  }
}

void App::calibCapture() {
  if (mode_ == Mode::CalibDown) {
    calA_[0] = ax_;
    calA_[1] = ay_;
    mode_ = Mode::CalibRight;
    synth_->triggerUi(0);
    return;
  }
  // 2 つの向きの読みから、8 通りの向き（90 度ずつ × 左右反転）のうち一番合うものを選ぶ
  const float bx = ax_, by = ay_;
  Settings keep = set_;
  int best = -1;
  float bestScore = -1e9f;
  for (int c = 0; c < 8; ++c) {
    set_.tiltRot = (uint8_t)(c & 3);
    set_.tiltFlip = (uint8_t)(c >> 2);
    float g1x, g1y, g2x, g2y;
    mapTilt(calA_[0], calA_[1], g1x, g1y);  // 下の辺を下に → (0, +1) のはず
    mapTilt(bx, by, g2x, g2y);              // 右の辺を下に → (+1, 0) のはず
    const float score = g1y + g2x;
    if (score > bestScore) { bestScore = score; best = c; }
  }
  set_ = keep;
  if (bestScore > 0.9f) {
    set_.tiltRot = (uint8_t)(best & 3);
    set_.tiltFlip = (uint8_t)(best >> 2);
    settingsDirty_ = true;
    toast("傾きを合わせました", 1500);
    synth_->triggerUi(2);
  } else {
    toast("合わせられません（もっと傾けて）", 2000);
    synth_->triggerUi(3);
  }
  mode_ = Mode::Menu;
  fullRedraw_ = true;
}


// ---- 見た目の小さな粒（しぶき・泡・演出）-------------------------------------------------------
// 物理（World）の外にある、描くためだけの粒。しぶきは速くて周りに粒の少ない水の粒と、おもちゃが水へ入った所から出す。
namespace {
const uint16_t kWhite = rgb565(255, 255, 255);
const uint16_t kPanel = rgb565(18, 20, 58);
const uint16_t kPanelHi = rgb565(40, 46, 104);
const uint16_t kInk = rgb565(34, 24, 64);
const uint16_t kGold = rgb565(255, 214, 90);
// あめ玉の色（ボタン・設定の枠）: 黄・水色・ピンク・みどり
const uint16_t kCandy[4] = {rgb565(255, 206, 70), rgb565(96, 210, 255), rgb565(255, 134, 180), rgb565(140, 232, 124)};
const uint16_t kCandyDark[4] = {rgb565(196, 124, 24), rgb565(34, 122, 204), rgb565(204, 66, 124), rgb565(62, 152, 74)};
const float kDir6[6][2] = {{0.966f, 0.259f}, {0.259f, 0.966f}, {-0.707f, 0.707f}, {-0.966f, -0.259f}, {-0.259f, -0.966f}, {0.707f, -0.707f}};
constexpr int kIconKind = 8;             // 帯の「おもちゃ」の絵 = ゴムのアヒル
constexpr uint32_t kArtBudgetUs = 5000;  // 絵の作り置きに 1 フレームで使ってよい時間

// 十字のきらめき（腕の長さ a、太さ t）
void sparkle(Gfx& g, int x, int y, int a, int t, uint16_t c) {
  g.fillRect(x - a, y - t / 2, 2 * a + 1, t, c);
  g.fillRect(x - t / 2, y - a, t, 2 * a + 1, c);
}
}  // namespace

uint32_t App::vrand() {
  vseed_ ^= vseed_ << 13;
  vseed_ ^= vseed_ >> 17;
  vseed_ ^= vseed_ << 5;
  return vseed_;
}

void App::addFx(int kind, float x, float y, uint16_t c) {
  Fx* slot = &fx_[0];
  for (auto& f : fx_) {
    if (!f.on) { slot = &f; break; }
    if (f.t > slot->t) slot = &f;  // 空きが無ければ、いちばん進んだものを使う
  }
  slot->on = true;
  slot->kind = (uint8_t)kind;
  slot->x = x;
  slot->y = y;
  slot->t = 0;
  slot->c = c;
}

void App::addDrop(float x, float y, float vx, float vy, float life) {
  Drop* slot = nullptr;
  for (auto& d : drops_)
    if (d.life <= 0) { slot = &d; break; }
  if (!slot) slot = &drops_[vrand() & 63];
  slot->x = x;
  slot->y = y;
  slot->vx = vx;
  slot->vy = vy;
  slot->life = slot->life0 = life;
}

void App::stepVisuals(int n) {
  if (n <= 0) return;
  const float s = lay_.scale, W = (float)lay_.w, H = (float)lay_.h;
  const float h = world_.interactionRadius();
  const float ga = 0.22f * s * kGravity[set_.gravity & 3] * n;
  const float cx = W * 0.5f, cy = H * 0.5f, R = (W < H ? W : H) * 0.5f - 3.0f;
  auto jit = [&]() { return (int)(vrand() & 1023) / 511.5f - 1.0f; };  // -1..1
  for (auto& d : drops_) {
    if (d.life <= 0) continue;
    d.vx += gx_ * ga;
    d.vy += gy_ * ga;
    d.x += d.vx * n;
    d.y += d.vy * n;
    d.life -= n;
    bool out = d.x < 1 || d.y < 1 || d.x > W - 2 || d.y > H - 2;
    if (lay_.round) out = (d.x - cx) * (d.x - cx) + (d.y - cy) * (d.y - cy) > R * R;
    // 出てすぐは水の中にいるので消さない。飛んだあと水へ戻ったら消える
    if (out || (d.life0 - d.life > 6 && water_.waterAt((int)d.x, (int)d.y) == 2)) d.life = 0;
  }
  // 水の粒から: 速くて、周りに粒が少ない（密度が低い）もの
  const int cnt = world_.count();
  if (cnt > 0) {
    const float* x = world_.xs();
    const float* y = world_.ys();
    const float* vx = world_.vxs();
    const float* vy = world_.vys();
    const float* rho = world_.densities();
    const float low = world_.restDensity() * 0.55f, fast2 = 0.20f * h * 0.20f * h;
    int emitted = 0;
    for (int i = (int)(vrand() % 5u); i < cnt && emitted < 3; i += 5) {
      if (rho[i] > low || vx[i] * vx[i] + vy[i] * vy[i] < fast2) continue;
      addDrop(x[i] + jit() * 0.3f * h, y[i] + jit() * 0.3f * h, vx[i] * 1.05f + jit() * 0.08f * h, vy[i] * 1.05f + jit() * 0.08f * h,
              (float)(14 + (vrand() % 18u)));
      ++emitted;
    }
  }
  // おもちゃが水へ入った瞬間: 水面から上へ跳ねる
  float ux = -gx_, uy = -gy_;
  const float gl = sqrtf(ux * ux + uy * uy);
  if (gl < 0.2f) { ux = 0; uy = -1; }
  else { ux /= gl; uy /= gl; }
  const Toy* t = world_.toys();
  for (int i = 0; i < 64; ++i) {
    const float wet = t[i].alive ? t[i].wet : 0;
    if (t[i].alive && prevWet_[i] < 0.10f && wet >= 0.10f) {
      const float sp = sqrtf(t[i].vx * t[i].vx + t[i].vy * t[i].vy);
      if (sp > 0.8f * s) {
        int k = 4 + (int)(sp / s * 1.5f);
        if (k > 10) k = 10;
        const float pw = sp / (2.0f * s) > 1.5f ? 1.5f : sp / (2.0f * s);
        for (int j = 0; j < k; ++j) {
          const float a = jit(), up = (1.2f + (vrand() & 255) / 255.0f * 1.8f) * s * pw;
          addDrop(t[i].x - uy * a * t[i].r, t[i].y + ux * a * t[i].r, ux * up - uy * a * 1.3f * s, uy * up + ux * a * 1.3f * s,
                  (float)(18 + (vrand() % 16u)));
        }
      }
    }
    prevWet_[i] = wet;
  }
}

// 水の中をのぼる泡。水の場（WaterView）を見て、水面に出たら消える
void App::stepBubbles() {
  const int n = lay_.round ? 12 : 9;
  const float s = lay_.scale;
  float ux = -gx_, uy = -gy_;
  const float gl = sqrtf(ux * ux + uy * uy);
  if (gl < 0.2f) ux = uy = 0;
  else { ux /= gl; uy /= gl; }
  const int cnt = world_.count();
  for (int i = 0; i < n; ++i) {
    Bubble& b = bubbles_[i];
    if (!b.on) {
      if (cnt <= 0 || (vrand() & 15) != 0) continue;
      const int k = (int)(vrand() % (uint32_t)cnt);
      b.x = world_.xs()[k];
      b.y = world_.ys()[k];
      if (water_.waterAt((int)b.x, (int)b.y) != 2) continue;
      b.on = true;
      b.ph = (float)(vrand() & 255) / 255.0f;
      b.r = (uint8_t)(1 + (vrand() % 5u) / 2u);  // 1・1・2・2・3
      continue;
    }
    b.ph += 0.06f * frameSub_;
    float tw = b.ph - (int)b.ph;  // 三角波で左右にゆれる
    tw = tw < 0.5f ? 4.0f * tw - 1.0f : 3.0f - 4.0f * tw;
    const float v = (0.30f + 0.12f * b.r) * s * frameSub_;
    b.x += ux * v - uy * tw * 0.35f * s;
    b.y += uy * v + ux * tw * 0.35f * s;
    if (water_.waterAt((int)b.x, (int)b.y) != 2) b.on = false;
  }
}

// ---- おもちゃの絵の作り置き ----------------------------------------------------------------
// 画面に居る種類の絵がまだ無ければ描く。1 枚に数 ms〜数十 ms かかるので、1 フレームの持ち時間（kArtBudgetUs）ずつ
// 行を進める。描いている間、そのおもちゃは「ぽん」と膨らむ玉で出しておく（出てくる演出の最初の数フレームに重なる）。
void App::artWork(Gfx& g) {
  if (&g != artGfx_) {  // 画面が替わった（PC の試験）: 作り置きは画面の側にあるので作り直す
    artGfx_ = &g;
    for (int i = 0; i < kToyKinds; ++i) toyImg_[i] = -1;
  }
  const uint32_t t0 = pf_->micros();
  for (;;) {
    if (artKind_ < 0) {
      int want = -1;
      const Toy* t = world_.toys();
      for (int i = 0; i < 64 && want < 0; ++i)
        if (t[i].alive && toyImg_[t[i].kind] == -1) want = t[i].kind;
      if (want < 0 && now_ < toastUntil_ && toastKind_ >= 0 && toyImg_[toastKind_] == -1) want = toastKind_;
      if (want < 0 && !lay_.hasKeys && toyImg_[kIconKind] == -1) want = kIconKind;
      if (want < 0 && set_.spawnOrder == 1 && toyImg_[set_.nextKind % kToyKinds] == -1) want = set_.nextKind % kToyKinds;  // 図鑑の次
      if (want < 0) return;
      artSize_ = toyArtSize(toyKind(want).radius * lay_.scale * toyArtDetail(lay_.scale));
      artBuf_ = (uint16_t*)malloc(sizeof(uint16_t) * (size_t)artSize_ * artSize_);
      if (!artBuf_) { toyImg_[want] = -2; return; }
      artKind_ = want;
      artRow_ = 0;
    }
    const float detail = toyArtDetail(lay_.scale);
    const float r = toyKind(artKind_).radius * lay_.scale * detail;
    while (artRow_ < artSize_) {
      const int y1 = artRow_ + 4 < artSize_ ? artRow_ + 4 : artSize_;
      paintToyArt(artKind_, r, artBuf_, artSize_, artRow_, y1, detail);
      artRow_ = y1;
      if (pf_->micros() - t0 > kArtBudgetUs) return;
    }
    const int id = g.createImage(artSize_, artSize_, artBuf_);
    toyImg_[artKind_] = (int16_t)(id >= 0 ? id : -2);
    float ku, kv;
    toyArtKnot(artKind_, ku, kv);
    knot_[artKind_][0] = (int8_t)(ku * 64.0f);
    knot_[artKind_][1] = (int8_t)(kv * 64.0f > 127 ? 127 : kv * 64.0f);
    free(artBuf_);
    artBuf_ = nullptr;
    artKind_ = -1;
    if (pf_->micros() - t0 > kArtBudgetUs) return;
  }
}

// ---- 描画 ----------------------------------------------------------------------------------
// 遊びの画面は「前回と今回の中身を囲む四角」だけを描き直す。その中は WaterView が背景・水・縁を 1 画素 1 回で塗り、
// その上におもちゃ・しぶき・演出・文字を重ねる。設定の画面は中身が変わったときだけ全面を描く。
void App::toastRect(int& x, int& y, int& w, int& h, int& px) const {
  px = lay_.round ? 26 : 16;
  h = px + 12;
  int cw = textW(toast_, px) + 6;
  if (toastKind_ >= 0) cw += h + textW(toastNo_, px * 3 / 4);
  w = cw + 18;
  x = lay_.w / 2 - w / 2;
  y = (lay_.round ? (int)(lay_.h * 0.20f) : 19) - h / 2;
}

uint32_t App::menuSignature() const {
  uint32_t hsh = 2166136261u;
  auto add = [&](uint32_t v) { hsh = (hsh ^ v) * 16777619u; };
  add((uint32_t)mode_);
  add((uint32_t)menuSel_);
  add((uint32_t)resetArm_);
  add((uint32_t)manualLimit());
  const uint8_t* p = (const uint8_t*)&set_;
  for (size_t i = 0; i < sizeof(set_); ++i) add(p[i]);
  for (int b = 0; b < BN; ++b) add(btn_[b].down ? 1u : 0u);
  if (mode_ != Mode::Menu) {  // 傾き合わせ: いまの重力の表示（0.02 刻み）
    float gx, gy;
    mapTilt(ax_, ay_, gx, gy);
    add((uint32_t)(int)(gx * 50.0f + 500.0f));
    add((uint32_t)(int)(gy * 50.0f + 500.0f));
  }
  return hsh | 1u;  // 0 は「まだ描いていない」
}

void App::render(Gfx& g) {
  const int W = lay_.w, H = lay_.h;
  if (mode_ != Mode::Play) {
    const uint32_t sig = menuSignature();
    if (sig == menuSig_) {  // 中身が同じなら何も描かない（機器は何も送らない）
      dirty_ = Rect();
      return;
    }
    menuSig_ = sig;
    Rect all;
    all.x0 = all.y0 = 0;
    all.x1 = W - 1;
    all.y1 = H - 1;
    g.clearClip();
    if (water_.ok()) {
      water_.clear(now_);
      water_.showMoon = false;
      water_.invalidate();
      water_.paint(g, all);
      water_.invalidate();  // この上に文字を描く
      water_.showMoon = true;
    } else {
      g.fillRect(0, 0, W, H, kBg);
    }
    if (mode_ == Mode::Menu) drawMenu(g);
    else drawCalib(g);
    dirty_ = prevBox_ = all;
    fullRedraw_ = true;  // 遊びに戻った最初のフレームは全部
    return;
  }

  if (oilOn()) {
    renderOil(g);
    return;
  }

  artWork(g);
  water_.build(world_, gx_, gy_, now_);
  stepBubbles();

  // 1) 今回描くものの範囲（先に求めて、前回の範囲と合わせた所だけ描き直す）
  const float s = lay_.scale;
  Rect box = water_.box();
  if (!water_.ok()) {
    const float* x = world_.xs();
    const float* y = world_.ys();
    for (int i = 0; i < world_.count(); ++i) box.add((int)x[i], (int)y[i], (int)world_.particleRadius() + 2);
  }
  // 水と背景の上に重ねるもの。縦の範囲を WaterView へ知らせる（背景だけの行を塗り直さないための印）
  auto over = [&](int x, int y, int r) {
    box.add(x, y, r);
    water_.touch(y - r, y + r);
  };
  auto overRect = [&](const Rect& r) {
    box.add(r);
    water_.touch(r.y0, r.y1);
  };
  {
    const Toy* t = world_.toys();
    for (int i = 0; i < 64; ++i)
      if (t[i].alive) over((int)t[i].x, (int)t[i].y, (int)(t[i].r * 2.3f) + 4);  // 絵（1.5 倍）× ぽんの膨らみ・風船のひも
    for (const auto& d : drops_)
      if (d.life > 0) over((int)d.x, (int)d.y, 3);
    for (const auto& f : fx_)
      if (f.on) over((int)f.x, (int)f.y, (int)(44 * s) + 2);
  }
  if (now_ < toastUntil_) {
    int x, y, w, h, px;
    toastRect(x, y, w, h, px);
    Rect r;
    r.x0 = x - 2; r.x1 = x + w + 2; r.y0 = y - (int)(10 * s) - 2; r.y1 = y + h + 2;
    overRect(r);
  }
  if (set_.showStats) {
    const int sy = lay_.round ? (int)(H * 0.82f) : H - (lay_.hasKeys ? 10 : kZoneH + 10);
    Rect r;
    r.x0 = lay_.round ? W / 2 - 170 : 0;
    r.x1 = lay_.round ? W / 2 + 170 : W - 1;
    r.y0 = sy - 16;
    r.y1 = sy + 16;
    overRect(r);
  }
  if (!lay_.hasKeys) {
    Rect r;
    r.x0 = 0; r.x1 = W - 1; r.y0 = H - kZoneH; r.y1 = H - 1;
    overRect(r);  // 帯の印は毎回描く（小さい）
  }
  Rect region = box;
  region.add(prevBox_);
  if (fullRedraw_) {
    region.x0 = region.y0 = 0;
    region.x1 = W - 1;
    region.y1 = H - 1;
    fullRedraw_ = false;
    water_.invalidate();
  }
  region.clamp(W, H);
  box.clamp(W, H);
  prevBox_ = box;
  dirty_ = region;
  if (region.empty()) return;

  g.setClip(region.x0, region.y0, region.x1 - region.x0 + 1, region.y1 - region.y0 + 1);
  // 2) 背景・水・丸い縁
  if (water_.ok()) {
    water_.paint(g, region);
    // 速い流れの白いあわ
    const int16_t* fm = water_.foam();
    const int fz = lay_.round ? 3 : 2;
    const uint16_t foamC = rgb565(206, 238, 255);
    for (int i = 0; i < water_.foamCount(); ++i) g.fillRect(fm[i * 2] - fz / 2, fm[i * 2 + 1] - fz / 2, fz, fz - 1, foamC);
    // のぼる泡
    const uint16_t bubC = rgb565(176, 228, 255);
    for (const auto& b : bubbles_) {
      if (!b.on) continue;
      const int rr = lay_.round ? b.r * 2 : b.r;
      if (rr <= 1) g.fillRect((int)b.x, (int)b.y, 2, 2, bubC);
      else {
        g.drawCircle((int)b.x, (int)b.y, rr, bubC);
        g.fillRect((int)b.x - rr / 2, (int)b.y - rr / 2, rr > 3 ? 2 : 1, rr > 3 ? 2 : 1, kWhite);
      }
    }
  } else {  // 場を作れなかったとき（メモリ不足）: 粒を丸で描く
    g.fillRect(region.x0, region.y0, region.x1 - region.x0 + 1, region.y1 - region.y0 + 1, kBg);
    const int R = (int)(world_.interactionRadius() * 0.42f + 0.5f);
    for (int i = 0; i < world_.count(); ++i) g.fillCircle((int)world_.xs()[i], (int)world_.ys()[i], R, kWater[2]);
  }
  // 3) おもちゃ・しぶき・演出・文字
  drawToys(g);
  drawSpray(g);
  drawFx(g);
  drawHud(g);
  if (!lay_.hasKeys) {
    static const char* const kLabels[3] = {"おもちゃ", "水", "片付け"};
    drawButtons(g, kLabels, now_ < hintUntil_, 0);
  }
  g.clearClip();
}

void App::drawToys(Gfx& g) {
  const Toy* toys = world_.toys();
  const float s = lay_.scale;
  const int th = lay_.round ? 2 : 1;  // 細い線・点の太さ
  const float invDetail = 1.0f / toyArtDetail(s);
  float gdx = gx_, gdy = gy_;
  const float gl = sqrtf(gdx * gdx + gdy * gdy);
  if (gl < 0.2f) { gdx = 0; gdy = 1; }
  else { gdx /= gl; gdy /= gl; }
  for (int i = 0; i < 64; ++i) {
    const Toy& t = toys[i];
    if (!t.alive) continue;
    const ToyKind& k = toyKind(t.kind);
    const int img = toyImg_[t.kind];
    const float r = t.r;
    // 「ぽん」: 小さく出て、大きく膨らみ、元の大きさへ戻る（bornFx は 1 → 0）
    float z = 1.0f;
    if (t.bornFx > 0) {
      const float p = 1.0f - t.bornFx;
      z = p < 0.45f ? 0.35f + 2.0f * p : 1.25f - 0.455f * (p - 0.45f);
    }
    if (img < 0) {  // 絵がまだ無い: 光る玉
      const int rr = (int)(r * z * 0.9f);
      g.fillCircle((int)t.x, (int)t.y, rr, k.color);
      g.drawCircle((int)t.x, (int)t.y, rr, kWhite);
      continue;
    }
    float zx = z * invDetail, zy = z * invDetail;  // 絵は細かく描いてあるので縮めて貼る
    if (k.material == Material::Jelly) {  // ぷるぷる: 動いているほど大きく、絵の軸で伸び縮み
      float sp = (fabsf(t.vx) + fabsf(t.vy)) / (2.0f * s);
      if (sp > 1) sp = 1;
      float ph = (now_ % 420u) / 420.0f;
      ph = ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
      const float wob = ph * (0.035f + 0.075f * sp);
      zx *= 1.0f + wob;
      zy *= 1.0f - wob;
    }
    if (k.material == Material::Balloon) {  // ひも: 結び目から重力の向きへ垂れる（絵と一緒には回らない）
      const float c = cosf(t.ang), sn = sinf(t.ang);
      const float ku = knot_[t.kind][0] / 64.0f * r * z, kv = knot_[t.kind][1] / 64.0f * r * z;
      const float kx = t.x + ku * c - kv * sn, ky = t.y + ku * sn + kv * c;
      float sw = ((now_ + i * 97u) % 900u) / 900.0f;
      sw = (sw < 0.5f ? 4.0f * sw - 1.0f : 3.0f - 4.0f * sw) * 0.16f * r;
      const float mx = kx + gdx * r * 0.42f - gdy * sw, my = ky + gdy * r * 0.42f + gdx * sw;
      const float ex = kx + gdx * r * 0.85f + gdy * sw, ey = ky + gdy * r * 0.85f - gdx * sw;
      const uint16_t sc = rgb565(236, 232, 244);
      g.drawLine((int)kx, (int)ky, (int)mx, (int)my, sc);
      g.drawLine((int)mx, (int)my, (int)ex, (int)ey, sc);
    }
    g.drawImage(img, t.x, t.y, t.ang * 57.29578f, zx, zy);
    // つや: 絵は回るが、光は左上から当たったまま（回さずに上から足す）
    const float off = (k.shape == Shape::Duck || k.shape == Shape::Fish) ? 0.20f : (k.shape == Shape::Ring ? 0.52f : 0.38f);
    const int hx = (int)(t.x - r * z * off * 0.94f), hy = (int)(t.y - r * z * off);
    switch (k.material) {
      case Material::Metal:
      case Material::Bell: sparkle(g, hx, hy, (int)(r * 0.26f) + 1, th, kWhite); break;
      case Material::Glass:
      case Material::Jelly: g.fillRect(hx - th, hy - th, th * 2, th * 2, kWhite); break;
      case Material::Balloon: g.fillCircle(hx, hy, (int)(r * 0.11f) + 1, kWhite); break;
      default: break;
    }
  }
}

// 名前の札・帯のボタンに出す小さな絵（box の中に収まる大きさで、回さずに貼る）
void App::drawToyIcon(Gfx& g, int kind, int x, int y, int box) {
  const ToyKind& k = toyKind(kind);
  const int img = toyImg_[kind];
  if (img < 0) {
    g.fillCircle(x, y, box / 2 - 2, k.color);
    return;
  }
  float z = box / (k.radius * lay_.scale * 2.5f);
  if (z > 1) z = 1;
  z /= toyArtDetail(lay_.scale);
  g.drawImage(img, (float)x, (float)y, 0, z, z);
}

void App::drawSpray(Gfx& g) {
  const uint16_t c1 = rgb565(240, 250, 255), c2 = rgb565(150, 214, 255);
  const int big = lay_.round ? 3 : 2, small = lay_.round ? 2 : 1;
  for (const auto& d : drops_) {
    if (d.life <= 0) continue;
    const bool young = d.life > d.life0 * 0.4f;
    const int z = young ? big : small;
    g.fillRect((int)d.x - z / 2, (int)d.y - z / 2, z, z, young ? c1 : c2);
  }
}

void App::drawFx(Gfx& g) {
  const float s = lay_.scale;
  const int th = lay_.round ? 2 : 1;
  for (const auto& f : fx_) {
    if (!f.on) continue;
    const int x = (int)f.x, y = (int)f.y;
    const uint8_t fade = (uint8_t)(f.t * 255);
    if (f.kind == 1) {  // 出てきた: 輪が広がり、きらきらが 6 つ飛ぶ
      g.drawCircle(x, y, (int)((7 + 20 * f.t) * s), blend565(kWhite, rgb565(70, 90, 200), fade));
      static const uint16_t kCol[3] = {rgb565(255, 236, 120), rgb565(255, 255, 255), rgb565(255, 170, 214)};
      const float d = (9 + 30 * f.t) * s;
      const int a = (int)((3.6f - 3.0f * f.t) * s);
      for (int k = 0; k < 6; ++k) sparkle(g, x + (int)(kDir6[k][0] * d), y + (int)(kDir6[k][1] * d), a, th, kCol[k % 3]);
    } else {  // 片付け: おもちゃの色の雲がぽふっと広がり、きらめきが残る
      const float d = (4 + 15 * f.t) * s;
      const int rr = (int)((5.5f * (1.0f - f.t) + 0.5f) * s);
      const uint16_t c = blend565(blend565(f.c, kWhite, 60), rgb565(120, 170, 255), (uint8_t)(fade / 2));
      for (int k = 0; k < 6; k += 2) g.fillCircle(x + (int)(kDir6[k][0] * d), y + (int)(kDir6[k][1] * d), rr, c);
      for (int k = 1; k < 6; k += 2)
        sparkle(g, x + (int)(kDir6[k][0] * d * 1.5f), y + (int)(kDir6[k][1] * d * 1.5f), (int)((3.0f - 2.4f * f.t) * s), th, kWhite);
    }
  }
}

void App::drawHud(Gfx& g) {
  const int W = lay_.w, H = lay_.h;
  if (now_ < toastUntil_) {
    int x, y, w, h, px;
    toastRect(x, y, w, h, px);
    // 上からすべり込む
    const uint32_t age = now_ - toastStart_;
    if (age < 140) y -= (int)((140 - age) * 10 * lay_.scale / 140);
    const uint16_t edge = toastKind_ >= 0 ? toyKind(toastKind_).color : kAccent;
    g.fillRoundRect(x, y, w, h, h / 2, edge);
    g.fillRoundRect(x + 2, y + 2, w - 4, h - 4, (h - 4) / 2, kPanel);
    const int cy = y + h / 2;
    if (toastKind_ >= 0) {
      drawToyIcon(g, toastKind_, x + h / 2 + 2, cy, h - 6);
      const int nx = x + h + 3;
      g.drawText(nx, cy + 1, toastNo_, px * 3 / 4, kGold, Align::Left);
      g.drawText(nx + textW(toastNo_, px * 3 / 4), cy, toast_, px, kText, Align::Left);
    } else {
      g.drawText(W / 2, cy, toast_, px, kText, Align::Center);
    }
  }
  if (set_.showStats) {
    char buf[64];
    if (oilOn()) snprintf(buf, sizeof(buf), "オイル %d  %.0ffps  物理 %.1fms", oil_.count(), fps_, physMs_);
    else snprintf(buf, sizeof(buf), "水 %d/%d  %.0ffps  物理 %.1fms", world_.count(), world_.limit(), fps_, physMs_);
    const int y = lay_.round ? (int)(H * 0.82f) : H - (lay_.hasKeys ? 10 : kZoneH + 10);
    const int px = lay_.round ? 22 : 12;
    g.drawText(W / 2 + 1, y + 1, buf, px, kInk, Align::Center);
    g.drawText(W / 2, y, buf, px, kText, Align::Center);
  }
}

// CoreS3 の下の帯の 3 つのボタン（あめ玉の形。押すと沈む）。show = false のときは場所の印だけ
void App::drawButtons(Gfx& g, const char* const labels[3], bool show, int style) {
  const bool menu = style == 1;
  const int W = lay_.w, H = lay_.h;
  for (int i = 0; i < 3; ++i) {
    const int cx = W * (2 * i + 1) / 6;
    const bool down = btn_[i].down;
    if (!show && !down) {
      g.fillRoundRect(cx - 12, H - 6, 24, 4, 2, kCandy[i]);  // 消えている間も場所の印だけ出す
      continue;
    }
    const int bw = W / 3 - 10, bh = kZoneH - 11, x = cx - bw / 2, y = H - kZoneH + 4;
    g.fillRoundRect(x, y + 3, bw, bh, 11, kCandyDark[i]);
    const int top = y + (down ? 2 : 0);
    g.fillRoundRect(x, top, bw, bh, 11, down ? blend565(kCandy[i], kWhite, 90) : kCandy[i]);
    const int iy = top + bh / 2, ix = x + 18;
    if (menu) {
      if (i == 0) g.fillTriangle(ix - 6, iy + 4, ix + 6, iy + 4, ix, iy - 6, kInk);
      else if (i == 2) g.fillTriangle(ix - 6, iy - 4, ix + 6, iy - 4, ix, iy + 6, kInk);
      g.drawText(i == 1 ? cx : cx + 8, iy + 1, labels[i], 14, kInk, Align::Center);
      continue;
    }
    if (style == 2) {  // オイルタイマー: 前の形・ひっくり返す・次の形
      if (i == 0) g.fillTriangle(ix + 5, iy - 7, ix + 5, iy + 7, ix - 6, iy, kInk);
      else if (i == 2) g.fillTriangle(ix - 5, iy - 7, ix - 5, iy + 7, ix + 6, iy, kInk);
      else {  // 上下の矢印（ひっくり返す）
        g.fillTriangle(ix - 7, iy - 1, ix - 1, iy - 1, ix - 4, iy - 8, kInk);
        g.fillRect(ix - 5, iy - 1, 3, 7, kInk);
        g.fillTriangle(ix + 1, iy + 1, ix + 7, iy + 1, ix + 4, iy + 8, kInk);
        g.fillRect(ix + 3, iy - 6, 3, 7, kInk);
      }
      g.drawText(cx + 10, iy + 1, labels[i], 14, kInk, Align::Center);
      continue;
    }
    if (i == 0) {
      drawToyIcon(g, kIconKind, ix, iy, 24);
    } else if (i == 1) {  // しずく
      const uint16_t c = rgb565(24, 96, 210);
      g.fillCircle(ix, iy + 3, 6, c);
      g.fillTriangle(ix - 5, iy, ix + 5, iy, ix, iy - 10, c);
      g.fillRect(ix - 3, iy + 1, 2, 4, kWhite);
    } else {  // きらきら（片付け）
      sparkle(g, ix - 1, iy + 2, 6, 2, kWhite);
      sparkle(g, ix + 7, iy - 6, 3, 1, kWhite);
    }
    g.drawText(cx + 10, iy + 1, labels[i], 14, kInk, Align::Center);
  }
}

void App::drawMenu(Gfx& g) {
  const int W = lay_.w, H = lay_.h;
  const bool rnd = lay_.round;
  const float s = rnd ? 1.6f : 1.0f;
  const int ty = (int)(rnd ? H * 0.135f : 15);
  g.drawText(W / 2, ty, "設定", (int)(18 * s), kGold, Align::Center);
  sparkle(g, W / 2 - (int)(34 * s), ty - (int)(2 * s), (int)(4 * s), rnd ? 2 : 1, kCandy[2]);
  sparkle(g, W / 2 + (int)(34 * s), ty + (int)(2 * s), (int)(3 * s), rnd ? 2 : 1, kCandy[1]);
  // いま何番目か（点の列）
  {
    const int sp = (int)(8 * s), x0 = W / 2 - (itemCount_ - 1) * sp / 2, y = ty + (int)(17 * s);
    for (int i = 0; i < itemCount_; ++i) {
      if (i == menuSel_) g.fillCircle(x0 + i * sp, y, (int)(3 * s), kCandy[i & 3]);
      else g.fillCircle(x0 + i * sp, y, (int)(1.3f * s), kDim);
    }
  }
  char l[48], v[48];
  const int cy = H / 2 + (rnd ? 0 : 2);
  for (int d = -1; d <= 1; ++d) {
    const int idx = (menuSel_ + d + itemCount_ * 4) % itemCount_;
    const Item it = items_[idx];
    itemText(it, l, sizeof l, v, sizeof v);
    if (d != 0) {
      g.drawText(W / 2, cy + d * (int)(51 * s), l, (int)(15 * s), kDim, Align::Center);
      continue;
    }
    const int bw = (int)(rnd ? W * 0.80f : W - 28), bh = (int)(62 * s), x = W / 2 - bw / 2, y = cy - bh / 2;
    const uint16_t edge = kCandy[idx & 3];
    g.fillRoundRect(x, y, bw, bh, (int)(15 * s), edge);
    g.fillRoundRect(x + 3, y + 3, bw - 6, bh - 6, (int)(12 * s), kPanel);
    g.drawText(W / 2, cy - (int)(13 * s), l, (int)(20 * s), kText, Align::Center);
    // 「変える」の目印
    const int ax = x + bw - (int)(14 * s), ah = (int)(6 * s);
    g.fillTriangle(ax - ah, cy - ah, ax - ah, cy + ah, ax, cy, edge);
    // 値: 数は目盛り、あり／なしはスイッチ、ほかは文字
    const int vy = cy + (int)(15 * s);
    int level = -1, levels = 0, toggle = -1;
    switch (it) {
      case ItVolume: level = set_.volume; levels = 10; break;
      case ItOilDesign: level = set_.oilDesign + 1; levels = kOilDesigns; break;
      case ItOilAuto: toggle = set_.oilAuto; break;
      case ItWaterAmount: level = set_.waterAmount % 3 + 1; levels = 3; break;
      case ItToyMax: level = (set_.toyMax & 3) + 1; levels = 4; break;
      case ItGravity: level = (set_.gravity & 3) + 1; levels = 4; break;
      case ItBrightness: level = set_.brightness; levels = 5; break;
      case ItWaterSound: toggle = set_.waterSound; break;
      case ItVibration: toggle = set_.vibration; break;
      case ItShowNames: toggle = set_.showNames; break;
      case ItShowStats: toggle = set_.showStats; break;
      default: break;
    }
    const int vpx = (int)(16 * s);
    if (levels > 0) {
      const int sw = (int)((levels > 5 ? 8 : 14) * s), gap = (int)(3 * s), sh = (int)(10 * s);
      const int tw = textW(v, vpx);
      const int total = levels * sw + (levels - 1) * gap + (int)(8 * s) + tw;
      const int gx0 = W / 2 - total / 2;
      for (int i = 0; i < levels; ++i)
        g.fillRoundRect(gx0 + i * (sw + gap), vy - sh / 2, sw, sh, (int)(3 * s), i < level ? edge : kPanelHi);
      g.drawText(gx0 + total, vy, v, vpx, kText, Align::Right);
    } else if (toggle >= 0) {
      const int tw2 = (int)(34 * s), thh = (int)(18 * s), tw = textW(v, vpx);
      const int gx0 = W / 2 - (tw2 + (int)(8 * s) + tw) / 2;
      g.fillRoundRect(gx0, vy - thh / 2, tw2, thh, thh / 2, toggle ? kCandy[3] : kPanelHi);
      g.fillCircle(toggle ? gx0 + tw2 - thh / 2 : gx0 + thh / 2, vy, thh / 2 - (int)(3 * s), toggle ? kWhite : kDim);
      g.drawText(gx0 + tw2 + (int)(8 * s), vy, v, vpx, kText, Align::Left);
    } else {
      g.drawText(W / 2, vy, v, vpx, edge, Align::Center);
    }
  }
  if (lay_.hasKeys) {
    g.drawText(W / 2, (int)(H * 0.87f), "A 次へ・B 変える・A+B 閉じる", (int)(13 * s), kDim, Align::Center);
  } else {
    static const char* const kLabels[3] = {"前", "変える", "次"};
    drawButtons(g, kLabels, true, 1);
  }
}

void App::drawCalib(Gfx& g) {
  const int W = lay_.w, H = lay_.h;
  const bool rnd = lay_.round;
  const float s = rnd ? 1.6f : 1.0f;
  const bool first = mode_ == Mode::CalibDown;
  g.drawText(W / 2, (int)(H * (rnd ? 0.20f : 0.09f)), first ? "傾きを合わせる 1/2" : "傾きを合わせる 2/2", (int)(16 * s), kGold, Align::Center);
  g.drawText(W / 2, (int)(H * (rnd ? 0.30f : 0.22f)), first ? "画面の「下」の辺を下にして" : "画面の「右」の辺を下にして", (int)(15 * s), kText, Align::Center);
  g.drawText(W / 2, (int)(H * (rnd ? 0.375f : 0.31f)), "立てて持ち、どこかを押す", (int)(15 * s), kText, Align::Center);
  // 水準器: 玉（いまの重力）を、的（下 または 右）へ合わせる
  float gx, gy;
  mapTilt(ax_, ay_, gx, gy);
  const int cx = W / 2, cy = (int)(H * (rnd ? 0.60f : 0.585f)), R = (int)(34 * s), br = (int)(7 * s);
  const float tx = first ? 0.0f : 1.0f, ty = first ? 1.0f : 0.0f;
  const bool hit = gx * tx + gy * ty > 0.85f;
  g.fillCircle(cx, cy, R + (int)(3 * s), hit ? kCandy[3] : kCandy[1]);
  g.fillCircle(cx, cy, R, kPanel);
  g.fillCircle(cx + (int)(tx * (R - br)), cy + (int)(ty * (R - br)), br + (int)(2 * s), kPanelHi);  // 的
  const int ah = (int)(8 * s), ad = R + (int)(12 * s);                                              // 的の外の矢印
  if (first) g.fillTriangle(cx - ah, cy + ad, cx + ah, cy + ad, cx, cy + ad + ah, kGold);
  else g.fillTriangle(cx + ad, cy - ah, cx + ad, cy + ah, cx + ad + ah, cy, kGold);
  float bx = gx, by = gy;
  const float bl = sqrtf(bx * bx + by * by);
  if (bl > 1.0f) { bx /= bl; by /= bl; }
  const int px = cx + (int)(bx * (R - br)), py = cy + (int)(by * (R - br));
  g.fillCircle(px, py, br, hit ? kCandy[3] : kCandy[0]);
  g.fillRect(px - br / 2, py - br / 2, rnd ? 3 : 2, rnd ? 3 : 2, kWhite);
  char buf[48];
  snprintf(buf, sizeof buf, "いまの重力 x %+.2f  y %+.2f", gx, gy);
  g.drawText(W / 2, (int)(H * (rnd ? 0.825f : 0.875f)), buf, (int)(12 * s), kDim, Align::Center);
  g.drawText(W / 2, (int)(H * (rnd ? 0.885f : 0.955f)), lay_.hasKeys ? "A+B でやめる" : "電源キーでやめる", (int)(12 * s), kDim, Align::Center);
}

}  // namespace sb
