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
