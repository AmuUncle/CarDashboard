# PLAN-014 — 移除表盘设置页 + 新增字体展示页

- 任务编号：T-012（B级）
- 日期：2026-12-03
- 状态：方案待确认
- 前置：T-011 中文点阵字体工具链（cn24，`cnText()` 已可用）

## 一、需求

1. **去掉表盘设置页**（用户："这个不需要"）——page 4 的十款缩略图列表页整体移除。
2. **新增字体展示页**——展示项目支持的各种文字：中文（新工具链）、英文（GFX 内置字体）、以及各自支持的字号大小，一站式看得见。

## 二、现状（挂载点全清单）

page 4 = 表盘设置页，参与竖向循环 `0(主页) → 3(G仪表) → 4(设置) → 0`，右侧三个纵向分页点对应这三页。

| 文件 | 挂载点 | 处理 |
|---|---|---|
| `src/pages/dials/DialSettings.h` | 整文件（十款缩略图列表） | **删除**（或保留文件不引用——建议删除，避免死代码） |
| `HomePage.h:136` | `#include "dials/DialSettings.h"` | 换成 `#include "FontGallery.h"` |
| `HomePage.h:146/152` | `if (page==4) DialSettings::draw()` / `drawDialSettings()` | 换成 `FontGallery::draw()` |
| `HomePage.h:153` | `dialSettingsTap()` | 删除（新页无交互） |
| `PageNavigation.h:149` | `renderPage`: `if (p==4) drawDialSettings()` | 换成新页 |
| `PageNavigation.h:259/279` | `slideCommit/slideCancel` 里 page==4 分支 | 保留（语义改字体页，仍是非导航静态页） |
| `IncomingCall.h:82` | 点按 `page==4 → dialSettingsTap()` | 删除该分支 |
| `FixedPageLayout.h:16-19` | 竖向循环 0→3→4→0 | **不改**（复用槽位，只改语义） |
| `FixedPageLayout.h:41-44` | 右侧三个纵点 sel 计算 | **不改**（page 4 仍高亮第三点） |
| `FunctionDeclarations.h:81-82` | `drawDialSettings` / `dialSettingsTap` 声明 | 删除 |
| `DeviceContext.h:41` | `dialSettingsDirty` | 删除（仅设置页用） |

**保留**：`dialStyleSet()` / `dialCycle()` / `dialStyleSave()` / BLE `#DIAL` —— 表盘切换能力不丢，只是入口变为主页点按循环 + App 命令。

## 三、字体展示页设计（复用 page 4 槽位）

新建 `src/pages/FontGallery.h`，namespace 内 `draw()`，静态展示（无交互、无定时器）。

### 3.1 两套字体能力

| 字体 | API | 支持字号 | 展示内容 |
|---|---|---|---|
| 中文点阵（T-011） | `cnText(cn24, s, x, y, color, align, scale)` | scale 0.5/0.75/1.0/1.25/1.5 → 12/18/24/30/36px | 中文词句，每档一行 |
| GFX 内置 5×7 位图 | `printCentered(s, cx, y, size, color)` | size 1/2/3/5/6/7（字符 6s×8s） | 英文 + 数字，每档一行 |

### 3.2 布局（466×466 圆屏，安全区 x/y ≈ 40~426）

```
y=52   标题：cnText 中文「字体展示」scale 1.0（24px）+ 英文 "FONT GALLERY" size 2
y=90   ── 中文区（cn24 全量字库）──
y=104  中文 scale 0.5  →  12px：「中文点阵字体 · 0123」
y=130  中文 scale 0.75 →  18px：「 HarmonyOS 中文」
y=162  中文 scale 1.0  →  24px：「表盘样式 · 速度」
y=202  中文 scale 1.25 →  30px：「中英文混排 ABC」
y=248  中文 scale 1.5  →  36px：「字体展示」
y=300  ── 英文区（GFX 内置）──
y=316  size 1  →  "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
y=334  size 2  →  "abcdefghijklmnopqrstuvwxyz"
y=358  size 3  →  "0123456789 : +-*/%"
y=390  size 5  →  "SPEED 88 km/h"
y=430  底部：分页点（右侧纵点）
```

注：字号 6/7（48/56px）单行占高太大，与 12~36px 中文区混排会溢出；改为在中文区两侧用大号数字点缀（如 speed `88` size 6），或不展示——实施时按实际渲染微调，目标是**全部字号都出现且不重叠**。

### 3.3 绘制约束

- 每帧全清重绘（`fillScreen`），无局部擦除（历史黑块铁律）。
- 中文混排走 `cnText`（UTF-8 解析，缺字静默跳过）；英文走 `printCentered`（`String` 重载——静态页面非每帧高频，可接受；若追求零堆分配可用 `gfx->print(const char*)` 自算居中）。
- 颜色 RGB565；标题青色 `C_CYAN`、中文白、英文灰阶区分层级。
- 复用 `drawPageDots()` 画右侧纵点，保持三页导航视觉一致。

## 四、改动清单

| 文件 | 变更 |
|---|---|
| `src/pages/FontGallery.h` | **新增**：字体展示页（中英双语 + 各字号） |
| `src/pages/dials/DialSettings.h` | **删除** |
| `HomePage.h` | include 换 FontGallery；`drawDialSettings/dialSettingsTap` 换 `FontGallery::draw` |
| `PageNavigation.h` | `renderPage` page4 分支换 FontGallery::draw |
| `IncomingCall.h` | 删 `page==4 → dialSettingsTap()` 分支 |
| `FunctionDeclarations.h` | 删两处声明 |
| `DeviceContext.h` | 删 `dialSettingsDirty` |
| `FixedPageLayout.h` | **不改**（槽位复用） |
| iOS | 无改动（表盘切换靠 `#DIAL`，协议不变） |

## 五、验收步骤

1. 烧录 → 主页上滑（或下滑）进入第 4 页 → 显示字体展示页，标题「字体展示 / FONT GALLERY」。
2. 中文区：12/18/24/30/36px 五档清晰、抗锯齿平滑，无重叠/裁切。
3. 英文区：size 1/2/3/5(/6/7) 各档可见，字号递进明显。
4. 右侧三个纵向分页点仍正常，第三点高亮表示当前在字体页；能滑回主页/G仪表。
5. 表盘切换仍可用：主页点按循环切表盘、App `#DIAL,n` 生效；设置页不再出现。

## 六、边界与风险

- 圆屏边缘裁切：36px 中文 + 底部字号行需实测，布局参数集中在 `FontGallery.h` 顶部常量，方便微调。
- `size 13`（78×104px）不纳入展示——单字符就占屏高 1/4，无展示价值；如需可加一个"巨型数字"专页。
- 删除 `DialSettings.h` 后，若要恢复设置页，需从 git 历史取回——删除是有意简化，非临时。

---

## 七、实施记录（12-03 13:50，待验收）

### 7.1 实际改动清单

| 文件 | 变更 |
|---|---|
| `src/pages/FontGallery.h` | **新增** 61 行：标题（cn24 24px 中文 + GFX size2 英文）、中文五档 12/18/24/30/36px、英文六档 size 1/2/3/5/6/7、两条分隔线、右侧分页点；`enText()` 自己算居中走 `gfx->print(const char*)`，零堆分配 |
| `src/pages/dials/DialSettings.h` | **删除**（十款缩略图列表页整体移除） |
| `src/pages/HomePage.h` | include 换 `FontGallery.h`；删 `drawDialSettings`/`dialSettingsTap` 定义；新增 `drawFontGallery()` 入口；`dialStyleSet` 删「page==4 时重绘设置页」分支（新页无选中态，无需重绘）；`drawWaiting` 早退注释改字体页 |
| `src/pages/PageNavigation.h` | `renderPage` page4 分支换 `drawFontGallery()`；`slideCommit` 删 `dialSettingsDirty=false` |
| `src/pages/IncomingCall.h` | 删 `page==4 → dialSettingsTap()` 点按分支 |
| `src/core/FunctionDeclarations.h` | 删 `drawDialSettings`/`dialSettingsTap` 声明，加 `drawFontGallery()` |
| `src/core/DeviceContext.h` | 删 `dialSettingsDirty`（只写不读的死变量） |
| `FixedPageLayout.h` | 逻辑零改动，仅 3 处注释「表盘设置页」→「字体展示页」 |
| `src/pages/dials/DialMinimal.h` | 3 处注释清理（不再引用已删的 `DialSettings::drawMini`） |

### 7.2 版式决策（实施中确认）

圆屏竖排空间不足以让英文六档全塞单列（六档字高合计 192px + 中文区 120px + 标题 40px > 可用 350px），故英文区**分两列**：
- 左列 x=150：size 1「ABC 123」/ size 2「abcdefgh」/ size 3「SPEED」
- 右列 x=300：size 5/6/7 统一示例「88」（控制宽度，底部 size7 42×56 落在 y=376~432，仍在圆屏安全区内）

中文五档行顶 y=112/134/162/196/234，均水平居中；36px 档底边 270，不与分隔线 278 重叠。

### 7.3 两处工程修正

1. **避免隐式 include 顺序依赖**：初稿在 `PageNavigation.h` 直接调 `FontGallery::draw()`，虽然 MotoNav.ino 里 HomePage.h(19) 先于 PageNavigation.h(24) 能编译，但属于脆弱依赖。改回项目惯例——`FunctionDeclarations.h` 声明 `drawFontGallery()`，HomePage.h 实现，PageNavigation.h 只调普通函数。
2. **删掉无意义的重绘分支**：`dialStyleSet` 原有 `if(page==4) 重绘设置页` 是为更新选中高亮；新页无选中态，切表盘不该触发字体页重绘，直接删。

### 7.4 静态自检

- 全项目 `DialSettings`/`dialSettings*` 引用：**零残留**（含文件删除）✓
- RGB565：新颜色 `CLR_TITLE/CLR_CN/CLR_EN/CLR_LINE` 全项目无重名 ✓
- 无堆分配：`enText` 走 `gfx->print(const char*)`，cnText 无 String ✓
- 每帧全清：`fillScreen` + 两条 `drawFastHLine`，无局部擦除 ✓
- 前向声明：`drawFontGallery` 已进 FunctionDeclarations.h ✓
- 回归：主页点按 `dialCycle()` 与 BLE `#DIAL`（`CommandReceiver.h:119` 用 `DIAL_COUNT` 校验 0~9）均保留 ✓
- 页面循环与分页点：FixedPageLayout 逻辑零改动 ✓

### 7.5 验收步骤

1. 烧录 → 竖向滑动到第 4 页 → 显示「字体展示 / FONT GALLERY」。
2. 中文五档 12/18/24/30/36px 清晰、平滑、不重叠不裁切。
3. 英文六档 size 1/2/3/5/6/7 全部可见（左三小右三大），字号递进明显。
4. 右侧三纵点第三点高亮，能滑回主页/G 仪表；表盘设置页不再出现。
5. 回归：主页点按循环切表盘、App `#DIAL,0~9` 生效。

---

## 八、验收结论（12-03 14:05）

用户烧录验证：**文字展示没问题**，T-012 关闭。

覆盖范围：字体展示页（page4）中英双语各字号渲染正常、右侧分页点与竖向循环正常、表盘设置页已移除、主页点按与 `#DIAL` 切表盘回归正常。

MEMORY.md 已在实施阶段同步更新（表盘 10 款清单 + 页面系统现状 + 「设置页已删除，切表盘靠主页点按 + #DIAL」契约），无需再改。
