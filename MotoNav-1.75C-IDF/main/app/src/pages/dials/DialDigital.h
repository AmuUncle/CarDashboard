#pragma once
// 款式 1：数字极简——大号时间 + 外圈秒进度环 + 日期，偏新能源车风格。
namespace DialDigital {
inline void draw(bool valid, int hour, int minute, float second) {
  gfx->fillScreen(C_BLACK);
  DialCommon::baseRings();
  // 外圈秒进度：留出顶部 8° 缺口给状态栏。
  const float secDeg = second * 6.f;
  DialCommon::arcSpan(8.f, 8.f + 344.f * (secDeg / 360.f), 199.f, 205.f, 0x1B6D);
  DialCommon::brandMark();
  char t[6];
  if (valid) snprintf(t, sizeof(t), "%02d:%02d", hour, minute);
  else snprintf(t, sizeof(t), "--:--");
  printCentered(t, CX, 205, 8, valid ? C_WHITE : C_GREY);
  if (valid) printCentered(homeClockDate, CX, 300, 2, 0x9536);
  else printCentered("NO TIME SYNC", CX, 300, 2, C_GREY);
  // 中央下方一道短横线，呼应原表盘的铭牌分隔线。
  gfx->drawFastHLine(CX - 26, 330, 52, 0x2187);
}

inline void mini(int cx, int cy, float r) {
  gfx->drawCircle(cx, cy, r, 0x2187);
  DialCommon::miniArc(cx, cy, r - 3, 0, 280, 0x1B6D);
  printCentered("88:88", cx, cy - 4, 1, C_WHITE);
  printCentered("12.01", cx, cy + 9, 1, 0x9536);
}
}
