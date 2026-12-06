#include "App.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Catalog.h"

namespace sb {

namespace {
constexpr uint32_t kLongMs = 600;        // 長押し
constexpr uint32_t kTapMs = 250;         // 触ってすぐ離す＝おもちゃ、これより長い＝水
constexpr uint32_t kRainMs = 140;        // 長押しでおもちゃを降らせる間隔
constexpr uint32_t kPourMs = 50;         // 長押しで水を注ぐ間隔
constexpr int kMinAutoLimit = 260;       // 自動でもこれより減らさない（水に見えなくなる）
constexpr int kZoneH = 38;               // CoreS3 の下の帯の高さ

const uint16_t kBg = rgb565(8, 12, 28);
const uint16_t kRim = rgb565(28, 40, 72);
const uint16_t kWater[6] = {rgb565(22, 74, 196), rgb565(32, 108, 226), rgb565(52, 146, 244),
                            rgb565(92, 188, 255), rgb565(164, 226, 255), rgb565(236, 250, 255)};
const uint16_t kText = rgb565(236, 240, 248);
const uint16_t kDim = rgb565(120, 132, 160);
const uint16_t kAccent = rgb565(90, 190, 255);

const int kToyMax[4] = {12, 24, 36, 48};
const float kGravity[4] = {0.5f, 1.0f, 1.5f, 2.0f};
const float kWaterAmount[3] = {0.45f, 0.65f, 0.85f};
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

  Settings loaded;
  if (pf_->loadSettings(&loaded, sizeof(loaded)) && loaded.version == set_.version) set_ = loaded;
  if (!lay_.hasVibration) set_.vibration = 0;
  autoLimit_ = lay.autoStart;
  applySettings();
  world_.setGravity(0, 1);
  world_.fillWater((int)(world_.limit() * kWaterAmount[set_.waterAmount % 3]));
  hintUntil_ = 8000;
  fullRedraw_ = true;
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
  pf_->setBrightness(set_.brightness);
}

void App::toast(const char* s, uint32_t ms) {
  snprintf(toast_, sizeof(toast_), "%s", s);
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
  // 遊び
  if (b == BA) spawn(false, 0, 0);
  else if (lay_.hasKeys ? b == BB : b == BC) clearToys();
  else if (b == BB) {  // CoreS3 の真ん中: 上から水をひとかたまり
    float cx = lay_.w * 0.5f, cy = lay_.h * 0.5f;
    float upx = -gx_, upy = -gy_;
    float l = sqrtf(upx * upx + upy * upy);
    if (l < 0.2f) { upx = 0; upy = -1; l = 1; }
    const float ext = (lay_.w < lay_.h ? lay_.w : lay_.h) * 0.38f;
    int added = world_.addWater(cx + upx / l * ext, cy + upy / l * ext, 40, world_.interactionRadius() * 1.6f);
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
  if (mode_ != Mode::Play) return;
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
    if (mode_ == Mode::Play) {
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
      else menuChange(+1);
    } else if (mode_ == Mode::CalibDown || mode_ == Mode::CalibRight) {
      calibCapture();
    }
  }
}

void App::tapField(int x, int y) { spawn(true, (float)x, (float)y); }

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
  if (set_.showNames) {
    char buf[48];
    snprintf(buf, sizeof(buf), "No.%d %s", kind + 1, toyKind(kind).name);
    toast(buf, 1600);
  }
}

void App::clearToys() {
  const Toy* t = world_.toys();
  int f = 0;
  for (int i = 0; i < 64 && f < 12; ++i) {
    if (!t[i].alive) continue;
    fx_[f].on = true;
    fx_[f].x = t[i].x;
    fx_[f].y = t[i].y;
    fx_[f].t = 0;
    fx_[f].c = toyKind(t[i].kind).color;
    ++f;
  }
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
  for (int i = 0; i < n; ++i) world_.substep();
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
  if (set_.limitMode != 0 || mode_ != Mode::Play) return;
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
  world_.setGravity(gx, gy);

  subAcc_ += dt * (60.0f / 1000.0f);
  int n = (int)subAcc_;
  if (n > 3) { n = 3; subAcc_ = 3; }
  subAcc_ -= n;
  if (async_) pending_ = n;
  else runPhysics(n);
  // 上限を下げたときは少しずつ消す
  const int over = world_.count() - world_.limit();
  if (over > 0) world_.trim(over / 20 + 1);
  synth_->setWater(clampf(world_.flow() * 1.3f, 0, 1));
}

// ---- 設定 ----------------------------------------------------------------------------------
void App::openMenu() {
  itemCount_ = 0;
  for (int i = 0; i < ItCount; ++i) {
    Item it = (Item)i;
    if (it == ItVibration && !lay_.hasVibration) continue;
    if (it == ItBack && !pf_->backLabel()) continue;
    items_[itemCount_++] = it;
  }
  if (menuSel_ >= itemCount_) menuSel_ = 0;
  mode_ = Mode::Menu;
  resetArm_ = 0;
  synth_->triggerUi(2);
  fullRedraw_ = true;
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
    case ItVolume: { int v = set_.volume + d; set_.volume = (uint8_t)(v < 0 ? 0 : (v > 10 ? 10 : v)); break; }
    case ItWaterSound: set_.waterSound ^= 1; break;
    case ItLimit: cyc(set_.limitMode, 5); break;
    case ItWaterAmount: cyc(set_.waterAmount, 3); break;
    case ItToyMax: cyc(set_.toyMax, 4); break;
    case ItGravity: cyc(set_.gravity, 4); break;
    case ItVibration: set_.vibration ^= 1; if (set_.vibration) pf_->vibrate(40); break;
    case ItBrightness: { int v = set_.brightness + d; set_.brightness = (uint8_t)(v < 1 ? 1 : (v > 5 ? 5 : v)); break; }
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
        set_ = def;
        resetArm_ = 0;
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

// ---- 描画 ----------------------------------------------------------------------------------
void App::render(Gfx& g) {
  const int W = lay_.w, H = lay_.h;
  if (mode_ != Mode::Play) {
    g.clearClip();
    g.fillRect(0, 0, W, H, kBg);
    if (mode_ == Mode::Menu) drawMenu(g);
    else drawCalib(g);
    dirty_ = Rect();
    dirty_.x0 = dirty_.y0 = 0;
    dirty_.x1 = W - 1;
    dirty_.y1 = H - 1;
    prevBox_ = dirty_;
    fullRedraw_ = true;  // 遊びに戻った最初のフレームは全部
    return;
  }

  // 1) 今回描くものの範囲（先に求めて、前回の範囲と合わせた所だけ消して描く）
  Rect box;
  const float pr = world_.interactionRadius() * 0.42f;
  const int R = (int)(pr + 1.5f);
  {
    const float* x = world_.xs();
    const float* y = world_.ys();
    for (int i = 0; i < world_.count(); ++i) box.add((int)x[i], (int)y[i], R + 1);
    const Toy* t = world_.toys();
    for (int i = 0; i < 64; ++i)
      if (t[i].alive) box.add((int)t[i].x, (int)t[i].y, (int)(t[i].r * (t[i].bornFx > 0 ? 2.6f : 1.35f)) + 3);
    for (auto& f : fx_)
      if (f.on) box.add((int)f.x, (int)f.y, (int)(24 * lay_.scale) + 2);
  }
  Rect hud;
  // 文字の範囲（決まった帯）
  const int toastY = lay_.round ? (int)(H * 0.20f) : 16;
  const int toastPx = lay_.round ? 28 : 16;
  if (now_ < toastUntil_) {
    int w = textW(toast_, toastPx);
    hud.add(W / 2, toastY, 0);
    hud.x0 = W / 2 - w / 2 - 6; hud.x1 = W / 2 + w / 2 + 6;
    hud.y0 = toastY - toastPx; hud.y1 = toastY + toastPx;
  }
  if (set_.showStats) {
    const int sy = lay_.round ? (int)(H * 0.82f) : H - (lay_.hasKeys ? 10 : kZoneH + 10);
    Rect r;
    r.x0 = lay_.round ? W / 2 - 160 : 0;
    r.x1 = lay_.round ? W / 2 + 160 : W - 1;
    r.y0 = sy - 16;
    r.y1 = sy + 16;
    hud.add(r);
  }
  if (!lay_.hasKeys) {
    Rect r; r.x0 = 0; r.x1 = W - 1; r.y0 = H - kZoneH; r.y1 = H - 1;
    hud.add(r);  // 帯の印は毎回描く（小さい）
  }
  box.add(hud);
  Rect region = box;
  region.add(prevBox_);
  if (fullRedraw_) { region.x0 = region.y0 = 0; region.x1 = W - 1; region.y1 = H - 1; fullRedraw_ = false; }
  region.clamp(W, H);
  box.clamp(W, H);
  prevBox_ = box;
  dirty_ = region;
  if (region.empty()) return;

  g.setClip(region.x0, region.y0, region.x1 - region.x0 + 1, region.y1 - region.y0 + 1);
  g.fillRect(region.x0, region.y0, region.x1 - region.x0 + 1, region.y1 - region.y0 + 1, kBg);
  if (lay_.round) g.drawCircle(W / 2, H / 2, W / 2 - 1, kRim);
  Rect dummy;
  drawWorld(g, dummy);
  drawHud(g, dummy);
  if (!lay_.hasKeys) drawButtonsHint(g, dummy);
  g.clearClip();
}

void App::drawWorld(Gfx& g, Rect& box) {
  (void)box;
  const float h = world_.interactionRadius();
  const int R = (int)(h * 0.42f + 0.5f);
  const float invV = 1.0f / (0.10f * h);
  const float* x = world_.xs();
  const float* y = world_.ys();
  const float* vx = world_.vxs();
  const float* vy = world_.vys();
  const float* rho = world_.densities();
  const float r1 = world_.restDensity() * 0.92f, r2 = world_.restDensity() * 0.60f;
  // 色: 速さ（流れ・しぶき）と密度（水面・跳ねた粒は密度が低い）で明るくする。
  // 暗い粒を先に、明るい粒（泡・水面）を後に描くと、白い縁と泡が上に見える
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < world_.count(); ++i) {
      const float sp2 = (vx[i] * vx[i] + vy[i] * vy[i]) * invV * invV;
      int lvl = sp2 < 1.0f ? 0 : (sp2 < 4.0f ? 1 : (sp2 < 9.0f ? 2 : (sp2 < 16.0f ? 3 : 4)));
      if (rho[i] < r1) ++lvl;
      if (rho[i] < r2) ++lvl;
      if (lvl > 5) lvl = 5;
      if ((pass == 0) != (lvl < 2)) continue;
      g.fillCircle((int)x[i], (int)y[i], R, kWater[lvl]);
    }
  }
  const Toy* t = world_.toys();
  for (int i = 0; i < 64; ++i)
    if (t[i].alive) drawToy(g, t[i], box);
  for (const auto& f : fx_) {
    if (!f.on) continue;
    const int r = (int)((6 + 22 * f.t) * lay_.scale);
    const uint16_t c = blend565(f.c, kBg, (uint8_t)(f.t * 255));
    g.drawCircle((int)f.x, (int)f.y, r, c);
    g.drawCircle((int)f.x, (int)f.y, r / 2, c);
  }
}

// 回した点
static inline void rot(float c, float s, float x, float y, float ox, float oy, int& rx, int& ry) {
  rx = (int)(ox + x * c - y * s);
  ry = (int)(oy + x * s + y * c);
}

void App::drawToy(Gfx& g, const Toy& t, Rect& box) {
  (void)box;
  const ToyKind& k = toyKind(t.kind);
  const float c = cosf(t.ang), s = sinf(t.ang);
  const float r = t.r;
  const float X = t.x, Y = t.y;
  const uint16_t col = k.color, acc = k.accent;
  int ax, ay, bx, by, cx, cy;
  auto poly = [&](int n, float rad, float phase) {  // 正多角形（中心から三角形を並べる）
    for (int i = 0; i < n; ++i) {
      float a0 = phase + 6.2831853f * i / n, a1 = phase + 6.2831853f * (i + 1) / n;
      rot(c, s, cosf(a0) * rad, sinf(a0) * rad, X, Y, ax, ay);
      rot(c, s, cosf(a1) * rad, sinf(a1) * rad, X, Y, bx, by);
      g.fillTriangle((int)X, (int)Y, ax, ay, bx, by, col);
    }
  };
  switch (k.shape) {
    case Shape::Ball:
      g.fillCircle((int)X, (int)Y, (int)r, col);
      rot(c, s, 0, -r * 0.55f, X, Y, ax, ay);
      rot(c, s, 0, r * 0.55f, X, Y, bx, by);
      g.drawLine(ax, ay, bx, by, acc);
      rot(c, s, r * 0.5f, 0, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.22f) + 1, acc);
      break;
    case Shape::Box: {
      const float q = r * 0.86f;
      rot(c, s, -q, -q, X, Y, ax, ay);
      rot(c, s, q, -q, X, Y, bx, by);
      rot(c, s, q, q, X, Y, cx, cy);
      int dx, dy;
      rot(c, s, -q, q, X, Y, dx, dy);
      g.fillTriangle(ax, ay, bx, by, cx, cy, col);
      g.fillTriangle(ax, ay, cx, cy, dx, dy, col);
      rot(c, s, -q * 0.4f, -q * 0.4f, X, Y, ax, ay);
      rot(c, s, q * 0.4f, q * 0.4f, X, Y, bx, by);
      g.drawLine(ax, ay, bx, by, acc);
      rot(c, s, q * 0.4f, -q * 0.4f, X, Y, ax, ay);
      rot(c, s, -q * 0.4f, q * 0.4f, X, Y, bx, by);
      g.drawLine(ax, ay, bx, by, acc);
      break;
    }
    case Shape::Tri: poly(3, r * 1.12f, -1.5708f); g.fillCircle((int)X, (int)Y, (int)(r * 0.2f) + 1, acc); break;
    case Shape::Star:
      for (int i = 0; i < 5; ++i) {
        float a0 = -1.5708f + 6.2831853f * i / 5, am = a0 + 6.2831853f / 10, a1 = a0 + 6.2831853f / 5;
        rot(c, s, cosf(a0) * r * 1.2f, sinf(a0) * r * 1.2f, X, Y, ax, ay);
        rot(c, s, cosf(am) * r * 0.5f, sinf(am) * r * 0.5f, X, Y, bx, by);
        rot(c, s, cosf(a1) * r * 1.2f, sinf(a1) * r * 1.2f, X, Y, cx, cy);
        g.fillTriangle((int)X, (int)Y, ax, ay, bx, by, col);
        g.fillTriangle((int)X, (int)Y, bx, by, cx, cy, col);
      }
      g.fillCircle((int)X, (int)Y, (int)(r * 0.22f) + 1, acc);
      break;
    case Shape::Heart:
      rot(c, s, -r * 0.45f, -r * 0.22f, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.52f), col);
      rot(c, s, r * 0.45f, -r * 0.22f, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.52f), col);
      rot(c, s, -r * 0.95f, -r * 0.05f, X, Y, ax, ay);
      rot(c, s, r * 0.95f, -r * 0.05f, X, Y, bx, by);
      rot(c, s, 0, r * 1.0f, X, Y, cx, cy);
      g.fillTriangle(ax, ay, bx, by, cx, cy, col);
      rot(c, s, -r * 0.45f, -r * 0.35f, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.15f) + 1, acc);
      break;
    case Shape::Diamond: {
      rot(c, s, 0, -r * 1.2f, X, Y, ax, ay);
      rot(c, s, r * 0.78f, 0, X, Y, bx, by);
      rot(c, s, 0, r * 1.2f, X, Y, cx, cy);
      int dx, dy;
      rot(c, s, -r * 0.78f, 0, X, Y, dx, dy);
      g.fillTriangle(ax, ay, bx, by, cx, cy, col);
      g.fillTriangle(ax, ay, cx, cy, dx, dy, col);
      g.drawLine(dx, dy, bx, by, acc);
      break;
    }
    case Shape::Hex: poly(6, r * 1.05f, 0); g.drawCircle((int)X, (int)Y, (int)(r * 0.45f), acc); break;
    case Shape::Ring: {
      g.fillArc((int)X, (int)Y, (int)r, (int)(r * 0.52f), 0, 360, col);
      const float a = t.ang * 57.29578f;
      g.fillArc((int)X, (int)Y, (int)r, (int)(r * 0.52f), a, a + 40, acc);
      break;
    }
    case Shape::Duck:
      rot(c, s, r * 0.12f, r * 0.22f, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.82f), col);
      rot(c, s, -r * 0.42f, -r * 0.48f, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.5f), col);
      rot(c, s, -r * 0.85f, -r * 0.55f, X, Y, bx, by);
      rot(c, s, -r * 1.2f, -r * 0.38f, X, Y, cx, cy);
      {
        int dx, dy;
        rot(c, s, -r * 0.85f, -r * 0.3f, X, Y, dx, dy);
        g.fillTriangle(bx, by, cx, cy, dx, dy, rgb565(255, 140, 30));
      }
      rot(c, s, -r * 0.5f, -r * 0.6f, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.1f) + 1, rgb565(20, 20, 30));
      break;
    case Shape::Fish:
      rot(c, s, r * 0.15f, 0, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.72f), col);
      rot(c, s, -r * 0.45f, 0, X, Y, ax, ay);
      rot(c, s, -r * 1.15f, -r * 0.6f, X, Y, bx, by);
      rot(c, s, -r * 1.15f, r * 0.6f, X, Y, cx, cy);
      g.fillTriangle(ax, ay, bx, by, cx, cy, col);
      rot(c, s, r * 0.45f, -r * 0.18f, X, Y, ax, ay);
      g.fillCircle(ax, ay, (int)(r * 0.12f) + 1, acc);
      break;
    default: g.fillCircle((int)X, (int)Y, (int)r, col); break;
  }
  // 素材の印: 金属・ガラス・鈴は光、風船はひも
  switch (k.material) {
    case Material::Metal:
    case Material::Glass:
    case Material::Bell:
      g.fillCircle((int)(X - r * 0.35f), (int)(Y - r * 0.4f), (int)(r * 0.16f) + 1, rgb565(255, 255, 255));
      break;
    case Material::Balloon: {
      int ex, ey;
      rot(c, s, 0, r * 1.0f, X, Y, ex, ey);
      int fx2, fy2;
      rot(c, s, r * 0.2f, r * 1.7f, X, Y, fx2, fy2);
      g.drawLine(ex, ey, fx2, fy2, rgb565(220, 220, 220));
      break;
    }
    default: break;
  }
  if (t.bornFx > 0) {  // 出てきたときの光の輪
    const float f = t.bornFx;
    const int rr = (int)(r * (1.2f + (1.0f - f) * 1.3f));
    g.drawCircle((int)X, (int)Y, rr, blend565(kBg, rgb565(255, 255, 255), (uint8_t)(f * 255)));
  }
}

void App::drawHud(Gfx& g, Rect& box) {
  (void)box;
  const int W = lay_.w, H = lay_.h;
  if (now_ < toastUntil_) {
    const int y = lay_.round ? (int)(H * 0.20f) : 16;
    const int px = lay_.round ? 28 : 16;
    const int w = textW(toast_, px);
    g.fillRoundRect(W / 2 - w / 2 - 6, y - px / 2 - 5, w + 12, px + 10, (px + 10) / 2, rgb565(20, 28, 56));
    g.drawText(W / 2, y, toast_, px, kText, Align::Center);
  }
  if (set_.showStats) {
    char buf[64];
    snprintf(buf, sizeof(buf), "水 %d/%d  %.0ffps  物理 %.1fms", world_.count(), world_.limit(), fps_, physMs_);
    const int y = lay_.round ? (int)(H * 0.82f) : H - (lay_.hasKeys ? 10 : kZoneH + 10);
    g.drawText(W / 2, y, buf, lay_.round ? 22 : 12, kDim, Align::Center);
  }
}

void App::drawButtonsHint(Gfx& g, Rect& box) {
  (void)box;
  const int W = lay_.w, H = lay_.h;
  const bool show = now_ < hintUntil_;
  static const char* const kLabels[3] = {"おもちゃ", "水", "片付け"};
  for (int i = 0; i < 3; ++i) {
    const int cx = W * (2 * i + 1) / 6;
    const bool down = btn_[i].down;
    if (show || down) {
      const uint16_t bg = down ? rgb565(40, 70, 130) : rgb565(18, 26, 52);
      g.fillRoundRect(cx - W / 6 + 4, H - kZoneH + 6, W / 3 - 8, kZoneH - 10, 8, bg);
      g.drawText(cx, H - kZoneH / 2 + 1, kLabels[i], 14, down ? kText : kDim, Align::Center);
    } else {
      g.fillRoundRect(cx - 14, H - 5, 28, 3, 1, kRim);  // 消えている間も場所の印だけ出す
    }
  }
}

void App::drawMenu(Gfx& g) {
  const int W = lay_.w, H = lay_.h;
  const bool rnd = lay_.round;
  const float s = rnd ? 1.6f : 1.0f;
  g.drawText(W / 2, (int)(rnd ? H * 0.14f : 14), "設定", (int)(16 * s), kAccent, Align::Center);
  char l[48], v[48];
  const int cy = H / 2;
  for (int d = -1; d <= 1; ++d) {
    const int idx = (menuSel_ + d + itemCount_ * 4) % itemCount_;
    itemText(items_[idx], l, sizeof l, v, sizeof v);
    if (d == 0) {
      const int bw = (int)(rnd ? W * 0.80f : W - 24), bh = (int)(56 * s);
      g.fillRoundRect(W / 2 - bw / 2, cy - bh / 2, bw, bh, (int)(12 * s), rgb565(24, 44, 92));
      g.drawText(W / 2, cy - (int)(12 * s), l, (int)(20 * s), kText, Align::Center);
      g.drawText(W / 2, cy + (int)(14 * s), v, (int)(16 * s), kAccent, Align::Center);
    } else {
      const int y = cy + d * (int)(50 * s);
      g.drawText(W / 2, y, l, (int)(15 * s), kDim, Align::Center);
    }
  }
  if (lay_.hasKeys) {
    g.drawText(W / 2, (int)(H * 0.87f), "A 次へ・B 変える・A+B 閉じる", (int)(13 * s), kDim, Align::Center);
  } else {
    static const char* const kLabels[3] = {"▲ 前", "変える", "▼ 次"};
    for (int i = 0; i < 3; ++i) {
      const int cx = W * (2 * i + 1) / 6;
      const bool down = btn_[i].down;
      g.fillRoundRect(cx - W / 6 + 4, H - kZoneH + 6, W / 3 - 8, kZoneH - 10, 8, down ? rgb565(40, 70, 130) : rgb565(18, 26, 52));
      g.drawText(cx, H - kZoneH / 2 + 1, kLabels[i], 14, kText, Align::Center);
    }
  }
}

void App::drawCalib(Gfx& g) {
  const int W = lay_.w, H = lay_.h;
  const bool rnd = lay_.round;
  const float s = rnd ? 1.6f : 1.0f;
  const bool first = mode_ == Mode::CalibDown;
  g.drawText(W / 2, (int)(H * (rnd ? 0.22f : 0.12f)), first ? "傾きを合わせる 1/2" : "傾きを合わせる 2/2", (int)(16 * s), kAccent, Align::Center);
  g.drawText(W / 2, (int)(H * (rnd ? 0.33f : 0.26f)), first ? "画面の「下」の辺を下にして" : "画面の「右」の辺を下にして", (int)(15 * s), kText, Align::Center);
  g.drawText(W / 2, (int)(H * (rnd ? 0.41f : 0.36f)), "立てて持ち、どこかを押す", (int)(15 * s), kText, Align::Center);
  // 下（または右）を指す矢印
  const int cx = W / 2, cy = (int)(H * 0.62f), a = (int)(26 * s);
  if (first) g.fillTriangle(cx - a, cy - a / 2, cx + a, cy - a / 2, cx, cy + a, kAccent);
  else g.fillTriangle(cx - a / 2, cy - a, cx - a / 2, cy + a, cx + a, cy, kAccent);
  char buf[48];
  float gx, gy;
  mapTilt(ax_, ay_, gx, gy);
  snprintf(buf, sizeof buf, "いまの重力 x %+.2f  y %+.2f", gx, gy);
  g.drawText(W / 2, (int)(H * (rnd ? 0.80f : 0.84f)), buf, (int)(12 * s), kDim, Align::Center);
  g.drawText(W / 2, (int)(H * (rnd ? 0.87f : 0.93f)), lay_.hasKeys ? "A+B でやめる" : "電源キーでやめる", (int)(12 * s), kDim, Align::Center);
}

}  // namespace sb
