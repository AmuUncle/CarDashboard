#pragma once
// 款式 9：绿大数字盘（参考用户图3）——黑底 + 巨大荧光绿 24 小时数字（含前导零，
// 如 08），白色时针分针压在数字上，白色细秒针。独立绘制，不依赖 DialPocket 模板。
namespace DialBigGreen {
// 调色板（RGB565，注释为原始 24 位设计色）
const uint16_t PAL_DIAL = 0x0000;   // 盘面 #000000 黑
const uint16_t PAL_GLOW = 0x7FE0;   // 大数字 #7CFC00 荧光绿
const uint16_t PAL_INK  = 0xFFFF;   // 针 #FFFFFF 白
const uint16_t PAL_DIM  = 0x6B4D;   // 单位字 #556 灰

// 居中文字（同 DialPocket::label：中心定位、直走 print(const char*)）
inline void label(const char *txt, float cx, float cy, int size, uint16_t c) {
  const int w = (int)strlen(txt) * 6 * size;
  gfx->setTextSize(size);
  gfx->setTextColor(c);
  gfx->setCursor((int)cx - w / 2, (int)(cy - 4.f * size));
  gfx->print(txt);
}

// 巨大小时数字：全向偏移描边加粗缓解位图字体块感（同 DialBigOrange::bigNum）。
inline void bigNum(int hour, float cx, float cy, int size, uint16_t c) {
  char b[3];
  if (hour >= 0) snprintf(b, sizeof(b), "%02d", hour % 24);
  else snprintf(b, sizeof(b), "--");
  const int w = 2 * 6 * size;
  gfx->setTextSize(size);
  gfx->setTextColor(c);
  const int x0 = (int)cx - w / 2, y0 = (int)(cy - 4.f * size);
  gfx->setCursor(x0, y0);           gfx->print(b);
  gfx->setCursor(x0 + 2, y0);       gfx->print(b);
  gfx->setCursor(x0, y0 + 2);       gfx->print(b);
  gfx->setCursor(x0 - 2, y0);       gfx->print(b);
  gfx->setCursor(x0, y0 - 2);       gfx->print(b);
}

inline void draw(bool valid, int hour, int minute, float second) {
  gfx->fillScreen(PAL_DIAL);

  // 极简细刻度：12 个五分钟位暗灰短线，不与数字抢视觉
  for (int i = 0; i < 60; i += 5) {
    const float deg = i * 6.f;
    if (i == 0 || i == 1 || i == 59) continue;   // 顶部三格留空（状态层）
    float x0, y0, x1, y1;
    DialCommon::point(deg, 214.f, x0, y0);
    DialCommon::point(deg, 224.f, x1, y1);
    gfx->drawLine(x0, y0, x1, y1, 0x2187);
  }

  // 巨大 24h 数字（含前导零）：中心 (CX, CY)，字号 13
  bigNum(valid ? hour : -1, (float)CX, (float)CY, 13, PAL_GLOW);

  // 速度小窗：中下方，绿数字 + 灰单位
  if (speedKmh >= 0 && (uint32_t)(millis() - speedAt) < 5000) {
    char b[6]; snprintf(b, sizeof(b), "%d", speedKmh);
    const int numW = (int)strlen(b) * 12, unitW = 24;
    const float x = CX - (numW + 4 + unitW) * .5f;
    label(b, x + numW * .5f, CY + 80.f, 2, PAL_GLOW);
    label("km/h", x + numW + 4 + unitW * .5f, CY + 84.f, 1, PAL_DIM);
  }

  // 白针压数字（原图即此层次），白细秒针
  DialClassic::hand((hour % 12 + minute / 60.f) * 30.f, 128.f, 9.f, 5.f, PAL_INK);
  DialClassic::hand((minute + second / 60.f) * 6.f, 186.f, 7.f, 4.f, PAL_INK);
  float dx, dy; DialCommon::point(second * 6.f, 1.f, dx, dy); dx -= CX; dy -= CY;
  DialClassic::aaNeedle(CX - dx * 40.f, CY - dy * 40.f,
                        CX + dx * 200.f, CY + dy * 200.f, 2.f, PAL_INK);
  aaDisc(CX, CY, 9, PAL_INK);
  aaDisc(CX, CY, 4, PAL_DIAL);
}

inline void mini(int cx, int cy, float r) {
  gfx->fillCircle(cx, cy, r, PAL_DIAL);
  gfx->drawCircle(cx, cy, r, 0x4228);
  gfx->drawRect(cx - r * .45f, cy - r * .25f, r * .9f, r * .35f, PAL_GLOW);  // 大数字块
  gfx->drawLine(cx, cy, cx + r * .30f, cy - r * .40f, PAL_INK);
  gfx->drawLine(cx, cy, cx - r * .12f, cy - r * .55f, PAL_INK);
  aaDisc(cx, cy, 2, PAL_GLOW);
}
}
