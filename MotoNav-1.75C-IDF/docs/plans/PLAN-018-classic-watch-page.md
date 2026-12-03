# PLAN-018：page7 拟真指针时钟页（ui::Page 机制）

| 项 | 内容 |
|---|---|
| 任务号 | T-016（A 级） |
| 日期 | 2026-12-03 |
| 状态 | 方案确认 → 实施中 |
| 依据 | 用户 12-03 15:00「下一个任务，使用目前这个 page 机制，增加一个时钟页面」，附参考图 |
| 前置 | T-013 骨架 / T-014 迁移批 1（样板）/ T-015 绘制测试页，均已验收通过 |

## 1. 目标

按参考图风格新增一个**独立的时钟页面**（page7）：黑底拟真腕表盘面，外圈分钟刻度 + 大号阿拉伯数字 + 银白锥形时分针 + 红色扫秒针 + 中心红点 + 3 点位星期日期窗口。全部绘制走 `ui::Page` + `ui::Painter`，不新增表盘样式（不改 `dialStyle`/NVS/主页十款表盘）。

**用户拍板（AskUserQuestion 12-03 15:00）**：
1. 槽位 → **page7 加入竖向循环**（0→3→4→5→6→7→0，不牺牲绘制测试页）；
2. 健康数据 → **不显示**参考图的「🔥328 / 🏃12 / ☾SLEEP」，只做纯时钟盘面（刻度、数字、指针、日期窗口）。

## 2. 参考图视觉拆解

| 元素 | 参考图 | 本实现 |
|---|---|---|
| 底色 | 纯黑盘面 | `p.clear(C_BLACK)` |
| 分钟刻度 | 外圈 60 格，5 分钟粗白线，其余细线，12 点双线 | 60 条：major 粗线 r182→205，minor 细线 r192→205；12 点补第二根双线 |
| 阿拉伯数字 | 1~12 白色大号，均布内圈 | GFX 内置 size5（30×40），中心半径 155，`textCentered` |
| 时针/分针 | 银白金属锥形，中心带尾部 | 抗锯齿锥形 `p.needle()`：时针长 105/base14/tip8，分针长 155/base10/tip5 |
| 秒针 | 红色细杆 + V 形箭头，扫秒 | 抗锯齿细线 `p.aaNeedle()` + 两笔箭头，长 165，尾部 -34 |
| 中心毂 | 白盘 + 红点 | `aaCircle(CX,CY,8,白)` + `aaCircle(CX,CY,4,红)` |
| 日期窗口 | 3 点内侧两个白底方框，黑字「五」「18」 | 白底 rect + cn24 黑字星期 + GFX size2 黑字日期，位置 CX+70~CX+130 |
| 健康数据 | 火焰328 / 步数12 / SLEEP | **按用户决定不实现** |

## 3. 技术契约

### 3.1 新页面 `src/ui/pages/ClassicWatchPage.h`
- `class ClassicWatchPage : public ui::Page`，全局实例 `classicWatchPage`，末尾定义。
- `draw(Painter &p, const DrawContext &ctx)`：
  1. `p.clear(C_BLACK)`（全清重绘铁律，禁止局部擦除）；
  2. 时间从 `ctx.now` 读：`homeClock.read(ctx.now, reading)`，未校时用 12:00:00 占位并显示 `--` 日期窗；
  3. **不从全局 `page` 取页号**——分页点走 `ctx.page/ctx.detail`；
  4. `preview=true` 时无副作用：不写全局、不发命令、不改 `needFlush`；
  5. 颜色全 `uint16_t` RGB565（白 `C_WHITE`、红 `C_RED`、灰 `0x9536`、暗灰 `0x2187`），无 24 位色。
- 星期算法：`HomeClock::Reading` 无 weekday 字段，本地用蔡勒公式从 `year/month/day` 算（0=周六 → 数组 `{"六","日","一","二","三","四","五"}`），中文用 `p.cnText(cn24,...)`。

### 3.2 `Painter.h` 扩展两个抗锯齿接口
参考图指针细长且有斜边，GFX 原生 `drawLine` 画不出锥形金属感。复用 `DialClassic::hand`/`aaNeedle` 已验证的逐像素覆盖率算法，**搬进 Painter 使其成为公开 API**（未来其他表盘 Page 化可复用）：

```cpp
void needle(float cx, float cy, float deg, float len, float baseW, float tipW, uint16_t c);
void aaNeedle(float x0, float y0, float x1, float y1, float w, uint16_t c);
```
- `deg` 语义：0=正上、顺时针（与 `DialCommon::point` 一致）；
- 内部用 `g_->getFramebuffer()` 直接混合，无 framebuffer 时降级走 `fillTriangle`/`thickLine`；
- 不依赖 `DialCommon`/全局 `CX/CY`，参数显式传入，降低包含顺序耦合。

### 3.3 导航扩展（与 T-015 同范式）
| 文件 | 改动 |
|---|---|
| `FixedPageLayout.h::move()` | 竖向环 0→3→4→5→6→7→0 双向闭合；`page==0` 上滑到 7，`page==6` 下滑到 7，`page==7` 下滑到 0/上滑到 6 |
| `FixedPageLayout.h::drawPageDots()` | 右侧纵点 5→6，`sel` 映射 0/3/4/5/6/7，间距 10px，居中偏移 `(i-2.5)*10` |
| `PageNavigation.h::renderPage()` | `p==4 || p==5 || p==6 || p==7` 合并走 `ui::uiPages.draw()`，`needFlush` 适配层置位 |
| `PageNavigation.h::slideCommit/slideCancel` | `page==4/5/6` 硬编码扩展到 7 |
| `HomePage.h::drawWaiting()` | `page==4/5/6` 排除扩展到 7 |
| `MotoNav.ino` | include `ClassicWatchPage.h`；`setup()` 注册 `ui::uiPages.add(7, &classicWatchPage)` |

`PageRegistry::MAX_PAGES=8`，page7 是末槽，不越界。

## 4. 为什么不改主页表盘
用户明确要「增加一个时钟**页面**」而非新增表盘样式。主页 10 款表盘由 `dialStyle` + NVS 管理，本页是独立 Page，不进 `switch(dialStyle)`，不动 `#DIAL` 协议，避免影响已验收的表盘体系。

## 5. 验收标准
1. `idf.py -p COM3 flash monitor` 编译通过；
2. 主页下滑依次到 G仪表 → 字体 → 测试1 → 测试2 → **时钟页** → 回主页，上滑反向也通；
3. 时钟页：黑底、60 刻度、1~12 数字、银白锥形时分针按当前时间指向、红秒针连续扫秒、中心红点、3 点位星期日期窗（如「五 18」）与实际日期一致；
4. 右侧 6 个分页点高亮正确；
5. 其他页面无回归。

## 6. 回滚方式
删除 `ClassicWatchPage.h`、撤销 `Painter.h` 两个新方法、`FixedPageLayout.h`/`PageNavigation.h`/`HomePage.h`/`MotoNav.ino` 的局部改动。不触及 NVS/协议/字体资源/主页表盘。

## 7. 实施与验收记录

### 变更文件表
| 文件 | 动作 | 说明 |
|---|---|---|
| `src/ui/pages/ClassicWatchPage.h` | 新增（117 行） | 第三个 `ui::Page` 子类：`draw()` 全清黑底 → 60 刻度 → 1~12 数字 → 日期窗 → 锥形时分针 → 红秒针 → 中心毂；`homeClock.read(ctx.now)` 取时间；蔡勒公式算星期；全局实例 `classicWatchPage` |
| `src/ui/Painter.h` | 新增 2 个方法 | `needle()` 抗锯齿锥形指针 + `aaNeedle()` 抗锯齿细线（移植自 `DialClassic::hand/aaNeedle` 已验证算法，无 framebuffer 时降级） |
| `FixedPageLayout.h` | 改导航 + 分页点 | 竖向环 6 页双向闭合；右侧纵点 5→6，`sel` 映射 0/3/4/5/6/7，居中偏移 `(i-2.5)*10` |
| `PageNavigation.h` | 改 4 处 + 新增 tick | `renderPage`/`slideCommit`/`slideCancel` 的 p==4 硬编码扩展到 7；新增 `classicWatchPageTick()`（~60fps 扫秒，走 `uiPages.draw`） |
| `HomePage.h` | 改 1 行 | `drawWaiting()` 排除扩展到 page7 |
| `MotoNav.ino` | 改 include + 注册 + 主循环 | include 新页头；`setup()` 注册 page7；主循环调 `classicWatchPageTick()` |

### 静态自检结论（全部通过）
- ✅ **扫秒驱动**：主循环原本只在 `controlWakeFrame` 唤醒帧重绘静态页，时钟页秒针不会动 → 按 `gInstrumentPageTick()` 范式新增 `classicWatchPageTick()`（16ms 节流、走注册表、置 `needFlush`）；
- ✅ **编译隐患修复**：`getFramebuffer()` 是 `Arduino_Canvas` 成员，Painter 持有的 `g_` 是基类 `Arduino_GFX*` 无此方法 → 两个新方法改用全局 `gfx->getFramebuffer()`（Painter 本就依赖全局 gfx）；
- ✅ **星期算法**：蔡勒公式对 5 个日期（含闰日 2024-02-29）与 Python `datetime.weekday()` 逐一比对一致；
- ✅ **RGB565**：新页无 24 位色常量，颜色全 `uint16_t`（`C_WHITE`/`C_RED`/`C_BLACK`/`0x9536`）；
- ✅ **全清重绘**：`draw()` 首行 `p.clear(C_BLACK)`，无局部擦除；
- ✅ **preview 无副作用**：页内不写 `needFlush`/`page`/`wxDetail`；时间仅从 `ctx.now` 读；
- ✅ **include 顺序**：`HomePage.h`(19) → ui 三件套(23-25) → `ClassicWatchPage.h`(29) → `PageNavigation.h`(34)，`homeClock`/`CY`/`cn24`/`blend565` 均在前序就位；
- ✅ **导航闭环**：0→3→4→5→6→7→0 双向闭合，6 个分页点映射正确；
- ✅ **硬编码同步**：`page==4/5/6` 四处全部扩展到 7，无遗漏（仅导航映射自身的 `page==4/5/6` 分支保留）；
- ✅ **槽位边界**：`PageRegistry::MAX_PAGES=8`，page7 为末槽不越界。

### 验收结论
（待用户烧录；验收项见 §5）
