#pragma once
// 款式 2：运动双环——外圈红色秒弧 + 内圈白色分弧 + 中央数字时间。
namespace DialSport {
inline void draw(bool valid, int hour, int minute, float second) {
  gfx->fillScreen(C_BLACK);
  DialCommon::baseRings();
  const float secP = valid ? second / 60.f : 0.f;
  const float minP = valid ? (minute + second / 60.f) / 60.f : 0.f;
  // 两圈都留顶部 8° 缺口；arcBand 跨度上限 180°，由 arcSpan 自动分段。
  DialCommon::arcSpan(8.f, 352.f, 197.f, 207.f, 0x4882);   // 秒环暗底
  DialCommon::arcSpan(8.f, 8.f + 344.f * secP, 197.f, 207.f, C_RED);
  DialCommon::arcSpan(8.f, 352.f, 180.f, 188.f, 0x29A7);   // 分环暗底
  DialCommon::arcSpan(8.f, 8.f + 344.f * minP, 180.f, 188.f, C_WHITE);
  DialCommon::brandMark();
  char t[6];
  if (valid) snprintf(t, sizeof(t), "%02d:%02d", hour, minute);
  else snprintf(t, sizeof(t), "--:--");
  printCentered(t, CX, 208, 7, valid ? C_WHITE : C_GREY);
  printCentered("SPORT", CX, 318, 2, C_RED);
  static const int decoDeg[] = {120, 150, 210, 240};
  for (unsigned i = 0; i < sizeof(decoDeg) / sizeof(decoDeg[0]); ++i) {
    float x, y; DialCommon::point(decoDeg[i], 152.f, x, y);
    gfx->fillCircle(x, y, 3, 0x1B6D);
  }
}

inline void mini(int cx, int cy, float r) {
  gfx->drawCircle(cx, cy, r, 0x2187);
  DialCommon::miniArc(cx, cy, r - 3, 0, 300, C_RED);
  DialCommon::miniArc(cx, cy, r - 11, 0, 210, C_WHITE);
  printCentered("88:88", cx, cy - 4, 1, C_WHITE);
}
}
