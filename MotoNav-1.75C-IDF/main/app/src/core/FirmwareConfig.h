#pragma once
// 版本、诊断选项及路口灯状态，保持原先位于 Arduino.h 之前的顺序。
#define FW_VERSION "v7.12.10-pages.175c.9"   // v7.12.10-pages.175c.9：G 页右侧纵向分页点 + 锁图标移至左上
#include "../../TrafficLightLab.h"
TrafficLightLab trafficLightLab;
TrafficLightFrame trafficLightFrame;
uint32_t trafficLightPreviewUntil=0;
#define FPS_SELFTEST 0
#define FPS_SERIAL_DIAGNOSTICS 1

// 调试时想在串口监视器里看到每条收到的文字指令，把 0 改成 1
#define DEBUG_SERIAL 0

// PLAN-037/040 巡航仪表 DEMO 数据源：1=开机初始 DEMO（本地模拟，不依赖手机/BLE），
// 0=开机初始真实数据。两种模式代码都参与编译，巡航页短按 BOOT 可运行期切换。
#define CRUISE_DEMO 1

// 导航中超过这么久没收到任何消息（含心跳），就提示数据中断
#define STALE_MS 6000

// 三阶段的分界距离（米），可按需要调整
#define STAGE_FAR_M  500   // 超过这个距离：远处预告画面
#define STAGE_NEAR_M 100   // 小于等于这个距离：橙色警示
