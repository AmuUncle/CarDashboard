#pragma once
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <cstring>
#include <cstdlib>

// 小财犬动画：RLE 数据保存在 dogres Flash 分区；仅当前表盘活动时占用 PSRAM。
namespace DogAnim {
static const uint8_t PART_SUBTYPE = 0x40;
static const uint8_t MAX_FRAMES = 24;
static const size_t HEADER_SIZE = 16;
static const size_t PALETTE_OFFSET = HEADER_SIZE;
static const size_t PALETTE_BYTES = 256 * sizeof(uint16_t);
static const size_t OFFSETS_OFFSET = PALETTE_OFFSET + PALETTE_BYTES;
static const size_t READ_CHUNK_BYTES = 4096; // 内部 RAM 小块读取，避免 esp_flash_read 临时申请大块 DRAM

static const esp_partition_t *part = nullptr;
static uint16_t palette[256];
static uint32_t offsets[MAX_FRAMES + 1];
static uint16_t frameW = 0, frameH = 0;
static uint8_t frameCount = 0, frameFps = 0;
static uint32_t maxFrameBytes = 0;
static size_t rleOffset = 0, pixelCount = 0;
static uint8_t *readBuffer = nullptr;
static uint16_t *pixelBuffer = nullptr;
static bool mountAttempted = false, mounted = false, corrupt = false;
static bool allocFailureLogged = false;
static uint32_t allocRetryAt = 0;

static inline uint16_t readLe16(const uint8_t *p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static inline uint32_t readLe32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline void releaseBuffers() {
  if (readBuffer) { free(readBuffer); readBuffer = nullptr; }
  if (pixelBuffer) { free(pixelBuffer); pixelBuffer = nullptr; }
}

inline bool mount() {
  if (mounted) return true;
  if (mountAttempted || corrupt) return false;
  mountAttempted = true;
  part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                  (esp_partition_subtype_t)PART_SUBTYPE, "dogres");
  if (!part || part->size < OFFSETS_OFFSET + (MAX_FRAMES + 1) * sizeof(uint32_t)) {
    LOGW("DOG data partition missing or too small");
    return false;
  }

  uint8_t head[HEADER_SIZE];
  if (esp_partition_read(part, 0, head, sizeof(head)) != ESP_OK ||
      memcmp(head, "DOG1", 4) != 0) {
    LOGW("DOG data header read/magic failed");
    corrupt = true;
    return false;
  }
  frameW = readLe16(head + 4);
  frameH = readLe16(head + 6);
  frameCount = head[8];
  frameFps = head[9];
  maxFrameBytes = readLe32(head + 12);
  if (!frameW || !frameH || frameW > LCD_WIDTH || frameH > LCD_HEIGHT ||
      frameCount != MAX_FRAMES || frameFps == 0 || frameFps > 30) {
    LOGW("DOG data dimensions/rate invalid %ux%u frames=%u fps=%u",
         (unsigned)frameW, (unsigned)frameH, (unsigned)frameCount, (unsigned)frameFps);
    corrupt = true;
    return false;
  }
  pixelCount = (size_t)frameW * frameH;
  if (maxFrameBytes < 2 || maxFrameBytes > pixelCount * 2) {
    LOGW("DOG max compressed frame invalid %lu", (unsigned long)maxFrameBytes);
    corrupt = true;
    return false;
  }
  if (esp_partition_read(part, PALETTE_OFFSET, palette, PALETTE_BYTES) != ESP_OK) {
    LOGW("DOG palette read failed");
    corrupt = true;
    return false;
  }
  uint8_t offsetBytes[(MAX_FRAMES + 1) * sizeof(uint32_t)];
  if (esp_partition_read(part, OFFSETS_OFFSET, offsetBytes, sizeof(offsetBytes)) != ESP_OK) {
    LOGW("DOG offsets read failed");
    corrupt = true;
    return false;
  }
  for (int i = 0; i <= MAX_FRAMES; ++i) offsets[i] = readLe32(offsetBytes + i * 4);
  if (offsets[0] != 0) {
    LOGW("DOG first offset is not zero");
    corrupt = true;
    return false;
  }
  for (int i = 0; i < MAX_FRAMES; ++i) {
    if (offsets[i + 1] <= offsets[i] ||
        offsets[i + 1] - offsets[i] > maxFrameBytes ||
        ((offsets[i + 1] - offsets[i]) & 1)) {
      LOGW("DOG frame offset invalid at %d", i);
      corrupt = true;
      return false;
    }
  }
  rleOffset = OFFSETS_OFFSET + sizeof(offsetBytes);
  if ((size_t)offsets[MAX_FRAMES] > part->size - rleOffset) {
    LOGW("DOG RLE payload exceeds partition");
    corrupt = true;
    return false;
  }
  mounted = true;
  LOGI("DOG mounted frames=%u size=%ux%u fps=%u maxRle=%lu",
       (unsigned)frameCount, (unsigned)frameW, (unsigned)frameH,
       (unsigned)frameFps, (unsigned long)maxFrameBytes);
  return true;
}

inline bool ensureBuffers() {
  if (!mount() || corrupt) return false;
  if (readBuffer && pixelBuffer) return true;
  if (allocFailureLogged && (int32_t)(millis() - allocRetryAt) < 0) return false;
  releaseBuffers();
  readBuffer = (uint8_t *)heap_caps_malloc(READ_CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  pixelBuffer = (uint16_t *)heap_caps_malloc(pixelCount * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!readBuffer || !pixelBuffer) {
    releaseBuffers();
    if (!allocFailureLogged) {
      LOGW("DOG buffer alloc failed intNeed=%u intFree=%lu intLargest=%lu psramNeed=%lu psramFree=%lu psramLargest=%lu",
           (unsigned)READ_CHUNK_BYTES,
           (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (unsigned long)(pixelCount * 2),
           (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
      allocFailureLogged = true;
      allocRetryAt = millis() + 500;
    }
    return false; // 保留重试机会；导航释放其他缓冲后仍可再试
  }
  allocFailureLogged = false;
  return true;
}

inline bool decodeFrame(uint8_t frame) {
  if (!ensureBuffers() || frame >= frameCount) return false;
  const uint32_t begin = offsets[frame], end = offsets[frame + 1];
  const size_t len = end - begin;
  size_t out = 0;
  for (size_t chunkAt = 0; chunkAt < len;) {
    const size_t chunkLen = (len - chunkAt > READ_CHUNK_BYTES) ? READ_CHUNK_BYTES : len - chunkAt;
    if ((chunkLen & 1) || esp_partition_read(part, rleOffset + begin + chunkAt,
                                              readBuffer, chunkLen) != ESP_OK) {
      LOGW("DOG frame read failed index=%u offset=%lu", (unsigned)frame, (unsigned long)chunkAt);
      corrupt = true;
      releaseBuffers();
      return false;
    }
    for (size_t i = 0; i < chunkLen; i += 2) {
      const size_t run = (size_t)readBuffer[i] + 1;
      if (run > pixelCount - out) {
        LOGW("DOG RLE overflow frame=%u", (unsigned)frame);
        corrupt = true;
        releaseBuffers();
        return false;
      }
      const uint16_t c = palette[readBuffer[i + 1]];
      for (size_t n = 0; n < run; ++n) pixelBuffer[out++] = c;
    }
    chunkAt += chunkLen;
  }
  if (out != pixelCount) {
    LOGW("DOG RLE pixel count mismatch frame=%u got=%lu expected=%lu", (unsigned)frame,
         (unsigned long)out, (unsigned long)pixelCount);
    corrupt = true;
    releaseBuffers();
    return false;
  }
  return true;
}

inline uint16_t width() { return frameW; }
inline uint16_t height() { return frameH; }
inline uint8_t fps() { return frameFps; }
inline uint8_t frames() { return frameCount; }
inline uint16_t *pixels() { return pixelBuffer; }
}
