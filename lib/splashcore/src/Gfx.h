// SplashBox - 描画の口（機器では M5GFX、PC ではソフトの描画で同じ絵を出す）。
// 形は ChaosWatch（souten-yd/ChaosWatch, MIT）の gfx/Gfx.h にならい、文字の描画を足した。
// 色は RGB565。角度は度で 0 = 3 時、時計回り。
#pragma once
#include <stdint.h>

namespace sb {

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// 2 色を混ぜる（t: 0 = a、255 = b）
inline uint16_t blend565(uint16_t a, uint16_t b, uint8_t t) {
  int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
  int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
  int r = ar + (((br - ar) * t) >> 8);
  int g = ag + (((bg - ag) * t) >> 8);
  int bl = ab + (((bb - ab) * t) >> 8);
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

enum class Align : uint8_t { Left, Center, Right };

// 作り置きの画像（おもちゃ）の透過色。この色の画素は貼られない（絵の側はこの色を使わない）
constexpr uint16_t kImageKey = 0xF81F;

class Gfx {
 public:
  virtual ~Gfx() {}
  virtual int width() const = 0;
  virtual int height() const = 0;
  virtual void fillRect(int x, int y, int w, int h, uint16_t c) = 0;
  virtual void drawCircle(int x, int y, int r, uint16_t c) = 0;
  virtual void fillCircle(int x, int y, int r, uint16_t c) = 0;
  virtual void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) = 0;
  virtual void fillArc(int x, int y, int r0, int r1, float a0, float a1, uint16_t c) = 0;
  virtual void drawLine(int x0, int y0, int x1, int y1, uint16_t c) = 0;
  virtual void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) = 0;
  // 文字（UTF-8）。px は文字の高さ（機器は近い大きさの日本語フォントを選ぶ）。y は文字の上下の中央
  virtual void drawText(int x, int y, const char* s, int px, uint16_t c, Align a) = 0;
  // 描く範囲を絞る（その外は描かれない）
  virtual void setClip(int x, int y, int w, int h) = 0;
  virtual void clearClip() = 0;

  // ---- 速く描くための口（0.2.0。機器の版が無ければふつうの描き方へ落ちる）----
  // 範囲の中だと分かっている四角（呼ぶ側が画面と setClip の範囲へ切ってから渡す）。水と背景を行ごとの区間で塗るのに使い、
  // 1 フレームに千回ほど呼ぶので、機器では切り取りの確認を省いた口へつなぐ
  virtual void fillSpan(int x, int y, int w, int h, uint16_t c) { fillRect(x, y, w, h, c); }
  // 画像を作り置く（RGB565・w×h・kImageKey は透過）。戻り値は番号（負 = 作れない）。px は呼んだあと捨ててよい。
  // 機器では PSRAM に置く。おもちゃの絵は種類ごとに 1 回だけ描いて、フレームでは回して貼るだけにする
  virtual int createImage(int w, int h, const uint16_t* px) { (void)w; (void)h; (void)px; return -1; }
  // 画像の中心を (cx,cy) に置き、angleDeg（時計回り）だけ回し、横 zx・縦 zy 倍（画像の軸で）にして貼る
  virtual void drawImage(int id, float cx, float cy, float angleDeg, float zx, float zy) {
    (void)id; (void)cx; (void)cy; (void)angleDeg; (void)zx; (void)zy;
  }
  // ---- 0.3.0（オイルタイマー）----
  // 呼ぶ側が組み立てた画素（RGB565・w×h・すき間なく並んだもの）をそのまま置く。透過なし。範囲は画面の中に収まっていること。
  // しずくと背景を 1 つの並びにまとめてから 1 回で出すのに使う。機器の版が無ければ、同じ色の続きごとに四角で塗る（遅い）
  virtual void pushPixels(int x, int y, int w, int h, const uint16_t* px) {
    for (int r = 0; r < h; ++r, px += w)
      for (int a = 0; a < w;) {
        int b = a + 1;
        while (b < w && px[b] == px[a]) ++b;
        fillRect(x + a, y + r, b - a, 1, px[a]);
        a = b;
      }
  }
};

// 1 フレームで描き直した範囲（機器はここだけ画面へ送る）
struct Rect {
  int x0 = 0, y0 = 0, x1 = -1, y1 = -1;  // 含む端。空なら x1 < x0
  bool empty() const { return x1 < x0 || y1 < y0; }
  void add(int x, int y, int r) {
    if (empty()) { x0 = x - r; y0 = y - r; x1 = x + r; y1 = y + r; return; }
    if (x - r < x0) x0 = x - r;
    if (y - r < y0) y0 = y - r;
    if (x + r > x1) x1 = x + r;
    if (y + r > y1) y1 = y + r;
  }
  void add(const Rect& o) {
    if (o.empty()) return;
    if (empty()) { *this = o; return; }
    if (o.x0 < x0) x0 = o.x0;
    if (o.y0 < y0) y0 = o.y0;
    if (o.x1 > x1) x1 = o.x1;
    if (o.y1 > y1) y1 = o.y1;
  }
  void clamp(int w, int h) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w - 1) x1 = w - 1;
    if (y1 > h - 1) y1 = h - 1;
  }
};

}  // namespace sb
