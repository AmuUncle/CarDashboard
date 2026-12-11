#pragma once
// 款式 4/5/6 共用模板：受 electric-pocket-watch 的 face_analog.c 启发，
// 一份绘制例程 + 结构体样式派生三款怀表风表盘（罗马盘 / 奶油阿拉伯盘 / 黑盘）。
// 与参考项目的区别：这里是 RGB565 framebuffer 命令式绘制（非 LVGL 控件树），
// 每帧全清重绘，因此所有几何按 466 圆屏现算，不做局部重绘。
// 依赖：DialCommon（角度换算）、DialClassic（抗锯齿指针 / 细线）、ProgressRings（aaDisc）。
namespace DialPocket {
struct Style {
  const char *const *numerals;   // 12 个数字串，从 12 点起顺时针
  int   fontSize;                // printCentered 字号（1 = 6x8 像素/字符）
  int   numInset;                // 数字中心距屏幕边缘的内缩像素
  bool  subSeconds;              // true = 6 点位小秒针副表盘；false = 中央秒针
  bool  minuteNumbers;           // true = 外圈再画 5..60 分钟数字（黑盘）
  bool  bezelRing;               // true = 最外圈画一道表壳色细环（银壳感）
  // 调色板（全部 RGB565，注释为原始 24 位设计色）
  uint16_t dial, sub, ink, accent, bezel, bezelEdge, hand, secColor;
  // 指针：长度按屏幕半径的比例，宽度为像素
  float hourLen, minLen, secLen;
  float hourW, minW, secW;
  // v7.13 速度小窗（App 经 BLE 推送 #v）：0 = 本款不显示；否则为数字中心 y 与字号。
  // 由各款薄包装按自身布局指定，避开副秒盘与 6 点数字。
  int speedY, speedSize;
};

// 任意圆心的极坐标（副秒盘刻度用；DialCommon::point 固定绕屏幕中心）。
inline void polar(int cx, int cy, float deg, float r, float &x, float &y) {
  const float a = (deg - 90.f) * DialCommon::DPI / 180.f;
  x = cx + cosf(a) * r;
  y = cy + sinf(a) * r;
}

// 文字按中心定位（算法同 printCentered），但直接走 Print::print(const char*)：
// 本模板每帧要画 12~24 个标签，避免每个标签构造一次 String 造成堆碎片。
inline void label(const char *txt, float cx, float cy, int size, uint16_t c) {
  const int w = (int)strlen(txt) * 6 * size;
  gfx->setTextSize(size);
  gfx->setTextColor(c);
  gfx->setCursor((int)cx - w / 2, (int)(cy - 4.f * size));
  gfx->print(txt);
}

inline void draw(const Style &s, bool valid, int hour, int minute, float second) {
  const float R = (float)CX;                     // 屏幕半径 233
  gfx->fillScreen(s.dial);
  if (s.bezelRing) gfx->drawCircle(CX, CY, 229, s.bezel);

  // 分针刻度：有外圈分钟数字时整圈往里收，给数字让位（同参考项目布局）。
  const float rOut = s.minuteNumbers ? 185.f : 208.f;
  for (int i = 0; i < 60; ++i) {
    //if (i == 0 || i == 1 || i == 59) continue;   // 顶部三格留空（状态层位置，同 DialClassic）
    const bool five = (i % 5 == 0);
    const float rIn = s.minuteNumbers ? (five ? rOut - 12.f : rOut - 8.f)
                                      : (five ? rOut - 20.f : rOut - 9.f);
    float x0, y0, x1, y1;
    DialCommon::point(i * 6.f, rIn, x0, y0);
    DialCommon::point(i * 6.f, rOut, x1, y1);
    const uint16_t c = s.minuteNumbers ? s.accent : s.ink;
    if (five) thickLine(x0, y0, x1, y1, s.minuteNumbers ? 3 : 4, c);
    else gfx->drawLine(x0, y0, x1, y1, c);
  }

  // 外圈 5..60 分钟数字（只有黑盘款）
  if (s.minuteNumbers) {
    static const char *const MIN[12] = {"60", "5", "10", "15", "20", "25",
                                        "30", "35", "40", "45", "50", "55"};
    for (int i = 0; i < 12; ++i) {
      float x, y; DialCommon::point(i * 30.f, R - 31.f, x, y);
      label(MIN[i], x, y, 1, s.accent);
    }
  }

  // 主数字（罗马 / 阿拉伯）
  for (int i = 0; i < 12; ++i) {
    float x, y; DialCommon::point(i * 30.f, R - s.numInset, x, y);
    label(s.numerals[i], x, y, s.fontSize, s.ink);
  }

  // 副秒盘（罗马款）：6 点位，半径 46，中心在屏幕中心下方 88px
  const int subR = 46, subCy = CY + 88;
  if (s.subSeconds) {
    aaDisc(CX, subCy, subR + 2, s.bezelEdge);     // 2px 边圈
    aaDisc(CX, subCy, subR, s.sub);
    for (int i = 0; i < 12; ++i) {
      float x0, y0, x1, y1;
      polar(CX, subCy, i * 30.f, subR - 9.f, x0, y0);
      polar(CX, subCy, i * 30.f, subR - 3.f, x1, y1);
      gfx->drawLine(x0, y0, x1, y1, s.ink);
    }
    // 副盘秒针画在时分针之下（同参考项目层级）
    float sx0, sy0, sx1, sy1;
    polar(CX, subCy, second * 6.f, -6.f, sx0, sy0);
    polar(CX, subCy, second * 6.f, subR - 6.f, sx1, sy1);
    DialClassic::aaNeedle(sx0, sy0, sx1, sy1, s.secW, s.accent);
  }

  if (!valid) label("--:--", CX, CY - 60.f, 2, s.ink);

  // v7.13 速度小窗：画在盘面层（主数字之后、时分针之前），针扫过属正常遮挡层次。
  // 超时判定与 DialSpeed 一致（5s），无有效速度则整块不画，不留空框。
  if (s.speedY && speedKmh >= 0 && (uint32_t)(millis() - speedAt) < 5000) {
    char b[6]; snprintf(b, sizeof(b), "%d", speedKmh);
    const int n = (int)strlen(b);
    const int numW = n * 6 * s.speedSize, unitW = 24;      // "km/h" 4 字符 × 6px（字号 1）
    const float x = CX - (numW + 4 + unitW) * .5f;
    label(b, x + numW * .5f, (float)s.speedY, s.speedSize, s.accent);
    label("km/h", x + numW + 4 + unitW * .5f,
          (float)(s.speedY + (s.speedSize - 1) * 4), 1, s.ink);
  }

  // 时分针（含 18px 尾杆，见 DialClassic::hand）
  DialClassic::hand((hour % 12 + minute / 60.f) * 30.f, R * s.hourLen, s.hourW, s.hourW * .6f, s.hand);
  DialClassic::hand((minute + second / 60.f) * 6.f, R * s.minLen, s.minW, s.minW * .6f, s.hand);

  if (s.subSeconds) {
    aaDisc(CX, CY, 9, s.accent);                  // 中心毂：黄铜圈 + 墨色芯
    aaDisc(CX, CY, 7, s.hand);
  } else {
    // 中央秒针（阿拉伯 / 黑盘）
    float dx, dy; DialCommon::point(second * 6.f, 1.f, dx, dy); dx -= CX; dy -= CY;
    DialClassic::aaNeedle(CX + dx * (-R * .20f), CY + dy * (-R * .20f),
                          CX + dx * (R * s.secLen), CY + dy * (R * s.secLen), s.secW, s.secColor);
    aaDisc(CX, CY, 9, s.hand);
    aaDisc(CX, CY, 5, s.secColor);
  }
}

// 设置页缩略图：盘面填充 + 12 格刻度 + 两根针（黑盘另加外圈刻度点）。
inline void mini(const Style &s, int cx, int cy, float r) {
  gfx->fillCircle(cx, cy, r, s.dial);
  gfx->drawCircle(cx, cy, r, s.bezelEdge);
  for (int i = 0; i < 12; ++i) {
    float x0, y0, x1, y1;
    polar(cx, cy, i * 30.f, r * .80f, x0, y0);
    polar(cx, cy, i * 30.f, r * .95f, x1, y1);
    gfx->drawLine(x0, y0, x1, y1, s.ink);
  }
  if (s.minuteNumbers) gfx->drawCircle(cx, cy, r * .70f, s.accent);
  gfx->drawLine(cx, cy, cx + r * .32f, cy - r * .38f, s.hand);
  gfx->drawLine(cx, cy, cx - r * .14f, cy - r * .62f, s.hand);
  if (s.subSeconds) {
    gfx->drawCircle(cx, cy + (int)(r * .42f), (int)(r * .22f), s.bezelEdge);
  } else {
    gfx->drawLine(cx, cy, cx + r * .5f, cy + r * .28f, s.secColor);
  }
  aaDisc(cx, cy, 2, s.secColor);
}
}
