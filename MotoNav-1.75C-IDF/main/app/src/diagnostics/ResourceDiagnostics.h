#pragma once
// 低开销资源阶段诊断。只在阶段首次到达时打印，帧循环不持续输出。
#include <esp_heap_caps.h>

enum ResourceStageBits : uint8_t {
  RESOURCE_STAGE_READY = 1 << 0,
  RESOURCE_STAGE_MAP = 1 << 1,
  RESOURCE_STAGE_NAV = 1 << 2,
  RESOURCE_STAGE_SLIDE = 1 << 3,
};

static uint8_t resourceStagesSeen = 0;
static const char *resourceLatestStage = "boot";

void resourceMarkStage(uint8_t bit, const char *name) {
  resourceLatestStage = name;
  if (resourceStagesSeen & bit) return;
  resourceStagesSeen |= bit;
  // 阶段样本仅 4 个里程碑，直出串口以免默认 WARN 日志级别把诊断吞掉。
  Serial.printf("MEMSTAGE stage=%s psram=%u largest=%u minEver=%u internal=%u intLargest=%u\n",
       name,
       (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
       (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
       (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

void resourceLogAllocFailure(const char *name, size_t bytes, uint32_t caps) {
  const bool psram = (caps & MALLOC_CAP_SPIRAM) != 0;
  const uint32_t mask = psram ? MALLOC_CAP_SPIRAM : (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  LOGE("ALLOC fail resource=%s bytes=%u arena=%s free=%u largest=%u stage=%s",
       name, (unsigned)bytes, psram ? "psram" : "internal",
       (unsigned)heap_caps_get_free_size(mask),
       (unsigned)heap_caps_get_largest_free_block(mask), resourceLatestStage);
}
