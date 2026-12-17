#pragma once
// 万年历 app（page 9）：圆屏公历月历 + 农历 + 节气，样式对齐用户参考图。
// 数据：公历来自 homeClock（HOME 页定义），农历来自 lunar.c（查表 1901~2099），
//       节气来自 solar_terms.h（离线天文算法生成，北京时间）。
// 字体铁律：全部文字用 cn24（缩放），不引入其他字体。
// 导航：右滑回应用中心（导航铁律）；翻月/翻年用点按箭头；BOOT 短按回今天。
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "core/CnText.h"
#include "resources/cn_assets.h"
#include "time/lunar.h"          // lunar_from_ymd / lunar_day_name / lunar_month_name / lunar_ganzhi
#include "resources/solar_terms.h"  // SOLAR_TERM_DAYS / SOLAR_TERM_YEAR_MIN/MAX

namespace Calendar {

// 参考图配色（RGB565，均由 #RRGGBB 换算）；前缀 CAL_ 避开 DeviceContext.h 的 C_* 宏。
static const uint16_t CAL_PINK  = 0xFA6D;  // 周末 #FF4D6A
static const uint16_t CAL_GREY  = 0x8C72;  // 农历/星期/箭头 #8E8E93
static const uint16_t CAL_DIM   = 0x5ACB;  // 非本月日期 #5A5A5E
static const uint16_t CAL_PILL  = 0x18E3;  // 胶囊底 #1C1C1E
static const uint16_t CAL_TODAY = 0x39C7;  // 今日深灰圆 #3A3A3C
static const uint16_t CAL_LINE  = 0x4A49;  // 详情条竖线 #48484A

// 24 节气名（termIdx: 0=小寒 … 23=冬至），与 solar_terms.h 表序一致。
static const char *const JQ[24] = {
  "小寒", "大寒", "立春", "雨水", "惊蛰", "春分", "清明", "谷雨",
  "立夏", "小满", "芒种", "夏至", "小暑", "大暑", "立秋", "处暑",
  "白露", "秋分", "寒露", "霜降", "立冬", "小雪", "大雪", "冬至"
};
static const char *const WEEK[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};

// 视图状态
static int  s_viewYear = 2026, s_viewMonth = 12;
static int  s_selDay = 23;         // 底部详情对应的日期
static bool s_yearMode = false;    // true: ‹/› 翻年
static int  s_todayY = 0, s_todayM = 0, s_todayD = 0;  // 今日（未校时为 0）
static bool s_synced = false;

// 前向声明
inline void draw();
inline void goToday();

// 闰年 / 当月天数
inline bool isLeap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
inline int daysInMonth(int y, int m) {
  static const int dm[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  if (m < 1 || m > 12) return 30;
  return dm[m-1] + ((m == 2 && isLeap(y)) ? 1 : 0);
}

// Zeller 同余：返回 0=周日 … 6=周六
inline int weekday(int y, int m, int d) {
  if (m < 3) { m += 12; y -= 1; }
  int k = y % 100, j = y / 100;
  int h = (d + 13 * (m + 1) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
  // Zeller: 0=周六,1=周日,2=周一... → 转成 0=周日
  return (h + 6) % 7;
}

// 查节气：命中返回节气名指针，否则 NULL。termIdx 的月份固定 = idx/2 + 1。
inline const char *solarTermAt(int y, int m, int d) {
  if (y < SOLAR_TERM_YEAR_MIN || y > SOLAR_TERM_YEAR_MAX) return NULL;
  const int base = (y - SOLAR_TERM_YEAR_MIN) * 24;
  // 该月对应的两个节气序：2*(m-1) 与 2*(m-1)+1
  for (int k = 0; k < 2; ++k) {
    const int idx = (m - 1) * 2 + k;
    if (idx < 0 || idx > 23) continue;
    if (SOLAR_TERM_DAYS[base + idx] == d) return JQ[idx];
  }
  return NULL;
}

// 每秒调用：从 homeClock 读今日；日期变化时更新并（若在页面）重绘。
inline void tick(uint32_t now) {
  HomeClock::Reading r;
  if (!homeClock.read(now, r)) {
    if (s_synced) { s_synced = false; if (page == 9) draw(); }
    return;
  }
  if (!s_synced || r.year != s_todayY || r.month != s_todayM || r.day != s_todayD) {
    s_synced = true;
    s_todayY = r.year; s_todayM = r.month; s_todayD = r.day;
    // 首次同步：把视图与选中日定位到今天
    static bool firstSync = true;
    if (firstSync) { firstSync = false; goToday(); }
    else if (page == 9) draw();
  }
}

inline void onEnter() {
  // 每次进入：若已校时，视图回到今天（选中日也回今天）
  if (s_synced) goToday();
  draw();
}

inline void goToday() {
  if (!s_synced) return;
  s_viewYear = s_todayY;
  s_viewMonth = s_todayM;
  s_selDay = s_todayD;
  s_yearMode = false;
  if (page == 9) draw();
}

// 翻月（跨年钳制 1901~2099）
inline void shiftMonth(int delta) {
  int y = s_viewYear, m = s_viewMonth + delta;
  while (m < 1) { m += 12; y--; }
  while (m > 12) { m -= 12; y++; }
  if (y < SOLAR_TERM_YEAR_MIN || y > SOLAR_TERM_YEAR_MAX) return;
  s_viewYear = y; s_viewMonth = m;
  // 选中日钳到当月最后一天
  if (s_selDay > daysInMonth(y, m)) s_selDay = daysInMonth(y, m);
  draw();
}

inline void shiftYear(int delta) {
  int y = s_viewYear + delta;
  if (y < SOLAR_TERM_YEAR_MIN || y > SOLAR_TERM_YEAR_MAX) return;
  s_viewYear = y;
  if (s_selDay > daysInMonth(y, s_viewMonth)) s_selDay = daysInMonth(y, s_viewMonth);
  draw();
}

// 点按：把原始触摸坐标换算到画布坐标后命中。
// 命中区：左箭头 ‹ (x 90~150, y 30~80)、右箭头 › (x 320~380, y 30~80)、
//         年月文字 (x 150~320, y 30~80)、日期格（7 列 × 最多 6 行）。
inline void tap(int rawX, int rawY) {
  if (page != 9) return;
  int hx = rawX, hy = rawY;
  antiBurnTouchCompensate(hx, hy);
  float cdx = hx - CX, cdy = hy - CX;
  touchVectorToCanvas(cdx, cdy);
  const int x = lroundf(CX + cdx), y = lroundf(CX + cdy);

  // 年月行
  if (y >= 30 && y <= 82) {
    if (x >= 88 && x < 150) {
      if (s_yearMode) shiftYear(-1); else shiftMonth(-1);
      return;
    }
    if (x >= 316 && x < 378) {
      if (s_yearMode) shiftYear(1); else shiftMonth(1);
      return;
    }
    if (x >= 150 && x <= 316) { s_yearMode = !s_yearMode; draw(); return; }
  }

  // 日期格：列中心 61+58*i（≈32..434），行基线 149/194/238/283/327（+可选第6行 372）
  const int firstWd = weekday(s_viewYear, s_viewMonth, 1);
  const int dim = daysInMonth(s_viewYear, s_viewMonth);
  const int rows = (firstWd + dim + 6) / 7;
  const int rowBase[6] = {149, 194, 238, 283, 327, 372};
  for (int r = 0; r < rows && r < 6; ++r) {
    for (int c = 0; c < 7; ++c) {
      const int cx = 61 + 58 * c, cy = rowBase[r];
      if (abs(x - cx) > 28 || abs(y - cy) > 20) continue;
      const int idx = r * 7 + c;
      if (idx < firstWd || idx >= firstWd + dim) continue;  // 非本月格不响应
      const int d = idx - firstWd + 1;
      s_selDay = d;
      draw();
      return;
    }
  }
}

// 底部详情串：公历 + 星期 + 农历（或节气）
inline void detailSolar(char *buf, size_t cap) {
  snprintf(buf, cap, "%d月%d日", s_viewMonth, s_selDay);
}
inline void detailWeek(char *buf, size_t cap) {
  int w = weekday(s_viewYear, s_viewMonth, s_selDay);
  snprintf(buf, cap, "%s", WEEK[w]);
}
inline void detailLunar(char *buf, size_t cap) {
  const char *jq = solarTermAt(s_viewYear, s_viewMonth, s_selDay);
  lunar_info_t li;
  if (lunar_from_ymd(s_viewYear, s_viewMonth, s_selDay, &li)) {
    if (jq) snprintf(buf, cap, "农历 %s", jq);
    else {
      const char *mn = lunar_month_name(li.month, li.leap);
      const char *dn = lunar_day_name(li.day);
      snprintf(buf, cap, "农历 %s%s", mn ? mn : "", dn ? dn : "");
    }
  } else {
    snprintf(buf, cap, "农历 %s", jq ? jq : "--");
  }
}

inline void draw() {
  gfx->fillScreen(C_BLACK);
  needFlush = true;

  if (!s_synced) {
    cnTextVisualCenter(cn24, "万年历", CX, 150, C_WHITE, 1.4f);
    cnTextVisualCenter(cn24, "等待时间同步", CX, 214, CAL_GREY, 0.7f);
    return;
  }

  // 极淡圆轮廓
  gfx->drawCircle(CX, CX, 229, CAL_PILL);

  // 年月翻页行（y 中心约 60）
  cnTextVisualCenter(cn24, "‹", 118, 60, CAL_GREY, 0.9f);
  char ybuf[8], mbuf[8];
  snprintf(ybuf, sizeof(ybuf), "%d", s_viewYear);
  snprintf(mbuf, sizeof(mbuf), "%d", s_viewMonth);
  cnTextVisualCenter(cn24, ybuf, 182, 60, C_WHITE, 1.25f);
  cnTextVisualCenter(cn24, "年", 228, 60, CAL_GREY, 0.6f);
  cnTextVisualCenter(cn24, mbuf, 262, 60, C_WHITE, s_yearMode ? 0.95f : 1.25f);
  cnTextVisualCenter(cn24, "月", 298, 60, CAL_GREY, 0.6f);
  cnTextVisualCenter(cn24, "›", 352, 60, CAL_GREY, 0.9f);
  if (s_yearMode) cnTextVisualCenter(cn24, "点年月返回翻月", CX, 82, CAL_DIM, 0.38f);

  // 星期表头胶囊
  gfx->fillRoundRect(44, 92, 378, 26, 13, CAL_PILL);
  const int wcol[7] = {62, 120, 178, 236, 294, 352, 410};
  for (int i = 0; i < 7; ++i)
    cnTextVisualCenter(cn24, WEEK[i], wcol[i], 105, (i == 0 || i == 6) ? CAL_PINK : C_WHITE, 0.5f);

  // 日期网格
  const int firstWd = weekday(s_viewYear, s_viewMonth, 1);
  const int dim = daysInMonth(s_viewYear, s_viewMonth);
  const int prevY = s_viewMonth == 1 ? s_viewYear - 1 : s_viewYear;
  const int prevM = s_viewMonth == 1 ? 12 : s_viewMonth - 1;
  const int prevDim = daysInMonth(prevY, prevM);
  const int colX[7] = {61, 119, 177, 235, 293, 351, 409};
  const int rowY[6] = {149, 194, 238, 283, 327, 372};
  const int rows = (firstWd + dim + 6) / 7;

  char ds[8];
  for (int r = 0; r < rows && r < 6; ++r) {
    for (int c = 0; c < 7; ++c) {
      const int idx = r * 7 + c;
      const int inMonth = (idx >= firstWd && idx < firstWd + dim);
      int d;
      if (idx < firstWd) d = idx - firstWd + prevDim;              // 上月
      else if (idx >= firstWd + dim) d = idx - (firstWd + dim) + 1; // 下月
      else d = idx - firstWd + 1;
      const bool weekend = (c == 0 || c == 6);
      uint16_t numCol = inMonth ? (weekend ? CAL_PINK : C_WHITE) : CAL_DIM;
      uint16_t subCol = inMonth ? (weekend ? CAL_PINK : CAL_GREY) : CAL_DIM;
      const int cx = colX[c], cy = rowY[r];
      const bool isToday = inMonth && s_synced && d == s_todayD &&
                           s_viewYear == s_todayY && s_viewMonth == s_todayM;

      // 今日：深灰实心圆 + 白字 + 下方白点
      if (isToday) {
        gfx->fillCircle(cx, cy + 6, 19, CAL_TODAY);
        numCol = C_WHITE; subCol = C_WHITE;
      }
      snprintf(ds, sizeof(ds), "%d", d);
      cnTextVisualCenter(cn24, ds, cx, cy - 3, numCol, 0.78f);

      // 农历 / 节气（小字，y+14）
      const char *sub = "--";
      if (inMonth) {
        const char *jq = solarTermAt(s_viewYear, s_viewMonth, d);
        if (jq) sub = jq;
        else {
          lunar_info_t li;
          if (lunar_from_ymd(s_viewYear, s_viewMonth, d, &li)) sub = lunar_day_name(li.day) ? lunar_day_name(li.day) : "--";
        }
      }
      cnTextVisualCenter(cn24, sub, cx, cy + 16, subCol, 0.4f);
      if (isToday) gfx->fillCircle(cx, cy + 31, 2, C_WHITE);
    }
  }

  // 底部详情条：双栏胶囊
  gfx->fillRoundRect(120, 382, 226, 38, 19, CAL_PILL);
  gfx->drawFastVLine(233, 391, 20, CAL_LINE);
  char b1[24], b2[16], b3[40];
  detailSolar(b1, sizeof(b1)); detailWeek(b2, sizeof(b2)); detailLunar(b3, sizeof(b3));
  cnTextVisualCenter(cn24, b1, 178, 393, C_WHITE, 0.56f);
  cnTextVisualCenter(cn24, b2, 178, 410, CAL_GREY, 0.46f);
  cnTextVisualCenter(cn24, b3, 300, 401, C_WHITE, 0.5f);
}

} // namespace Calendar
