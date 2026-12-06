// 出どころ: souten-yd/ChaosWatch（MIT）host/Png.h をそのまま写した。
// Minimal PNG writer (no dependencies): 8-bit RGB, zlib "stored" blocks (no compression). Host tools only.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <vector>

namespace sb {

inline uint32_t pngCrc(const uint8_t* d, size_t n, uint32_t c = 0xFFFFFFFFu) {
  static uint32_t tab[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; ++i) { uint32_t v = i; for (int k = 0; k < 8; ++k) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1; tab[i] = v; }
    init = true;
  }
  for (size_t i = 0; i < n; ++i) c = tab[(c ^ d[i]) & 255] ^ (c >> 8);
  return c;
}

inline void pngChunk(FILE* f, const char* type, const std::vector<uint8_t>& data) {
  uint8_t len[4] = {(uint8_t)(data.size() >> 24), (uint8_t)(data.size() >> 16), (uint8_t)(data.size() >> 8), (uint8_t)data.size()};
  fwrite(len, 1, 4, f);
  std::vector<uint8_t> td(type, type + 4);
  td.insert(td.end(), data.begin(), data.end());
  fwrite(td.data(), 1, td.size(), f);
  uint32_t crc = ~pngCrc(td.data(), td.size());
  uint8_t c[4] = {(uint8_t)(crc >> 24), (uint8_t)(crc >> 16), (uint8_t)(crc >> 8), (uint8_t)crc};
  fwrite(c, 1, 4, f);
}

inline bool writePng(const char* path, int w, int h, const std::vector<uint8_t>& rgb) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  fwrite(sig, 1, 8, f);
  std::vector<uint8_t> ihdr = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                               (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h, 8, 2, 0, 0, 0};
  pngChunk(f, "IHDR", ihdr);
  std::vector<uint8_t> raw;  // filter byte 0 + the row
  raw.reserve((size_t)h * (w * 3 + 1));
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3, rgb.begin() + (size_t)(y + 1) * w * 3);
  }
  std::vector<uint8_t> z = {0x78, 0x01};
  uint32_t a = 1, b = 0;
  for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
  for (size_t pos = 0; pos < raw.size();) {
    size_t n = raw.size() - pos > 65535 ? 65535 : raw.size() - pos;
    z.push_back(pos + n >= raw.size() ? 1 : 0);
    z.push_back((uint8_t)n); z.push_back((uint8_t)(n >> 8)); z.push_back((uint8_t)~n); z.push_back((uint8_t)(~n >> 8));
    z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
    pos += n;
  }
  uint32_t ad = (b << 16) | a;
  z.push_back((uint8_t)(ad >> 24)); z.push_back((uint8_t)(ad >> 16)); z.push_back((uint8_t)(ad >> 8)); z.push_back((uint8_t)ad);
  pngChunk(f, "IDAT", z);
  pngChunk(f, "IEND", {});
  fclose(f);
  return true;
}

}  // namespace sb
