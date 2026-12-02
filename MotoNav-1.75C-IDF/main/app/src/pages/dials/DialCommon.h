#pragma once
// 四种表盘共用的几何与绘制小工具。由 HomePage.h 在依赖就绪后包含。
namespace DialCommon {
static const float DPI = 3.14159265f;

// 0° = 12 点方向，顺时针；返回相对屏幕圆心的坐标。
inline void point(float deg, float r, float &x, float &y) {
  const float a = (deg - 90.f) * DPI / 180.f;
  x = CX + cosf(a) * r;
  y = CY + sinf(a) * r;
}

// arcBand 只支持小于 180° 的跨度；这里拆成多段以便画任意长圆弧。
// 两端补圆头端帽：否则端面是径向平切，顶部缺口看着像被挖掉一块方形黑。
inline void arcSpan(float a0, float a1, float rIn, float rOut, uint16_t c, int alpha = 255) {
  if (a1 <= a0) return;
  float a = a0;
  while (a < a1 - 0.001f) {
    const float b = fminf(a + 90.f, a1);
    arcBand(a, b, rIn, rOut, c, alpha);
    a = b;
  }
  const float rm = (rIn + rOut) * .5f, cr = (rOut - rIn) * .5f;
  const float rad0 = a0 * DPI / 180.f, rad1 = a1 * DPI / 180.f;
  aaDisc(CX + sinf(rad0) * rm, CY - cosf(rad0) * rm, cr, c);
  aaDisc(CX + sinf(rad1) * rm, CY - cosf(rad1) * rm, cr, c);
}

// 任意圆心的小圆弧（设置页缩略图用；arcBand 固定画在屏幕圆心，不能复用）。
inline void miniArc(int cx, int cy, float r, float a0, float a1, uint16_t c) {
  for (float a = a0; a < a1; a += 4.f) {
    const float b = fminf(a + 4.f, a1);
    const float r0 = a * DPI / 180.f, r1 = b * DPI / 180.f;
    gfx->drawLine(cx + sinf(r0) * r, cy - cosf(r0) * r,
                  cx + sinf(r1) * r, cy - cosf(r1) * r, c);
  }
}

// 外圈暗色底环 + 内圈暗色底环，四款表盘共用。
inline void baseRings() {
  gfx->drawCircle(CX, CY, 210, 0x2187);   // #24303C
  gfx->drawCircle(CX, CY, 176, 0x10C4);   // #121A22
}

// 顶部品牌铭牌，所有款式统一位置。
inline void brandMark() {
  gfx->draw16bitRGBBitmap(CX - BrandMark::W / 2, 118,
    const_cast<uint16_t *>(BrandMark::data), BrandMark::W, BrandMark::H);
}
}
