#pragma once
// ui::PageRegistry —— 页面注册表（PLAN-015 骨架 T-013；PLAN-016 起逐页迁移）
// ============================================================================
// 定位：为替换 renderPage() 的 if-else 链、触摸分发的 page== 链提供统一抓手。
//
// 迁移进度：
//   T-014 批 1：page 4 字体展示页已挂载（setup() 中 uiPages.add(4, &fontGalleryPage)），
//              renderPage 的 p==4 分支已改走 uiPages.draw()；
//   待迁移：page 0/1/2/3 仍走旧函数，空槽由旧 if-else 分支承接。
//
// 用法（目标范式）：
//   uiPages.add(0, &homePage);  uiPages.add(3, &gPage);  ...
//   uiPages.draw(page, painter, ctx);      // 替代 renderPage 的 if-else
//   uiPages.tap(page, x, y, ctx);          // 替代 touchPoll 的 page== 分发
//   uiPages.tick(ctx);                     // 统一驱动各页 refresh
//
// 索引：按逻辑页号直接索引（0 首页 / 1 天气 / 2 音乐 / 3 G 仪表 / 4 字体展示）。
//       天气子页 detail 由 DrawContext.detail 传递，不另开槽。
// 空槽安全：get/draw/tap/tick 对 nullptr 静默跳过，迁移期可逐页接入。
//
// 依赖：Page.h。本头由 MotoNav.ino 在包含链末尾统一 include（单编译单元，仅一次）。
// ============================================================================
#include <string.h>
#include "Page.h"

namespace ui {

class PageRegistry {
 public:
  // 槽位上限：0..7（page 0/3/4/5/6/7 已注册，留 1/2 给左右页迁移）。
  static const int MAX_PAGES = 8;

  PageRegistry() { memset(slots_, 0, sizeof(slots_)); }

  // 注册页面：page 越界或重复注册（非空）时忽略，避免迁移期误操作覆盖。
  void add(int page, Page *p) {
    if (page < 0 || page >= MAX_PAGES || !p) return;
    slots_[page] = p;
  }

  Page *get(int page) const {
    if (page < 0 || page >= MAX_PAGES) return nullptr;
    return slots_[page];
  }

  // 绘制指定页。未注册时返回 false，调用方（迁移期）可回退到旧 renderPage。
  bool draw(int page, Painter &p, const DrawContext &ctx) {
    Page *pg = get(page);
    if (!pg) return false;
    pg->draw(p, ctx);
    return true;
  }

  bool tap(int page, int x, int y, const DrawContext &ctx) {
    Page *pg = get(page);
    if (!pg) return false;
    pg->tap(x, y, ctx);
    return true;
  }

  // 遍历所有已注册页的 tick（页面内自行判断 page/detail 是否活跃）。
  void tick(const DrawContext &ctx) {
    for (int i = 0; i < MAX_PAGES; ++i) if (slots_[i]) slots_[i]->tick(ctx);
  }

 private:
  Page *slots_[MAX_PAGES];
};

// 单编译单元内唯一实例：本头只被 MotoNav.ino 包含一次，直接定义即可。
// 各页面实例在 setup() 中通过 uiPages.add() 挂载（单编译单元内直接可见，无需 extern）。
PageRegistry uiPages;

}  // namespace ui
