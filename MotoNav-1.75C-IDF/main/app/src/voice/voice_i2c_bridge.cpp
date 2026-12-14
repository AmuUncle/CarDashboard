// PLAN-077: C++ -> C 桥接，把 TwoWire::busHandle() 暴露给 audio_hw.c。
// 主工程 I2C0 是共享总线（触摸/PMU/ES8311/ES7210 同一条），绝不重复建 bus。
#include "voice_i2c_bridge.h"
#include <Wire.h>   // main/compat/Wire.h 转发头 -> WireCompat.h

extern "C" i2c_master_bus_handle_t voice_i2c_bus(void)
{
    return Wire.busHandle();
}
