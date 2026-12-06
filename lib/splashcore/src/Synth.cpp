#include "Synth.h"
#include <math.h>
#include <string.h>

namespace sb {

namespace {
constexpr int kSinN = 1024;
float g_sin[kSinN + 1];
bool g_sinReady = false;

inline float sin01(float ph) {  // ph は 0..1（範囲外も可）
  ph -= (float)(int)ph;
  if (ph < 0) ph += 1.0f;
  float f = ph * kSinN;
  int i = (int)f;
  float t = f - i;
  return g_sin[i] + (g_sin[i + 1] - g_sin[i]) * t;
}

// 1/e になるまでの秒 → 1 標本あたりの倍率
inline float decayMul(float seconds, float sr) {
  if (seconds < 0.002f) seconds = 0.002f;
  return expf(-1.0f / (seconds * sr));
}
}  // namespace

void Synth::init(int sampleRate) {
  sr_ = sampleRate;
  invSr_ = 1.0f / sampleRate;
  if (!g_sinReady) {
    for (int i = 0; i <= kSinN; ++i) g_sin[i] = sinf(6.2831853f * i / kSinN);
    g_sinReady = true;
  }
  for (auto& v : v_) v.on = false;
  head_ = tail_ = 0;
}

float Synth::rnd() {
  seed_ ^= seed_ << 13;
  seed_ ^= seed_ >> 17;
  seed_ ^= seed_ << 5;
  return (seed_ >> 8) * (1.0f / 16777216.0f);
}
float Synth::noiseSample() { return rnd() * 2.0f - 1.0f; }

// ---- 画面の側 -------------------------------------------------------------------------------
void Synth::push(const Event& e) {
  while (__atomic_exchange_n(&pushLock_, 1, __ATOMIC_ACQUIRE)) {
  }
  uint32_t h = head_;
  uint32_t next = (h + 1) % kRing;
  if (next != __atomic_load_n(&tail_, __ATOMIC_ACQUIRE)) {  // あふれたら捨てる（音が 1 つ欠けるだけ）
    ring_[h] = e;
    __atomic_store_n(&head_, next, __ATOMIC_RELEASE);
  }
  __atomic_store_n(&pushLock_, 0, __ATOMIC_RELEASE);
}

void Synth::triggerToy(int kind, float vol) { push({Ev::Toy, (uint8_t)kind, vol, 0}); }
void Synth::triggerBubble(float vol, float size01) { push({Ev::Bubble, 0, vol, size01}); }
void Synth::triggerSplash(float vol) { push({Ev::Splash, 0, vol, 0}); }
void Synth::triggerSpawn(int kind) { push({Ev::Spawn, (uint8_t)kind, 1.0f, 0}); }
void Synth::triggerClear() { push({Ev::Clear, 0, 1.0f, 0}); }
void Synth::triggerUi(int tone) { push({Ev::Ui, (uint8_t)tone, 1.0f, 0}); }
void Synth::triggerDrip(float vol, float pitch01) { push({Ev::Drip, 0, vol, pitch01}); }
void Synth::triggerTick(int kind, float vol) { push({Ev::Tick, (uint8_t)kind, vol, 0}); }

int Synth::activeVoices() const {
  int n = 0;
  for (const auto& v : v_) n += v.on ? 1 : 0;
  return n;
}

// ---- 音の側 ---------------------------------------------------------------------------------
Synth::Voice* Synth::alloc(uint8_t prio) {
  for (auto& v : v_)
    if (!v.on) return &v;
  // 空きが無ければ、優先度が低く・小さい音を奪う
  Voice* best = nullptr;
  float bestScore = 1e9f;
  for (auto& v : v_) {
    if (v.prio > prio) continue;
    float score = v.amp + v.prio * 10.0f;
    if (score < bestScore) {
      bestScore = score;
      best = &v;
    }
  }
  return best;
}

void Synth::startSpec(const SoundSpec& s, float vol, uint8_t prio, float pitchMul) {
  Voice* v = alloc(prio);
  if (!v) return;
  *v = Voice();
  v->on = true;
  v->prio = prio;
  v->wave = s.wave;
  float f = s.freq * pitchMul;
  if (f > sr_ * 0.45f) f = sr_ * 0.45f;
  v->inc = f * invSr_;
  v->incMul = powf(s.sweep > 0.01f ? s.sweep : 0.01f, invSr_);
  v->peak = vol;
  v->amp = vol;
  v->ampMul = decayMul(s.decay, (float)sr_);
  v->attackLen = sr_ / 500;  // 2 ms（ぷつっと鳴らないように）
  v->fmRatio = s.fmRatio;
  v->fmIdx = s.fmIndex;
  v->fmIdxMul = decayMul(s.decay * 0.5f, (float)sr_);
  v->noise = s.noise;
  v->lpC = 0.35f;
  v->vibInc = s.vibRate * invSr_;
  v->vibDepth = s.vibDepth;
  v->second = s.second;
  v->amp2 = s.second > 0 ? 0.5f : 0.0f;
  v->amp2Mul = decayMul(s.decay * 0.6f, (float)sr_);
}

void Synth::startBubble(float vol, float size01) {
  Voice* v = alloc(0);
  if (!v) return;
  *v = Voice();
  v->on = true;
  v->prio = 0;
  v->wave = Wave::Bubble;
  // 泡の音は van den Doel (2005)「Physically based models for liquid sounds」に合わせる:
  //  高さ f = 3/半径（ミナールト）。水の跳ねで出る泡は 1〜3mm が多いので 1〜3.5kHz が中心、大きい泡はまれ。
  //  減衰 d = 0.043 f + 0.0014 f^1.5 [1/s]（1kHz で時定数 ~11ms、3kHz で ~3ms。すぐ消える「ぷちっ」）。
  //  高さの上がり方は d の 0.1 倍（ξ）。0.1.0 は時定数 25〜65ms・380Hz〜で 0.3 秒ほど鳴り、「ポヨポヨ」に聞こえた。
  const float sz = size01 * size01 * size01;           // 小さい泡ほど多い
  // 12/06「パチパチがでかい」: 高い泡は耳につくので 0.8〜2.6kHz に下げ、立ち上がりを 3ms にして「ぷつ」の角を丸める
  const float f = 800.0f + (1.0f - sz) * 1600.0f + rnd() * 200.0f;
  const float d = 0.043f * f + 0.0014f * f * sqrtf(f);
  v->inc = f * invSr_;
  v->incMul = expf(0.1f * d * invSr_);
  v->peak = vol;
  v->amp = vol;
  v->ampMul = expf(-d * invSr_);
  v->attackLen = sr_ * 3 / 1000;
}

// オイルタイマーのしずく: 泡の音（van den Doel 2005）と同じ式で、粘る液の大きめのしずくに合わせて低く（350〜1250Hz）、
//  少し長く（減衰を 0.6 倍）、立ち上がりを 5ms にして丸くする。水の「ぷちっ」より「ぽちゃ・ぽこ」に聞こえる
void Synth::startDrip(float vol, float pitch01) {
  Voice* v = alloc(0);
  if (!v) return;
  *v = Voice();
  v->on = true;
  v->prio = 0;
  v->wave = Wave::Bubble;
  const float p = pitch01 < 0 ? 0 : (pitch01 > 1 ? 1 : pitch01);
  const float f = 350.0f + p * 850.0f + rnd() * 50.0f;
  const float d = 0.6f * (0.043f * f + 0.0014f * f * sqrtf(f));
  v->inc = f * invSr_;
  v->incMul = expf(0.14f * d * invSr_);
  v->peak = vol;
  v->amp = vol;
  v->ampMul = expf(-d * invSr_);
  v->attackLen = sr_ * 5 / 1000;
}

void Synth::startNoiseBurst(float vol, float decay, float cutoff, float sweep) {
  Voice* v = alloc(1);
  if (!v) return;
  *v = Voice();
  v->on = true;
  v->prio = 1;
  v->wave = Wave::Noise;
  v->peak = vol;
  v->amp = vol;
  v->ampMul = decayMul(decay, (float)sr_);
  v->attackLen = sr_ / 300;
  v->lpC = cutoff;
  v->inc = 0;
  v->incMul = powf(sweep, invSr_);  // Noise では lpC にかける
}

void Synth::handle(const Event& e) {
  switch (e.type) {
    case Ev::Toy: {
      const ToyKind& k = toyKind(e.kind);
      // 強くぶつかるほど少し高く・大きく
      float pm = 0.97f + 0.06f * e.vol;
      startSpec(k.sound, 0.10f + 0.32f * e.vol, 1, pm);  // 12/06「うるさい」でさらに下げた（弱い当たりは約 -5dB）  // 12/06 利用者「少し下げて」で約 3dB 下げた
      break;
    }
    case Ev::Bubble: startBubble(0.05f + 0.12f * e.vol, e.p); break;
    case Ev::Splash: {
      startNoiseBurst(0.20f + 0.30f * e.vol, 0.06f + 0.10f * e.vol, 0.55f, 0.3f);
      int n = 2 + (int)(e.vol * 4);
      for (int i = 0; i < n; ++i) startBubble(0.04f + 0.10f * e.vol * rnd(), rnd());
      break;
    }
    case Ev::Spawn: {
      const ToyKind& k = toyKind(e.kind);
      SoundSpec pop = {Wave::Sine, 500.0f, 3.5f, 0.05f, 0, 0, 0, 0, 0, 0};
      startSpec(pop, 0.35f, 1, 1.0f);
      // 自分の音を高めに小さく 1 回（何が出たか耳でも分かる）
      startSpec(k.sound, 0.25f, 1, 1.5f);
      break;
    }
    case Ev::Clear: startNoiseBurst(0.45f, 0.35f, 0.08f, 6.0f); break;
    // オイルタイマーの音は、水の泡（0.05〜0.17）より小さく（12/06「パチパチがでかい」に合わせる）
    case Ev::Drip: startDrip(0.03f + 0.07f * e.vol, e.p); break;
    case Ev::Tick: {
      if (e.kind == 0) {  // 水車: 小さな木の「カタ」
        SoundSpec s = {Wave::Sine, 950.0f + 250.0f * rnd(), 0.7f, 0.012f, 0, 0, 0, 0, 0, 0};
        startSpec(s, 0.02f + 0.04f * e.vol, 0, 1.0f);
      } else {            // シーソー: 「カコン」
        SoundSpec s = {Wave::Sine, 520.0f, 0.75f, 0.045f, 0, 0, 0, 0, 0, 0};
        startSpec(s, 0.06f + 0.08f * e.vol, 0, 1.0f);
      }
      break;
    }
    case Ev::Ui: {
      static const float kUi[4] = {1200.0f, 900.0f, 1600.0f, 600.0f};
      SoundSpec s = {Wave::Sine, kUi[e.kind & 3], 1.0f, 0.03f, 0, 0, 0, 0, 0, 0};
      startSpec(s, 0.35f, 1, 1.0f);
      break;
    }
  }
}

void Synth::render(int16_t* out, int n) {
  // 届いた知らせを処理する
  uint32_t head = __atomic_load_n(&head_, __ATOMIC_ACQUIRE);
  while (tail_ != head) {
    handle(ring_[tail_]);
    __atomic_store_n(&tail_, (tail_ + 1) % kRing, __ATOMIC_RELEASE);
  }

  const float vol = volume_;
  const bool waterOn = waterOn_;
  const float target = waterOn ? waterTarget_ : 0.0f;

  // 流れに応じた泡（ちゃぷちゃぷ）。ブロック単位で決める
  water_ += (target - water_) * 0.15f;
  if (waterOn && water_ > 0.03f) {
    bubbleAcc_ += water_ * water_ * 35.0f * n * invSr_;  // 強い流れで 1 秒に最大 35 個（主役は雑音の「じゃばじゃば」。泡は粒立ち）
    while (bubbleAcc_ >= 1.0f) {
      bubbleAcc_ -= 1.0f;
      startBubble(0.02f + 0.08f * water_ * rnd(), rnd());
    }
  }

  // 水の雑音: 流れが強いほど明るく・大きい。粒ごとに音量を揺らして「じゃばじゃば」にする
  const float c1 = 0.05f + 0.35f * water_;
  const float c2 = 0.01f + 0.02f * water_;
  const int grainMin = sr_ / 40, grainSpan = sr_ / 15;

  for (int i = 0; i < n; ++i) {
    float mix = 0.0f;

    if (water_ > 0.002f) {
      if (--wGrainLeft_ <= 0) {
        wGrainLeft_ = grainMin + (int)(rnd() * grainSpan);
        wGainTarget_ = 0.25f + 0.75f * rnd() * rnd();
      }
      wGain_ += (wGainTarget_ - wGain_) * 0.002f;
      float w = noiseSample();
      wLp1_ += c1 * (w - wLp1_);
      wLp2_ += c2 * (wLp1_ - wLp2_);
      wLp3_ += 0.2f * ((wLp1_ - wLp2_) - wLp3_);
      mix += wLp3_ * water_ * wGain_ * 0.6f;  // 12/06 利用者「水面の音を少し下げて」
    }

    for (auto& v : v_) {
      if (!v.on) continue;
      float env = v.amp;
      if (v.attack < v.attackLen) {
        env *= (float)v.attack / v.attackLen;
        ++v.attack;
      }
      float inc = v.inc;
      if (v.vibDepth > 0) {
        v.vibPh += v.vibInc;
        if (v.vibPh >= 1) v.vibPh -= 1;
        inc *= 1.0f + v.vibDepth * sin01(v.vibPh);
      }
      float s = 0;
      switch (v.wave) {
        case Wave::Sine:
        case Wave::Bubble: s = sin01(v.ph); break;
        case Wave::Square: s = v.ph < 0.5f ? 0.6f : -0.6f; break;
        case Wave::Tri: s = v.ph < 0.5f ? (4.0f * v.ph - 1.0f) : (3.0f - 4.0f * v.ph); break;
        case Wave::Saw: s = (2.0f * v.ph - 1.0f) * 0.6f; break;
        case Wave::Fm:
          v.fmPh += inc * v.fmRatio;
          if (v.fmPh >= 1) v.fmPh -= (float)(int)v.fmPh;
          s = sin01(v.ph + v.fmIdx * 0.159f * sin01(v.fmPh));
          v.fmIdx *= v.fmIdxMul;
          break;
        case Wave::Noise:
          v.lp += v.lpC * (noiseSample() - v.lp);
          s = v.lp;
          v.lpC *= v.incMul;
          if (v.lpC > 0.9f) v.lpC = 0.9f;
          break;
      }
      if (v.second > 0) {
        v.ph2 += inc * v.second;
        if (v.ph2 >= 1) v.ph2 -= (float)(int)v.ph2;
        s += v.amp2 * sin01(v.ph2);
        v.amp2 *= v.amp2Mul;
      }
      if (v.noise > 0 && v.wave != Wave::Noise) {
        v.lp += v.lpC * (noiseSample() - v.lp);
        s = s * (1.0f - v.noise) + v.lp * v.noise * 2.0f;
      }
      mix += s * env;
      v.ph += inc;
      if (v.ph >= 1) v.ph -= (float)(int)v.ph;
      if (v.wave != Wave::Noise) {
        v.inc *= v.incMul;
        if (v.inc > 0.45f) v.inc = 0.45f;
      }
      v.amp *= v.ampMul;
      ++v.age;
      if (v.amp < 0.0005f) v.on = false;
    }

    mix *= vol;
    // やわらかい頭打ち（音が割れない）
    // 0.8 を超えた分だけ tanh で縮める（超えないときは計算しない）
    if (mix > 0.8f) mix = 0.8f + 0.18f * tanhf((mix - 0.8f) * 5.0f);
    else if (mix < -0.8f) mix = -0.8f - 0.18f * tanhf((-mix - 0.8f) * 5.0f);
    out[i] = (int16_t)(mix * 32000.0f);
  }
}

}  // namespace sb
