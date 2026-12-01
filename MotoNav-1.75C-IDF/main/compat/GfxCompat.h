#pragma once
// GfxCompat —— P1 阶段接入点（PLAN-001 §6 第 5 项）。
//
// 源工程的 gfx-> / panel-> 来自已复制的
//   main/app/libraries/GFX_Library_for_Arduino/（官方锁 1.6.4）
// 实际用到的类：Arduino_ESP32QSPI、Arduino_CO5300、SwapCanvas(继承 Arduino_Canvas)、
// Arduino_GFX 基类的 20 种绘图原语（PLAN-000 §4.4 共 153 处）。
//
// 不猜原则：P1 直接编译该库里对应的 .cpp，并把库对 Arduino.h 的依赖替换为
// ArduinoCompat.h（GFX 库只用 millis/delay/pinMode/digitalWrite/SPI），
// 而不是手写一套"看起来一样"的绘图原语。这里先占位，P0 不 include 业务代码。
