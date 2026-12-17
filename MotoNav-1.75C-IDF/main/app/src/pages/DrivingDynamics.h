#pragma once
// 驾驶动态小应用（应用中心第 3 格）。page = 7。
// 由 MotoNav.ino 在 PageNavigation.h / AppCenter.h 之后包含（单编译单元，static 状态仅此一份）。
//
// 依赖调用方已提供：gfx / CX / LCD_WIDTH / LCD_HEIGHT / C_BLACK/C_WHITE/C_GREY/C_CYAN/C_GREEN/C_RED /
//   cn24 / cnTextVisualCenter / aaDisc / blend565 / PI / needFlush / page / deviceControls /
//   gOutput (GInstrument::Output) / gState / gEstimator（均由 GInstrumentRuntime.h / DeviceInstruments.h 提供）。
//
// 数据：复用现成 IMU 采样链路 gOutput.trail[100] 与四向峰值 accel/brake/left/right，
//       不新增传感器/协议。IMU 在 page7 的激活与校准可见性由 MotoNav.ino / DeviceInstruments.h 负责。
// 字体铁律：全部文字/数字用 cn24 真点阵。
// 导航铁律：右滑返回由 FixedPageLayout 处理；本页只做静态绘制 + 低频刷新 + 事件计数 tick。
//
// gState: 0=未校准 1=等待静止 3=校准中 4=失败 5=无传感器；gOutput.valid=数据可用。

#include <cmath>                             // fmaxf / sqrtf / cos / sin / lroundf
#include "core/CnText.h"
#include "resources/cn_assets.h"

namespace DrivingDynamics {

// 前缀 DD_ 避免与 DeviceContext.h 全局颜色宏撞名。
static constexpr uint16_t DD_AMBER = 0xFD84;  // 急弯计数
static constexpr uint16_t DD_DIM   = 0x4ACE;  // 刻度/轴标签
static constexpr uint16_t DD_PANEL = 0x141D;  // 面板底
static constexpr uint16_t DD_EDGE  = 0x1E2B;  // 面板描边
static constexpr uint16_t DD_GRID  = 0x1E2B;  // 虚线网格
static constexpr uint16_t DD_AXIS  = 0x2234;  // 十字轴

// ---- 事件计数（本次会话累计，进页面起算，离开不清零）----
static uint32_t cntAccel = 0, cntBrake = 0, cntTurn = 0;

// 去抖：上升沿进阈值并保持 >=300ms 计 1 次，回落到 0.2g 以下才重新布防。
struct Debounce {
  bool armed = true;        // 是否允许触发
  uint32_t start = 0;       // 首次越过阈值的时刻
  bool counted = false;     // 本次越界已计数
  void update(float v, float on, float off, uint32_t now, uint32_t &counter) {
    if (armed) {
      if (v >= on) {
        if (!counted) { start = now; counted = true; }
        if (now - start >= 300) { ++counter; armed = false; counted = false; }
      } else {
        counted = false;
      }
    } else if (v <= off) {
      armed = true;
      counted = false;
    }
  }
};
static Debounce dbAccel, dbBrake, dbTurn;

// 低频 tick：仅在 page7 激活时统计事件（gInstrumentTick 已在主循环按 page7 打开采样）。
inline void tick(uint32_t now) {
  if (page != 7 || deviceControls.asleep || !gOutput.valid) return;
  // 注意：必须用当前瞬时值 gOutput.lateral，不能用 gOutput.left/right（那两个是 fmax 累积峰值，
  //       一旦出现就永不回落，会导致事件只触发一次）。
  dbAccel.update( gOutput.longitudinal, 0.4f, 0.2f, now, cntAccel);          // 急加速：纵向 > +0.4g
  dbBrake.update(-gOutput.longitudinal, 0.5f, 0.2f, now, cntBrake);          // 急刹：纵向 < -0.5g
  dbTurn.update(fabsf(gOutput.lateral), 0.5f, 0.2f, now, cntTurn);           // 急弯：横向 |G| > 0.5g
}

// ---- 绘图工具 ----

// G-G 坐标映射：圆心 (233,222)，量程 scale=1.5g 对应半径 92px。
// x 向右为右转(+lateral)，y 向上为加速(+longitudinal)。
inline void ggPoint(float lat, float lon, int &px, int &py) {
  const int gcx = CX, gcy = 222, R = 92;
  float k = 1.5f;
  const float len = sqrtf(lat * lat + lon * lon);
  if (len > k) k = len;                     // 超限压缩到圆边（比例保留）
  px = lroundf(gcx + lat / k * R);
  py = lroundf(gcy - lon / k * R);
}

// 虚线圆：按角度分段画短弧线（gfx 无原生虚线圆，手工分段）。
inline void dashedCircle(int cx, int cy, int r, uint16_t col) {
  const int segs = 48;
  for (int i = 0; i < segs; i += 2) {
    const float a0 = 2.0f * PI * i / segs;
    const float a1 = 2.0f * PI * (i + 1) / segs;
    gfx->drawLine(lroundf(cx + r * cosf(a0)), lroundf(cy + r * sinf(a0)),
                  lroundf(cx + r * cosf(a1)), lroundf(cy + r * sinf(a1)), col);
  }
}

inline void draw() {
  if (deviceControls.asleep) return;
  gfx->fillScreen(C_BLACK);
  needFlush = true;

  // ---- 标题 ----
  cnTextVisualCenter(cn24, "驾驶动态", CX, 84, C_WHITE, 1.05f);
  gfx->fillRect(CX - 40, 102, 80, 2, C_CYAN);

  const int gcx = CX, gcy = 222;

  // ---- 未校准/数据中断：只画提示，不画数值 ----
  const bool ready = gOutput.valid && gState == 2;
  if (!ready) {
    const char *msg =
        gState == 5 ? "未检测到 IMU 传感器" :
        gState == 3 ? "正在校准，请保持静止" :
        gState == 1 ? "请静止 3 秒完成校准" :
        gState == 4 ? "校准失败，请重启校准" :
                      "请静止 3 秒完成校准";
    cnTextVisualCenter(cn24, msg, CX, 222, C_GREY, 0.72f);
  }

  // ---- G-G 图：背景圆 + 同心虚线(0.5/1.0/1.5g) + 十字轴 ----
  gfx->drawCircle(gcx, gcy, 98, DD_EDGE);
  dashedCircle(gcx, gcy, 33, DD_GRID);       // 0.5g
  dashedCircle(gcx, gcy, 65, DD_GRID);       // 1.0g
  dashedCircle(gcx, gcy, 98, DD_GRID);       // 1.5g（与背景重合，省略亦可，保留加强）
  gfx->drawFastHLine(gcx - 98, gcy, 197, DD_AXIS);
  gfx->drawFastVLine(gcx, gcy - 98, 197, DD_AXIS);

  // 轴标签 / 刻度
  cnTextVisualCenter(cn24, "加速", gcx, gcy - 112, DD_DIM, 0.42f);
  cnTextVisualCenter(cn24, "制动", gcx, gcy + 112, DD_DIM, 0.42f);
  cnTextVisualCenter(cn24, "左", gcx - 112, gcy + 2, DD_DIM, 0.42f);
  cnTextVisualCenter(cn24, "右", gcx + 112, gcy + 2, DD_DIM, 0.42f);

  // ---- 轨迹（渐隐折线）----
  const uint32_t now = millis();
  bool prev = false;
  int oldX = 0, oldY = 0;
  for (unsigned i = 0; i < gOutput.count; i++) {
    const auto &v = gOutput.trail[(gOutput.head + 100 - gOutput.count + i) % 100];
    if (!v.valid || uint32_t(now - v.at) >= 5000) { prev = false; continue; }
    int x, y; ggPoint(v.lateral, v.longitudinal, x, y);
    const int fade = int(uint32_t(now - v.at) * 200 / 5000);   // 0=新(亮青) → 200=旧(暗)
    const uint16_t col = blend565(C_CYAN, C_BLACK, fade);
    if (prev) gfx->drawLine(oldX, oldY, x, y, col);
    oldX = x; oldY = y; prev = true;
  }
  // 当前点（高亮）
  if (gOutput.valid) {
    int x, y; ggPoint(gOutput.lateral, gOutput.longitudinal, x, y);
    aaDisc(x, y, 6, C_CYAN);
    aaDisc(x, y, 2.5f, C_WHITE);
  }

  // ---- 四向峰值（围绕 G 图外侧）----
  char b[20];
  snprintf(b, sizeof(b), "%.2fg", gOutput.accel);
  cnTextVisualCenter(cn24, b, gcx, 128, C_GREEN, 0.6f);         // 加速峰（上）
  snprintf(b, sizeof(b), "%.2fg", gOutput.brake);
  cnTextVisualCenter(cn24, b, gcx, 316, C_RED, 0.6f);           // 制动峰（下）
  snprintf(b, sizeof(b), "%.2f", gOutput.left);
  cnTextVisualCenter(cn24, b, 108, gcy - 2, C_CYAN, 0.55f);     // 左峰
  snprintf(b, sizeof(b), "%.2f", gOutput.right);
  cnTextVisualCenter(cn24, b, 358, gcy - 2, C_CYAN, 0.55f);     // 右峰

  // ---- 事件计数条 ----
  gfx->fillRoundRect(96, 366, 274, 42, 12, DD_PANEL);
  gfx->drawRoundRect(96, 366, 274, 42, 12, DD_EDGE);
  cnTextVisualCenter(cn24, "急加速", 148, 379, C_GREY, 0.44f);
  cnTextVisualCenter(cn24, "急刹", 233, 379, C_GREY, 0.44f);
  cnTextVisualCenter(cn24, "急弯", 318, 379, C_GREY, 0.44f);
  // uint32_t 在本平台是 unsigned long，%u 会触发 -Wformat 错误；强转为 unsigned int。
  snprintf(b, sizeof(b), "%u", (unsigned)cntAccel);
  cnTextVisualCenter(cn24, b, 148, 397, C_GREEN, 0.68f);
  snprintf(b, sizeof(b), "%u", (unsigned)cntBrake);
  cnTextVisualCenter(cn24, b, 233, 397, C_RED, 0.68f);
  snprintf(b, sizeof(b), "%u", (unsigned)cntTurn);
  cnTextVisualCenter(cn24, b, 318, 397, DD_AMBER, 0.68f);

  // ---- 状态行 ----
  if (ready) {
    aaDisc(150, 429, 4, C_GREEN);
    cnTextVisualCenter(cn24, "已校准 · IMU 就绪", 226, 429, C_GREEN, 0.46f);
  } else {
    aaDisc(150, 429, 4, DD_AMBER);
    cnTextVisualCenter(cn24, "等待校准", 226, 429, DD_AMBER, 0.46f);
  }
  cnTextVisualCenter(cn24, "右滑返回", 380, 429, DD_DIM, 0.42f);
}

inline void onEnter() { /* 计数保留，进入不重置 */ }

} // namespace DrivingDynamics
