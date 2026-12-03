#pragma once
// 字体展示页（page 4）：一屏看全项目两套文字渲染能力。
//   中文：cn24 点阵字库（T-011 生成产物），scale 0.5~1.5 → 12/18/24/30/36px，4bit 抗锯齿平滑。
//   英文：Arduino_GFX 内置 glcdfont（5×7 位图），size 1/2/3/5/6/7 → 字符 6s×8s。
// 静态页：无交互、无定时器；每帧由 renderPage() 全清重绘（历史黑块铁律：禁止局部擦除）。
//
// include 位置：由 HomePage.h 在 DeviceContext.h（提供 gfx/CX/FixedPageLayout）之后包含。
#include "resources/cn_assets.h"   // cn24 字模数据（tools/cn_assets.py 生成，勿手改）
#include "core/CnText.h"           // cnText：UTF-8 解析 + 二分查表 + 4bit 掩码混合

namespace FontGallery {

// 颜色分层（RGB565）：标题青、中文白、英文中灰、分隔线暗灰。
static const uint16_t CLR_TITLE = 0x07FF;   // #00FFFF 青
static const uint16_t CLR_CN    = 0xFFFF;   // #FFFFFF 白
static const uint16_t CLR_EN    = 0xAD55;   // #AAAAAA 中灰（英文次级信息）
static const uint16_t CLR_LINE  = 0x10C4;   // #222222 暗灰（分隔线）

// 英文行绘制：自己算居中走 gfx->print(const char*)，不构造 String（每帧零堆分配）。
// x = 居中中心；y = 文字顶边（GFX 的 setCursor 语义）；size = 整数倍字号。
inline void enText(const char *s, int cx, int y, int size, uint16_t color) {
  int n = 0;
  while (s[n]) ++n;                          // 手动 strlen，避免引入 <string.h> 与堆分配
  gfx->setTextSize(size);
  gfx->setTextColor(color);
  gfx->setCursor(cx - n * 6 * size / 2, y);  // 每字符宽 6*size，反推左边界
  gfx->print(s);                             // const char* 重载，不构造临时 String
}

inline void draw() {
  gfx->fillScreen(C_BLACK);

  // ── 标题区 ───────────────────────────────────────────
  cnText(cn24, "字体展示", CX, 52, CLR_TITLE, 1, 1.00f);     // 中文 24px，行顶 52
  enText("FONT GALLERY", CX, 80, 2, CLR_TITLE);              // 英文 size2（12×16）
  gfx->drawFastHLine(100, 104, 266, CLR_LINE);

  // ── 中文区：cn24 单字号缩放五档（行顶坐标，字号越大行距越宽）──
  cnText(cn24, "中文点阵字体 · 0123", CX, 112, CLR_CN, 1, 0.50f);  // 12px
  cnText(cn24, "HarmonyOS 中文",      CX, 134, CLR_CN, 1, 0.75f);  // 18px
  cnText(cn24, "表盘样式 · 速度",      CX, 162, CLR_CN, 1, 1.00f);  // 24px
  cnText(cn24, "中英文混排 ABC",       CX, 196, CLR_CN, 1, 1.25f);  // 30px
  cnText(cn24, "字体展示",            CX, 234, CLR_CN, 1, 1.50f);  // 36px
  gfx->drawFastHLine(100, 278, 266, CLR_LINE);

  // ── 英文区：GFX 内置位图字体六档 ──────────────────────
  // 左列放小字（size 1/2/3），右列放大字（size 5/6/7）—— 圆屏竖排空间不足，
  // 若六档全塞单列会溢出底部安全区，故分两列；右列示例统一用 "88" 控制宽度。
  enText("ABC 123",  150, 282, 1, CLR_EN);   // size1：6×8 px
  enText("abcdefgh", 150, 300, 2, CLR_EN);   // size2：12×16 px
  enText("SPEED",    150, 324, 3, CLR_EN);   // size3：18×24 px
  enText("88",       300, 280, 5, CLR_EN);   // size5：30×40 px
  enText("88",       300, 324, 6, CLR_EN);   // size6：36×48 px
  enText("88",       300, 376, 7, CLR_EN);   // size7：42×56 px

  gfx->setTextSize(1);                       // 复位字号，避免影响后续页面
  FixedPageLayout::drawPageDots(page, wxDetail, inNav);  // 右侧三纵点，语义变字体页（槽位复用）
  needFlush = true;
}

}  // namespace FontGallery
