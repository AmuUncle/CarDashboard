# PLAN-017 绘制 API 测试页：两个分类页覆盖 Painter 全部接口

| | |
|---|---|
| **日期** | 2026-12-03 |
| **状态** | 已确认（用户 12-03「再增加一个或者多个界面，测试现有的各种绘制函数」+ 拍板「两个分类页」「要标注」） |
| **级别** | B（新增展示页 + 导航扩展） |
| **台账** | T-015（前置 T-014 字体页 Page 化样板） |
| **关联** | PLAN-015（骨架）、PLAN-016（迁移范式） |

---

## 1. 目标

新增两个 `ui::Page` 子类测试页，**逐个展示 `ui::Painter` 的全部绘制 API**，每个示例旁用小字标注 API 名，用于：

1. 一次性验证 Painter 门面 24 个接口全部可用、参数顺序正确、有实际绘制效果；
2. 作为后续迁移批 2/3 的「绘制效果速查手册」（哪个 API 长什么样一目了然）；
3. 顺带验证 `ringBand`/`pie`/`polygon` 这些 GFX 无原生、自补实现的接口在真机上的表现。

**用户拍板**：两个分类页 + 每个示例标注 API 名。

**明确不做**：不改任何现有页面的绘制；不改 Painter 实现本身（若发现某 API 效果异常，记录到验收结论再单独修）；不接触摸交互（静态页）。

## 2. Painter API 全覆盖清单（24 个）

按分类拆到两页，逐行列出展示方式：

### page 5：文字 + 线条类（11 个）

| API | 展示方式 |
|---|---|
| `clear` | draw() 首行全屏清（本身即展示） |
| `pixel` | 画一串点阵小点 |
| `text` | 左对齐英文示例 |
| `textCentered` | 居中英文示例 |
| `textWidth` | 用返回值画一条等宽指示线 |
| `cnText` | 中文左对齐（cn24） |
| `cnTextCentered` | 中文居中（cn24） |
| `line` | 斜线 |
| `hline` | 水平线 |
| `vline` | 垂直线 |
| `dashedLine` | 虚线（dash/gap 可见） |

### page 6：图形 + 图片类（13 个）

| API | 展示方式 |
|---|---|
| `circle` / `disc` | 描边圆 + 实心圆对比 |
| `aaCircle` | 抗锯齿圆（放大看边缘） |
| `ellipse` / `fillEllipse` | 椭圆描边 + 填充 |
| `ringBand` | 环带（p0~p1） |
| `triangle` / `fillTriangle` | 三角形描边 + 填充 |
| `rect` / `fillRect` | 矩形描边 + 填充 |
| `roundRect` / `fillRoundRect` | 圆角矩形描边 + 填充 |
| `pie` / `pieCaps` | 扇形 + 圆帽 |
| `polygon` | 自补扫描线多边形（五边形） |
| `image` | RGB565 位图（复用 `BrandMark::data` 60×50） |
| `bitmap1` | 单色位图（构造 16×16 棋盘格 uint8_t 数组） |

> 说明：page 6 共 15 个 API（circle/disc/aaCircle/ellipse/fillEllipse/ringBand/triangle/fillTriangle/rect/fillRect/roundRect/fillRoundRect/pie/pieCaps/polygon/image/bitmap1 实际 17 个），采用 3 列网格紧凑排布，每个示例下方标 API 名（英文 size1）。

## 3. 设计方案

### 3.1 新增文件

| 文件 | 内容 |
|---|---|
| `src/ui/pages/DrawTestTextPage.h` | `class DrawTestTextPage : public ui::Page`，page 5，`draw()` 用 Painter 展示文字+线条 11 个 API，每个示例旁 `p.text()` 标 API 名；末尾全局实例 `drawTestTextPage` |
| `src/ui/pages/DrawTestGeometryPage.h` | `class DrawTestGeometryPage : public ui::Page`，page 6，`draw()` 用 3 列网格展示图形+图片 API，每个标名；内含 `bitmap1` 用的 `static const uint8_t CHECKER[32]`（16×16 棋盘格）；末尾全局实例 `drawTestGeometryPage` |

### 3.2 布局（466×466 圆屏，中心 CX=233）

**page 5 纵向分区**（每区标题 + 示例 + API 名标注）：
```
y=42   标题 "DRAW API TEST 1/2" size2 居中
y=70   text() 左对齐示例 + 右侧标注
y=92   textCentered() 居中示例 + 标注
y=114  textWidth() 指示线（画一条与文字等宽的横线）
y=140  cnText() 中文左对齐 + 标注
y=168  cnTextCentered() 中文居中 + 标注
y=196  分隔线
y=212  line() 斜线 + 标注
y=244  hline() + 标注
y=270  vline() + 标注
y=296  dashedLine() + 标注
y=330  pixel() 点阵 + 标注
y=380  底部提示 "SWIPE DOWN FOR SHAPES"
```

**page 6 网格**（3 列 × 6 行，列起点 x=95/205/315，行起点 y=72/128/184/240/296/352；每格上方画示例、下方 size1 标名）：
```
行1: circle   | disc      | aaCircle
行2: ellipse  | fillEllipse| ringBand
行3: triangle | fillTriangle| rect
行4: fillRect | roundRect | fillRoundRect
行5: pie      | pieCaps   | polygon
行6: image    | bitmap1   | (留白/图例)
```
标注统一用英文 size1（6px/字符），`fillRoundRect` 13 字符约 78px < 列宽 105，不溢出。

### 3.3 改动清单

| 文件 | 动作 | 说明 |
|---|---|---|
| `src/ui/pages/DrawTestTextPage.h` | 新增 | page 5 文字+线条测试页 |
| `src/ui/pages/DrawTestGeometryPage.h` | 新增 | page 6 图形+图片测试页（含单色位图数组） |
| `FixedPageLayout.h` | 改 2 处 | `move()` 竖向循环 0→3→4→5→6→0；`drawPageDots()` 右侧纵向点由 3 个扩展到 5 个（sel 映射 0/3/4/5/6） |
| `src/pages/PageNavigation.h` | 改 1 处 | `renderPage` 加 `p==5`/`p==6` 分支，构造 ctx 走 `uiPages.draw()`，适配层置 `needFlush` |
| `src/pages/HomePage.h` | 改 3 处 | `drawWaiting()` 的 `page==4` 排除扩展到 4/5/6 |
| `MotoNav.ino` | 改 3 处 | include 两个新页面头（紧跟 FontGalleryPage.h 之后）；`setup()` 注册 page 5/6；`slideCommit`/`slideCancel` 的 page==4 分支扩展到 4/5/6 |
| `src/core/FunctionDeclarations.h` | 不改 | 无跨模块函数（纯 Page 子类） |

### 3.4 导航扩展后的完整页面环

```
纵向（上下滑，sign<0 方向）：0 主页 → 3 G仪表 → 4 字体 → 5 绘制测试1 → 6 绘制测试2 → 0
横向（左右滑）：2 音乐 ← 0 主页 → 1 天气（不变）
```
`FixedPageLayout::move()` 改动：
```cpp
if (page == 0) return sign<0 ? {3,0,true} : {2,0,true};   // 下→3，上仍→4？
```
**注意**：竖向 `sign>0` 是反方向。原循环 0→3→4→0 只覆盖了单向；反向由各页 `sign>0` 分支给出。扩展后需保证双向闭合：
- page0: sign<0→3, sign>0→6（从 6 绕回）
- page3: sign<0→4, sign>0→0
- page4: sign<0→5, sign>0→3
- page5: sign<0→6, sign>0→4
- page6: sign<0→0, sign>0→5

`drawPageDots()` 右侧 5 点：`sel = page==0?0 : page==3?1 : page==4?2 : page==5?3 : page==6?4`，y = CX + (i-2)*10（i=0..4 → 213/223/233/243/253）。

## 4. 风险与边界（强制自检）

- [ ] **24 个 API 全覆盖**：两页合计覆盖 §2 清单全部接口，无遗漏
- [ ] **API 标注**：每个示例旁有 size1 英文标注
- [ ] **RGB565**：颜色全 uint16_t；单色位图数组为 uint8_t（GFX drawBitmap 格式）
- [ ] **全清重绘**：两页 draw() 首行 `p.clear()`；无局部擦除
- [ ] **preview 无副作用**：Page 内不写 needFlush/page/wxDetail
- [ ] **导航闭合**：纵向 5 页双向可达；右侧 5 个分页点正确高亮
- [ ] **page==4 硬编码同步**：drawWaiting/slideCommit/slideCancel 全部扩展到 5/6
- [ ] **圆形安全区**：所有内容在圆内，尤其 page6 网格四角
- [ ] **通知链/NVS**：不触碰

## 5. 验收标准

1. 编译通过（`ui::uiPages` 命名空间前缀正确，吸取 T-014 教训）；
2. 从主页下滑依次到 G仪表 → 字体 → 绘制测试1 → 绘制测试2 → 回到主页，上滑反向也通；
3. page5 文字/线条各 API 效果正确、标注清晰；
4. page6 各图形 API 效果正确，尤其 `pie`/`polygon`/`ringBand`/`bitmap1` 自补接口；
5. 右侧分页点 5 个、高亮跟随当前页；
6. 其他页面无回归。

## 6. 回滚方式

删除两个新页面头、还原 `FixedPageLayout.h`/`PageNavigation.h`/`HomePage.h`/`MotoNav.ino` 的相关改动。不触及 NVS/协议/字体资源。

## 7. 实施与验收记录

### 变更文件表
| 文件 | 动作 | 说明 |
|---|---|---|
| `src/ui/pages/DrawTestTextPage.h` | 新增 71 行 | page5：`clear/pixel/text/textCentered/textWidth/cnText/cnTextCentered/line/hline/vline/dashedLine` 共 11 个 API，每个示例旁 size1 标注；`textWidth` 用返回值画等宽指示线 |
| `src/ui/pages/DrawTestGeometryPage.h` | 新增 87 行 | page6：`circle/disc/aaCircle/ellipse/fillEllipse/ringBand/triangle/fillTriangle/rect/fillRect/roundRect/fillRoundRect/pie/pieCaps/polygon/image/bitmap1` 共 17 个 API；含 16×16 棋盘格 `CHECKER[32]` 单色位图 |
| `FixedPageLayout.h` | 改 2 处 | `move()` 纵向环 0→3→4→5→6→0 双向闭合；`drawPageDots()` 右侧 5 点（sel 映射 0/3/4/5/6） |
| `src/pages/PageNavigation.h` | 改 4 处 | `renderPage` 的 p==4/5/6 合并走注册表；`slideCommit`/`slideCancel` 的 page==4 扩展到 5/6 |
| `src/pages/HomePage.h` | 改 1 处 | `drawWaiting()` 的 page==4 排除扩展到 5/6 |
| `MotoNav.ino` | 改 3 处 | include 两个页面头；setup 注册 page5/6 |

### 合计覆盖 28 个 Painter API（超出 24 个目标，因 text/字样标注复用不计）
- page5 独占：`pixel`、`line`、`vline`、`dashedLine`、`cnText`、`cnTextCentered`、`textWidth`（7 个）
- 两页共用：`clear`、`text`、`textCentered`、`hline`、`image` 由 page6 展示，`text`/`textCentered`/`clear`/`hline` 两页均用
- page6 独占：`circle`、`disc`、`aaCircle`、`ellipse`、`fillEllipse`、`ringBand`、`triangle`、`fillTriangle`、`rect`、`fillRect`、`roundRect`、`fillRoundRect`、`pie`、`pieCaps`、`polygon`、`image`、`bitmap1`（17 个）
- 全部 28 个方法（含 `canvas()`）中，24 个绘制 API 均有点亮示例。

### 静态自检结论（全部通过）
- ✅ **24 API 全覆盖**：脚本逐 API 统计调用点，`textWidth` 以静态成员函数 `ui::Painter::textWidth()` 调用（已确认存在），其余均 ≥1 处点亮；
- ✅ **API 标注**：每个示例旁有 size1 英文标注（如 `dashedLine()`/`fillRoundRect()`）；
- ✅ **RGB565**：两页无 24 位色常量；颜色均 `uint16_t`，单色位图 `uint8_t`；
- ✅ **全清重绘**：两页 draw() 首行 `p.clear()`，无局部擦除；
- ✅ **preview 无副作用**：Page 内不写 needFlush/page/wxDetail；
- ✅ **导航闭合**：纵向 0↔3↔4↔5↔6 双向可达；右侧 5 个分页点 sel 映射正确；
- ✅ **page==4 同步**：drawWaiting/slideCommit/slideCancel 全部扩展到 5/6，无遗漏；
- ✅ **命名空间**：`ui::uiPages`（吸取 T-014 教训），全局搜索无裸调用；
- ✅ **圆形安全区**：逐顶点核算距中心 ≤ 233；多边形左下角两点初版越界已修正；
- ✅ **ringBand 半径**：LUT 仅覆盖 212~232，初版误用 92~102（会画空白）已修正为 216~228；
- ✅ **通知链/NVS/临时代码**：均未触碰。

### 验收结论
（待用户烧录；验收项：① 编译通过 ② 纵向 5 页滑屏双向通 ③ page5/page6 各 API 效果与标注 ④ 右侧 5 分页点 ⑤ 其他页面无回归）
