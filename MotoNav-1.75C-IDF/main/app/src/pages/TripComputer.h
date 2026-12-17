#pragma once
// 行车电脑小应用（应用中心第 2 格）。page = 6。
// 由 MotoNav.ino 在 PageNavigation.h / AppCenter.h 之后包含（单编译单元，static 状态仅此一份）。
//
// 依赖调用方已提供：gfx / CX / LCD_WIDTH / LCD_HEIGHT / C_BLACK/C_WHITE/C_GREY/C_CYAN/C_GREEN/C_RED /
//   cn24 / cnTextVisualCenter / aaDisc / blend565 / RGB565 / PI / needFlush /
//   speedKmh / speedAt（全局车速链路，BLE #v，约 1Hz 整数 km/h，-1=无数据）/ page / deviceControls。
//
// 数据：全程用现成车速链路，不新增协议/硬件。里程为「速度梯形积分估算值」，非仪表级精度。
// 字体铁律：全部文字/数字用 cn24 真点阵（大字用 cn24 放大）；未用 spd80，因七段字体无小数点。
// 导航铁律：右滑返回由 FixedPageLayout 处理；本页只提供静态绘制 + 低频 tick + 点按清零。
//
// 交互：左下角「点按清零」区，第一次点按进入待确认（3 秒内），再点一次才清零——防误触。
//       由于 tap 回调只给坐标不含按压时长，用「双击确认」替代方案里的「长按确认」，效果等价。

#include <Preferences.h>
#include <cmath>                             // fabsf / fmaxf
#include "core/CnText.h"                     // cn24 / cnTextVisualCenter
#include "resources/cn_assets.h"             // extern const CnFont cn24

namespace TripComputer {

// ---- 配色（RGB565，与 UI 预览一致）----
// 注意：前缀 TC_ 避免与 DeviceContext.h 的全局颜色宏撞名——
// 全局宏会在预处理期无条件展开，同名 constexpr 会被替换成字面量导致语法错误。
static constexpr uint16_t TC_AMBER = 0xFD84;  // #FFB020 琥珀：0-100
static constexpr uint16_t TC_DIM   = 0x4ACE;  // #4A5A73 暗灰：提示/刻度
static constexpr uint16_t TC_CARD  = 0x10E5;  // #141d2b 卡片底
static constexpr uint16_t TC_EDGE  = 0x1E30;  // 卡片描边（深蓝灰）
static constexpr uint16_t TC_TRACK = 0x1B27;  // 弧环轨道底

// ---- 行程状态（跨页面保留，离开不清零）----
static float    distanceKm = 0.0f;    // 本次里程（梯形积分估算）
static float    maxSpeed   = 0.0f;    // 本次最高车速
static float    moveSec    = 0.0f;    // 有效行驶秒数（只统计速度有效段）
static uint32_t run001Ms   = 0;       // 本次行程最佳 0-100 耗时（ms），0=未完成
static uint32_t best001Ms  = 0;       // 全局最佳 0-100（NVS tripBest001）
static float    totalKm    = 0.0f;    // 累计里程（NVS tripTotalKm）

// ---- 采样去抖 / 有效性 ----
static uint32_t lastSpeedAt = 0;      // 上次参与积分的速度包时间戳（speedAt）
static int      lastSpeed   = -1;     // 上次速度
static bool     armed001    = false;  // 已出现 <2km/h 起点，等待冲上 100
static uint32_t belowAt     = 0;      // 最近一次 <2km/h 的时刻

// ---- 清零双击确认 ----
static uint32_t clearArmAt = 0;       // 第一次点按清零的时刻（0=未布防）

// NVS 存取（命名空间 "motonav"，与项目其余设置一致）
// 0-100 耗时以毫秒整数存 int（最长 60s=60000ms，远在 int32 范围内），与项目 NVS 惯例一致。
inline void loadBest() {
  Preferences pr;
  if (pr.begin("motonav", true)) {
    best001Ms = (uint32_t)pr.getInt("tripBest001", 0);
    totalKm   = pr.getFloat("tripTotalKm", 0.0f);
    pr.end();
  }
}
inline void saveBest() {
  Preferences pr;
  if (pr.begin("motonav", false)) {
    pr.putInt("tripBest001", (int)best001Ms);
    pr.putFloat("tripTotalKm", totalKm);
    pr.end();
  }
}

// 速度有效性：无数据 / 断流 >3s 视为无效
inline bool speedValid(uint32_t now) {
  return speedKmh >= 0 && (now - speedAt) <= 3000;
}

// 低频采样：主循环每帧调用，内部按速度包更新节流（BLE #v 约 1Hz）。
// 仅在 page==6 时累计；离开页面把基准同步到当前速度，回来从当前速度起算（不追溯历史）。
inline void tick(uint32_t now) {
  if (page != 6) {
    lastSpeedAt = speedAt;
    lastSpeed   = speedKmh;
    return;
  }
  if (!speedValid(now)) return;                 // 断流：暂停积分、不计时
  if (speedAt == lastSpeedAt) return;           // 无新速度包

  if (lastSpeedAt == 0 || lastSpeed < 0) {      // 首次进入：只起算，不追溯
    lastSpeedAt = speedAt;
    lastSpeed   = speedKmh;
    if (speedKmh < 2) { armed001 = true; belowAt = speedAt; }
    return;
  }

  const uint32_t dt = speedAt - lastSpeedAt;     // ms
  const int v = speedKmh;
  if (dt == 0 || dt > 3000) {                    // 间隔异常：同步基准，丢弃该段
    lastSpeedAt = speedAt; lastSpeed = v;
    return;
  }
  if (fabsf((float)v - (float)lastSpeed) > 80.0f && dt < 1000) {  // 跳变干扰：丢弃
    lastSpeedAt = speedAt; lastSpeed = v;
    return;
  }

  // 梯形积分：路程 = 平均速度(km/h) × dt(h)
  const float dtH = dt / 3600000.0f;
  const float seg = (lastSpeed + v) * 0.5f * dtH;
  if (seg > 0) {
    distanceKm += seg;
    totalKm    += seg;
    moveSec    += dt / 1000.0f;                  // 只统计有效速度段
  }
  if (v > maxSpeed) maxSpeed = v;

  // 0-100：从 <2km/h 起算，首次冲到 >=100 记录耗时
  if (v < 2) { armed001 = true; belowAt = speedAt; }
  else if (armed001 && v >= 100 && run001Ms == 0 && belowAt) {
    const uint32_t ms = speedAt - belowAt;
    if (ms > 0 && ms < 60000) {
      run001Ms = ms;
      if (best001Ms == 0 || ms < best001Ms) { best001Ms = ms; saveBest(); }
    }
    armed001 = false;
  }

  lastSpeedAt = speedAt;
  lastSpeed   = v;
}

// ---- 绘图小工具 ----

// 画一段圆弧：a0/a1 为「从正上方顺时针」的角度（度），用 aaDisc 逐点画圆帽，视觉平滑。
inline void arc(float cx, float cy, float rad, float a0, float a1, uint16_t col, float thick) {
  if (a1 <= a0) return;
  const float step = 1.5f;
  for (float a = a0; a <= a1; a += step) {
    const float r = a * PI / 180.0f;
    aaDisc(cx + rad * sinf(r), cy - rad * cosf(r), thick * 0.5f, col);
  }
  const float re = a1 * PI / 180.0f;
  aaDisc(cx + rad * sinf(re), cy - rad * cosf(re), thick * 0.5f, col);  // 补终点
}

inline void card(int x, int y, int w, int h) {
  gfx->fillRoundRect(x, y, w, h, 12, TC_CARD);
  gfx->drawRoundRect(x, y, w, h, 12, TC_EDGE);
}

inline void draw() {
  if (deviceControls.asleep) return;
  const int CXs = CX;
  gfx->fillScreen(C_BLACK);
  needFlush = true;

  // ---- 标题 + 下划线 ----
  cnTextVisualCenter(cn24, "行车电脑", CXs, 84, C_WHITE, 1.05f);
  gfx->fillRect(CXs - 40, 102, 80, 2, C_CYAN);

  // ---- 中央弧环（圆心 233,232；半径 118；顶部 ±58° 开口）----
  const int acx = CXs, acy = 232, ar = 118;
  const float A0 = 58.0f, A1 = 302.0f;
  arc(acx, acy, ar, A0, A1, TC_TRACK, 9.0f);                // 轨道
  const float speedPct = (speedValid(millis()) && speedKmh > 0)
                       ? fminf(1.0f, (float)speedKmh / 120.0f) : 0.0f;
  if (speedPct > 0.01f) {
    const float ap = A0 + (A1 - A0) * speedPct;             // 青→绿渐变填充（分两段近似）
    const float amid = A0 + (A1 - A0) * speedPct * 0.5f;
    arc(acx, acy, ar, A0, amid, C_CYAN, 9.0f);
    arc(acx, acy, ar, amid, ap, C_GREEN, 9.0f);
  }
  // 刻度点（正上/右/下/左）
  aaDisc(acx, acy - ar, 2.5f, TC_DIM);
  aaDisc(acx + ar, acy, 2.5f, TC_DIM);
  aaDisc(acx, acy + ar, 2.5f, TC_DIM);
  aaDisc(acx - ar, acy, 2.5f, TC_DIM);

  // 环心大字：本次里程（cn24 放大；无 spd80 小数点问题）
  char b[24];
  snprintf(b, sizeof(b), "%.1f", distanceKm);
  cnTextVisualCenter(cn24, b, acx, 214, C_WHITE, 2.0f);
  cnTextVisualCenter(cn24, "本次里程 km", acx, 253, C_GREY, 0.58f);
  const int avg = moveSec > 1.0f ? (int)(distanceKm / moveSec * 3600.0f) : 0;
  const int mins = (int)(moveSec / 60.0f);
  char sub[40];
  snprintf(sub, sizeof(sub), "均速 %d · 行驶 %d min", avg, mins);
  cnTextVisualCenter(cn24, sub, acx, 284, C_GREEN, 0.5f);

  // ---- 四宫格数据卡 ----
  // 卡1 均速
  card(86, 300, 140, 60);
  cnTextVisualCenter(cn24, "平均车速", 156, 321, C_GREY, 0.5f);
  char v1[24]; snprintf(v1, sizeof(v1), "%d", avg);
  cnTextVisualCenter(cn24, v1, 148, 346, C_CYAN, 0.95f);
  cnTextVisualCenter(cn24, "km/h", 198, 346, C_GREY, 0.5f);
  // 卡2 最高速
  card(240, 300, 140, 60);
  cnTextVisualCenter(cn24, "最高车速", 310, 321, C_GREY, 0.5f);
  char v2[16]; snprintf(v2, sizeof(v2), "%d", (int)maxSpeed);
  cnTextVisualCenter(cn24, v2, 300, 346, C_WHITE, 0.95f);
  cnTextVisualCenter(cn24, "km/h", 352, 346, C_GREY, 0.5f);
  // 卡3 时长
  card(86, 368, 140, 52);
  cnTextVisualCenter(cn24, "行驶时长", 156, 387, C_GREY, 0.5f);
  const int hh = (int)(moveSec / 3600.0f);
  const int mm = ((int)moveSec / 60) % 60;
  const int ss = (int)moveSec % 60;
  char v3[24]; snprintf(v3, sizeof(v3), "%02d:%02d:%02d", hh, mm, ss);
  cnTextVisualCenter(cn24, v3, 156, 410, C_WHITE, 0.78f);
  // 卡4 0-100（保留；未完成显示 --）
  card(240, 368, 140, 52);
  cnTextVisualCenter(cn24, "0-100 km/h", 310, 387, C_GREY, 0.5f);
  char v4[24];
  if (run001Ms) snprintf(v4, sizeof(v4), "%.1f s", run001Ms / 1000.0f);
  else snprintf(v4, sizeof(v4), "--");
  cnTextVisualCenter(cn24, v4, 310, 410, run001Ms ? TC_AMBER : TC_DIM, 0.78f);

  // ---- 底部提示（上移到 y=430，避开圆屏裁切；x 收紧到安全区）----
  cnTextVisualCenter(cn24, clearArmAt ? "再按一次清零" : "点按清零", 130, 430,
                     clearArmAt ? TC_AMBER : TC_DIM, 0.42f);
  cnTextVisualCenter(cn24, "数据为估算", 336, 430, TC_DIM, 0.42f);
}

// 进出：进入时读取 NVS 最佳成绩；离开时清清零确认态。
inline void onEnter() { loadBest(); clearArmAt = 0; }
inline void onLeave() { clearArmAt = 0; }

// 清零区命中：左下角 (x 86..226, y 405..449)。
inline bool inClearZone(int x, int y) {
  antiBurnTouchCompensate(x, y);
  float dx = x - CX, dy = y - CX;
  touchVectorToCanvas(dx, dy);
  const int cx = lroundf(CX + dx), cy = lroundf(CX + dy);
  return cx >= 86 && cx <= 226 && cy >= 405 && cy <= 449;
}

// 点按：双击确认清零（第一次布防，3 秒内第二次执行）。
inline void tap(int rawX, int rawY) {
  if (dragging || page != 6 || callOn || pairOn) return;
  if (!inClearZone(rawX, rawY)) return;
  const uint32_t now = millis();
  if (clearArmAt && now - clearArmAt <= 3000) {
    distanceKm = 0; maxSpeed = 0; moveSec = 0; run001Ms = 0;
    armed001 = false; belowAt = 0;
    lastSpeedAt = speedAt; lastSpeed = speedKmh;
    clearArmAt = 0;
    draw();
  } else {
    clearArmAt = now;
    draw();                                      // 显示「再按一次清零」
  }
}

} // namespace TripComputer
