#pragma once
// 字体展示页（page 4）—— PLAN-016 迁移批 1 样板：第一个 ui::Page 子类。
// ============================================================================
// 定位：把原 FontGallery::draw()（直接 gfx-> 绘制）迁成 Page 子类 + ui::Painter，
//       为批 2/3 确立「一页一文件 + 全局实例 + 注册表挂载」的迁移范式。
//       绘制内容与迁移前逐像素一致（坐标/字号/颜色一一对应，见 PLAN-016 §3.2）。
//
// 依赖与包含顺序（单编译单元强约束）：
//   本文件由 MotoNav.ino 在 ui 三件套（Painter/Page/PageRegistry）之后 include，
//   且必须在 HomePage.h 之后 —— 后者经 FontGallery.h 提供 cn24 / CnText.h、
//   FixedPageLayout.h、CX / inNav / C_BLACK 等全局符号。
//
// 硬约束：
//   - 颜色 RGB565（复用 FontGallery 的 uint16_t 常量）；
//   - draw() 首行 p.clear() 全清，无局部擦除；
//   - preview=true 时禁副作用：本页不写 needFlush / page / 任何全局状态；
//   - needFlush 由 renderPage 适配层统一置位。
// ============================================================================
#include "../Page.h"

class FontGalleryPage : public ui::Page {
 public:
  void draw(ui::Painter &p, const ui::DrawContext &ctx) override {
    p.clear(C_BLACK);                                  // 原 gfx->fillScreen(C_BLACK)

    // ── 标题区（原样复刻）─────────────────────────────────
    p.cnText(cn24, "字体展示", CX, 52, FontGallery::CLR_TITLE, 1, 1.00f);  // 中文 24px
    p.textCentered("FONT GALLERY", CX, 80, 2, FontGallery::CLR_TITLE);     // 英文 size2
    p.hline(100, 104, 266, FontGallery::CLR_LINE);

    // ── 中文区：cn24 单字号缩放五档 ──────────────────────
    p.cnText(cn24, "中文点阵字体 · 0123", CX, 112, FontGallery::CLR_CN, 1, 0.50f);  // 12px
    p.cnText(cn24, "HarmonyOS 中文",      CX, 134, FontGallery::CLR_CN, 1, 0.75f);  // 18px
    p.cnText(cn24, "表盘样式 · 速度",      CX, 162, FontGallery::CLR_CN, 1, 1.00f);  // 24px
    p.cnText(cn24, "中英文混排 ABC",       CX, 196, FontGallery::CLR_CN, 1, 1.25f);  // 30px
    p.cnText(cn24, "字体展示",            CX, 234, FontGallery::CLR_CN, 1, 1.50f);  // 36px
    p.hline(100, 278, 266, FontGallery::CLR_LINE);

    // ── 英文区：GFX 内置位图字体六档（左小右大两列）──────
    p.textCentered("ABC 123",  150, 282, 1, FontGallery::CLR_EN);
    p.textCentered("abcdefgh", 150, 300, 2, FontGallery::CLR_EN);
    p.textCentered("SPEED",    150, 324, 3, FontGallery::CLR_EN);
    p.textCentered("88",       300, 280, 5, FontGallery::CLR_EN);
    p.textCentered("88",       300, 324, 6, FontGallery::CLR_EN);
    p.textCentered("88",       300, 376, 7, FontGallery::CLR_EN);

    // 原实现末尾的 gfx->setTextSize(1) 复位已删除：Painter::text/textCentered
    // 每次都会 setTextSize(size)，不留残留，也就不影响后续页面。
    // 分页点从 ctx 取页号（而非全局 page）—— 预渲染帧也能画对，这是迁移的核心收益。
    FixedPageLayout::drawPageDots(ctx.page, ctx.detail, inNav);
    // 注意：这里不写 needFlush，见文件头 preview 约束。
  }

  const char *name() const override { return "FontGallery"; }
};

// 单编译单元内唯一实例。注册表挂载在 MotoNav.ino 的 setup() 中统一完成，
// 避免头文件初始化期依赖 uiPages 的定义顺序。
FontGalleryPage fontGalleryPage;
