#pragma once
// PLAN-048 / T-068：用户上传的自定义巡航背景。
// 数据存 userbg data 分区（subtype 0x41），466x466 RGB565 裸像素；显示时搬到 PSRAM，
// 由 CruiseBgSets::userPixels 暴露给 frame(2)。参照 DogAnim.h 的「分区 + PSRAM 缓冲」范式。
// 依赖顺序：必须在 cruise_bg_sets.h（提供 userPixels 声明）、Log.h、DeviceContext.h 之后包含。
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <cstring>
#include <cstdint>

namespace UserBackground {
static const uint8_t PART_SUBTYPE = 0x41;
static const uint16_t IMG_W = 466;
static const uint16_t IMG_H = 466;
static const uint32_t IMG_BYTES = (uint32_t)IMG_W * IMG_H * 2;   // 434312 B
static const uint32_t HEADER_SIZE = 32;
static const uint32_t DATA_OFFSET = HEADER_SIZE;
static const uint32_t ERASE_BYTES = ((HEADER_SIZE + IMG_BYTES + 4095) / 4096) * 4096;

// header 布局（32B）：[0..3]="HYCB" [4]=valid [5..6]=w [7..8]=h
//                     [9..12]=bytes [13..16]=crc32 [17..31]=保留
static const esp_partition_t *part = nullptr;
static uint16_t *pixelBuffer = nullptr;
static bool mountAttempted = false;
static bool validFlag = false;
static bool allocWarned = false;
static uint32_t lastAllocTry = 0;

static uint32_t crc32(const uint8_t *d, uint32_t n) {
  uint32_t c = 0xFFFFFFFFu;
  for (uint32_t i = 0; i < n; ++i) {
    c ^= d[i];
    for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}
static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline bool findPart() {
  if (part) return true;
  part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                  (esp_partition_subtype_t)PART_SUBTYPE, "userbg");
  if (!part || part->size < DATA_OFFSET + IMG_BYTES) {
    LOGW("USERBG partition missing or too small");
    part = nullptr;
    return false;
  }
  return true;
}

inline bool mount() {
  if (validFlag) return true;
  if (mountAttempted) return false;
  mountAttempted = true;
  if (!findPart()) return false;
  uint8_t head[HEADER_SIZE];
  if (esp_partition_read(part, 0, head, sizeof(head)) != ESP_OK) {
    LOGW("USERBG header read failed");
    return false;
  }
  if (memcmp(head, "HYCB", 4) != 0 || head[4] != 1) {
    LOGW("USERBG header invalid/magic mismatch");
    return false;
  }
  if (rd16(head + 5) != IMG_W || rd16(head + 7) != IMG_H || rd32(head + 9) != IMG_BYTES) {
    LOGW("USERBG header meta mismatch");
    return false;
  }
  // CRC 在 ensureBuffer() 读到像素后校验；此处只校验元数据。
  validFlag = true;
  LOGI("USERBG mounted %ux%u bytes=%lu", (unsigned)IMG_W, (unsigned)IMG_H,
       (unsigned long)IMG_BYTES);
  return true;
}

inline bool ensureBuffer() {
  if (!mount()) return false;
  if (pixelBuffer) {
    CruiseBgSets::userPixels = pixelBuffer;
    return true;
  }
  if (allocWarned && (int32_t)(millis() - lastAllocTry) < 0) return false;
  pixelBuffer = (uint16_t *)heap_caps_malloc(IMG_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!pixelBuffer) {
    if (!allocWarned) {
      LOGW("USERBG psram alloc fail need=%lu free=%lu largest=%lu",
           (unsigned long)IMG_BYTES,
           (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
      allocWarned = true;
      lastAllocTry = millis() + 1000;
    }
    return false;
  }
  if (esp_partition_read(part, DATA_OFFSET, pixelBuffer, IMG_BYTES) != ESP_OK) {
    LOGW("USERBG pixel read failed");
    free(pixelBuffer); pixelBuffer = nullptr;
    return false;
  }
  uint8_t head[HEADER_SIZE];
  if (esp_partition_read(part, 0, head, sizeof(head)) != ESP_OK ||
      crc32((const uint8_t *)pixelBuffer, IMG_BYTES) != rd32(head + 13)) {
    LOGW("USERBG CRC mismatch — discard");
    free(pixelBuffer); pixelBuffer = nullptr;
    validFlag = false;
    return false;
  }
  allocWarned = false;
  CruiseBgSets::userPixels = pixelBuffer;
  return true;
}

inline bool available() { return ensureBuffer(); }
inline const uint16_t *pixels() { return ensureBuffer() ? (const uint16_t *)pixelBuffer : nullptr; }

// 从 bulk 接收缓冲提交一张完整图：先擦除、写数据区，最后写 header valid 标志。
// 掉电时最多丢这次上传，旧图因 header 被擦而失效 → frame(2) 回退内置背景（安全降级）。
// err 输出简短原因供 ACK 回传（"size"/"erase"/"write"/"alloc"）。
inline bool commit(const uint8_t *data, uint32_t len, const char **err = nullptr) {
  if (err) *err = nullptr;
  if (!data || len != IMG_BYTES) {
    LOGW("USERBG commit size %lu != %lu", (unsigned long)len, (unsigned long)IMG_BYTES);
    if (err) *err = "size";
    return false;
  }
  if (!findPart()) {
    if (err) *err = "erase";
    return false;
  }
  if (esp_partition_erase_range(part, 0, ERASE_BYTES) != ESP_OK) {
    LOGW("USERBG erase failed");
    if (err) *err = "erase";
    return false;
  }
  if (esp_partition_write(part, DATA_OFFSET, data, IMG_BYTES) != ESP_OK) {
    LOGW("USERBG write data failed");
    if (err) *err = "write";
    return false;
  }
  if (!pixelBuffer) {
    pixelBuffer = (uint16_t *)heap_caps_malloc(IMG_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pixelBuffer) {
      // 不写 valid 标志：本次判定失败，App 提示重试；数据区残留内容不会生效。
      LOGW("USERBG commit psram alloc failed");
      if (err) *err = "alloc";
      return false;
    }
  }
  memcpy(pixelBuffer, data, IMG_BYTES);

  uint8_t head[HEADER_SIZE];
  memset(head, 0, sizeof(head));
  memcpy(head, "HYCB", 4);
  head[4] = 1;
  head[5] = IMG_W & 0xFF;  head[6] = (IMG_W >> 8) & 0xFF;
  head[7] = IMG_H & 0xFF;  head[8] = (IMG_H >> 8) & 0xFF;
  head[9] = IMG_BYTES & 0xFF;        head[10] = (IMG_BYTES >> 8) & 0xFF;
  head[11] = (IMG_BYTES >> 16) & 0xFF; head[12] = (IMG_BYTES >> 24) & 0xFF;
  const uint32_t crc = crc32(data, IMG_BYTES);
  head[13] = crc & 0xFF;             head[14] = (crc >> 8) & 0xFF;
  head[15] = (crc >> 16) & 0xFF;     head[16] = (crc >> 24) & 0xFF;
  if (esp_partition_write(part, 0, head, sizeof(head)) != ESP_OK) {
    LOGW("USERBG write header failed");
    if (err) *err = "write";
    return false;
  }
  mountAttempted = false;
  validFlag = true;
  if (pixelBuffer) CruiseBgSets::userPixels = pixelBuffer;
  LOGI("USERBG commit OK bytes=%lu", (unsigned long)IMG_BYTES);
  return true;
}
}  // namespace UserBackground
