#pragma once
// 应用中心图标 APPI v1 运行时解码器。
// 资源 appsIconsBin 由 tools/apps_pack.py 从 res/apps/*.png 生成，编进 app rodata。
// 与 DogPack 不同：图标随 app 一起 XIP，不从分区读取，解码后直接写 framebuffer，
// 无需 PSRAM 缓冲、无需读块 carry（整幅 RLE 常驻 .rodata）。
//   APPI v1：header16 + index(count×8) + per-icon RLE
//   run header: bit7=0 透明(len=(b&0x7f)+1)；bit7=1 不透明，后跟 RGB565 lo/hi + alpha
//   run 不跨行，x 到 size 后换行。
#include "../resources/apps_icons.h"

namespace AppsIcons {

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// 与 dogBlend 同逻辑，独立内联避免依赖 DogPack.h 的 esp_partition/命名空间。
static inline uint16_t blend565(uint16_t a, uint16_t b, int t) {
  if (t >= 255) return b;
  if (t <= 0) return a;
  const int it = 255 - t;
  const int r  = (((a >> 11) & 0x1F) * it + ((b >> 11) & 0x1F) * t + 127) / 255;
  const int g  = (((a >> 5) & 0x3F) * it + ((b >> 5) & 0x3F) * t + 127) / 255;
  const int bl = ((a & 0x1F) * it + (b & 0x1F) * t + 127) / 255;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

inline int count() { return rd16(appsIconsBin + 6); }
inline int size()  { return rd16(appsIconsBin + 8); }

// 解码第 idx 个图标，左上角放到 (dx,dy)，混合到 framebuffer。
// fbW/fbH 为目标画布尺寸，用于裁剪；直接写 RGB565 像素。
inline void drawIcon(int idx, int dx, int dy, uint16_t *fb, int fbW, int fbH) {
  if (idx < 0 || idx >= count()) return;
  const uint8_t *base = appsIconsBin;
  const int ib = APPI_HEADER_BYTES + idx * APPI_INDEX_BYTES;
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
      const uint16_t color = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
      const int alpha = p[2];
      p += 3;
      for (int k = 0; k < run; ++k) {
        const int sx = dx + x, sy = dy + y;
        if (sx >= 0 && sx < fbW && sy >= 0 && sy < fbH) {
          uint16_t *dst = fb + (size_t)sy * fbW + sx;
          *dst = blend565(*dst, color, alpha);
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

// 缩放绘制：把 S×S 源图标缩放到 dstSize×dstSize（最近邻，目标像素去重避免重复混合）。
// 用于"按住缩小"反馈；中心对齐由调用方通过左上角坐标保证。
inline void drawIconScaled(int idx, int dx, int dy, int dstSize, uint16_t *fb, int fbW, int fbH) {
  if (idx < 0 || idx >= count() || dstSize <= 0) return;
  const uint8_t *base = appsIconsBin;
  const int ib = APPI_HEADER_BYTES + idx * APPI_INDEX_BYTES;
  uint32_t off = rd32(base + ib);
  uint32_t len = rd32(base + ib + 4);
  const uint8_t *p = base + off;
  const uint8_t *end = base + off + len;
  const int S = size();
  int x = 0, y = 0;
  int lastTx = -1, lastTy = -1;
  bool hasLast = false;
  while (p < end && y < S) {
    const uint8_t hb = *p++;
    const int run = (hb & 0x7F) + 1;
    if (hb & 0x80) {
      const uint16_t color = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
      const int alpha = p[2];
      p += 3;
      for (int k = 0; k < run; ++k) {
        const int tx = dx + (x * dstSize) / S;
        const int ty = dy + (y * dstSize) / S;
        if (!hasLast || tx != lastTx || ty != lastTy) {
          if (tx >= 0 && tx < fbW && ty >= 0 && ty < fbH) {
            uint16_t *dst = fb + (size_t)ty * fbW + tx;
            *dst = blend565(*dst, color, alpha);
          }
          lastTx = tx; lastTy = ty; hasLast = true;
        }
        if (++x >= S) { x = 0; ++y; }
        if (y >= S) break;
      }
    } else {
      // 透明区不画像素；tx/ty 单调推进，保留去重状态以避免边缘 alpha 被重复混合。
      for (int k = 0; k < run; ++k) {
        if (++x >= S) { x = 0; ++y; }
        if (y >= S) break;
      }
    }
  }
}

} // namespace AppsIcons
