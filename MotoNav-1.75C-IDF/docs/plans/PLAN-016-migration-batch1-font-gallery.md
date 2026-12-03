# PLAN-016 迁移批 1：字体展示页 Page 化样板

| | |
|---|---|
| **日期** | 2026-12-03 |
| **状态** | 已确认（用户 12-03「编译通过，先跑样板页把迁移批 1 做出来」指令；方案细节按 PLAN-015 §附 既定批次展开） |
| **级别** | A（架构迁移首例，确立后续批次的统一范式） |
| **台账** | T-014（前置 T-013 骨架已由用户确认编译通过） |
| **关联** | PLAN-015（骨架方案）、PLAN-014（字体展示页原始实现） |

---

## 1. 目标与背景

T-013 骨架已落盘并通过用户烧录（编译通过、画面零变化）。本批把**最简单的静态页（page 4 字体展示）**迁成 `ui::Page` 子类，作为批 2/3 的样板，验证四件事：

1. Page 子类 + Painter 门面能完整复刻原绘制结果（逐像素一致）；
2. `DrawContext` 能替代「临时改写全局 `page`」的预渲染手法；
3. 注册表 `uiPages` 能真正接管 `renderPage` 的页分发；
4. 单编译单元的 include 顺序能支撑上述改造而不破坏现有页面。

**本批明确不做**：不迁 G 仪表/音乐/首页/天气；不改 `FixedPageLayout` 导航逻辑；不改 touchPoll 触摸分发（字体页无 tap）；不改 `renderPage` 中其他页的分支。

## 2. 关键约束（本批最大风险）

### 2.1 include 顺序是硬约束
当前 `MotoNav.ino` 的链：
```
19  HomePage.h → 136 FontGallery.h → CnText.h（cnText/CnFont）
24  PageNavigation.h（renderPage 定义）
50  ui/Painter.h, 51 ui/Page.h, 52 ui/PageRegistry.h   ← 骨架在最后
```
`renderPage` 要用 `uiPages`/`ui::Painter`，骨架必须在它**之前**可见；而 `Painter.h` 的函数体依赖 `gfx`（DeviceContext）、`aaDisc/fillRingBand`（ProgressRings）、`cnText/CnFont`（CnText.h）——这些在 `HomePage.h`（第 19 行）之后全部就位。

**决策**：把三件套 include 从第 50-52 行**前移**到 `HomePage.h` 之后（第 20 行位置），紧随其后 include 新的 `src/ui/pages/FontGalleryPage.h`。不改变其他头之间的相对顺序。

### 2.2 单一实现，不留两份绘制代码
原 `FontGallery::draw()` 用 `gfx->` 直接画；新 Page 用 `ui::Painter` 画。若两份并存，后续改一处就会不一致。**决策**：绘制逻辑全部迁到新 Page 类，`FontGallery.h` 收敛为「资源 include + 颜色常量」的纯数据头，删除旧的 `draw()` / `enText()` / `drawFontGallery()` 兼容层。

### 2.3 静态页也要置 needFlush
原 `FontGallery::draw()` 末尾自己写 `needFlush = true`。Pain ter 化后由 `renderPage` 的适配层统一置位（Page 内不碰全局调度变量），保持与 `slidePrepare` 末尾强制 `needFlush = false` 的既有语义。

### 2.4 preview 禁副作用
`renderPage` 被调用的场景有三：主循环正常绘制、滑屏预渲染（`slidePrepare`）、滑回取消（`slideCancel`）。字体页是纯静态页，无副作用，但 `DrawContext.preview` 按 true 传入，确立「Page 内不写全局状态」的范式，供批 2/3 参照。

## 3. 设计方案

### 3.1 文件清单

| 文件 | 动作 | 说明 |
|---|---|---|
| `src/ui/pages/FontGalleryPage.h` | **新增** | `class FontGalleryPage : public ui::Page`；`draw()` 用 `ui::Painter` 复刻原字体页全部绘制；`name()` 返回 `"FontGallery"`；末尾定义全局实例 `fontGalleryPage` |
| `src/pages/FontGallery.h` | 改（收敛） | 保留 `cn_assets.h` / `CnText.h` include 与四个颜色常量；删除 `enText()` / `draw()` |
| `src/pages/HomePage.h` | 改（删除 2 行） | 删 `void drawFontGallery() { FontGallery::draw(); }` 兼容层；保留 `#include "FontGallery.h"`（CnText.h 的来源，顺序不能动） |
| `src/pages/PageNavigation.h` | 改（`renderPage` 一个分支） | `if (p == 4)` 分支改为构造 `DrawContext` + `ui::Painter`，调用 `uiPages.draw(4, painter, ctx)`，然后 `needFlush = true`；其余分支原样 |
| `src/core/FunctionDeclarations.h` | 改（删 1 行） | 删除 `void drawFontGallery();`（已无定义与调用） |
| `MotoNav.ino` | 改 include 顺序 + setup 注册 | 三件套从第 50-52 行前移到 HomePage.h 之后；新增 `src/ui/pages/FontGalleryPage.h` include；`setup()` 开头加 `uiPages.add(4, &fontGalleryPage);` |

### 3.2 新页面骨架（示意）

```cpp
// src/ui/pages/FontGalleryPage.h
#pragma once
// 依赖：MotoNav.ino 在 HomePage.h（提供 cn24/CnText.h/FixedPageLayout）之后 include 本文件
class FontGalleryPage : public ui::Page {
 public:
  void draw(ui::Painter &p, const ui::DrawContext &ctx) override {
    p.clear(C_BLACK);
    p.cnText(cn24, "字体展示", CX, 52, FontGallery::CLR_TITLE, 1, 1.00f);
    p.textCentered("FONT GALLERY", CX, 80, 2, FontGallery::CLR_TITLE);
    p.hline(100, 104, 266, FontGallery::CLR_LINE);
    // ...中文五档 / 英文六档，逐行对应原实现...
    FixedPageLayout::drawPageDots(ctx.page, ctx.detail, inNav);  // 从 ctx 取页号
  }
  const char *name() const override { return "FontGallery"; }
};
FontGalleryPage fontGalleryPage;   // 单编译单元唯一实例
```

**逐行映射表**（保证像素一致）：

| 原实现 | Painter 实现 |
|---|---|
| `gfx->fillScreen(C_BLACK)` | `p.clear(C_BLACK)` |
| `cnText(cn24, s, CX, y, c, 1, scale)` | `p.cnText(cn24, s, CX, y, c, 1, scale)` |
| `enText(s, cx, y, size, c)`（手写 strlen 居中） | `p.textCentered(s, cx, y, size, c)`（同算法：strlen×6×size/2） |
| `gfx->drawFastHLine(x, y, w, c)` | `p.hline(x, y, w, c)` |
| `gfx->setTextSize(1)` 复位 | **删除**（Painter::text 每次 `setTextSize(size)`，无残留） |
| `drawPageDots(page, wxDetail, inNav)` | `drawPageDots(ctx.page, ctx.detail, inNav)` |
| `needFlush = true` | 移到 `renderPage` 适配层 |

### 3.3 renderPage 适配层（迁移期范式）

```cpp
if (p == 4) {
  ui::Painter painter;
  ui::DrawContext ctx;
  ctx.page = p; ctx.detail = detail; ctx.preview = true; ctx.now = millis();
  uiPages.draw(p, painter, ctx);   // 未注册时静默跳过（注册表行为）
  needFlush = true;
}
else if (p == 3) drawGInstrument();   // 其余分支不动
```

**为什么不用回退旧路径**：旧实现已删，注册表在 `setup()` 早期注册，未注册只可能是代码缺陷——静默跳过比画出错页更容易在验收时被发现（整页空白）。

## 4. 风险与边界（强制自检）

- [ ] **include 顺序**：三件套必须在 `HomePage.h` 之后、`PageNavigation.h` 之前；`FontGalleryPage.h` 在三件套之后；其余头的相对顺序不变
- [ ] **RGB565**：新页颜色全用 `FontGallery::CLR_*`（uint16_t），无 24 位色
- [ ] **全清重绘**：`draw()` 首行 `p.clear()`；无局部擦除；`drawPageDots` 仍是叠加绘制
- [ ] **像素一致**：11 行文字 + 2 条分隔线与旧实现坐标/字号/颜色逐一对应
- [ ] **preview 无副作用**：Page 内不写 `needFlush`/`page`/`wxDetail` 等全局
- [ ] **通知链/NVS**：不碰 BLE 校时、开机、配对
- [ ] **临时代码**：无诊断残留
- [ ] **兼容层清理**：`drawFontGallery` 全局零引用（定义/声明/调用全删）

## 5. 验收标准

1. `idf.py -p COM3 flash monitor` **编译通过**；
2. 滑到 page 4（字体展示页），**画面与迁移前逐像素一致**（中文五档、英文六档、分隔线、右侧三纵点）；
3. **滑屏切换正常**：从主页/G 仪表滑入字体页、从字体页滑出，动画与落页无异常；
4. 其他页面（首页/G 仪表/音乐/天气/导航）行为无回归。

## 6. 回滚方式

本批改动集中在 1 个新文件 + 5 个文件的局部修改。回滚 = 删除 `FontGalleryPage.h`、恢复 `FontGallery.h` 的 draw 实现、`HomePage.h`/`FunctionDeclarations.h` 恢复兼容层、`PageNavigation.h` 恢复 `drawFontGallery()` 分支、`MotoNav.ino` 还原 include 顺序与 setup 注册。不触及 NVS/协议/字体资源。

## 7. 实施与验收记录

### 变更文件表
| 文件 | 动作 | 说明 |
|---|---|---|
| `src/ui/pages/FontGalleryPage.h` | 新增 | 第一个 `ui::Page` 子类：`draw()` 用 `ui::Painter` 复刻字体页全部绘制（中文五档 + 英文六档 + 2 条分隔线 + 分页点）；分页点从 `ctx.page/ctx.detail` 读取；`name()="FontGallery"`；末尾定义全局实例 `fontGalleryPage` |
| `src/pages/FontGallery.h` | 改（收敛） | 删 `enText()`/`draw()`，只保留 `cn_assets.h`/`CnText.h` include 与 4 个颜色常量 |
| `src/pages/HomePage.h` | 改（删 2 行） | 删 `drawFontGallery()` 兼容层，保留 `#include "FontGallery.h"`（CnText.h 来源） |
| `src/core/FunctionDeclarations.h` | 改（删 1 行） | 删 `void drawFontGallery();` |
| `src/pages/PageNavigation.h` | 改（一个分支） | `renderPage` 的 `p==4` 改走 `uiPages.draw()` + 适配层置 `needFlush`；其余分支原样 |
| `MotoNav.ino` | 改 include 顺序 + 1 行注册 | 三件套前移到 `HomePage.h` 之后、`PageNavigation.h` 之前；新增 `FontGalleryPage.h` include；`setup()` 首行注册页面 |
| `src/ui/PageRegistry.h` | 改注释 | 头部状态从"空注册表"同步为"批 1 已挂载字体页" |

### 静态自检结论（全部通过）
- ✅ **单一实现**：`drawFontGallery` / `FontGallery::draw` / `FontGallery::enText` 全局零引用（仅注释中说明"已删除"）；
- ✅ **include 顺序**：`HomePage.h`(19) → ui 三件套(23-25) → `FontGalleryPage.h`(26) → `PageNavigation.h`(31)；`gfx`(DeviceContext:7)、`aaDisc/fillRingBand`(ProgressRings:13)、`CnFont/cnText`(CnFontDefs/CnText 经 HomePage→FontGallery) 均在前序就位；
- ✅ **RGB565**：新页无 24 位色常量，颜色全走 `FontGallery::CLR_*`（uint16_t）；
- ✅ **全清重绘**：`draw()` 首行 `p.clear(C_BLACK)`，无局部擦除；
- ✅ **像素一致**：11 行文字坐标/字号/颜色/对齐与旧实现逐行对应；`textCentered` 与旧 `enText` 同为 `strlen×6×size/2` 居中算法；
- ✅ **preview 无副作用**：`draw()` 内不写 `needFlush`/`page`/`wxDetail`；`needFlush` 由 `renderPage` 适配层统一置位，`slidePrepare` 之后照旧强制清掉，滑屏语义不变；
- ✅ **字号复位删除安全**：`printCentered` 及所有直接 `gfx->print` 调用点（StatusWidgets/DialBigGreen/DialBigOrange/DialMinimal/DialPocket）均自带 `setTextSize`；
- ✅ **前置符号验证**：`C_BLACK`(DeviceContext:69)、`CX`(DeviceContext:83)、`inNav`(DeviceContext:120) 均在 include 点前定义；`Painter::cnText` 签名与 `::cnText` 精确匹配（align/scale/spacing 三参数透传）；
- ✅ **通知链/NVS/临时代码**：均未触碰。

### 验收结论
12-03 14:57 用户验收通过（"字体页 T-014 也一起验收了 不错 验收通过"）：编译通过、字体页画面正常、滑屏切换正常、其他页面无回归。四项验收标准全部满足。
