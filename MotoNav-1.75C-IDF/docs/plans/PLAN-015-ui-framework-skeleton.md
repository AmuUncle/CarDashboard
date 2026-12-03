# PLAN-015 UI 框架骨架：Painter 门面 + Page 基类 + 注册表

| | |
|---|---|
| **日期** | 2026-12-03 |
| **状态** | 已确认（用户 12-03「按你推荐的来，先建骨架再迁移」拍板三点） |
| **级别** | A（架构调整） |
| **台账** | T-013 |
| **关联** | DEV-WORKFLOW.md、PLAN-014（字体展示页）、PLAN-013（中文字体） |

---

## 1. 目标与背景

### 要解决什么
当前 UI 是「一堆函数直接往 framebuffer 画」的命令式结构，能跑但**加页/改页成本高、边界模糊**：

| 症状 | 事实（本轮实测统计） |
|---|---|
| 绘制调用散 | `printCentered` 约 100 处/19 文件、`aaDisc` 约 66 处/18 文件，大量代码直接 `gfx->fillRect/drawCircle` |
| 页面边界模糊 | `PageNavigation.h` 一个文件塞了 G 仪表 + 音乐 + 滑屏动画三套逻辑；页面状态散在 20+ 全局变量（`page/wxDetail/callOn/fxOn/musicDirty…`） |
| 生命周期散落 | 页面进入/退出散在 `MotoNav.ino:328-408` 的四重分支；触摸分发按 `page==` 硬编码 if-else |
| 命名冲突 | `BootAnimation.h:47` 已有 `class Painter`（开机动画私有、直接写 fb），新绘制接口必须隔离 |

### 目标（本轮边界）
**只建骨架，不改任何现有页面的绘制与调度行为。** 建立三个可长期演进的基础设施：
1. `ui::Painter` —— 统一绘制门面，把散落的 GFX/AA 原语收成一套 API；
2. `ui::Page` —— 页面基类，统一 `draw/tick/tap/wantsRedraw` 生命周期；
3. `ui::PageRegistry` —— 注册表，为将来替换 `renderPage` if-else 链提供抓手。

**明确不做**（留待后续迁移任务）：
- 不改 `MotoNav.ino` 的任何调度分支、`FixedPageLayout`、`renderPage`；
- 不把任何现有页面函数改成 Page 子类（老页面保持原样继续跑）；
- 不改 `BootAnimation::Painter`，改名由 namespace 隔离解决。

### 验收标准
1. 本地 `idf.py -p COM3 flash monitor` **编译通过**；
2. 烧录后**画面与改动前逐像素一致**（骨架是纯增量基础设施，未接入任何调用点）；
3. 静态自检清单全过（见 §5）。

---

## 2. 现状分析

### 2.1 编译模型（硬约束）
`app_main.cpp include MotoNav.ino`，全部实现头按依赖顺序包含，**单编译单元、仅编译一次**。头文件顺序敏感：
- `DeviceContext.h` 定义全局 `gfx`（`SwapCanvas*`）→ 所有绘制头必须在它之后；
- `FunctionDeclarations.h` 提供跨模块前向声明；
- `CnText.h` 依赖 `gfx`，且自带 `cnText/cnTextCentered`（`static inline`），只能在单编译单元链内使用；
- `ProgressRings.h` 定义 `blend565`（static inline）和 `aaDisc`。

### 2.2 现有绘制原语盘点
| 能力 | 现有实现 | 出处 |
|---|---|---|
| 文字（英） | `printCentered` / `gfx->print` + `setTextSize` | VectorDrawing.h:226 |
| 文字（中） | `cnText` / `cnTextCentered`（cn24 点阵，scale 缩放） | CnText.h:178 |
| 直线/矩形/圆角矩形 | `gfx->drawLine/fillRect/drawRoundRect/fillRoundRect` | Arduino_GFX.h |
| 圆/实心圆/椭圆 | `gfx->drawCircle/fillCircle/drawEllipse/fillEllipse` | Arduino_GFX.h |
| 三角形 | `gfx->drawTriangle/fillTriangle` | Arduino_GFX.h |
| 弧带 | `gfx->drawArc` / `fillRingBand` / `arcBand` | Arduino_GFX.h / ProgressRings.h / DialCommon.h |
| 抗锯齿圆 | `aaDisc` | ProgressRings.h:54 |
| 抗锯齿细线 | `aaNeedle`（表盘私有）/ `thickLine` | DialClassic.h / VectorDrawing.h |
| RGB565 位图 | `gfx->draw16bitRGBBitmap` | Arduino_GFX.h:374 |
| **缺** | 虚线、扇形填充、任意多边形填充、带遮罩的通用图片 | —— |

### 2.3 页面调度现状（迁移阶段的目标，本轮不动）
```
renderPage(p, detail):                     ← PageNavigation.h:144
  if p==4 drawFontGallery()
  else if p==3 drawGInstrument()
  else if p==2 drawMusic()
  ...
MotoNav.ino loop:
  pairOn → drawPairScreen / callOn → drawCallScreen / else renderPage(page,wxDetail)
  touchPoll() 按 page== 硬编码分发 tap
```
技术难点：`renderPage` 靠**临时改写全局 `page/wxDetail/sliding`** 预渲染目标页（供滑屏用），页面函数内部又读全局 `page`。Page 化后若 `Page::draw()` 仍读全局 `page`，滑屏预览会画错。骨架阶段先把 `DrawContext{page,detail,preview}` 参数位留出来，迁移时页面统一从 context 读页号。

---

## 3. 设计方案

### 3.1 结构
```
src/ui/
  Painter.h        ← 绘制门面（header-only，namespace ui）
  Page.h           ← 页面基类 + DrawContext（namespace ui）
  PageRegistry.h   ← 注册表（namespace ui，全局单例）
```
```
   ┌──────────── 现有页面函数（不动）────────────┐
   │ drawHomeClock / drawMusic / drawWeather ... │
   └──────────────────┬──────────────────────────┘
                      │ 旧路径继续跑
   ┌──────────────────▼──────────────────────────┐
   │ gfx / aaDisc / cnText（底层原语，保留）      │
   └──────────────────▲──────────────────────────┘
                      │ 新路径（仅新页面用）
   ┌──────────────────┴──────────────────────────┐
   │ ui::Painter  →  ui::Page  →  ui::PageRegistry│
   └─────────────────────────────────────────────┘
```

### 3.2 ui::Painter（门面，header-only）
- `namespace ui`，类名 `Painter` → 与 `BootAnimation::Painter` 隔离，调用需写 `ui::Painter`；
- 内部只持 `gfx` 指针（全局 `gfx`），**不拷贝、不分配**；
- 方法签名统一收 `uint16_t` RGB565 颜色（硬约束：禁止 24 位色）；
- API 清单：
  | 类别 | 方法 | 后端 |
  |---|---|---|
  | 画布 | `clear(c)` / `pixel(x,y,c)` | fillScreen / framebuffer 直写 |
  | 文字 | `text(s,x,y,size,c)` / `textCentered(s,cx,y,size,c)` | `gfx->print` / `printCentered` |
  | 中文 | `cnText(font,s,x,y,c,align,scale,spacing)` / `cnTextCentered` | `cnText.h`（透传 cn24） |
  | 线 | `line` / `dashedLine(x0,y0,x1,y1,dash,gap,c)` | drawLine / 自补虚线 |
  | 圆 | `circle` / `disc` / `aaDisc` / `ellipse` / `fillEllipse` | GFX + aaDisc |
  | 面 | `triangle` / `fillTriangle` / `pie(cx,cy,r,a0,a1,c)` / `polygon(pts,n,c)` / `roundRect` | GFX + 自补扇形/多边形 |
  | 图 | `image(x,y,bitmap,w,h)`（RGB565 位图） | draw16bitRGBBitmap |
- **选择性抗锯齿**（已确认决策）：圆/扇形走 `aaDisc`/覆盖率混合，直线/矩形/三角形用 GFX 原生，**不追求每个图元都 AA**——控制每帧开销、降低风险。

### 3.3 ui::Page（基类）
```cpp
struct DrawContext { int page; int detail; bool preview; uint32_t now; };
class Page {
public:
  virtual ~Page() {}
  virtual void draw(Painter& p, const DrawContext& ctx) = 0;  // 纯虚
  virtual void tick(const DrawContext&) {}                    // 可选：定时刷新
  virtual void tap(int x, int y, const DrawContext&) {}       // 可选：触摸
  virtual bool wantsRedraw() const { return true; }           // 可选：脏标记（默认每帧重画）
  virtual const char* name() const { return ""; }
};
```
- `draw` 纯虚，`tick/tap/wantsRedraw/name` 有默认实现（已确认决策：一次收全，避免二次改接口）；
- `DrawContext.preview = true` 表示滑屏预渲染——迁移时页面据此避免读全局 `page`，从 ctx 取页号；
- 每页一个 `.h` 文件 + 一个全局实例（迁移阶段建，本轮不建具体页）。

### 3.4 ui::PageRegistry（注册表）
```cpp
class PageRegistry {
  Page* slots[N];   // 按逻辑页 id 索引，N 预留 16
public:
  void add(int id, Page* p);
  Page* get(int id) const;
  void draw(int id, Painter& p, const DrawContext& ctx);
  void tick(const DrawContext& ctx);                 // 遍历 active 页
  void tap(int id, int x, int y, const DrawContext& ctx);
};
extern PageRegistry uiPages;   // 单编译单元内唯一实例
```
- 本轮只定义类与全局实例，**不注册任何页面**；
- 迁移阶段用它替代 `renderPage` 的 if-else 与触摸 `page==` 链。

### 3.5 命名冲突处理
`BootAnimation.h` 的 `class Painter` 保持原样（开机动画私有，改动=回归风险）。新接口放 `namespace ui`，调用处显式写 `ui::Painter`。两者互不可见、互不冲突。

---

## 4. 改动清单

| 文件 | 动作 | 说明 |
|---|---|---|
| `src/ui/Painter.h` | 新增 | 绘制门面，header-only，namespace ui |
| `src/ui/Page.h` | 新增 | Page 基类 + DrawContext |
| `src/ui/PageRegistry.h` | 新增 | 注册表 + `uiPages` 全局实例声明 |
| `src/core/FunctionDeclarations.h` | 不改（骨架无跨模块函数） | —— |
| `MotoNav.ino` | 仅在末尾追加 3 行 include | 让新头进入单编译单元参与语法检查；不改任何逻辑/调用点 |
| `TASKS.md` | 新增 T-013 | 状态流转 |
| 本文 | 新增 | 方案 + 实施记录 |

> 骨架阶段**零行为变更**：三个新头文件只定义类型和空注册表，没有任何函数被调用，`MotoNav.ino` 只多三行 include。

---

## 5. 风险与边界（强制自检）

- [x] **命名冲突**：`ui::Painter` vs `BootAnimation::Painter`，namespace 隔离，无全局符号冲突
- [x] **RGB565**：所有颜色形参 `uint16_t`，无 24 位色常量
- [x] **前向声明**：骨架无跨模块函数；`uiPages` 全局实例在单编译单元内定义一次
- [x] **全清重绘**：骨架不含任何 `fillRect` 擦除逻辑，不改现有绘制路径
- [x] **包含顺序**：三头放在 `DeviceContext.h`（提供 gfx）之后；`Painter.h` 用到 `cnText` 的部分仅在函数体内、由后续迁移调用点保证 `CnText.h` 已在链内——本轮骨架**不实例化**中文调用，避免顺序风险
- [x] **通知链契约**：不触碰开机/配对/校时链路
- [x] **临时代码**：无诊断代码
- [x] **NVS**：无新增键

---

## 6. 实施步骤（每步一个验证点）

1. **写方案文档 + 台账** → 本文落盘，T-013 建条目（本步）
2. **建 `ui/Painter.h`** → 静态检查：颜色类型、API 齐全、只依赖 gfx 与现有原语
3. **建 `ui/Page.h`** → 静态检查：DrawContext 含 preview、虚接口齐全
4. **建 `ui/PageRegistry.h`** → 静态检查：单例声明、不注册页面
5. **接入 include 链** → 静态检查：顺序在 DeviceContext 之后、无逻辑改动
6. **用户烧录验收** → 编译通过 + 画面零变化

## 7. 回滚方式
骨架阶段是纯增量文件，回滚=删除 `src/ui/` 目录 + 撤掉 `MotoNav.ino` 三行 include + 台账标记取消。不触及 NVS/协议/现有页面，零兼容性风险。

## 8. 实施与验收记录

### 变更文件表
| 文件 | 动作 | 行数 | 说明 |
|---|---|---|---|
| `src/ui/Painter.h` | 新增 | 199 | `ui::Painter` 门面：clear/pixel、text/textCentered/cnText/cnTextCentered、line/dashedLine、circle/disc/aaCircle/ellipse/fillEllipse/ringBand、triangle/fillTriangle、rect/fillRect/roundRect/fillRoundRect、pie/pieCaps、polygon、image/bitmap1；选择性 AA（圆/扇形走 aaDisc 与 fillRingBand） |
| `src/ui/Page.h` | 新增 | 50 | `DrawContext{page,detail,preview,now}` + `ui::Page` 基类（draw 纯虚，tick/tap/wantsRedraw/name 默认实现） |
| `src/ui/PageRegistry.h` | 新增 | 69 | `ui::PageRegistry`（MAX_PAGES=8，add/get/draw/tap/tick，空槽静默跳过）+ 全局实例 `uiPages` |
| `MotoNav.ino` | 改 4 行 | — | 包含链末尾追加 3 个 include + 3 行说明注释；无逻辑改动 |
| `TASKS.md` | 改 2 行 | — | 新增 T-013 条目，状态 方案确认 → 待验收 |

### 静态自检结论（全部通过）
- ✅ **零行为变更**：全局搜索 `ui::Painter/uiPages/ui::Page/DrawContext`，除注释外无任何调用点；注册表为空、未 add 任何页面；
- ✅ **RGB565**：骨架内无 24 位色常量，所有颜色形参 `uint16_t`；
- ✅ **命名冲突**：`ui::Painter` 与 `BootAnimation::Painter` namespace 隔离，各自独立；
- ✅ **包含顺序**：三头放在 `MotoNav.ino` 包含链末尾（51-53 行），此时 `gfx`（DeviceContext）、`aaDisc/fillRingBand`（ProgressRings）、`cnText`（经 FontGallery→CnText.h）、`Arduino_GFX` 全部已定义；
- ✅ **符号可见**：`drawEllipse/fillEllipse/drawRoundRect/drawBitmap(6参)/draw16bitRGBBitmap(5参)` 均在 Arduino_GFX.h 确认存在；`image()` 的 const_cast 与项目 BrandMark 既有做法一致；
- ✅ **自包含**：`pRound()` 局部实现不依赖全局 `rnd()`；Painter/PageRegistry 各带 `<string.h>`，降低包含顺序耦合；
- ✅ **全清重绘**：`rect/fillRect` 仅为门面 API 定义（供迁移使用），骨架自身无任何擦除调用；
- ✅ **无诊断残留**：`DialWhiteTest/WHITE TEST` 全局零残留；
- ✅ **通知链/NVS/临时代码**：均未触碰。

### 验收结论
（待用户烧录；验收项：① 编译通过 ② 画面与改动前逐像素一致）

---

## 附：迁移阶段预告（本轮不做，供后续任务拆分参考）
1. 迁移批 1：字体展示页（静态页，最简单）→ Page 子类样板
2. 迁移批 2：G 仪表页 + 音乐页（带 tick/tap）
3. 迁移批 3：首页 + 天气页（复杂状态）
4. 收尾：`renderPage` if-else → `uiPages.draw()`，触摸分发 → `uiPages.tap()`，删除兼容层
