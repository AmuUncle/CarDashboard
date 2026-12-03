#pragma once
// 绘制 API 测试页 2/2（page 6）—— 图形 + 图片类 Painter 接口（PLAN-017，T-015）。
// ============================================================================
// 展示 17 个 API：circle/disc/aaCircle/ellipse/fillEllipse/ringBand/
//              triangle/fillTriangle/rect/fillRect/roundRect/fillRoundRect/
//              pie/pieCaps/polygon/image/bitmap1。
// 每个示例旁用 size1 英文标注 API 名。ringBand 因 LUT 固定在屏幕中心，单独居中展示。
//
// 依赖与包含顺序：MotoNav.ino 在 HomePage.h（提供 BrandMark.h/cn24/CX）之后、
// ui 三件套之后 include 本文件。静态页，无交互、无定时器。
// 硬约束：RGB565、首行 p.clear() 全清、preview 禁副作用（不写 needFlush/page）。
// ============================================================================
#include "../Page.h"

class DrawTestGeometryPage : public ui::Page {
 public:
  void draw(ui::Painter &p, const ui::DrawContext &ctx) override {
    p.clear(0x0000);                                   // clear()
    const uint16_t CYAN = 0x07FF, WHITE = 0xFFFF, GREY = 0x8410;
    const uint16_t YELLOW = 0xFFE0, RED = 0xF800, BLUE = 0x001F;
    const uint16_t MAGENTA = 0xF81F, GREEN = 0x07E0, ORANGE = 0xFC08;

    p.textCentered("DRAW API TEST 2/2", CX, 30, 2, CYAN);

    // ── 上区：基础图形 3 列 × 2 行 ────────────────────────
    // 列中心 x = 92 / 233 / 374；行中心 y = 92 / 150
    p.circle(92, 90, 20, WHITE);            p.text("circle()", 62, 114, 1, GREY);
    p.disc(233, 90, 20, CYAN);              p.text("disc()", 208, 114, 1, GREY);
    p.aaCircle(374, 90, 20.f, YELLOW);      p.text("aaCircle()", 336, 114, 1, GREY);

    p.ellipse(92, 150, 26, 16, WHITE);      p.text("ellipse()", 62, 170, 1, GREY);
    p.fillEllipse(233, 150, 26, 16, RED);   p.text("fillEllipse()", 192, 170, 1, GREY);
    p.triangle(354, 132, 394, 132, 374, 168, WHITE);
                                            p.text("triangle()", 338, 172, 1, GREY);

    // ── 中区：ringBand 固定屏幕中心（LUT 预计算，半径必须落在 212~232）──
    // 画一段 0.08~0.22 的弧带（约 29°~79°，正上方偏右），避开下方图形区。
    p.ringBand(0.08f, 0.22f, 216, 228, MAGENTA);
    p.text("ringBand()", 150, 124, 1, MAGENTA);

    // ── 中部：填充三角 + 矩形类 ───────────────────────────
    p.fillTriangle(72, 236, 112, 236, 92, 272, YELLOW);
    p.text("fillTriangle()", 58, 278, 1, GREY);

    p.rect(170, 232, 60, 36, WHITE);        p.text("rect()", 184, 272, 1, GREY);
    p.fillRect(280, 232, 60, 36, BLUE);     p.text("fillRect()", 286, 272, 1, GREY);

    p.roundRect(60, 300, 66, 40, 10, WHITE);
    p.text("roundRect()", 62, 344, 1, GREY);
    p.fillRoundRect(160, 300, 66, 40, 10, GREEN);
    p.text("fillRoundRect()", 150, 344, 1, GREY);

    // ── 扇形 + 圆帽 + 多边形 ──────────────────────────────
    p.pie(300, 320, 30, 0, 90, CYAN);       p.text("pie()", 290, 356, 1, GREY);
    p.pieCaps(380, 320, 26, 200, 340, 4, MAGENTA);
    p.text("pieCaps()", 344, 356, 1, GREY);

    const float px[5] = {95, 130, 118, 85, 75};
    const float py[5] = {365, 365, 395, 395, 380};
    p.polygon(px, py, 5, ORANGE);           p.text("polygon()", 95, 400, 1, GREY);

    // ── 图片：RGB565 位图 + 单色位图 ──────────────────────
    // BrandMark 60×50，位于 HomePage.h 引入的 resources/BrandMark.h。
    p.image(190, 370, BrandMark::data, BrandMark::W, BrandMark::H);
    p.text("image()", 206, 426, 1, GREY);

    // bitmap1：16×16 棋盘格（每行 2 字节，MSB 先；GFX drawBitmap 单色格式）
    p.bitmap1(310, 384, CHECKER, 16, 16, WHITE);
    p.text("bitmap1()", 300, 426, 1, GREY);

    FixedPageLayout::drawPageDots(ctx.page, ctx.detail, inNav);
  }

  const char *name() const override { return "DrawTestGeometry"; }
 private:
  // 16×16 棋盘格：每个字节 8 像素（1=前景），行间交替形成棋盘。
  static const uint8_t CHECKER[32];
};

const uint8_t DrawTestGeometryPage::CHECKER[32] = {
  0xAA,0xAA, 0x55,0x55, 0xAA,0xAA, 0x55,0x55,
  0xAA,0xAA, 0x55,0x55, 0xAA,0xAA, 0x55,0x55,
  0xAA,0xAA, 0x55,0x55, 0xAA,0xAA, 0x55,0x55,
  0xAA,0xAA, 0x55,0x55, 0xAA,0xAA, 0x55,0x55,
};

DrawTestGeometryPage drawTestGeometryPage;
