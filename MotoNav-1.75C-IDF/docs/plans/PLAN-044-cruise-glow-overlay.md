# PLAN-044 巡航超速红环改为运行时叠加（为动图背景铺路）

| 项 | 内容 |
|---|---|
| 编号 | PLAN-044 |
| 日期 | 2026-12-08 |
| 级别 | B（固件资源替换 + 绘制改动；不改协议/状态机/页面结构） |
| 状态 | 已实施，待用户烧录验收 |
| 台账 | T-060 |

## 一、背景与目标

用户探讨「后续加动图背景」时发现：当前超速红环是**预合成进超速背景图**的（`cruise_bg_over.cpp`，424.1 KiB），动图每帧都要配一张超速版，Flash 直接 ×2。经实测发现红环素材颜色恒定纯红、只有 alpha 在变，完全不必预合成——改为**运行时叠加**后只需存 1 份 66.6 KiB 遮罩，动图背景接入时不再翻倍。

本次只做「红环改运行时叠加」这一步，为后续动图背景铺路；**动图背景本身不在本次范围**（帧数/帧率/素材待后续确认）。

## 二、实测数据（决策依据）

| 项 | 结果 |
|---|---|
| 红环素材 | `res/red_edge_glow_466_20pct_w30.png`，466×466 RGBA |
| RGB 颜色唯一值 | **只有 `(255,0,0)` 一种** —— 颜色恒定，无需存储 RGB |
| alpha | 52 级（0~51，即最大 20% 强度）；alpha>0 共 40748 px（18.8%），中心全透明 |
| 有效区域 | 全屏边缘环带，中心数据区完全不遮挡 |
| 编码实测 | uint8 run + uint8 alpha → 34105 段 → **68210 B（66.6 KiB）** |
| 对照：预合成超速图 | 424.1 KiB —— **省 357.5 KiB Flash** |

### 性能估算（240MHz CPU，帧周期 33ms）

| 实现方式 | 开销 | 结论 |
|---|---|---|
| 直接调通用 `blend565` | 40748 px × 50 cyc ≈ 8.5 ms | 有风险，不用 |
| 查表 LUT | ≈ 2.5 ms | 安全 |
| **移位近似（本次采用）** | 40748 px × 8 cyc ≈ **1.4 ms** | 安全，余量充足 |

关键：叠加只在**超速且奇数秒**发生（沿用现有隔秒闪烁 `(cruiseDurS % 2 == 1)`），绝大多数帧零开销。推屏 DMA 22ms 是硬约束，叠加绘制在推屏之前完成，1.4ms 不影响 33ms 周期。

## 三、设计

### 3.1 生成脚本 `tools/gen_cruise_glow.py`

新脚本，独立于 `gen_cruise_bg.py`（后者继续生成正常背景 + 预合成超速图，保留向后兼容）。流程：

1. 读 `res/red_edge_glow_466_20pct_w30.png` 的 **alpha 通道**（不读 RGB，因为恒定纯红）。
2. 顺序 RLE 编码：`[run-1][alpha]` 两字节一组，run>256 自动拆段（源图最长 run=425，共 364 段需拆）。
3. 展开后总像素数必须 = 466×466 = 217156，否则报错退出。
4. 输出 `resources/cruise_glow.{h,cpp}`：
   - 头文件 `namespace CruiseGlow { W=466, H=466, SEGMENTS=34105, extern const uint8_t rle[]; }`
   - 颜色是纯红硬编码在板端代码里，资源只存 alpha 遮罩。

### 3.2 板端叠加 `src/core/CruiseGlow.h`

移位近似混合公式（`a` 是原始 alpha 0~51，不含 /255 除法）：

```cpp
// 背景像素 c=(r,g,b)，红环纯红(31,0,0) 强度 a∈[0,51]
// 精确式: c' = c*(1 - a/255) + red*(a/255)
// 移位近似: 用 a>>8 代替 a/255（a≤51 时误差 <0.3/255，视觉无差）
r' = r + ((31-r) * a >> 8);
g' = g - (g * a >> 8);
b' = b - (b * a >> 8);
```

按段解码 RLE：`run-1==0` 的透明段推进游标不写；非透明段逐像素混合。游标用扁平索引 `p`（0~217155），直接映射 `fb[p]`，无需 x/y 除法。红环 alpha>0 的半径范围是 202.6~233.7，四角 50×50 全透明；圆外（r>233）仅 369 px（半径 233~233.7 的极细外沿），圆形面板本就不显示，故不加圆形裁剪（省每像素开方开销）。

**前置守卫**：`gfx->getFramebuffer()` 返回空时静默跳过（单缓冲降级路径），不影响数据层。

### 3.3 绘制接入 `src/pages/NavigationPage.h`

`drawCruiseDashboard()` 改动：

```cpp
// 旧：按 over 选预合成图，一次贴图
const uint16_t *bg = (over && (cruiseDurS % 2 == 1)) ? CruiseBgOver::pixels : CruiseBg::pixels;
gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t *>(bg), CruiseBg::W, CruiseBg::H);
drawStatus();

// 新：永远贴正常背景，超速奇秒再运行时叠红环
gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t *>(CruiseBg::pixels), CruiseBg::W, CruiseBg::H);
if (over && (cruiseDurS % 2 == 1)) CruiseGlow::overlay();
drawStatus();   // 数据层在红环之上，不受染色影响
```

叠加顺序铁律：**背景 → 红环 → drawStatus → 数据层**。红环只染背景，不碰车速/限速牌/路名/里程。`cruise_bg_over.{h,cpp}` 不再被引用（文件保留但不进 CMake，回退时加回即可）。

### 3.4 编译链

- `main/CMakeLists.txt`：SRCS 加 `app/resources/cruise_glow.cpp`（独立 TU）；移除 `cruise_bg_over.cpp`（省 424 KiB）。
- `MotoNav.ino`：include `resources/cruise_glow.h` + `src/core/CruiseGlow.h`（放在 `cruise_bg.h` 之后、`NavigationPage.h` 之前，保证 `gfx`/`LCD_WIDTH` 可见）。

## 四、改动清单

| 文件 | 改动 |
|---|---|
| `tools/gen_cruise_glow.py` | 新增：alpha 提取 + RLE 生成器 |
| `resources/cruise_glow.{h,cpp}` | 新增：68210 B 红环 alpha 遮罩 |
| `src/core/CruiseGlow.h` | 新增：RLE 解码 + 移位近似混合 |
| `src/pages/NavigationPage.h` | `drawCruiseDashboard` 改运行时叠加 |
| `main/CMakeLists.txt` | 加 cruise_glow.cpp，移除 cruise_bg_over.cpp |
| `MotoNav.ino` | include 调整 |

**不删** `resources/cruise_bg_over.{h,cpp}`（留作回退，不参与编译）。**不改**：BLE 协议、命令解析、导航状态机、字库、DEMO 逻辑、layout0/1 数据层。

## 五、风险与对策

| 风险 | 对策 |
|---|---|
| 移位近似导致红环颜色偏差 | a≤51 时误差 <0.3/255，视觉无差；若实测偏色可调回 LUT 方案 |
| 叠加拖慢帧率 | 仅超速奇秒生效、1.4ms 估算；烧录后肉眼观察超速闪烁有无卡顿 |
| 单缓冲降级 fb 为空 | `getFramebuffer()` 空守卫，静默跳过不影响数据层 |
| 回退 | CMake 加回 cruise_bg_over.cpp、`drawCruiseDashboard` 恢复选图、移除 include 即可 |

## 六、静态自检清单（实施后执行）

- [ ] RLE 展开长度 = 466×466，段数一致，无越界
- [ ] 移位公式边界：a=0 时原色不变、a=51 时红通道不超过 31、g/b 不为负
- [ ] `CruiseGlow.h` include 位置在 `NavigationPage.h` 之前（gfx 可见）
- [ ] CMakeLists 加 cruise_glow.cpp、移除 cruise_bg_over.cpp
- [ ] 叠加顺序：背景 → 红环 → drawStatus → 数据层
- [ ] RGB565 值合法、无局部擦除残留（每帧全清重绘）
- [ ] `git diff --check` 干净
- [ ] **不编译、不烧录**（用户约束）

## 七、验收标准

1. 超速（含 DEMO 95km/h 档）时红环正常显示，隔秒闪烁节奏不变。
2. 红环只染背景，车速/限速牌/路名/里程颜色正常。
3. 帧率无明显下降，超速闪烁无卡顿。
4. 非超速帧画面与改动前完全一致。

## 八、后续（动图背景，本次不做）

待用户提供动图素材与确认帧数后，另开 PLAN：
- 帧数/帧率：建议 12 帧 6fps（约 5 MiB）起步，24 帧（约 10 MiB）备选。
- 存储：RLE 对照片几乎无效（实测 1.33×），裸帧用 CMake `EMBED_FILES` 嵌 .bin，**不写 C 数组文本**（24 帧源码 43 MB 编译灾难）。
- 红环：直接复用本次的运行时叠加，每帧贴完背景再叠 1 份遮罩，不再 ×2。

**回退方式**：按第五节回退步骤恢复 `drawCruiseDashboard` 选图 + CMakeLists 加回 `cruise_bg_over.cpp`，删除 `gen_cruise_glow.py` / `cruise_glow.{h,cpp}` / `CruiseGlow.h`，撤销 include 即可。
