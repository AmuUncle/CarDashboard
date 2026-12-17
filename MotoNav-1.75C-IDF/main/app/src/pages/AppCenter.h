#pragma once
// 应用中心（Launchpad 风格九宫格，单页）。由 MotoNav.ino 在 PageNavigation.h 之后包含，
// 依赖调用方已提供：gfx / CX / LCD_WIDTH / LCD_HEIGHT / C_WHITE / C_BLACK /
// printCentered / needFlush / appsIconsBin。
// 手势：主页上滑进入（page 4），下滑退出回主页（右滑出口已移除）；点按图标进对应小应用。
// 选中反馈：按住图标时缩小，松手还原；不叠加任何背景/描边。
#include "../core/AppsIcons.h"
#include "ResourceMonitor.h"   // 第 1 格 → 资源监控（page 5）；依赖已由调用方满足
#include "TripComputer.h"      // 第 2 格 → 行车电脑（page 6）
#include "DrivingDynamics.h"   // 第 3 格 → 驾驶动态（page 7）
#include "AnswerBook.h"        // 第 4 格 → 答案之书（page 8）
#include "Calendar.h"          // 第 5 格 → 万年历（page 9）

namespace AppCenter {

constexpr int ICON_SIZE = 64;
constexpr int STEP = 118;          // 相邻格中心间距（图标缩小后加大间距；圆屏角落仍在安全区内）
constexpr int ICONS = 9;
constexpr int PRESS_SCALE = 86;    // 按住时缩放到 86%（64→55），中心对齐
// 图标按 1..9（对应 app (1..9).png），行优先：第 0 格在左上。
// 中心坐标：col/row = 0,1,2 → CX + (n-1)*STEP
inline int centerX(int slot) { return CX + ((slot % 3) - 1) * STEP; }
inline int centerY(int slot) { return CX + ((slot / 3) - 1) * STEP; }

// touchDown 定义在 IncomingCall.h 的全局命名空间（更早包含），此处直接引用 ::touchDown，
// 不要在 namespace 内写 extern 声明——否则会被解析成 AppCenter::touchDown 导致链接失败。
int selected = -1;                 // 当前手指按住的图标槽（-1 无）

inline void draw() {
  if (deviceControls.asleep) return;
  gfx->fillScreen(C_BLACK);
  needFlush = true;

  printCentered("APPS", CX, 46, 3, C_WHITE);
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) return;

  const int pressedSize = ICON_SIZE * PRESS_SCALE / 100;
  for (int i = 0; i < ICONS; ++i) {
    const int cx = centerX(i), cy = centerY(i);
    const bool pressed = ::touchDown && selected == i;
    if (pressed) {
      // 按住：以格中心对齐，缩小绘制（原地清空由 fillScreen 保证，无残影）
      const int half = pressedSize / 2;
      AppsIcons::drawIconScaled(i, cx - half, cy - half, pressedSize,
                                fb, LCD_WIDTH, LCD_HEIGHT);
    } else {
      AppsIcons::drawIcon(i, cx - ICON_SIZE / 2, cy - ICON_SIZE / 2,
                          fb, LCD_WIDTH, LCD_HEIGHT);
    }
  }

  // 单页：底部中央一个高亮点
  {
    uint16_t *fb2 = gfx->getFramebuffer();
    if (fb2) {
      for (int y = 0; y < 7; ++y) {
        int sy = 430 + y;
        if (sy < 0 || sy >= LCD_HEIGHT) continue;
        for (int x = 0; x < 7; ++x) {
          int sx = CX - 3 + x;
          if (sx < 0 || sx >= LCD_WIDTH) continue;
          fb2[(size_t)sy * LCD_WIDTH + sx] = C_WHITE;
        }
      }
    }
  }
}

// 触摸坐标（原始）→ 图标槽位 0..8；非图标区返回 -1。
inline int iconAt(int rawX, int rawY) {
  antiBurnTouchCompensate(rawX, rawY);
  float dx = rawX - CX, dy = rawY - CX;
  touchVectorToCanvas(dx, dy);
  const int x = lroundf(CX + dx), y = lroundf(CX + dy);
  for (int i = 0; i < ICONS; ++i) {
    const int cx = centerX(i), cy = centerY(i);
    if (abs(x - cx) <= ICON_SIZE / 2 && abs(y - cy) <= ICON_SIZE / 2) return i;
  }
  return -1;
}

// 手指按下/移动时更新选中：跨格才重绘；滑动换页期间忽略。
inline void setSelected(int rawX, int rawY) {
  if (page != 4 || dragging || sliding || callOn || pairOn) return;
  const int slot = iconAt(rawX, rawY);
  if (slot != selected) {
    selected = slot;
    draw();                       // touchDown=true → 对应图标缩小
  }
}

// 松手取消选中：touchDown 此时已为 false，draw 后图标还原。
// 滑动退出/切页期间只清状态不重绘，避免覆盖目标页。
inline void clearSelection() {
  if (selected < 0) return;
  selected = -1;
  if (page == 4 && !dragging && !sliding) draw();
}

// 点按处理：slot 0→资源监控(5)、slot 1→行车电脑(6)、slot 2→驾驶动态(7)，其余占位无响应。
inline void tap(int rawX, int rawY) {
  if (dragging || page != 4 || callOn || pairOn) return;
  const int slot = iconAt(rawX, rawY);
  if (slot < 0) return;
  LOGD("APP center tap slot=%d", slot);
  // 直接切页：tap 在主循环上下文、非 slide 状态，改全局 page 后立即重绘安全。
  if (slot == 0) {
    page = 5;
    onWaitScreen = false;
    ResourceMonitor::onEnter();
    ResourceMonitor::draw();
  } else if (slot == 1) {
    page = 6;
    onWaitScreen = false;
    TripComputer::onEnter();
    TripComputer::draw();
  } else if (slot == 2) {
    page = 7;
    onWaitScreen = false;
    DrivingDynamics::onEnter();
    DrivingDynamics::draw();
  } else if (slot == 3) {
    page = 8;
    onWaitScreen = false;
    AnswerBook::onEnter();
    AnswerBook::draw();
  } else if (slot == 4) {
    page = 9;
    onWaitScreen = false;
    Calendar::onEnter();
  }
}

inline void resetOnLeave() { selected = -1; }

} // namespace AppCenter
