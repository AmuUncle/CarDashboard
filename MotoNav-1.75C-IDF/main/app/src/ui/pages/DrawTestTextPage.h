#pragma once
// 绘制 API 测试页 1/2（page 5）—— 文字 + 线条类 Painter 接口（PLAN-017，T-015）。
// ============================================================================
// 展示 11 个 API：clear / pixel / text / textCentered / textWidth /
//              cnText / cnTextCentered / line / hline / vline / dashedLine。
// 每个示例旁用 size1 英文标注 API 名，作为后续迁移的「绘制效果速查手册」。
//
// 依赖与包含顺序：MotoNav.ino 在 HomePage.h（提供 cn24/CnText.h、CX、C_BLACK 等）
// 之后、ui 三件套之后 include 本文件。静态页，无交互、无定时器。
// 硬约束：RGB565、首行 p.clear() 全清、preview 禁副作用（不写 needFlush/page）。
// ============================================================================
#include "../Page.h"

class DrawTestTextPage : public ui::Page {
 public:
  void draw(ui::Painter &p, const ui::DrawContext &ctx) override {
    p.clear(0x0000);                                   // clear(uint16_t)：全屏黑底
    const uint16_t CYAN = 0x07FF, WHITE = 0xFFFF, GREY = 0x8410;
    const uint16_t YELLOW = 0xFFE0, GREEN = 0x07E0, ORANGE = 0xFC08;

    p.textCentered("DRAW API TEST 1/2", CX, 38, 2, CYAN);
    p.hline(70, 60, 326, 0x4208);

    // ── 文字类 ────────────────────────────────────────────
    p.text("text() LEFT", 92, 76, 2, WHITE);
    p.text("text", 240, 80, 1, GREY);                   // 标注

    p.textCentered("textCentered()", CX, 108, 2, WHITE);
    p.text("textCentered", 300, 112, 1, GREY);

    const char *tw = "textWidth()";
    int w = ui::Painter::textWidth(tw, 1);              // textWidth：静态返回像素宽
    p.text(tw, 92, 140, 1, GREEN);
    p.hline(92, 152, w, GREEN);                         // 用返回值画等宽指示线
    p.text("textWidth", 92, 158, 1, GREY);

    p.cnText(cn24, "cnText() 中文左对齐", 92, 176, WHITE, 0, 0.75f);
    p.text("cnText", 320, 182, 1, GREY);

    p.cnTextCentered(cn24, "cnTextCentered 中文居中", CX, 214, YELLOW, 0.75f);
    p.text("cnTextCentered", 300, 232, 1, GREY);

    p.hline(70, 254, 326, 0x4208);

    // ── 线条类 ────────────────────────────────────────────
    p.line(90, 280, 180, 320, WHITE);                   // line(float x0,y0,x1,y1,c)
    p.text("line()", 196, 294, 1, GREY);

    p.hline(90, 340, 110, GREEN);                       // hline(x,y,w,c)
    p.text("hline()", 210, 336, 1, GREY);

    p.vline(300, 280, 60, ORANGE);                      // vline(x,y,h,c)
    p.text("vline()", 310, 304, 1, GREY);

    p.dashedLine(90, 360, 380, 360, 8, 5, CYAN);        // dashedLine(x0,y0,x1,y1,dash,gap,c)
    p.text("dashedLine()", 150, 366, 1, GREY);

    // pixel()：画一串渐亮点
    for (int i = 0; i < 12; i++) p.pixel(100 + i * 12, 392, i % 2 ? WHITE : YELLOW);
    p.text("pixel()", 260, 388, 1, GREY);

    p.textCentered("SWIPE DOWN FOR SHAPES", CX, 424, 1, GREY);

    FixedPageLayout::drawPageDots(ctx.page, ctx.detail, inNav);
    // 注意：不写 needFlush，由 renderPage 适配层置位。
  }

  const char *name() const override { return "DrawTestText"; }
};

DrawTestTextPage drawTestTextPage;
