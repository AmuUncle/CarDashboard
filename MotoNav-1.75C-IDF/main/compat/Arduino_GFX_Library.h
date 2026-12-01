#pragma once
// 裁剪版 Arduino_GFX_Library.h —— 覆盖库版同名聚合头（337 行，无条件 include 38 个
// databus 头 + 55 个 display 头，覆盖 AVR/SWD/RPi/STM32/RTL/mbed 全平台，纯 IDF 编译不过）。
// 命中方式：main/CMakeLists.txt INCLUDE_DIRS 里 compat 在 GFX src 之前，业务
// DeviceContext.h:3 的 #include "Arduino_GFX_Library.h" 先搜到本文件。
// 内容 = 业务实际用到的类（PLAN-002 §1 第 1 条 grep 实测）：
//   Arduino_ESP32QSPI（databus）、Arduino_Canvas（canvas）、Arduino_CO5300（display）、
//   基类 Arduino_GFX / Arduino_TFT / Arduino_OLED / Arduino_DataBus / Arduino_G。
// include 分组顺序照抄库版（databus → core → canvas → display）。
// U8g2lib 不提供：源工程 libraries 无 U8g2，__has_include 守卫自动跳过（原构建即如此）。

#include "Arduino_DataBus.h"
#include "databus/Arduino_ESP32QSPI.h"

#include "Arduino_GFX.h" // Core graphics library
#include "canvas/Arduino_Canvas.h"

// ⚠️ 顺序约束：Arduino_OLED.h 只 include DataBus/GFX，类却继承 Arduino_TFT
// （库版聚合头靠 display/Arduino_CO5300.h 自带的 ../Arduino_TFT.h 先行引入）。
// 编译实测：OLED 在 TFT 之前会 "expected class-name before '{'"。
#include "Arduino_TFT.h"
#include "Arduino_OLED.h"
#include "display/Arduino_CO5300.h"
