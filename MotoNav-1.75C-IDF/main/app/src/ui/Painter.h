#pragma once
// ui::Painter —— 统一绘制门面（PLAN-015 骨架，A 级任务 T-013）
// ============================================================================
// 定位：把项目里散落的 gfx->xxx / aaDisc / cnText / printCentered 调用收成一套
//       稳定 API。本骨架阶段【零行为变更】：只定义类，不实例化、不接入任何页面；
//       后续迁移任务再逐页把绘制代码改走 Painter。
//
// 命名冲突：BootAnimation.h 里有一个 BootAnimation::Painter（开机动画专用、直接
//       写 framebuffer）。本类放在 namespace ui 内，调用方写 ui::Painter，两者互不
//       影响；开机动画保持原样不改。
//
// 依赖与包含顺序（强约束，单编译单元）：
//   本头必须在 DeviceContext.h（提供 gfx / CX / LCD_WIDTH）、
//   ProgressRings.h（提供 blend565 / aaDisc）、
//   VectorDrawing.h 或 FunctionDeclarations.h（提供 printCentered 声明）、
//   CnText.h（提供 cnText/cnTextCentered）、
//   以及 Arduino_GFX.h 之后被包含。由 MotoNav.ino 在包含链末尾统一 include。
//
// 硬约束：
//   - 颜色一律 uint16_t RGB565，禁止 24 位色直写；
//   - 每帧全清重绘架构：本类不提供任何「局部擦除」接口，clear() 是全屏填充；
//   - 无堆分配（不用 String）：文字接口收 const char*；
//   - 选择性抗锯齿：圆/扇形/文字走 aaDisc 与 4bit 掩码混合，其余图元用 GFX 原生。
//   - 半透明填充（PLAN-073/T-096）：5 个 fill* 图元带 int alpha=255 尾参数；
//     <=0 不画、0~255 逐像素 blend565（越大越不透明）、>=255 走 GFX 原生快路径。
//     老调用不传 alpha 时行为/性能与此前完全一致。
// ============================================================================
#include <Arduino.h>
#include <math.h>
#include <string.h>

namespace ui {

// 局部取整（不依赖 VectorDrawing.h 的全局 rnd，降低包含顺序耦合）
static inline int pRound(float v) { return (int)lroundf(v); }

class Painter {
 public:
  // gfx 是全局 SwapCanvas*（DeviceContext.h 定义，继承 Arduino_GFX）。
  // 默认取全局 gfx；迁移阶段可为离屏缓冲传入别的画布。
  explicit Painter(Arduino_GFX *target = nullptr)
      : g_(target ? target : static_cast<Arduino_GFX *>(gfx)) {}

  Arduino_GFX *canvas() const { return g_; }

  // ---------------- 画布 ----------------
  void clear(uint16_t c) { g_->fillScreen(c); }
  void pixel(int x, int y, uint16_t c) { g_->drawPixel(x, y, c); }

  // ---------------- 文字（GFX 内置点阵，size 为整数倍）----------------
  // 左对齐：x = 左边界，y = 顶边（与 gfx->setCursor 语义一致）
  void text(const char *s, int x, int y, int size, uint16_t c) {
    if (!s) return;
    g_->setTextSize(size);
    g_->setTextColor(c);
    g_->setCursor(x, y);
    g_->print(s);
  }
  // 居中：cx = 水平中心，y = 顶边；字符宽 6*size（与 printCentered 完全一致）
  void textCentered(const char *s, int cx, int y, int size, uint16_t c) {
    if (!s) return;
    text(s, cx - (int)strlen(s) * 6 * size / 2, y, size, c);
  }
  // 文本宽度估算（GFX 内置字体：每字符 6*size 像素）
  static int textWidth(const char *s, int size) { return s ? (int)strlen(s) * 6 * size : 0; }

  // ---------------- 文字（cn24 点阵，抗锯齿 4bit 掩码）----------------
  // 透传 CnText.h，字体资源由调用方传入（如 cn24）；align：0 左 / 1 居中 / 2 右
  void cnText(const CnFont &font, const char *s, int x, int y, uint16_t c,
              int align = 0, float scale = 1.f, int spacing = 0) {
    ::cnText(font, s, x, y, c, align, scale, spacing);
  }
  void cnTextCentered(const CnFont &font, const char *s, int cx, int cy,
                      uint16_t c, float scale = 1.f, int spacing = 0) {
    ::cnTextCentered(font, s, cx, cy, c, scale, spacing);
  }
  // T-056 真·视觉居中：cy = 字形墨迹中心，按 line/2 自动折算基线（cnTextCentered 的 cy 是基线）
  void cnTextVisualCenter(const CnFont &font, const char *s, int cx, int cy,
                          uint16_t c, float scale = 1.f, int spacing = 0) {
    ::cnTextVisualCenter(font, s, cx, cy, c, scale, spacing);
  }

  // ---------------- 直线 ----------------
  void line(float x0, float y0, float x1, float y1, uint16_t c) {
    g_->drawLine(pRound(x0), pRound(y0), pRound(x1), pRound(y1), c);
  }
  void hline(int x, int y, int w, uint16_t c) { g_->drawFastHLine(x, y, w, c); }
  void vline(int x, int y, int h, uint16_t c) { g_->drawFastVLine(x, y, h, c); }
  // 虚线：dash = 实线段长，gap = 空段长（像素）。按参数 t 在 [0,1] 上切片后画短线。
  void dashedLine(float x0, float y0, float x1, float y1, int dash, int gap, uint16_t c) {
    if (dash <= 0) dash = 4;
    if (gap < 0) gap = dash;
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.5f) return;
    const float period = (float)(dash + gap);
    for (float d = 0; d < len; d += period) {
      const float e = fminf(d + dash, len);
      line(x0 + dx * (d / len), y0 + dy * (d / len),
           x0 + dx * (e / len), y0 + dy * (e / len), c);
    }
  }

  // ---------------- 抗锯齿指针（PLAN-018 T-016，供拟真时钟页复用）----------------
  // 锥形指针：deg 0=正上、顺时针；len=针尖距中心距离；baseW/tipW=根部/尖端宽度。
  // 逐像素覆盖率混合（移植自 DialClassic::hand 已验证算法），中心带短尾。
  // 无 framebuffer 时降级为两个 fillTriangle（行为可用但不抗锯齿）。
  void needle(float cx, float cy, float deg, float len, float baseW, float tipW, uint16_t c) {
    const float a = (deg - 90.f) * 0.01745329252f;
    const float ux = cosf(a), uy = sinf(a);          // 针指向单位向量
    const float px = -uy, py = ux;                   // 垂直向量（算半宽）
    const float tail = 18.f, total = len + tail;
    const float baseHalf = baseW * .5f, tipHalf = tipW * .5f;
    const float extU = len + 2.f, extP = baseHalf + 2.f;
    const float rx = fabsf(ux) * extU + fabsf(px) * extP;
    const float ry = fabsf(uy) * extU + fabsf(py) * extP;
    // getFramebuffer 是 Arduino_Canvas 成员，g_（Arduino_GFX*）基类没有；走全局 gfx。
    uint16_t *fb = gfx->getFramebuffer();
    if (!fb) {
      const float bx = cx - ux * tail, by = cy - uy * tail;
      const float tx = cx + ux * len,  ty = cy + uy * len;
      fillTriangle(pRound(bx + px * baseHalf), pRound(by + py * baseHalf),
                   pRound(bx - px * baseHalf), pRound(by - py * baseHalf),
                   pRound(tx + px * tipHalf),  pRound(ty + py * tipHalf), c);
      fillTriangle(pRound(bx - px * baseHalf), pRound(by - py * baseHalf),
                   pRound(tx + px * tipHalf),  pRound(ty + py * tipHalf),
                   pRound(tx - px * tipHalf),  pRound(ty - py * tipHalf), c);
      return;
    }
    const int x0 = (int)fmaxf(0.f, floorf(cx - rx));
    const int x1 = (int)fminf((float)LCD_WIDTH - 1, ceilf(cx + rx));
    const int y0 = (int)fmaxf(0.f, floorf(cy - ry));
    const int y1 = (int)fminf((float)LCD_HEIGHT - 1, ceilf(cy + ry));
    for (int y = y0; y <= y1; ++y) {
      const float sy = y + .5f - cy;
      for (int x = x0; x <= x1; ++x) {
        const float sx = x + .5f - cx;
        const float t = sx * ux + sy * uy;            // 沿针方向的投影
        if (t < -tail || t > len) continue;
        const float d = fabsf(sx * px + sy * py);     // 到轴线的垂距
        const float half = baseHalf + (tipHalf - baseHalf) * ((t + tail) / total);
        const float a = half + .5f - d;
        if (a <= 0) continue;
        uint16_t &dst = fb[y * LCD_WIDTH + x];
        dst = a >= 1 ? c : ::blend565(dst, c, (int)(a * 255.f));
      }
    }
  }
  // 抗锯齿细线：秒针杆与 V 形箭头用（移植自 DialClassic::aaNeedle）。
  void aaNeedle(float x0, float y0, float x1, float y1, float w, uint16_t c) {
    uint16_t *fb = gfx->getFramebuffer();   // 同上：Arduino_Canvas 成员
    const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    if (!fb || len2 < 1.f) { line(x0, y0, x1, y1, c); return; }
    const float half = w * .5f;
    const int ix0 = (int)fmaxf(0.f, floorf(fminf(x0, x1) - half - 1.f));
    const int ix1 = (int)fminf((float)LCD_WIDTH - 1, ceilf(fmaxf(x0, x1) + half + 1.f));
    const int iy0 = (int)fmaxf(0.f, floorf(fminf(y0, y1) - half - 1.f));
    const int iy1 = (int)fminf((float)LCD_HEIGHT - 1, ceilf(fmaxf(y0, y1) + half + 1.f));
    for (int y = iy0; y <= iy1; ++y) for (int x = ix0; x <= ix1; ++x) {
      const float sx = x + .5f - x0, sy = y + .5f - y0;
      float t = (sx * dx + sy * dy) / len2;
      t = t < 0 ? 0 : t > 1 ? 1 : t;
      const float ex = sx - t * dx, ey = sy - t * dy;
      const float a = half + .5f - sqrtf(ex * ex + ey * ey);
      if (a <= 0) continue;
      uint16_t &dst = fb[y * LCD_WIDTH + x];
      dst = a >= 1 ? c : ::blend565(dst, c, (int)(a * 255.f));
    }
  }

  // ---------------- 圆 / 椭圆（选择性抗锯齿）----------------
  void circle(int cx, int cy, int r, uint16_t c) { g_->drawCircle(cx, cy, r, c); }
  // 半透明填充：alpha<=0 不画；0<alpha<255 逐像素混合；>=255 走 GFX 原生（同下）。
  void disc(int cx, int cy, int r, uint16_t c, int alpha = 255) {
    if (alpha <= 0) return;
    if (alpha < 255 && blendFill_(cx - r, cy - r, cx + r, cy + r, c, alpha,
        [cx, cy, r](int x, int y) {
          const int dx = x - cx, dy = y - cy;
          return dx * dx + dy * dy <= r * r;
        })) return;
    g_->fillCircle(cx, cy, r, c);
  }
  // 抗锯齿实心圆：复用 ProgressRings.h 的 aaDisc（逐像素覆盖率混合）
  void aaCircle(float cx, float cy, float rad, uint16_t c) { ::aaDisc(cx, cy, rad, c); }
  void ellipse(int cx, int cy, int rx, int ry, uint16_t c) { g_->drawEllipse(cx, cy, rx, ry, c); }
  void fillEllipse(int cx, int cy, int rx, int ry, uint16_t c, int alpha = 255) {
    if (alpha <= 0) return;
    if (alpha < 255 && blendFill_(cx - rx, cy - ry, cx + rx, cy + ry, c, alpha,
        [cx, cy, rx, ry](int x, int y) {
          if (rx <= 0 || ry <= 0) return false;
          const float dx = (float)(x - cx) / rx, dy = (float)(y - cy) / ry;
          return dx * dx + dy * dy <= 1.f;
        })) return;
    g_->fillEllipse(cx, cy, rx, ry, c);
  }
  // 抗锯齿圆环带：p0~p1 为 0~1 一圈位置，复用 fillRingBand（LUT + 覆盖率）
  void ringBand(float p0, float p1, float rIn, float rOut, uint16_t c) {
    ::fillRingBand(p0, p1, rIn, rOut, c);
  }

  // ---------------- 三角形 ----------------
  void triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    g_->drawTriangle(x0, y0, x1, y1, x2, y2, c);
  }
  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    g_->fillTriangle(x0, y0, x1, y1, x2, y2, c);
  }

  // ---------------- 矩形 / 圆角矩形 ----------------
  void rect(int x, int y, int w, int h, uint16_t c) { g_->drawRect(x, y, w, h, c); }
  void fillRect(int x, int y, int w, int h, uint16_t c, int alpha = 255) {
    if (alpha <= 0) return;
    if (alpha < 255 && blendFill_(x, y, x + w - 1, y + h - 1, c, alpha,
        [](int, int) { return true; })) return;
    g_->fillRect(x, y, w, h, c);
  }
  void roundRect(int x, int y, int w, int h, int r, uint16_t c) {
    g_->drawRoundRect(x, y, w, h, r, c);
  }
  void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c, int alpha = 255) {
    if (alpha <= 0) return;
    if (alpha < 255 && blendFill_(x, y, x + w - 1, y + h - 1, c, alpha,
        [x, y, w, h, r](int px, int py) {
          const int nx = px < x + r ? x + r : (px > x + w - 1 - r ? x + w - 1 - r : px);
          const int ny = py < y + r ? y + r : (py > y + h - 1 - r ? y + h - 1 - r : py);
          const int dx = px - nx, dy = py - ny;
          return dx * dx + dy * dy <= r * r;
        })) return;
    g_->fillRoundRect(x, y, w, h, r, c);
  }
  void roundRectCenter(int cx, int cy, int w, int h, int r, uint16_t c) {
      g_->drawRoundRect(cx - w / 2, cy - h / 2, w, h, r, c);
  }

  void fillRoundRectCenter(int cx, int cy, int w, int h, int r, uint16_t c, int alpha = 255) {
    const int x = cx - w / 2, y = cy - h / 2;
    if (alpha <= 0) return;
    if (alpha < 255 && blendFill_(x, y, x + w - 1, y + h - 1, c, alpha,
        [x, y, w, h, r](int px, int py) {
          const int nx = px < x + r ? x + r : (px > x + w - 1 - r ? x + w - 1 - r : px);
          const int ny = py < y + r ? y + r : (py > y + h - 1 - r ? y + h - 1 - r : py);
          const int dx = px - nx, dy = py - ny;
          return dx * dx + dy * dy <= r * r;
        })) return;
    g_->fillRoundRect(x, y, w, h, r, c);
  }

  // ---------------- 扇形（GFX 无现成接口，自补）----------------
  // 圆心 (cx,cy)、半径 r、角度 a0~a1（度，0=正上、顺时针），三角形扇逐片填充。
  // 抗锯齿选项：默认扇形边界用 GFX 原生；观感敏感处可再把端头补 aaCircle。
  void pie(float cx, float cy, float r, float a0, float a1, uint16_t c) {
    if (r <= 0) return;
    const float rad = 0.01745329252f;
    float span = a1 - a0;
    while (span <= 0) span += 360.f;
    if (span > 360.f) span = 360.f;
    const int steps = fmaxf(2, ceilf(span / 3.f));   // 每 3° 一片，边缘足够密
    for (int i = 0; i < steps; ++i) {
      float s = (a0 + span * i / steps) * rad;
      float e = (a0 + span * (i + 1) / steps) * rad;
      fillTriangle(pRound(cx), pRound(cy),
                   pRound(cx + sinf(s) * r), pRound(cy - cosf(s) * r),
                   pRound(cx + sinf(e) * r), pRound(cy - cosf(e) * r), c);
    }
  }
  // 扇形端头补圆帽（抗锯齿观感）：在起止角度的边缘点各画一个 aaDisc
  void pieCaps(float cx, float cy, float r, float a0, float a1, float capR, uint16_t c) {
    const float rad = 0.01745329252f;
    aaCircle(cx + sinf(a0 * rad) * r, cy - cosf(a0 * rad) * r, capR, c);
    aaCircle(cx + sinf(a1 * rad) * r, cy - cosf(a1 * rad) * r, capR, c);
  }

  // ---------------- 多边形填充（GFX 无现成接口，自补）----------------
  // 扫描线算法：逐行求与边的交点（x 数组上限 32），排序后成对填充。
  void polygon(const float *xs, const float *ys, int n, uint16_t c) {
    if (!xs || !ys || n < 3) return;
    int yMin = 2147483647, yMax = -2147483647;
    for (int i = 0; i < n; ++i) {
      yMin = (int)fminf(yMin, floorf(ys[i]));
      yMax = (int)fmaxf(yMax, ceilf(ys[i]));
    }
    yMin = fmaxf(yMin, 0);
    yMax = fminf(yMax, LCD_HEIGHT - 1);
    float cross[32];
    for (int y = yMin; y <= yMax; ++y) {
      const float py = y + 0.5f;
      int m = 0;
      for (int i = 0; i < n && m < 32; ++i) {
        const int j = (i + 1) % n;
        const float y0 = ys[i], y1 = ys[j];
        if ((y0 <= py && py < y1) || (y1 <= py && py < y0)) {
          cross[m++] = xs[i] + (py - y0) * (xs[j] - xs[i]) / (y1 - y0);
        }
      }
      for (int k = 0; k + 1 < m; k += 2) {
        float a = cross[k], b = cross[k + 1];
        if (a > b) { float t = a; a = b; b = t; }
        const int xa = (int)ceilf(a - 0.5f), xb = (int)floorf(b - 0.5f);
        if (xb >= xa) hline(xa, y, xb - xa + 1, c);
      }
    }
  }

  // ---------------- 图片 ----------------
  // RGB565 位图（资源头里的 static const uint16_t[]）；不透明整块拷贝。
  void image(int x, int y, const uint16_t *bitmap, int w, int h) {
    if (!bitmap || w <= 0 || h <= 0) return;
    // GFX 的两个重载 const 限制不一致，统一用 const_cast 走只读路径（实现不写源数据）。
    g_->draw16bitRGBBitmap(x, y, const_cast<uint16_t *>(bitmap), w, h);
  }
  // 单色位图（1bit）：1 = 前景色 c，0 = 透明（走 GFX drawBitmap 不含背景色的重载）
  void bitmap1(int x, int y, const uint8_t *bits, int w, int h, uint16_t c) {
    if (!bits) return;
    g_->drawBitmap(x, y, bits, w, h, c);
  }

 private:
  // 半透明填充统一辅助（PLAN-073/T-096）：遍历 [x0,x1]×[y0,y1]，对满足 inside(x,y) 的像素
  // 做 blend565(px,c,alpha)。返回 true=已完成混合；false=无 framebuffer，调用方须降级原生填充。
  // 注意：与 needle/aaNeedle 一样固定走全局 gfx 的 fb（Arduino_Canvas 成员，基类无 getFramebuffer）。
  template <typename Inside>
  bool blendFill_(int x0, int y0, int x1, int y1, uint16_t c, int alpha, Inside inside) {
    uint16_t *fb = gfx->getFramebuffer();
    if (!fb) return false;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > LCD_WIDTH - 1) x1 = LCD_WIDTH - 1;
    if (y1 > LCD_HEIGHT - 1) y1 = LCD_HEIGHT - 1;
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        if (inside(x, y)) {
          uint16_t &px = fb[y * LCD_WIDTH + x];
          px = ::blend565(px, c, alpha);
        }
      }
    }
    return true;
  }

  Arduino_GFX *g_;
};

}  // namespace ui
