#pragma once

// 触摸锁定徽标：锁定期间显示在屏幕顶部正中的黄色挂锁。
// 2026-12-11 应用户要求改回顶部居中（DX=0）。顶部状态栏元素（蓝牙点/电池/百分比）
// 已在先前版本全部移除、drawStatus() 为空函数，中央无内容，居中不会重叠。
// 几何常量同时给固件绘制与回归测试使用。
// 依赖包含方先提供 gfx / CX / C_YELLOW / C_BLACK（单翻译单元头文件顺序已满足）。
namespace TouchLockBadge {
constexpr int DX = 0;                // 中心相对 CX 的水平偏移：0=顶部正中
constexpr int LEFT = -9;            // 锁体左缘相对中心
constexpr int RIGHT = 9;            // 锁体右缘相对中心
constexpr int BODY_TOP = 22, BODY_H = 14;
constexpr int SHACKLE_LEFT = -6, SHACKLE_W = 12, SHACKLE_TOP = 14, SHACKLE_H = 15;
constexpr int TOP = SHACKLE_TOP;                 // 14
constexpr int BOTTOM = BODY_TOP + BODY_H - 1;    // 35
inline int centerX(int cx) { return cx + DX; }

// 徽标整体外接矩形（擦除残留用）
struct Rect { int x, y, w, h; };
inline Rect bounds(int cx) {
  return Rect{centerX(cx) + LEFT, TOP, RIGHT - LEFT + 1, BOTTOM - TOP + 1};
}

inline void erase(int cx) {
  Rect r = bounds(cx);
  gfx->fillRect(r.x, r.y, r.w, r.h, C_BLACK);
}

inline void draw(int cx) {
  const int x = centerX(cx);
  gfx->fillRoundRect(x + LEFT, BODY_TOP, RIGHT - LEFT + 1, BODY_H, 3, C_YELLOW);
  gfx->drawRoundRect(x + SHACKLE_LEFT, SHACKLE_TOP, SHACKLE_W, SHACKLE_H, 5, C_YELLOW);
}
}
