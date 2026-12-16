#pragma once
// 资源监控小应用（应用中心第 1 格）。page = 5。
// 由 MotoNav.ino 在 PageNavigation.h / AppCenter.h 之后包含。
// 依赖调用方已提供：gfx / CX / LCD_WIDTH / LCD_HEIGHT / C_BLACK/C_WHITE/C_GREY /
//   printCentered / aaDisc / needFlush / bleConnected / bleAuthed / bleConnAt /
//   sr_engine_get_status / CpuMonitor。
//
// 布局（V2，圆屏防裁切）：466 圆屏内接正方形半宽 ~164（安全区 x/y ∈ [69,397]）。
//   内容宽 300px 居中（x 83..383），四层锁高，整体落在 y 118..372，
//   上下各留白，四角不触圆弧。字体为 6×8 点阵 × size。
//   标题/副标题 → CPU+运行时间 → 内存 → 蓝牙+语音。
// 数据源：CPU=CpuMonitor（idle hook），内存=heap_caps，蓝牙=ble* 全局，
//   语音=sr_engine_get_status，uptime=millis。
#include <esp_heap_caps.h>                 // heap_caps_get_free_size/total_size
#include "../voice/sr_engine.h"            // sr_engine_get_status / vp_sr_status_t
#include "../core/CpuMonitor.h"

namespace ResourceMonitor {

// 采样节流：每 1000ms 重采一次 CPU/Uptime，界面每秒重绘时读缓存。
static uint32_t lastSampleAt = 0;

inline void sampleIfDue(uint32_t now) {
  if (now - lastSampleAt < 1000) return;
  lastSampleAt = now;
  CpuMonitor::setCached(CpuMonitor::sample());
}

// 进度条：x,y 为左上角，w 宽、h 高（3px），pct 0..100，颜色 col。
inline void bar(int x, int y, int w, int pct, uint16_t col) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  gfx->fillRect(x, y, w, 3, 0x18E3);                 // 深色轨道
  gfx->fillRect(x, y, w * pct / 100, 3, col);        // 填充
}

// 画一张卡片圆角底 + 可选色点。
inline void card(int x, int y, int w, int h) {
  gfx->fillRoundRect(x, y, w, h, 10, 0x1082);        // 深灰卡片底（与 JunctionOverlay 同色系）
}

inline void draw() {
  if (deviceControls.asleep) return;
  const uint32_t now = millis();
  sampleIfDue(now);

  gfx->fillScreen(C_BLACK);
  needFlush = true;

  const int L = 83, R = 383, W = R - L;             // 内容左右边界，宽 300
  const int MID = CX;                               // 233

  // ---- 标题 ----
  printCentered("资源监控", MID, 116, 2, C_WHITE);
  printCentered("下滑返回 · 每秒刷新", MID, 140, 1, C_GREY);

  // ---- 第 1 层：CPU + 运行时间（y 168..222，高 54）----
  const int cw = (W - 10) / 2;                       // 每卡宽 ~145
  const int rx = L + cw + 10;
  card(L, 168, cw, 54);
  card(rx, 168, cw, 54);
  printCentered("CPU 占用", L + cw / 2, 174, 1, C_GREY);
  {
    char b[16]; snprintf(b, sizeof(b), "%d%%", CpuMonitor::cached());
    printCentered(b, L + cw / 2, 187, 2, C_CYAN);
  }
  bar(L + 14, 211, cw - 28, CpuMonitor::cached(), C_CYAN);

  printCentered("运行时间", rx + cw / 2, 174, 1, C_GREY);
  {
    const uint32_t s = now / 1000;
    char b[16]; snprintf(b, sizeof(b), "%lu:%02lu", s / 60, s % 60);
    printCentered(b, rx + cw / 2, 187, 2, C_WHITE);
  }
  printCentered("min:sec", rx + cw / 2, 210, 1, C_GREY);

  // ---- 第 2 层：内存（y 232..300，高 68）----
  card(L, 232, W, 68);
  printCentered("内存占用", MID, 238, 1, C_GREY);
  {
    const size_t intFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t intTotal = heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const int intPct = intTotal ? (int)(100 - (uint64_t)intFree * 100 / intTotal) : 0;
    printCentered("内部 RAM", L + 70, 256, 1, C_WHITE);
    char b[24]; snprintf(b, sizeof(b), "%u/%u KB", (unsigned)(intFree / 1024), (unsigned)(intTotal / 1024));
    printCentered(b, R - 78, 256, 1, C_GREY);
    bar(L + 14, 270, W - 28, intPct, 0x07E0);
  }
  {
    const size_t psFree = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const size_t psTotal = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    const int psPct = psTotal ? (int)(100 - (uint64_t)psFree * 100 / psTotal) : 0;
    printCentered("PSRAM", L + 70, 278, 1, C_WHITE);
    char b[24]; snprintf(b, sizeof(b), "%u/%u MB", (unsigned)(psFree / 1048576), (unsigned)(psTotal / 1048576));
    printCentered(b, R - 78, 278, 1, C_GREY);
    bar(L + 14, 292, W - 28, psPct, 0x07E0);
  }

  // ---- 第 3 层：蓝牙 + 语音（y 310..372，高 62）----
  card(L, 310, cw, 62);
  card(rx, 310, cw, 62);
  printCentered("蓝牙", L + cw / 2, 316, 1, C_GREY);
  {
    const bool on = bleConnected;
    const uint16_t dot = on ? (bleAuthed ? 0x07E0 : 0xFFE0) : C_RED;
    aaDisc(L + cw / 2 - 30, 334, 3, dot);
    printCentered(on ? (bleAuthed ? "已连接" : "未认证") : "未连接", L + cw / 2 + 8, 328, 1, C_WHITE);
    char b[24];
    if (on) { const uint32_t sec = (millis() - bleConnAt) / 1000; snprintf(b, sizeof(b), "已连接 %lu:%02lu", sec / 60, sec % 60); }
    else snprintf(b, sizeof(b), "等待连接");
    printCentered(b, L + cw / 2, 350, 1, C_GREY);
  }
  printCentered("语音服务", rx + cw / 2, 316, 1, C_GREY);
  {
    vp_sr_status_t st; sr_engine_get_status(&st);
    const bool ok = st.init_done && st.feed_alive && st.fetch_alive;
    const uint16_t dot = ok ? 0x07E0 : C_RED;
    aaDisc(rx + cw / 2 - 34, 334, 3, dot);
    printCentered(ok ? (st.listening ? "聆听中" : "运行中") : "异常", rx + cw / 2 + 4, 328, 1, C_WHITE);
    char b[24]; snprintf(b, sizeof(b), "唤醒 %u 次", (unsigned)st.wake_cnt);
    printCentered(b, rx + cw / 2, 350, 1, C_GREY);
  }
}

// 进出：进入时立即采样一次，保证首屏 CPU 不是占位 0。
inline void onEnter() { lastSampleAt = 0; sampleIfDue(millis()); }

} // namespace ResourceMonitor
