#pragma once
// 资源监控小应用（应用中心第 1 格）。page = 5。
// 由 MotoNav.ino 在 PageNavigation.h / AppCenter.h 之后包含。
// 依赖调用方已提供：gfx / CX / LCD_WIDTH / LCD_HEIGHT / C_BLACK/C_WHITE/C_GREY/C_CYAN/C_GREEN/C_RED /
//   cn24 / cnTextVisualCenter / needFlush / bleConnected / bleAuthed / bleConnAt /
//   sr_engine_get_status / CpuMonitor。
//
// 布局（V4）：标题上移、无副标题、四行卡片整体在圆屏内垂直居中。
//   标题视觉中心 y≈82；卡片 x 80..386（宽 306），y 114/175/236/297（高 55，行距 6），
//   整组上沿 114、下沿 352，中心恰为屏幕中线 233；四角距圆心 ~194 < 233 半径，全部落圆内。
//   中文/数字统一用 cn24（24px 真点阵）按 scale 放大，视觉居中定位。
// 数据源：CPU=CpuMonitor（idle hook），内存=heap_caps，蓝牙=ble* 全局，
//   语音=sr_engine_get_status，uptime=millis。
#include <esp_heap_caps.h>                 // heap_caps_get_free_size/total_size
#include "../voice/sr_engine.h"            // sr_engine_get_status / vp_sr_status_t
#include "../core/CpuMonitor.h"
#include "core/CnText.h"                   // cnTextVisualCenter / cn24（第 22 行已定义）
#include "resources/cn_assets.h"            // extern const CnFont cn24

namespace ResourceMonitor {

// 采样节流：每 1000ms 重采一次 CPU/Uptime，界面每秒重绘时读缓存。
static uint32_t lastSampleAt = 0;

inline void sampleIfDue(uint32_t now) {
  if (now - lastSampleAt < 1000) return;
  lastSampleAt = now;
  CpuMonitor::setCached(CpuMonitor::sample());
}

// 卡片圆角底。
inline void card(int x, int y, int w, int h) {
  gfx->fillRoundRect(x, y, w, h, 12, 0x1082);       // 深灰卡片底
}

// 状态色点。
inline void dot(int cx, int cy, uint16_t col) {
  aaDisc(cx, cy, 6, col);
}

// 进度条：x,y 左上角，w 宽、h 高，pct 0..100。
inline void bar(int x, int y, int w, int pct, uint16_t col) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  gfx->fillRect(x, y, w, 4, 0x18E3);                // 轨道
  if (pct > 0) gfx->fillRect(x, y, w * pct / 100, 4, col);
}

inline void draw() {
  if (deviceControls.asleep) return;
  const uint32_t now = millis();
  sampleIfDue(now);

  gfx->fillScreen(C_BLACK);
  needFlush = true;

  const int CXs = CX;                                // 233

  // ---- 标题（上移；副标题已按用户要求去掉）----
  cnTextVisualCenter(cn24, "资源监控", CXs, 72, C_WHITE, 1.15f);

  const int LX = 80, CW = 306;                       // 卡片左右边界
  const int LBLX = 150;                              // 标签视觉中心
  const int VALX = 300;                              // 数值视觉中心

  const int HCARD = 55;
  const int VSPACE = 10;

  const int TCARD = 114;

  // ---- 第 1 行：CPU（y 114..169）----
  {
    const int y = TCARD + 0 * (VSPACE + HCARD), cy = y + 27;
    card(LX, y, CW, HCARD);
    dot(103, cy, C_CYAN);
    cnTextVisualCenter(cn24, "CPU 占用", LBLX, cy, C_GREY, 0.72f);
    const int pct = CpuMonitor::cached();
    char b[16]; snprintf(b, sizeof(b), "%d%%", pct);
    cnTextVisualCenter(cn24, b, VALX, cy - 2, C_CYAN, 1.05f);
    bar(180, y + 45, 180, pct, C_CYAN);
  }

  // ---- 第 2 行：内存（内部 RAM + PSRAM，y 175..230）----
  {
    const int y = TCARD + 1 * (VSPACE + HCARD), cy = y + 27;
    card(LX, y, CW, HCARD);
    dot(103, cy, C_GREEN);
    cnTextVisualCenter(cn24, "内存占用", LBLX, cy, C_GREY, 0.72f);
    const size_t intFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t intTotal = heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t psFree = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const size_t psTotal = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    const int intPct = intTotal ? (int)(100 - (uint64_t)intFree * 100 / intTotal) : 0;
    const int psPct = psTotal ? (int)(100 - (uint64_t)psFree * 100 / psTotal) : 0;
    char b[24]; snprintf(b, sizeof(b), "%d / %d%%", intPct, psPct);
    cnTextVisualCenter(cn24, b, VALX, cy - 2, C_GREEN, 0.88f);
    bar(180, y + 45, 86, intPct, C_CYAN);
    bar(270, y + 45, 86, psPct, C_GREEN);
  }

  // ---- 第 3 行：蓝牙（y 236..291）----
  {
    const int y = TCARD + 2 * (VSPACE + HCARD), cy = y + 24;
    card(LX, y, CW, HCARD);
    const bool on = bleConnected;
    const uint16_t col = !on ? C_RED : (bleAuthed ? C_GREEN : 0xFFE0);
    dot(103, cy, col);
    cnTextVisualCenter(cn24, "蓝牙连接", LBLX, cy, C_GREY, 0.72f);
    const char *st = !on ? "未连接" : (bleAuthed ? "已连接" : "未认证");
    cnTextVisualCenter(cn24, st, VALX, cy - 4, col, 0.92f);
    if (on) {
      const uint32_t sec = (millis() - bleConnAt) / 1000;
      char b[24]; snprintf(b, sizeof(b), "%lu:%02lu", sec / 60, sec % 60);
      cnTextVisualCenter(cn24, b, VALX, cy + 18, C_GREY, 0.60f);
    } else {
      cnTextVisualCenter(cn24, "等待连接", VALX, cy + 18, C_GREY, 0.60f);
    }
  }

  // ---- 第 4 行：语音（y 297..352）----
  {
    const int y = TCARD + 3 * (VSPACE + HCARD), cy = y + 23;
    card(LX, y, CW, HCARD);
    vp_sr_status_t st; sr_engine_get_status(&st);
    const bool ok = st.init_done && st.feed_alive && st.fetch_alive;
    const uint16_t col = ok ? C_GREEN : C_RED;
    dot(103, cy, col);
    cnTextVisualCenter(cn24, "语音服务", LBLX, cy, C_GREY, 0.72f);
    const char *s = !ok ? "异常" : (st.listening ? "拾音中" : "运行中");
    cnTextVisualCenter(cn24, s, VALX, cy - 4, col, 0.92f);
    char b[24]; snprintf(b, sizeof(b), "唤醒 %u 次", (unsigned)st.wake_cnt);
    cnTextVisualCenter(cn24, b, VALX, cy + 18, C_GREY, 0.60f);
  }
}

// 进出：进入时立即采样一次，保证首屏 CPU 不是占位 0。
inline void onEnter() { lastSampleAt = 0; sampleIfDue(millis()); }

} // namespace ResourceMonitor
