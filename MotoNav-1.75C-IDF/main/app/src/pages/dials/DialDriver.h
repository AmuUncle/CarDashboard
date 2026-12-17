#pragma once
// 移植自 esp32-car-dashboard-main 的 V5「驾驶员表盘」：外圈 0-200 刻度环 + 橙色指针
// + 中央驾驶员三态插画 + 底部圆形速度子仪表，白底完整照搬。
//
// 依赖顺序：本头由 HomePage.h 在 DialCommon/CnText/DriverFaces 之后 include。
// 字体铁律：所有文字/数字统一 cn24（按 scale 缩放），不用 6×8 ASCII 点阵、不用 spd80。
// 颜色前缀 DD_ 避免与 DeviceContext.h 全局宏（C_DIM 等）撞名。
#include "../../core/DriverFaces.h"

namespace DialDriver {
static const float MAX_SPEED = 200.0f;
static const float ANGLE_START = 225.0f;   // 0 km/h：左下（0°=12点，顺时针）
static const float ANGLE_SWEEP = 270.0f;    // 扫到右下 135°，底部留缺口
static const int   TICK_R_OUT = 214;
static const int   TICK_R_MAJOR_IN = 196;
static const int   TICK_R_MINOR_IN = 204;
static const int   LABEL_R = 176;

// 白底配色：刻度随速度 深灰→橙→红，指针橙（超速转红）
static const uint16_t DD_TICK_DARK  = 0x4A4A;  // #4A4A50 深灰（低速刻度）
static const uint16_t DD_TICK_AMBER = 0xFD84;  // #FFB020 琥珀（中段）
static const uint16_t DD_TICK_RED   = 0xF800;  // 红（高速段）
static const uint16_t DD_LABEL      = 0x3A3A;  // #3A3A40 刻度数字
static const uint16_t DD_SUBTLE     = 0x9CD3;  // #9A9A9E 中灰（次要文字）
static const uint16_t DD_EDGE       = 0xD7BC;  // #D7D7DC 子仪表描边

inline float speedAngle(float speed) {
  return ANGLE_START + ANGLE_SWEEP * (speed / MAX_SPEED);
}

// 刻度/数字按速度段着色：0-40 深灰，40-120 琥珀，120-200 渐变到红。
inline uint16_t tickColor(int s) {
  if (s <= 40) return DD_TICK_DARK;
  if (s <= 120) return DD_TICK_AMBER;
  float t = (s - 120) / (MAX_SPEED - 120);
  if (t > 1.f) t = 1.f;
  // 琥珀 → 红 线性插值
  int r0 = 0xFF, g0 = 0xB0, b0 = 0x20;
  int r1 = 0xFF, g1 = 0x2A, b1 = 0x1A;
  int r = (int)(r0 + (r1 - r0) * t);
  int g = (int)(g0 + (g1 - g0) * t);
  int b = (int)(b0 + (b1 - b0) * t);
  return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

inline int stateForSpeed(int speed) {
  if (speed > 100) return DRVF_SHOUT;
  if (speed > 80)  return DRVF_FROWN;
  return DRVF_CALM;
}

// 画一根圆头粗指针：沿角度从 rIn 到 rOut，用密集 aaDisc 堆出宽度，端点加圆帽。
inline void needle(float deg, uint16_t color) {
  float rad = deg * DialCommon::DPI / 180.f;
  const int x0 = CX + (int)lroundf(sinf(rad) * 150.f);
  const int y0 = CY - (int)lroundf(cosf(rad) * 150.f);
  const int x1 = CX + (int)lroundf(sinf(rad) * (TICK_R_OUT - 2));
  const int y1 = CY - (int)lroundf(cosf(rad) * (TICK_R_OUT - 2));
  const int steps = (int)hypotf((float)(x1 - x0), (float)(y1 - y0)) + 1;
  for (int i = 0; i <= steps; ++i) {
    float t = (float)i / steps;
    int x = x0 + (int)lroundf((x1 - x0) * t);
    int y = y0 + (int)lroundf((y1 - y0) * t);
    aaDisc(x, y, 3.4f, color);
  }
  aaDisc(x1, y1, 4.2f, color);   // 尖端圆头
}

// speed: 已判有效的车速（km/h）；valid=false 时传 0，指针归零、插画回平静。
inline void draw(int speed, bool valid) {
  gfx->fillScreen(C_WHITE);

  // ---- 外圈刻度：每 5 km/h 一根，0/40/80/120/160/200 为长刻度 ----
  for (int s = 0; s <= 200; s += 5) {
    const bool major = (s % 40 == 0);
    const float a = speedAngle((float)s);
    float ux, uy;
    DialCommon::point(a, 1.f, ux, uy);   // 单位方向（相对圆心）
    const int rin = major ? TICK_R_MAJOR_IN : TICK_R_MINOR_IN;
    const int x0 = CX + (int)lroundf(ux * rin);
    const int y0 = CY + (int)lroundf(uy * rin);
    const int x1 = CX + (int)lroundf(ux * TICK_R_OUT);
    const int y1 = CY + (int)lroundf(uy * TICK_R_OUT);
    const uint16_t c = tickColor(s);
    gfx->drawLine(x0, y0, x1, y1, c);
    if (major) {
      gfx->drawLine(x0 + 1, y0, x1 + 1, y1, c);   // 长刻度略加粗
    }
  }

  // ---- 刻度数字（cn24，按段着色）----
  const int labels[] = {0, 40, 80, 120, 160, 200};
  char buf[4];
  for (int i = 0; i < 6; ++i) {
    int s = labels[i];
    float lx, ly;
    DialCommon::point(speedAngle((float)s), LABEL_R, lx, ly);
    snprintf(buf, sizeof(buf), "%d", s);
    cnTextVisualCenter(cn24, buf, (int)lroundf(lx), (int)lroundf(ly), DD_LABEL, 0.85f);
  }

  // ---- 中央三态插画：300×300，居中略下移 10px（与原点一致）----
  const int faceSize = DriverFaces::size();
  const int fx = CX - faceSize / 2;
  const int fy = CY - faceSize / 2 + 10;
  uint16_t *fb = gfx->getFramebuffer();
  if (fb) DriverFaces::draw(stateForSpeed(valid ? speed : 0), fx, fy, fb, LCD_WIDTH, LCD_HEIGHT);

  // ---- 指针：橙（超速转红），内端 r=150 不压插画 ----
  needle(speedAngle((float)(valid ? speed : 0)), (valid && speed > 100) ? C_RED : C_ORANGE);

  // ---- 底部圆形速度子仪表 ----
  const int scx = CX, scy = CY + 182, sr = 43;
  gfx->fillCircle(scx, scy, sr, C_WHITE);
  gfx->drawCircle(scx, scy, sr, DD_EDGE);
  gfx->drawCircle(scx, scy, sr - 1, DD_EDGE);
  // 数字 + km/h 作为一组在圆内垂直居中：两行视觉中心 scy-11 / scy+12，中点≈scy。
  // 已按要求去除分隔线与状态点/状态文字行。
  if (valid) {
    snprintf(buf, sizeof(buf), "%d", speed);
    cnTextVisualCenter(cn24, buf, scx, scy - 11, DD_LABEL, 1.0f);
  } else {
    cnTextVisualCenter(cn24, "--", scx, scy - 11, DD_SUBTLE, 1.0f);
  }
  cnTextVisualCenter(cn24, "km/h", scx, scy + 12, DD_SUBTLE, 0.55f);
}

// 缩略图：选择器 capture 失败时的后备小图（白底 + 渐变刻度 + 简化驾驶员头像 + 橙针）
inline void mini(int cx, int cy, float r) {
  gfx->fillCircle(cx, cy, r, C_WHITE);                  // 白底覆盖 drawDialMini 的黑底
  for (float a = 135.f; a <= 405.f; a += 9.f) {
    float ux, uy;
    DialCommon::point(a, 1.f, ux, uy);
    const int x0 = cx + (int)lroundf(ux * r * 0.72f);
    const int y0 = cy + (int)lroundf(uy * r * 0.72f);
    const int x1 = cx + (int)lroundf(ux * r * 0.90f);
    const int y1 = cy + (int)lroundf(uy * r * 0.90f);
    gfx->drawLine(x0, y0, x1, y1, tickColor((int)((a - 135.f) / 270.f * 200.f)));
  }
  const int fr = (int)(r * 0.46f);                       // 脸半径
  gfx->fillCircle(cx, cy, fr, 0xF654);                   // 肤色脸
  gfx->fillCircle(cx, cy - (int)(fr * 0.34f), (int)(fr * 0.92f), 0x4A49);  // 深色头发
  gfx->fillCircle(cx - (int)(fr * 0.32f), cy + (int)(fr * 0.08f), (int)(fr * 0.10f) + 1, 0x0000);
  gfx->fillCircle(cx + (int)(fr * 0.32f), cy + (int)(fr * 0.08f), (int)(fr * 0.10f) + 1, 0x0000);
  gfx->drawFastHLine(cx - (int)(fr * 0.22f), cy + (int)(fr * 0.42f), (int)(fr * 0.44f), 0x8C51);
  float ux, uy;
  DialCommon::point(speedAngle(110.f), 1.f, ux, uy);
  gfx->drawLine(cx + (int)lroundf(ux * r * 0.55f), cy + (int)lroundf(uy * r * 0.55f),
                cx + (int)lroundf(ux * r * 0.88f), cy + (int)lroundf(uy * r * 0.88f), C_ORANGE);
}

} // namespace DialDriver
