# PLAN-045：巡航仪表内置多套背景（静态 + 动图），App 可切换

- 状态：**待用户确认**（B 级，未改任何代码）
- 提出：2026-12-08 15:35
- 关联：PLAN-035（巡航背景）、PLAN-038/044（超速红环，后者改运行时叠加）、PLAN-040（巡航数据源）、T-059/T-060（已完成）
- 前置：T-060 已验收（红环运行时叠加，效果 OK、18fps 无掉帧），本方案在其之上扩展

## 一、需求

1. 固件内置**若干套巡航背景**，编号从 0 开始：
   - **第 0 套**：现有静态背景 `res/background3.jpeg`（已验收，保持不变）
   - **第 1 套**：`res/bg4/` 下 4 张 AI 生成夜间车道图，作为**4 帧循环动图**
   - 未来可继续追加（架构预留，不写死 2 套）
2. App 通过 BLE 命令切换，固件 NVS 记忆选择，回 ACK 确认。
3. 超速红环沿用 PLAN-044 的**运行时叠加**（两套背景共用一份 66.6 KiB 遮罩，不随背景套数翻倍）。

## 二、现状与素材实测

### 2.1 第一套（已上线）

| 项 | 值 |
|---|---|
| 资源 | `resources/cruise_bg.{h,cpp}`，`CruiseBg::pixels[466*466]` |
| 源图 | `res/background3.jpeg`（1000×1000 → cover 466×466） |
| 生成脚本 | `tools/gen_cruise_bg.py`（固定素材，一键重跑） |
| 大小 | 217156 px × 2 B = 424.1 KiB |

### 2.2 第二套素材（`res/bg4/`）

| 项 | 值 |
|---|---|
| 文件 | `bg4 (1).jpg` ~ `bg4 (4).jpg`，各约 25 KB |
| 尺寸 / 模式 | 全部 **600×600 RGB** |
| 画面 | 夜间视角，红色马自达车尾 + 蓝色发光车道线，圆形暗角构图；右下角"豆包AI生成"水印 |
| 水印 | 位于原图 x[494,586) y[568,587)，cover 到 466 后距圆心 257~315 px，**全在圆外，自动裁掉** |
| 车速区亮度 | 四帧车速数字区（y150~231）均值 **34~38**，亮像素(>120)占比 1.5~1.9%；对比第一套均值 96、占比 25.4% —— **第二套对白字更友好** |
| 帧间差异 | 相邻帧全图平均 3.56~4.99，变化集中在车尾区（33~42%）与车道线（17~19%），天空不变 |
| 首尾 | 4→1 差异 4.20，与相邻帧同量级 → **直接循环无跳变，不需要 ping-pong** |

### 2.3 空间账

| 项 | 大小 |
|---|---|
| app0 容器 | 31.38 MiB |
| 当前固件 | 3.05 MiB |
| app0 余量 | **28.33 MiB** |
| 第二套裸帧 4 × 424 KiB | **1.66 MiB** |
| 红环遮罩（共用，已存在） | 66.6 KiB |
| 加入后固件 | 约 4.71 MiB（XIP 16MB 边界远未触及） |

照片类背景 RLE 压缩率差（实测段数 6 万+/帧，约 250 KiB/帧，省一半但要付每帧解码开销）；裸帧 XIP 直接贴图零解码，本方案选**裸帧**。

## 三、架构设计

### 3.1 统一抽象（可扩展，不写死 2 套）

新增资源索引层 `resources/cruise_bg_sets.h/.cpp`，对外只暴露三个 API：

```cpp
namespace CruiseBgSets {
  const int COUNT = 2;                 // 当前内置套数，加套时 +1
  int frameCount(int set);             // 第 set 套的帧数：第0套=1，第1套=4
  const uint16_t *frame(int set, int sub);  // 返回 466*466 RGB565 裸帧指针
  int fps(int set);                    // 第 set 套播放帧率：静态=0，动图=3
}
```

- `frame()` 内部用 `switch(set)` 映射到各套的 `pixels` 数组（编译期常量地址，无运行时查表开销）。
- 加第 2、3 套的步骤固定为：生成资源 → `frameCount/frame/fps` 各加一个 case → `COUNT+1`。绘制层与协议层零改动。

### 3.2 资源生成

新增 `tools/gen_cruise_bg_sets.py`：
- 第 0 套：复用现有 `cruise_bg.{h,cpp}`（**不重新生成、不动第一套文件**）
- 第 1 套：读 `res/bg4/bg4 (1)...(4).jpg` → cover 466×466 → RGB565 裸数组 → 输出 `resources/cruise_bg2_f0.{h,cpp}` ~ `cruise_bg2_f3.{h,cpp}`（namespace `CruiseBg2F0..3`）
- 同时输出 4 张 PC 预览 PNG 到 `tools/preview/`（烧录前确认构图）
- 复用 `cruise_bg.py` 的 `cover466/rgb565/flat_pixels` 纯函数，与现有脚本逻辑一致
- 生成后校验：每个数组 217156 元素、无双逗号、RGB565 合法

`cruise_bg_sets.cpp` 由脚本一并生成（include 4 个帧头 + 填三张 switch 表），避免手改遗漏。

### 3.3 运行时绘制调度

`NavigationPage.h:drawCruiseDashboard()` 当前逻辑：

```cpp
gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t *>(CruiseBg::pixels), W, H);
if (over && (cruiseDurS % 2 == 1)) CruiseGlow::overlay();   // PLAN-044
drawStatus();
```

改为：

```cpp
const int set = cruiseBgStyle;                       // 0/1，NVS 恢复，范围钳制
const int sub = CruiseBgSets::frameCount(set) > 1
              ? (millis() / (1000 / CruiseBgSets::fps(set))) % CruiseBgSets::frameCount(set)
              : 0;
gfx->draw16bitRGBBitmap(0, 0,
    const_cast<uint16_t *>(CruiseBgSets::frame(set, sub)), CruiseBg::W, CruiseBg::H);
if (over && (cruiseDurS % 2 == 1)) CruiseGlow::overlay();
drawStatus();
```

- **动图帧索引按 `millis()` 算**，与 33ms 置脏（约 30fps 重绘）解耦：巡航页本来就在重绘，动图自然以 3fps 换帧，无需额外 tick。
- 切换套别时不需要重置帧索引（按绝对时间走，切换后从当前时刻对应帧继续，无副作用）。
- 红环叠加位置不变（贴背景之后、`drawStatus()` 之前），两套背景共用，PLAN-044 零改动。

### 3.4 协议与持久化（照抄 #LAYOUT 范式）

| 项 | 设计 |
|---|---|
| 新命令 | `#BG,n`（n = 0..COUNT-1），非法值钳制到当前值 |
| 解析位置 | `CommandReceiver.h`，放在 `#LAYOUT` 分支旁、`#` 兜底之前 |
| 运行时变量 | `int cruiseBgStyle;` 定义在 `DeviceContext.h` |
| NVS | `Preferences("motonav").putInt("cruisebg", id)`；`MotoNav.ino` setup 里 `cruiseBgStyle = pr.getInt("cruisebg", 0);` 并钳制 `[0, COUNT)` |
| ACK | `String pendingBgAck;` → `Notifications.h:sendPendingAck()` 里 notify `"BG,n"`（与 `LAYOUT,n` 并列） |
| 切换副作用 | `navDirty = true`（立即重绘）；路名滚动不动（背景切换与路名无关） |
| Swift | `NaviBridge.swift` 新增 `sendCruiseBg(_ style: Int)`，发送 `#BG,\(max(0,min(1,style)))`；与 `sendCruiseLayout` 相邻。UI 入口本次不做（用户后续接） |

## 四、改动清单

| 文件 | 改动 |
|---|---|
| `tools/gen_cruise_bg_sets.py` | 新增：生成第二套 4 帧裸数组 + 预览 + 索引表 cpp |
| `resources/cruise_bg2_f{0..3}.{h,cpp}` | 新增：4 帧 RGB565 裸帧（各 424.1 KiB） |
| `resources/cruise_bg_sets.{h,cpp}` | 新增：套数/帧数/取帧/帧率索引层 |
| `main/CMakeLists.txt` | SRCS 加 5 个独立 TU（4 帧 + 索引表） |
| `main/app/MotoNav.ino` | include 资源索引头；setup 读 NVS `cruisebg` |
| `main/app/src/core/DeviceContext.h` | 新增 `cruiseBgStyle`、`pendingBgAck` |
| `main/app/src/core/FunctionDeclarations.h` | 如需新函数则声明（本方案预计无需） |
| `main/app/src/pages/NavigationPage.h` | `drawCruiseDashboard` 背景贴图改走 `CruiseBgSets::frame()` |
| `main/app/src/protocol/CommandReceiver.h` | 新增 `#BG,n` 解析 + NVS + ACK |
| `main/app/src/connectivity/Notifications.h` | 新增 `pendingBgAck` notify |
| `ios/MotoNav/NaviBridge.swift` | 新增 `sendCruiseBg(_:)` |

## 五、静态自检清单（实施后执行）

- [ ] 第二套 4 帧数组各 217156 元素、无双逗号、RGB565 值合法
- [ ] `cruise_bg_sets.cpp` 的 `COUNT/frameCount/frame/fps` 与实际资源一一对应
- [ ] 第一套 `cruise_bg.{h,cpp}` 字节未变（保持已验收状态）
- [ ] `#BG` 分支在 `#` 兜底之前，不被吞掉
- [ ] NVS 读取有范围钳制，越界回落第 0 套
- [ ] `pendingBgAck` 在 `sendPendingAck()` 中 Sent 后清空（参照 LAYOUT）
- [ ] 动图帧索引按 `millis()` 绝对时间计算，无局部擦除、无副作用
- [ ] 红环叠加仍在背景之后、`drawStatus()` 之前，两套共用
- [ ] CMakeLists 独立 TU 齐全；include 顺序正确
- [ ] `git diff --check` 干净
- [ ] **不编译、不烧录**（用户约束）

## 六、验收标准

1. 默认启动第 0 套（静态背景），与当前线上完全一致。
2. App 发 `#BG,1`（或 Swift `sendCruiseBg(1)`）后，巡航背景切到 4 帧动图，约 3fps 循环、首尾无跳变。
3. 超速时红环正常叠加在两套背景上，隔秒闪烁不变，车速/路名/里程不受影响。
4. 重启后背景选择从 NVS 恢复；ACK `BG,n` 回传正确。
5. 帧率无明显下降（此前实测约 18fps），无 PSRAM 异常（`$MEM` 无新增占用 —— 裸帧走 Flash XIP）。
6. 其他页面与 BLE 功能无回归。

## 七、风险与应对

| 风险 | 应对 |
|---|---|
| 4 帧动图太短促 | 先按 3fps（1.33s 一轮），用户实机看后可改 `fps()` 一处 |
| 1.66 MiB 源码文本拖慢编译 | 独立 TU 隔离；若不可接受，后续改 `EMBED_FILES` 嵌 bin（本次不做） |
| 第二套观感不达预期（重蹈气流覆辙） | 生成脚本同时输出 PC 预览 PNG，**烧录前先看**；确认后再 build |
| 多套背景指针表写错导致花屏 | 静态自检逐项核对索引表 + 帧数组元素数；首验只看第 0/1 套 |

## 八、待用户确认的决策点

| # | 决策 | 推荐 |
|---|---|---|
| 1 | 第二套帧率 | **3fps**（每帧 333ms，一轮 1.33s）；也可 2fps（2s）或 4fps（1s） |
| 2 | 存储方式 | **裸帧 1.66 MiB**（零解码，XIP 直贴）；备选 RLE 约 1 MiB 但每帧解码有开销 |
| 3 | 本次范围 | **固件 + Swift 底层 `sendCruiseBg(_:)`，不做 App UI**；UI 入口后续接 |
| 4 | 命令名 | **`#BG,n`** + ACK `BG,n`（与 `#LAYOUT` 风格一致） |
| 5 | 第一套 | **完全不动**，保持已验收字节不变 |

## 九、回退方式

删除 `tools/gen_cruise_bg_sets.py`、`cruise_bg2_f{0..3}.*`、`cruise_bg_sets.*`，撤销 `NavigationPage.h` 一处绘制调用、`CMakeLists` 5 行、`MotoNav.ino` include+NVS 各一处、`DeviceContext.h` 两变量、`CommandReceiver.h` 一个分支、`Notifications.h` 一个 ACK 块、`NaviBridge.swift` 一个方法，即可完全回到改动前状态。第一套资源文件不参与回退。
