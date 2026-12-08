#pragma once
// CnText.h — 中文点阵文字绘制（板端消费层，PLAN-013）
// 数据来源：tools/cn_assets.py 预渲染（PC 端 FreeType 一次成型，板端只查表混合）。
// 移植自 HaloWatch components/halo/src/halo_draw.cpp 的纯文字路径，三处裁剪：
//   ① 去掉 bswap16 —— Halo framebuffer 是大端，本项目标准小端 RGB565 直接写；
//   ② 去掉脏矩形体系（halo_hits/hb）—— 本项目每帧全清重绘，裁剪只对屏幕边界做；
//   ③ 去掉 Paint LUT/抖动/亚像素 —— 本项目用现有 4bit→255 映射走 cnBlend 就够平滑。
// 命名全部带 cn 前缀：不与项目既有符号（blend565/halo_*）冲突。
#include <Arduino.h>
#include <math.h>
#include <string.h>
#include "CnFontDefs.h"   // CnMask/CnFont 结构（与生成产物对应）；绘制函数依赖 DeviceContext.h
                          // 的全局 gfx —— 本头文件只准在单编译单元 include 链（DeviceContext
                          // 之后）中使用，独立 .cpp 不要 include 本文件（用 CnFontDefs.h 即可）。

// ---------- 基础工具 ----------

// 取掩码第 i 像素（0..15）：偶数下标在高 4bit，奇数在低 4bit
static inline int cnNib(const uint8_t *row, int i) {
  const uint8_t b = row[i >> 1];
  return (i & 1) ? (b & 15) : (b >> 4);
}

// UTF-8 解码下一个码点，s 前移。带截断保护：续字节不合法（0x80..0xBF 之外）立即返回，
// 避免被截断字符串导致越界读。缺字显示为空白由上层处理。
static inline uint32_t cnUtf8Next(const char *&s) {
  const uint8_t c = (uint8_t)*s++;
  if (c < 0x80) return c;                                  // 1 字节 ASCII
  auto cont = [&]() -> int {                               // 取一个续字节（不合法返回 -1）
    const uint8_t b = (uint8_t)*s;
    if ((b & 0xC0) != 0x80) return -1;
    s++;
    return b & 0x3F;
  };
  if ((c >> 5) == 6) {                                     // 2 字节（U+0080..U+07FF）
    const int b = cont();
    return b < 0 ? '?' : ((uint32_t)(c & 0x1F) << 6) | b;
  }
  if ((c >> 4) == 14) {                                    // 3 字节（U+0800..U+FFFF，全部常用汉字）
    const int b1 = cont(), b2 = cont();
    if (b1 < 0) return '?';
    return b2 < 0 ? '?' : ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)b1 << 6) | b2;
  }
  const int b1 = cont(), b2 = cont(), b3 = cont();         // 4 字节（U+10000+，emoji 等，本字集没有）
  if (b1 < 0) return '?';
  return b2 < 0 || b3 < 0 ? '?' : ((uint32_t)(c & 0x07) << 18) | ((uint32_t)b1 << 12) | ((uint32_t)b2 << 6) | b3;
}

// 码点 → 字形：codes 升序，标准二分。没有该字（字集外/字体缺字形）返回 nullptr，上层跳过。
static inline const CnMask *cnGlyph(const CnFont &f, uint32_t cp) {
  int lo = 0, hi = f.count - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (f.codes[mid] == cp) return &f.glyphs[mid];
    if (f.codes[mid] < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  return nullptr;
}

// 文本宽度（像素）：逐字累加步进 adv。用于手动居中/右对齐（cnText 的 align 也可直接用）。
static inline int cnTextWidth(const CnFont &f, const char *s, int spacing = 0) {
  int w = 0;
  while (*s) {
    const CnMask *g = cnGlyph(f, cnUtf8Next(s));
    if (g) w += g->adv + spacing;
  }
  return w > 0 ? w - spacing : 0;
}

// ---------- 像素混合 ----------

// RGB565 混合：t 0..255（255 = 全部用 color）。命名避开项目现有的 blend565（ProgressRings.h）。
static inline uint16_t cnBlend(uint16_t a, uint16_t b, int t) {
  const int it = 255 - t;
  const int r = (((a >> 11) & 0x1F) * it + ((b >> 11) & 0x1F) * t + 127) / 255;
  const int g = (((a >> 5) & 0x3F) * it + ((b >> 5) & 0x3F) * t + 127) / 255;
  const int bl = ((a & 0x1F) * it + (b & 0x1F) * t + 127) / 255;
  return (r << 11) | (g << 5) | bl;
}

// 4bit 掩码值 → 255 制透明度：15 级 × 17 = 255，v==15 直接实色免混合（笔画内部的主路径）
static inline void cnPut(uint16_t &px, uint16_t color, int v) {
  px = (v >= 15) ? color : cnBlend(px, color, v * 17);
}

// ---------- 字形绘制（内部） ----------

// scale == 1 快路径：逐行按 ext 的非空区间画，跳过整段空白（比逐像素判断快一个量级）。
// X/Y = 位图左上角在屏幕上的坐标（含字形自身 ox/oy 偏移后）。
// clipX0/Y0/X1/Y1 = 允许写入的闭区间；原 cnText 传屏幕边界，cnTextWindow 可传胶囊内区。
static inline void cnMask1x(const CnMask &m, int X, int Y, uint16_t color,
                            int clipX0, int clipY0, int clipX1, int clipY1) {
  const int W = gfx->width();
  uint16_t *fb = gfx->getFramebuffer();
  const int stride = (m.w + 1) / 2;
  const int ya = max(Y, clipY0), yb = min(Y + m.h - 1, clipY1);
  for (int y = ya; y <= yb; y++) {
    const int r = y - Y;                                           // 屏幕行 → 掩码行
    const int e0 = m.ext[2 * r], e1 = m.ext[2 * r + 1];            // 该行非空列区间
    if (e0 > e1) continue;                                         // 空行
    const int xa = max(X + e0, clipX0), xb = min(X + e1, clipX1);
    if (xa > xb) continue;
    const uint8_t *bits = m.bits + r * stride;
    uint16_t *row = fb + y * W;
    for (int x = xa; x <= xb; x++) {
      const int v = cnNib(bits, x - X);
      if (v) cnPut(row[x], color, v);
    }
  }
}

// scale != 1：双线性放大（缩小走同一条路）。精简自 Halo mask_scaled：
// 源坐标放大 65536 倍定点运算，每屏幕像素对源 2×2 邻域插值出一个 0..15 强度。
static inline void cnMaskScaled(const CnMask &m, float fx, float fy, float s, uint16_t color,
                                int clipX0, int clipY0, int clipX1, int clipY1) {
  const int W = gfx->width();
  uint16_t *fb = gfx->getFramebuffer();
  const int stride = (m.w + 1) / 2;
  const float inv = 1 / s;
  const int xa = max((int)floorf(fx), clipX0), xb = min((int)ceilf(fx + m.w * s), clipX1);
  const int ya = max((int)floorf(fy), clipY0), yb = min((int)ceilf(fy + m.h * s), clipY1);
  if (xa > xb || ya > yb) return;
  const int32_t du = (int32_t)(inv * 65536);                       // 源 x 步进（定点）
  for (int y = ya; y <= yb; y++) {
    const int32_t v = (int32_t)(((y + 0.5f - fy) * inv - 0.5f) * 65536);
    const int j = v >> 16, fj = (v >> 8) & 255;                    // 源行 j 与其小数权重 fj/256
    if (j < -1 || j >= m.h) continue;
    int e0 = 1 << 14, e1 = -1;                                     // 相邻两源行 ext 的并集
    for (int jj = j; jj <= j + 1; jj++)
      if (jj >= 0 && jj < m.h && m.ext[2 * jj] <= m.ext[2 * jj + 1]) {
        e0 = min(e0, (int)m.ext[2 * jj]);
        e1 = max(e1, (int)m.ext[2 * jj + 1]);
      }
    if (e0 > e1) continue;
    const int xs = max(xa, (int)floorf(fx + (e0 - 1) * s));
    const int xe = min(xb, (int)ceilf(fx + (e1 + 2) * s));
    const uint8_t *r0 = j >= 0 ? m.bits + j * stride : nullptr;    // j = -1 → 上边缘半透明插值
    const uint8_t *r1 = j + 1 < m.h ? m.bits + (j + 1) * stride : nullptr;
    uint16_t *row = fb + y * W;
    int32_t u = (int32_t)(((xs + 0.5f - fx) * inv - 0.5f) * 65536);
    for (int x = xs; x <= xe; x++, u += du) {
      const int i = u >> 16, fi = (u >> 8) & 255;                  // 源列 i 与其小数权重 fi/256
      int a00 = 0, a01 = 0, a10 = 0, a11 = 0;
      if (i >= 0 && i < m.w - 1) {                                 // 邻域完整落在掩码内
        const uint8_t *p0 = r0 ? r0 + (i >> 1) : nullptr;
        const uint8_t *p1 = r1 ? r1 + (i >> 1) : nullptr;
        if (i & 1) {                                               // i 奇数：i 在低 4bit、i+1 在下一字节高 4bit
          a00 = p0 ? p0[0] & 15 : 0; a01 = p0 ? p0[1] >> 4 : 0;
          a10 = p1 ? p1[0] & 15 : 0; a11 = p1 ? p1[1] >> 4 : 0;
        } else {                                                   // i 偶数：i、i+1 同在高/低 4bit
          a00 = p0 ? p0[0] >> 4 : 0; a01 = p0 ? p0[0] & 15 : 0;
          a10 = p1 ? p1[0] >> 4 : 0; a11 = p1 ? p1[0] & 15 : 0;
        }
      } else {                                                     // 左右边缘：越界一侧按 0 处理
        if (i < -1 || i >= m.w) continue;
        a00 = (i >= 0 && r0) ? cnNib(r0, i) : 0;
        a01 = (i + 1 < m.w && r0) ? cnNib(r0, i + 1) : 0;
        a10 = (i >= 0 && r1) ? cnNib(r1, i) : 0;
        a11 = (i + 1 < m.w && r1) ? cnNib(r1, i + 1) : 0;
      }
      if (!(a00 | a01 | a10 | a11)) continue;
      const int top = (a00 << 8) + (a01 - a00) * fi;               // 上行水平插值
      const int bot = (a10 << 8) + (a11 - a10) * fi;               // 下行水平插值
      const int a = ((top << 8) + (bot - top) * fj) >> 16;         // 垂直插值 → 0..15
      if (a) cnPut(row[x], color, a);
    }
  }
}

// ---------- 对外 API ----------

// 内部实现：与 cnText 相同，但额外限制写入区间（PLAN-041 胶囊滚动用）。
static inline void cnTextImpl(const CnFont &f, const char *s, int x, int y, uint16_t color,
                              int clipX0, int clipY0, int clipX1, int clipY1,
                              int align, float scale, int spacing) {
  if (!s || !*s) return;
  const CnMask *gs[64];
  int n = 0, width = 0;
  for (const char *p = s; *p && n < 64;) {                 // 先收集字形：宽度与绘制共用一次查找
    const CnMask *g = cnGlyph(f, cnUtf8Next(p));
    if (g) gs[n++] = g, width += g->adv + spacing;
  }
  const float tw = (n ? width - spacing : 0) * scale;
  float fx = (float)x;
  if (align == 1) fx -= tw / 2.f;                          // 居中：左移半宽
  else if (align == 2) fx -= tw;                           // 右对齐：左移全宽
  const bool one = fabsf(scale - 1.f) < 0.002f;
  int pen = 0;                                             // 笔尖：累积步进
  for (int k = 0; k < n; k++) {
    const CnMask *g = gs[k];
    if (one) {
      const int X = (int)floorf(fx + 0.5f), Y = (int)floorf(y + 0.5f);
      cnMask1x(*g, X + pen + g->ox, Y + g->oy, color, clipX0, clipY0, clipX1, clipY1);
    } else {
      cnMaskScaled(*g, fx + (pen + g->ox) * scale, y + g->oy * scale, scale, color,
                   clipX0, clipY0, clipX1, clipY1);
    }
    pen += g->adv + spacing;
  }
}

// 绘制一行 UTF-8 文本（支持中英文混排）。
//   f      字体资源（cn_assets.h 里的 cn24）
//   x,y    align=0: 文本行左上角；align=1: 水平居中锚点（x 为中心）；align=2: 右对齐（x 为右缘）
//          y 始终是行顶（行高 f.line，字面主体大约从 y+f.ascent-f.size 到 y+f.ascent）
//   color  RGB565 实色
//   scale  1 = 原始字号（24px）；0.5 = 12px；1.5 = 36px（双线性缩放，>1.5 会明显发虚）
//   spacing 字间额外间距 px
// 缺字（字集外/字体无字形）静默跳过——显示上就是没有这个字，不会崩。
// 无堆分配、无 String；最多一次处理 64 个字形（超出截断，屏幕一行足够）。
static inline void cnText(const CnFont &f, const char *s, int x, int y, uint16_t color,
                          int align = 0, float scale = 1.f, int spacing = 0) {
  cnTextImpl(f, s, x, y, color, 0, 0, gfx->width() - 1, gfx->height() - 1,
             align, scale, spacing);
}

// PLAN-041：只在指定矩形内写像素，用于路名胶囊内滚动；参数同 cnText，多一组裁剪边界。
static inline void cnTextWindow(const CnFont &f, const char *s, int x, int y, uint16_t color,
                                int clipX0, int clipY0, int clipX1, int clipY1,
                                int align = 0, float scale = 1.f, int spacing = 0) {
  cnTextImpl(f, s, x, y, color, clipX0, clipY0, clipX1, clipY1, align, scale, spacing);
}

// PLAN-041：按完整 UTF-8 码点安全截取到 maxGlyphs 个，超出则追加 tail（默认中文省略号）。
// 不切断续字节；与 cnText 的 64 字形上限对齐（默认 63 + tail = 64）。
static inline void cnTextCap(const CnFont &f, const char *src, char *dst, size_t dstCap,
                             int maxGlyphs = 63, const char *tail = "…") {
  (void)f;                                                 // 字形存在性由 cnTextWidth/绘制统一跳过
  if (!src || !dst || dstCap == 0) return;
  size_t used = 0;
  int n = 0;
  const char *p = src;
  while (*p && n < maxGlyphs && used + 4 < dstCap) {       // 最坏 4 字节码点，留 1 字节结尾
    const char *start = p;
    cnUtf8Next(p);
    const size_t len = (size_t)(p - start);
    if (used + len + 1 >= dstCap) break;
    memcpy(dst + used, start, len); used += len; ++n;
  }
  if (*p && tail) {                                        // 确有截断才追加省略号
    for (const char *t = tail; *t && used + 1 < dstCap; ++t) dst[used++] = *t;
  }
  dst[used] = 0;
}

// 便捷封装：水平居中 + 以 cy 为「基线」垂直定位（注意 cy 不是视觉中心）。
// 字形墨迹主体在基线上方，若要把字面视觉居中到某点，请用下面的 cnTextVisualCenter()。
static inline void cnTextCentered(const CnFont &f, const char *s, int cx, int cy,
                                  uint16_t color, float scale = 1.f, int spacing = 0) {
  cnText(f, s, cx, (int)(cy - f.ascent * scale), color, 1, scale, spacing);
}

// T-056 真·视觉居中：让字形墨迹中心（而不是基线）对齐到 (cx, cy)。
// cnTextCentered 的 cy 是基线，中文/数字墨迹在基线上方约 9px（cn24），直接传几何中心会偏上。
// 实测墨迹中心 ≈ 行顶 + line/2，误差 <0.5px；故令行顶 = cy - line*scale/2，
// 等价于基线 = cy + (ascent - line/2)*scale。用字体自身度量折算，换字体/换字号自动正确，
// 不硬编码 9px。
static inline void cnTextVisualCenter(const CnFont &f, const char *s, int cx, int cy,
                                      uint16_t color, float scale = 1.f, int spacing = 0) {
  cnText(f, s, cx, (int)(cy - f.line * scale / 2.f + 0.5f), color, 1, scale, spacing);
}

// PLAN-039 七段数码管车速：等宽数字以 cx 为中心水平居中，y 为行顶。
// DSEG7 等宽（adv 恒定），cnText align=1 即按整串步进宽度居中，数字跳动不左右晃。
// 语义封装，仅固定 align=1、默认 scale=1（80px 字模原尺寸显示）。
static inline void cnNumber(const CnFont &f, const char *s, int cx, int y,
                            uint16_t color, float scale = 1.f) {
  cnText(f, s, cx, y, color, 1, scale);
}

// T-047 描边数字：背景是杂乱实拍图（树叶/雾光）时纯色数字会被吞掉。
// 绘制顺序从底到顶：右下投影 → 8 邻域描边 → 亮色本体。描边只在本体边缘外露 1px，
// 内部被本体盖住，任意底色下都能读；本体色不变（正常白、超速红）。
//   cx,y   中心 x / 行顶 y（同 cnNumber）
//   scale  同 cnNumber；描边宽度固定 1px、投影偏移 2px，不随 scale 缩放
// 成本：10 次 cnText（1 投影 + 8 描边 + 1 本体），3 字形，约 10 万像素操作/帧。
static inline void cnNumberOutlined(const CnFont &f, const char *s, int cx, int y,
                                    uint16_t color, float scale = 1.f) {
  const uint16_t edge = RGB565(6, 12, 16);                 // 近黑微蓝：比纯黑柔和
  cnText(f, s, cx + 2, y + 2, edge, 1, scale);             // 1. 右下投影（连着描边形成右下方厚边）
  for (int dx = -1; dx <= 1; ++dx) {                        // 2. 8 邻域描边
    for (int dy = -1; dy <= 1; ++dy) {
      if (dx == 0 && dy == 0) continue;
      cnText(f, s, cx + dx, y + dy, edge, 1, scale);
    }
  }
  cnText(f, s, cx, y, color, 1, scale);                     // 3. 亮色本体最后画，盖住描边内部
}
