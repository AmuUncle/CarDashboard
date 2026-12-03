#pragma once
// ui::Page —— 页面抽象基类 + 绘制上下文（PLAN-015 骨架，A 级任务 T-013）
// ============================================================================
// 定位：把页面生命周期（绘制 / 定时刷新 / 触摸 / 脏标记）收进一个统一接口。
// 本骨架阶段【零行为变更】：只定义类型，不实例化、不注册、不接入调度。
//
// 设计要点：
//   1. draw() 纯虚，迁移阶段每个页面一个 .h + 一个全局实例，必须实现 draw；
//   2. tick/tap/wantsRedraw/name 都有默认实现，页面按需覆盖，不强求一次写全；
//   3. DrawContext 携带 page/detail/preview/now —— 解决「renderPage 靠临时改写全局 page
//      预渲染目标页」的坑：迁移后页面从 ctx.page 读页号，不再读全局 page；
//      preview=true 表示这是滑屏预渲染帧，页面应避免副作用（发命令/改状态）。
//
// 依赖：Painter.h（draw 参数）。本头由 MotoNav.ino 在包含链末尾统一 include。
// 硬约束：颜色 RGB565、每帧全清重绘、无堆分配；Page 本身不持有 framebuffer。
// ============================================================================
#include "Painter.h"

namespace ui {

// 绘制上下文：把「当前是哪一页、是否预渲染、此刻时间」显式传给页面。
struct DrawContext {
  int page = 0;          // 逻辑页号（迁移完成前与全局 page 一致）
  int detail = 0;        // 子页号（天气 detail 等）
  bool preview = false;  // true = 滑屏预渲染，页面不得产生副作用
  uint32_t now = 0;      // millis()，供页面做动画相位，避免各自重复取时间
};

class Page {
 public:
  virtual ~Page() {}

  // 必选：把整页画进传入的画布。迁移铁律：先全屏 clear，再画内容（禁止局部擦除）。
  virtual void draw(Painter &p, const DrawContext &ctx) = 0;

  // 可选：定时刷新（如 G 仪表 100ms、来电动画 80ms）。默认空，由调度方按帧调用。
  virtual void tick(const DrawContext &) {}

  // 可选：触摸点按。x/y 已经过 touchVectorToCanvas 校正，是画布坐标。
  virtual void tap(int, int, const DrawContext &) {}

  // 可选：是否需要重绘。默认 true（每帧全清重绘，与现有架构一致）。
  // 迁移阶段若某页有明确的静止态可覆盖为条件返回，但必须保证状态变化时会重新置脏。
  virtual bool wantsRedraw() const { return true; }

  // 可选：调试名，日志/诊断用。
  virtual const char *name() const { return ""; }
};

}  // namespace ui
