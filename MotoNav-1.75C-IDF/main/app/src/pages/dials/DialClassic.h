#pragma once
// 款式 0：经典拟物指针表盘（白时分针 + 红色扫秒针 + 品牌铭牌）。
namespace DialClassic {
// 抗锯齿锥形指针：按像素中心到轴线的投影算半宽，边缘覆盖率混合，整根针一次成型。
inline void hand(float deg, float len, float baseW, float tipW, uint16_t c) {
  float ux, uy; DialCommon::point(deg, 1.f, ux, uy); ux -= CX; uy -= CY;
  const float px = -uy, py = ux;
  const float tail = 18.f, total = len + tail;
  const float baseHalf = baseW * .5f, tipHalf = tipW * .5f;
  const float extU = len + 2.f, extP = baseHalf + 2.f;
  const float rx = fabsf(ux) * extU + fabsf(px) * extP;
  const float ry = fabsf(uy) * extU + fabsf(py) * extP;
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) {
    const float bx = CX - ux * tail, by = CY - uy * tail, tx = CX + ux * len, ty = CY + uy * len;
    gfx->fillTriangle(bx + px * baseHalf, by + py * baseHalf, bx - px * baseHalf, by - py * baseHalf, tx + px * tipHalf, ty + py * tipHalf, c);
    gfx->fillTriangle(bx - px * baseHalf, by - py * baseHalf, tx + px * tipHalf, ty + py * tipHalf, tx - px * tipHalf, ty - py * tipHalf, c);
    return;
  }
  const int x0 = max(0, (int)floorf(CX - rx)), x1 = min(LCD_WIDTH - 1, (int)ceilf(CX + rx));
  const int y0 = max(0, (int)floorf(CY - ry)), y1 = min(LCD_HEIGHT - 1, (int)ceilf(CY + ry));
  for (int y = y0; y <= y1; ++y) {
    const float sy = y + .5f - CY;
    for (int x = x0; x <= x1; ++x) {
      const float sx = x + .5f - CX;
      const float t = sx * ux + sy * uy;
      if (t < -tail || t > len) continue;
      const float d = fabsf(sx * px + sy * py);
      const float half = baseHalf + (tipHalf - baseHalf) * ((t + tail) / total);
      const float a = half + .5f - d;
      if (a <= 0) continue;
      uint16_t &dst = fb[y * LCD_WIDTH + x];
      dst = a >= 1 ? c : blend565(dst, c, (int)(a * 255.f));
    }
  }
}

// 抗锯齿细线（秒针杆与 V 形箭头）。
inline void aaNeedle(float x0, float y0, float x1, float y1, float w, uint16_t c) {
  uint16_t *fb = gfx->getFramebuffer();
  const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
  if (!fb || len2 < 1) { thickLine(x0, y0, x1, y1, w, c); return; }
  const float half = w * .5f;
  const int ix0 = max(0, (int)floorf(fminf(x0, x1) - half - 1)), ix1 = min(LCD_WIDTH - 1, (int)ceilf(fmaxf(x0, x1) + half + 1));
  const int iy0 = max(0, (int)floorf(fminf(y0, y1) - half - 1)), iy1 = min(LCD_HEIGHT - 1, (int)ceilf(fmaxf(y0, y1) + half + 1));
  for (int y = iy0; y <= iy1; ++y) for (int x = ix0; x <= ix1; ++x) {
    const float sx = x + .5f - x0, sy = y + .5f - y0;
    float t = (sx * dx + sy * dy) / len2; t = t < 0 ? 0 : t > 1 ? 1 : t;
    const float ex = sx - t * dx, ey = sy - t * dy;
    const float a = half + .5f - sqrtf(ex * ex + ey * ey);
    if (a <= 0) continue;
    uint16_t &dst = fb[y * LCD_WIDTH + x];
    dst = a >= 1 ? c : blend565(dst, c, (int)(a * 255.f));
  }
}

inline void draw(bool valid, int hour, int minute, float second) {
  gfx->fillScreen(C_BLACK);
  DialCommon::baseRings();
  for (int i = 0; i < 60; ++i) {
    //if (i == 0 || i == 1 || i == 59) continue;   // 顶部三格留空给状态栏
    float x0, y0, x1, y1;
    const bool major = (i % 5 == 0);
    DialCommon::point(i * 6.f, major ? 184.f : 194.f, x0, y0);
    DialCommon::point(i * 6.f, major ? 205.f : 202.f, x1, y1);
    if (major) thickLine(x0, y0, x1, y1, 4, C_WHITE);
    else gfx->drawLine(x0, y0, x1, y1, 0x9536);
  }
  printCentered("12", CX, 62, 5, C_WHITE);
  printCentered("3", CX + 158, 216, 5, C_WHITE);
  printCentered("6", CX, 362, 5, C_WHITE);
  printCentered("9", CX - 158, 216, 5, C_WHITE);
  DialCommon::brandMark();
  static const int decoDeg[] = {120, 150, 210, 240};
  for (unsigned i = 0; i < sizeof(decoDeg) / sizeof(decoDeg[0]); ++i) {
    float x, y; DialCommon::point(decoDeg[i], 150.f, x, y);
    gfx->fillCircle(x, y, 4, 0x1B6D);
  }
  if (!valid) printCentered("--:--", CX, 178, 2, C_GREY);
  hand((hour % 12 + minute / 60.f) * 30.f, 98.f, 13.f, 8.f, C_WHITE);
  hand((minute + second / 60.f) * 6.f, 148.f, 9.f, 5.f, C_WHITE);
  float dx, dy; DialCommon::point(second * 6.f, 1.f, dx, dy); dx -= CX; dy -= CY;
  const float tipX = CX + dx * 158.f, tipY = CY + dy * 158.f;
  aaNeedle(CX - dx * 34.f, CY - dy * 34.f, tipX, tipY, 3, C_RED);
  const float px = -dy, py = dx;
  aaNeedle(tipX - dx * 9.f + px * 5.f, tipY - dy * 9.f + py * 5.f, tipX, tipY, 2.5f, C_RED);
  aaNeedle(tipX - dx * 9.f - px * 5.f, tipY - dy * 9.f - py * 5.f, tipX, tipY, 2.5f, C_RED);
  aaDisc(CX, CY, 9, C_WHITE);
  aaDisc(CX, CY, 4, C_RED);
}

inline void mini(int cx, int cy, float r) {
  gfx->drawCircle(cx, cy, r, 0x2187);
  for (int i = 0; i < 12; ++i) {
    float x0, y0, x1, y1;
    DialCommon::point(i * 30.f, 1.f, x0, y0);
    x0 = cx + (x0 - CX) * r / 190.f; y0 = cy + (y0 - CY) * r / 190.f;
    x1 = cx + (x0 - cx) * .82f; y1 = cy + (y0 - cy) * .82f;
    gfx->drawLine(x0, y0, x1, y1, C_WHITE);
  }
  gfx->drawLine(cx, cy, cx + r * .35f, cy - r * .42f, C_WHITE);
  gfx->drawLine(cx, cy, cx - r * .12f, cy - r * .58f, C_WHITE);
  gfx->drawLine(cx + r * .22f, cy + r * .2f, cx - r * .5f, cy - r * .5f, C_RED);
  aaDisc(cx, cy, 2, C_RED);
}
}
