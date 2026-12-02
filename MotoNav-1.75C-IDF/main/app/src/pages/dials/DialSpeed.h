#pragma once
// 款式 3：车速仪表——外圈 270° 车速表 + 中央数字时间；无车速时回退为时钟。
namespace DialSpeed {
#define DIAL_SPEED_MAX 240
inline void draw(bool valid, int hour, int minute, float second) {
  gfx->fillScreen(C_BLACK);
  DialCommon::baseRings();
  const bool hasSpeed = speedKmh >= 0 && (uint32_t)(millis() - speedAt) < 5000;
  const float spd = hasSpeed ? (float)constrain(speedKmh, 0, DIAL_SPEED_MAX) : 0.f;
  const float a0 = 225.f, sweep = 270.f;

  DialCommon::arcSpan(a0, a0 + sweep, 190.f, 205.f, 0x2187);       // 刻度盘暗底
  if (hasSpeed) DialCommon::arcSpan(a0, a0 + sweep * spd / DIAL_SPEED_MAX, 190.f, 205.f, C_RED);
  // 数字刻度 0 / 40 / ... / 240，放在弧内侧。
  for (int v = 0; v <= DIAL_SPEED_MAX; v += 40) {
    const float a = (a0 + sweep * v / DIAL_SPEED_MAX - 90.f) * DialCommon::DPI / 180.f;
    const float ux = cosf(a), uy = sinf(a);
    gfx->drawLine(CX + ux * 176.f, CY + uy * 176.f, CX + ux * 186.f, CY + uy * 186.f, C_WHITE);
    char label[4]; snprintf(label, sizeof(label), "%d", v);
    printCentered(label, CX + ux * 158.f, CY + uy * 158.f - 4, 1, 0x9536);
  }

  char t[6];
  if (valid) snprintf(t, sizeof(t), "%02d:%02d", hour, minute);
  else snprintf(t, sizeof(t), "--:--");
  printCentered(t, CX, 195, 6, valid ? C_WHITE : C_GREY);
  if (hasSpeed) {
    char s[12]; snprintf(s, sizeof(s), "%d", speedKmh);
    printCentered(s, CX, 285, 5, C_RED);
    printCentered("km/h", CX, 345, 2, 0x9536);
  } else {
    printCentered("NO SPEED", CX, 300, 2, C_GREY);
    printCentered("GPS / APP", CX, 326, 1, 0x6B4D);
  }
  (void)second;
}

inline void mini(int cx, int cy, float r) {
  gfx->drawCircle(cx, cy, r, 0x2187);
  DialCommon::miniArc(cx, cy, r - 3, 135, 405, 0x2187);
  DialCommon::miniArc(cx, cy, r - 3, 135, 300, C_RED);
  printCentered("88:88", cx, cy - 5, 1, C_WHITE);
  printCentered("km/h", cx, cy + 8, 1, 0x9536);
}
}
