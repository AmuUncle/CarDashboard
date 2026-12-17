#pragma once
// 驾驶员表盘三态插画 DRVF v1 运行时解码器。
// 资源 driverFacesBin 由 tools/driver_pack.py 从 res/driver 生成，编进 app rodata。
// 与 AppsIcons 同构，但无 alpha：底色纯白与表盘一致，白色 run 直接跳过（不写像素），
// 只把非白像素的 RGB565 写进 framebuffer；边缘近白像素按原色保留，过渡平滑。
//   DRVF v1：header16 + index(count×8) + per-face RLE
//   run header: bit7=0 → 白/跳过(len=(b&0x7f)+1)；bit7=1 → 不透明，后跟 RGB565 小端 2B
//   run 不跨行，x 到 size 后换行。
#include "../resources/driver_faces.h"

namespace DriverFaces {

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline int count() { return rd16(driverFacesBin + 6); }
inline int size()  { return rd16(driverFacesBin + 8); }

// 解码第 idx 个插画，左上角放到 (dx,dy)，非白像素直接写 framebuffer。
// fbW/fbH 为目标画布尺寸，用于裁剪。调用方需先把目标区域填白。
inline void draw(int idx, int dx, int dy, uint16_t *fb, int fbW, int fbH) {
  if (idx < 0 || idx >= count()) return;
  const uint8_t *base = driverFacesBin;
  const int ib = DRVF_HEADER_BYTES + idx * DRVF_INDEX_BYTES;
  uint32_t off = rd32(base + ib);
  uint32_t len = rd32(base + ib + 4);
  const uint8_t *p = base + off;
  const uint8_t *end = base + off + len;
  const int S = size();
  int x = 0, y = 0;
  while (p < end && y < S) {
    const uint8_t hb = *p++;
    const int run = (hb & 0x7F) + 1;
    if (hb & 0x80) {
      const uint16_t color = rd16(p);
      p += 2;
      for (int k = 0; k < run; ++k) {
        const int sx = dx + x, sy = dy + y;
        if (sx >= 0 && sx < fbW && sy >= 0 && sy < fbH) {
          fb[(size_t)sy * fbW + sx] = color;
        }
        if (++x >= S) { x = 0; ++y; }
        if (y >= S) break;
      }
    } else {
      for (int k = 0; k < run; ++k) {
        if (++x >= S) { x = 0; ++y; }
        if (y >= S) break;
      }
    }
  }
}

} // namespace DriverFaces
