#pragma once
// PLAN-086 / T-136：小财犬「静态财神 + 图片序列」资源解码器。
// DOG2 v2 多组 sprite 从 dogres data 分区按需解码，逐 run 写 framebuffer：
//   - 变长 RLE：透明 run [len-1][0] 2B；不透明 run [len-1][色索引][alpha] 3B
//   - 不透明像素按 alpha 与 framebuffer 混合（dogBlend），复现 Qt drawPixmap 柔和边缘
//   - 背景 G_BACK 已在 PC 端三合一（img_0001+财神+表壳），满幅不透明，运行时只画动态层
//   - 4 KiB 读块 + carry 缓冲处理跨界 run；矩形裁剪到屏幕边界
//   - 读块优先 PSRAM，失败回退静态 .bss（内部 RAM 紧张）
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <cstring>
#include <cstdlib>

namespace DogPack {
static const uint8_t  PART_SUBTYPE = 0x40;
static const uint8_t  GROUP_COUNT = 7;
static const size_t   HEADER_SIZE = 16;
static const size_t   GROUP_BYTES = 24;
static const size_t   PALETTE_BYTES = 256 * sizeof(uint16_t);
static const size_t   TABLE_SIZE = HEADER_SIZE + GROUP_COUNT * GROUP_BYTES;
static const size_t   READ_CHUNK_BYTES = 4096;

// 组 id（与 dog_pack.py 的 GROUPS 顺序一致）
// v2：表壳/财神已三合一进 G_BACK，独立组删除；id 重排（与 dog_pack.py GROUPS 一致）
enum GroupId { G_BACK = 0, G_BLESS = 1, G_WEATHER = 2, G_DIGIT = 3,
               G_WEEK = 4, G_SYMBOL = 5, G_TIME = 6 };

struct Group {
  uint8_t  id;
  uint16_t count;
  uint16_t w, h;
  uint32_t paletteOff, offsetsOff, rleOff, rleBytes;
};

static const uint16_t FORMAT_VERSION = 2;

// RGB565 混合：t=0 全用 a(dst)，t=255 全用 b(src)。自包含，避免依赖 ProgressRings.h 的声明时机。
static inline uint16_t dogBlend(uint16_t a, uint16_t b, int t) {
  if (t >= 255) return b;
  if (t <= 0) return a;
  const int it = 255 - t;
  const int r = (((a >> 11) & 0x1F) * it + ((b >> 11) & 0x1F) * t + 127) / 255;
  const int g = (((a >> 5) & 0x3F) * it + ((b >> 5) & 0x3F) * t + 127) / 255;
  const int bl = ((a & 0x1F) * it + (b & 0x1F) * t + 127) / 255;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

static const esp_partition_t *part = nullptr;
static Group groups[GROUP_COUNT];
static uint16_t palette[GROUP_COUNT][256];       // 7 × 512 B ≈ 3.5 KiB 内部 RAM
static uint32_t offStorage[GROUP_COUNT][20];     // 20 项足够（最大组 18 张 + 1 = 19）
static uint8_t staticBuffer[READ_CHUNK_BYTES];   // PSRAM 不可用时的静态兜底读块（.bss，零运行时依赖）
static uint8_t *readBuffer = nullptr;
static bool mountAttempted = false, mounted = false, corrupt = false;
static size_t partSize = 0;

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline void releaseBuffers() {
  if (readBuffer && readBuffer != staticBuffer) free(readBuffer);
  readBuffer = nullptr;
}

inline void reset() {
  releaseBuffers();
  mounted = false;
  mountAttempted = false;
  corrupt = false;
  part = nullptr;
}

inline bool mount() {
  if (mounted) return true;
  if (mountAttempted || corrupt) return false;
  mountAttempted = true;
  part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                  (esp_partition_subtype_t)PART_SUBTYPE, "dogres");
  if (!part) { LOGW("DOG2 data partition missing"); return false; }
  partSize = part->size;
  if (partSize < TABLE_SIZE) { LOGW("DOG2 partition too small"); return false; }

  uint8_t buf[TABLE_SIZE];
  if (esp_partition_read(part, 0, buf, sizeof(buf)) != ESP_OK ||
      memcmp(buf, "DOG2", 4) != 0) {
    LOGW("DOG2 header read/magic failed"); corrupt = true; return false;
  }
  const uint16_t ver = rd16(buf + 4), gc = rd16(buf + 6);
  if (ver != FORMAT_VERSION || gc != GROUP_COUNT) {
    LOGW("DOG2 version/groups invalid ver=%u gc=%u", (unsigned)ver, (unsigned)gc);
    corrupt = true; return false;
  }

  for (uint8_t i = 0; i < GROUP_COUNT; ++i) {
    const uint8_t *p = buf + HEADER_SIZE + i * GROUP_BYTES;
    Group &g = groups[i];
    g.id = p[0];
    g.count = rd16(p + 2);
    g.w = rd16(p + 4);
    g.h = rd16(p + 6);
    g.paletteOff = rd32(p + 8);
    g.offsetsOff = rd32(p + 12);
    g.rleOff = rd32(p + 16);
    g.rleBytes = rd32(p + 20);
    if (g.id != i || !g.count || g.count > 20 || !g.w || !g.h ||
        g.w > LCD_WIDTH || g.h > LCD_HEIGHT) {
      LOGW("DOG2 group %u invalid id=%u cnt=%u %ux%u",
           (unsigned)i, (unsigned)g.id, (unsigned)g.count, (unsigned)g.w, (unsigned)g.h);
      corrupt = true; return false;
    }
    const size_t offBytes = (size_t)(g.count + 1) * sizeof(uint32_t);
    if (g.paletteOff < TABLE_SIZE || g.offsetsOff != g.paletteOff + PALETTE_BYTES ||
        g.rleOff != g.offsetsOff + offBytes ||
        (size_t)g.rleOff + g.rleBytes > partSize) {
      LOGW("DOG2 group %u offsets out of range", (unsigned)i);
      corrupt = true; return false;
    }
  }

  // 读每组调色板 + 偏移表
  for (uint8_t i = 0; i < GROUP_COUNT; ++i) {
    Group &g = groups[i];
    if (esp_partition_read(part, g.paletteOff, palette[i], PALETTE_BYTES) != ESP_OK ||
        palette[i][0] != 0) {
      LOGW("DOG2 group %u palette read/slot0 failed", (unsigned)i); corrupt = true; return false;
    }
    const size_t offBytes = (size_t)(g.count + 1) * sizeof(uint32_t);
    if (esp_partition_read(part, g.offsetsOff, offStorage[i], offBytes) != ESP_OK) {
      LOGW("DOG2 group %u offsets read failed", (unsigned)i); corrupt = true; return false;
    }
    if (offStorage[i][0] != 0 || offStorage[i][g.count] != g.rleBytes) {
      LOGW("DOG2 group %u offsets mismatch", (unsigned)i); corrupt = true; return false;
    }
    // v2 变长 RLE：帧字节数可为奇数（run 2B/3B 混合），不再要求偶数。
    for (uint16_t k = 0; k < g.count; ++k) {
      if (offStorage[i][k + 1] <= offStorage[i][k]) {
        LOGW("DOG2 group %u frame %u offset invalid", (unsigned)i, (unsigned)k);
        corrupt = true; return false;
      }
    }
  }
  mounted = true;
  LOGI("DOG2 mounted groups=%u size=%u", (unsigned)GROUP_COUNT, (unsigned)partSize);
  return true;
}

inline bool ensureBuffers() {
  if (!mount() || corrupt) return false;
  if (readBuffer) return true;
  // 内部 RAM 在语音/NimBLE/双缓冲之后可能已无 4KiB 连续块，优先用 PSRAM。
  readBuffer = (uint8_t *)heap_caps_malloc(READ_CHUNK_BYTES, MALLOC_CAP_SPIRAM);
  if (!readBuffer) {
    // PSRAM 不可用/耗尽：回退静态 .bss 缓冲，绝不因分配失败而画不出表盘。
    LOGW("DOG2 PSRAM alloc failed, fallback to static buffer need=%u", (unsigned)READ_CHUNK_BYTES);
    readBuffer = staticBuffer;
  }
  return true;
}

// 解码 group 的第 index 张图，左上角贴到屏幕 (dx,dy)。v2 变长 RLE + alpha 混合：
//   [len-1][0]          透明 run，跳过
//   [len-1][ci][alpha]  不透明 run，dogBlend(dst, pal[ci], alpha) 逐像素混合
// 4 KiB 分块读取，跨块的半个 run 用 carry 暂存；越界像素裁剪。
inline bool decode(uint8_t group, uint16_t index, int dx, int dy) {
  if (!ensureBuffers() || group >= GROUP_COUNT) return false;
  const Group &g = groups[group];
  if (index >= g.count) return false;

  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) { LOGW("DOG2 no framebuffer"); return false; }

  const uint32_t begin = offStorage[group][index];
  const uint32_t end = offStorage[group][index + 1];
  const size_t pixelCount = (size_t)g.w * g.h;
  const uint16_t *pal = palette[group];
  size_t out = 0;
  size_t chunkPos = 0;     // 分区内已读取到的位置（相对本帧 RLE 起点）
  size_t carry = 0;        // readBuffer 开头残留的、未解析完的 run 字节数

  while (chunkPos < (end - begin) || carry > 0) {
    // 补读：carry 之后的空隙填满，且不超过本帧剩余字节
    const size_t room = READ_CHUNK_BYTES - carry;
    const size_t remain = (end - begin) - chunkPos;
    size_t got = remain < room ? remain : room;
    if (got > 0) {
      if (esp_partition_read(part, g.rleOff + begin + chunkPos,
                             readBuffer + carry, got) != ESP_OK) {
        LOGW("DOG2 read failed g=%u i=%u off=%lu", (unsigned)group, (unsigned)index,
             (unsigned long)chunkPos);
        corrupt = true; releaseBuffers(); return false;
      }
      chunkPos += got;
    }
    const size_t chunkLen = carry + got;

    // 解析本块；末尾若遇半个 run，留给下一块（carry）
    size_t i = 0;
    while (i + 1 < chunkLen) {           // 至少需要 [len-1][ci] 2 字节
      const size_t run = (size_t)readBuffer[i] + 1;
      const uint8_t ci = readBuffer[i + 1];
      const size_t unit = ci ? 3 : 2;    // 不透明 run 多 1 字节 alpha
      if (i + unit > chunkLen) break;    // alpha 字节在下一块
      if (run > pixelCount - out) {
        LOGW("DOG2 RLE overflow g=%u i=%u", (unsigned)group, (unsigned)index);
        corrupt = true; releaseBuffers(); return false;
      }
      if (ci != 0) {
        const uint16_t color = pal[ci];
        const int alpha = readBuffer[i + 2];
        for (size_t n = 0; n < run; ++n) {
          const int px = dx + (int)(out % g.w);
          const int py = dy + (int)(out / g.w);
          if ((unsigned)px < (unsigned)LCD_WIDTH && (unsigned)py < (unsigned)LCD_HEIGHT) {
            uint16_t &dst = fb[py * LCD_WIDTH + px];
            dst = dogBlend(dst, color, alpha);
          }
          ++out;
        }
      } else {
        out += run;  // 透明：跳过，不写 framebuffer
      }
      i += unit;
    }
    // 未解析的尾部字节挪到缓冲开头，作为下一块的 carry
    carry = chunkLen - i;
    if (carry && i > 0) memmove(readBuffer, readBuffer + i, carry);
    if (carry == chunkLen && got == 0) {   // 无进展，防止死循环
      LOGW("DOG2 stalled g=%u i=%u carry=%u", (unsigned)group, (unsigned)index,
           (unsigned)carry);
      corrupt = true; releaseBuffers(); return false;
    }
  }
  if (out != pixelCount) {
    LOGW("DOG2 pixel mismatch g=%u i=%u got=%lu exp=%lu", (unsigned)group, (unsigned)index,
         (unsigned long)out, (unsigned long)pixelCount);
    corrupt = true; releaseBuffers(); return false;
  }
  return true;
}

inline uint16_t groupWidth(uint8_t g) { return g < GROUP_COUNT ? groups[g].w : 0; }
inline uint16_t groupHeight(uint8_t g) { return g < GROUP_COUNT ? groups[g].h : 0; }
inline uint16_t groupCount(uint8_t g) { return g < GROUP_COUNT ? groups[g].count : 0; }
}
