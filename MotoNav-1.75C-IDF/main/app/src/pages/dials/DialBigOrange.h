#pragma once
// 款式 8：橙扇大数字盘（参考用户图2）——奶白盘 + 左下半区橙色扇形装饰 +
// 巨大黑色 24 小时数字（如 23）横贯中上部，黑针带白描边 + 黄色细秒针。
// 独立绘制，不依赖 DialPocket 模板。
namespace DialBigOrange {
// 调色板（RGB565，注释为原始 24 位设计色）
const uint16_t PAL_DIAL   = 0xF77D;   // 盘面 #F2EFE8 奶白
const uint16_t PAL_ORANGE = 0xF2C5;   // 扇形 #F05A28 橙
const uint16_t PAL_DARK   = 0x1B5A;   // 大数字/时分针 #1A1A1A 黑
const uint16_t PAL_YELLOW = 0xFE20;   // 秒针 #FFC400 黄
const uint16_t PAL_DIM    = 0x6B4D;   // 单位字 #556 灰

// 居中文字（同 DialPocket::label：中心定位、直走 print(const char*)）
inline void label(const char *txt, float cx, float cy, int size, uint16_t c) {
  const int w = (int)strlen(txt) * 6 * size;
  gfx->setTextSize(size);
  gfx->setTextColor(c);
  gfx->setCursor((int)cx - w / 2, (int)(cy - 4.f * size));
  gfx->print(txt);
}

// 巨大小时数字：字号 S（字符 6S×8S 像素），全向偏移描边加粗缓解位图字体块感。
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

  // 左下扇形装饰：95°→265°（跨度 170° < arcBand 的 180° 上限），实心到 r20。
  arcBand(95.f, 265.f, 20.f, 226.f, PAL_ORANGE);

  // 五分钟位细刻度：只点 3 处（右上 45°、右 90°、左上 315°），避开橙色区与数字。
  static const float marks[3] = {45.f, 90.f, 315.f};
  for (int k = 0; k < 3; ++k) {
    float x0, y0, x1, y1;
    DialCommon::point(marks[k], 212.f, x0, y0);
    DialCommon::point(marks[k], 224.f, x1, y1);
    gfx->drawLine(x0, y0, x1, y1, PAL_DARK);
  }

  // 巨大 24h 数字：中心 (CX, CY-55)，字号 13（两位 156×104，加描边约 160×108）
  bigNum(valid ? hour : -1, (float)CX, CY - 55.f, 13, PAL_DARK);

  if (!valid) label("--:--", CX, CY + 40.f, 2, PAL_DIM);

  // 速度小窗：下部橙色扇形上，白数字 + 黑单位
  if (speedKmh >= 0 && (uint32_t)(millis() - speedAt) < 5000) {
    char b[6]; snprintf(b, sizeof(b), "%d", speedKmh);
    const int numW = (int)strlen(b) * 12, unitW = 24;
    const float x = CX - (numW + 4 + unitW) * .5f;
    label(b, x + numW * .5f, CY + 78.f, 2, 0xFFFF);
    label("km/h", x + numW + 4 + unitW * .5f, CY + 82.f, 1, PAL_DARK);
  }

  // 时分针：白描边（+4px）再黑针，在白盘/橙扇/数字上都留边界
  DialClassic::hand((hour % 12 + minute / 60.f) * 30.f, 128.f, 15.f, 11.f, 0xFFFF);
  DialClassic::hand((minute + second / 60.f) * 6.f, 186.f, 11.f, 7.f, 0xFFFF);
  DialClassic::hand((hour % 12 + minute / 60.f) * 30.f, 128.f, 11.f, 7.f, PAL_DARK);
  DialClassic::hand((minute + second / 60.f) * 6.f, 186.f, 7.f, 4.f, PAL_DARK);
  // 黄秒针（带尾）
  float dx, dy; DialCommon::point(second * 6.f, 1.f, dx, dy); dx -= CX; dy -= CY;
  DialClassic::aaNeedle(CX - dx * 46.f, CY - dy * 46.f,
                        CX + dx * 214.f, CY + dy * 214.f, 3.f, PAL_YELLOW);
  aaDisc(CX, CY, 10, PAL_DARK);
  aaDisc(CX, CY, 4, PAL_YELLOW);
}

inline void mini(int cx, int cy, float r) {
  gfx->fillCircle(cx, cy, r, PAL_DIAL);
  gfx->drawCircle(cx, cy, r, 0x4228);
  DialCommon::miniArc(cx, cy, r * .80f, 95, 265, PAL_ORANGE);   // 橙扇
  gfx->drawRect(cx - r * .45f, cy - r * .30f, r * .9f, r * .38f, PAL_DARK);  // 大数字块
  gfx->drawLine(cx, cy, cx + r * .30f, cy - r * .40f, PAL_DARK);
  gfx->drawLine(cx, cy, cx + r * .50f, cy + r * .20f, PAL_YELLOW);
  aaDisc(cx, cy, 2, PAL_DARK);
}
}
