# PLAN-038 巡航超速红环换成发光素材图

| | |
|---|---|
| **日期** | 2026-12-07 |
| **状态** | 方案确认（用户选 A）→ 已实施（待用户烧录验收） |
| **级别** | B（固件新增预合成资源 + 改生成脚本 + 改绘制选图；不改协议/状态机） |
| **台账** | T-041 |

## 1. 目标

把巡航仪表超速时 `fillRingBand(0, 1, 228, 233, C_RED)` 画的纯色红环，换成用户提供的 `res/red_edge_glow_466_v2.png`（边缘红色发光环），提升视觉效果。`CRUISE_DEMO=1` 时 95km/h 档同样能看到新效果。

## 2. 素材分析（已实测）

| 项目 | 结果 |
|---|---|
| 尺寸 / 格式 | 466×466 RGBA PNG，正好铺满圆屏 |
| 透明分布 | alpha==0 共 149088 像素（中心全透明）；alpha 1~254 共 67104；alpha==255 共 964（环最亮处） |
| 颜色 | 非透明像素 RGB 均值 (202, 16, 16)，深红 |
| 位置 | 环带在屏幕边缘（半径约 200~233），中心完全不遮挡数据 |
| 结论 | 是整屏 alpha 叠加层，需要按 alpha 混合到背景图上，不能当普通 RGB 位图直接盖 |

## 3. 方案选择

| 方案 | 做法 | Flash 代价 | 运行时开销 | 换图流程 |
|---|---|---|---|---|
| **A 预合成两张背景（推荐）** | 脚本一次生成「正常背景」+「超速背景」（红环预先混合进背景），固件按 `over` 选一张贴图 | +424.1 KiB | **零**（和现在一样只贴一次图） | 不变，脚本自动出两张 |
| B 运行时 alpha 混合 | 只存红环的 alpha 掩码 + 固定色，超速时逐像素混合到 framebuffer | +约 66 KiB | 每帧多遍历约 6.8 万像素混合（数毫秒） | 不变 |

**选 A**：app0 有 31.875 MiB、当前镜像约 3.6 MiB，424 KiB 完全不是问题；零运行时开销对 60fps 全清重绘更友好；用户以后换背景图时脚本一次出两张，无感。

## 4. 设计

### 4.1 生成脚本 `tools/cruise_bg.py`

- 新增可选第二参数：红环素材路径，默认 `res/red_edge_glow_466_v2.png`（存在即用，不存在则只生成正常背景，保持向后兼容）。
- 主流程：源图按现有 cover 规则缩放到 466×466 → 导出正常背景数组 `cruise_bg.{h,cpp}` → 若红环素材存在，用 `Image.alpha_composite(bg转为RGBA, 红环)` 合成 → 导出超速背景数组 `cruise_bg_over.{h,cpp}`。
- 两个头文件各自声明自己的 `namespace CruiseBg` / `CruiseBgOver`（`W/H/pixels`），数组名不冲突。
- `Image.alpha_composite` 用素材自带 RGB(202,16,16) 和 alpha 渐变，忠实还原发光效果。

### 4.2 绘制 `src/pages/NavigationPage.h`

`drawCruiseDashboard()` 首段改为按 `over` 选图：

```cpp
bool over = hasCam && camLimit > 0 && speedKmh > camLimit;
const uint16_t *bg = over ? CruiseBgOver::pixels : CruiseBg::pixels;
gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t *>(bg), CruiseBg::W, CruiseBg::H);
// 删除原 fillRingBand(0,1,228,233,C_RED)
```

其余数据层（车速/限速牌/预警/路名/里程）完全不变。

### 4.3 编译链

- `main/CMakeLists.txt` SRCS 加 `app/resources/cruise_bg_over.cpp`（独立 TU）。
- `MotoNav.ino` include `resources/cruise_bg_over.h`（放在现有 `cruise_bg.h` 旁）。

## 5. 改动清单

| 文件 | 改动 |
|---|---|
| `tools/cruise_bg.py` | 加红环可选参数 + 合成超速背景数组 |
| `resources/cruise_bg_over.{h,cpp}` | 新增预合成超速背景（217156 像素 / 424.1 KiB） |
| `resources/cruise_bg.{h,cpp}` | 脚本重跑覆盖（内容不变，仍对应当前 `background3.jpeg`） |
| `main/CMakeLists.txt` | SRCS 加 `cruise_bg_over.cpp` |
| `MotoNav.ino` | include `cruise_bg_over.h` |
| `src/pages/NavigationPage.h` | 按 `over` 选背景图，删除 `fillRingBand` 纯色红环 |

**不改**：BLE 协议、命令解析、导航状态机、字库、DEMO 模式逻辑。

## 6. 风险与对策

| 风险 | 对策 |
|---|---|
| 忘记重跑脚本导致两张背景不同步 | 脚本一次生成两张；指南强调换图必须跑脚本 |
| 超速背景多占 424 KiB Flash | app0 余量 28 MiB+，可接受 |
| 红环素材丢失 | 第二参数默认路径，文件不存在时只生成正常背景并提示，`drawCruiseDashboard` 仍引用 `CruiseBgOver` 会链接失败——故脚本缺素材时**直接报错退出**，不允许生成半成品 |
| 红环颜色与背景叠加发暗 | `alpha_composite` 在 RGB 空间混合，实测首/中/末像素与手算一致 |

## 7. 验收清单（用户执行，助手不编译）

- [ ] 编译通过、烧录后超速时（DEMO 95km/h 档或真实超速）显示红色发光环
- [ ] 红环边缘发光自然、中心数据不受遮挡
- [ ] 未超速时无红环，背景正常
- [ ] 换背景图后跑脚本能同时更新两张，超速红环跟随新背景
