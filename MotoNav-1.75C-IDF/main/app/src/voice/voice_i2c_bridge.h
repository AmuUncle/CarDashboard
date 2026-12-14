#pragma once
/* PLAN-077: 把主工程 WireCompat 的 I2C0 bus 句柄暴露给纯 C 的 audio_hw.c。
 * 不二次 i2c_new_master_bus —— I2C0 已由 MotoNav.ino setup() 的 Wire.begin() 建立。 */
#ifdef __cplusplus
extern "C" {
#endif

#include "driver/i2c_master.h"

/* 返回主工程共享的 I2C0 bus 句柄；Wire.begin() 之后才有效。 */
i2c_master_bus_handle_t voice_i2c_bus(void);

#ifdef __cplusplus
}
#endif
