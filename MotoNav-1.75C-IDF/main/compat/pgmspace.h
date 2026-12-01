#pragma once
// pgmspace 转发头 —— Arduino_GFX.cpp:14-16（ESP32 分支）#include <pgmspace.h>。
// arduino-esp32 core 的 pgmspace.h 在 ESP32 上：PROGMEM=空段属性（数据在可直读 flash）、
// pgm_read_* = 直接解引用。本项目 sdkconfig 开 SPIRAM_RODATA（照抄 CircleBase 基线），
// rodata 自动落 PSRAM，直读语义不变。pgm_read_* 宏由 Arduino_GFX.h:185-197 的
// #ifndef 兜底提供，这里只需 PROGMEM。
#include <stdint.h>

#ifndef PROGMEM
#define PROGMEM
#endif
#ifndef PGM_P
#define PGM_P const char *
#endif
