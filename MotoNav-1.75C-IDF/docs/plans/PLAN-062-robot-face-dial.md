# PLAN-062：新增第 11 款表盘 —— robot-face 表情动画表盘

日期：2026-12-10
状态：方案确认（用户 19:26 确认 4 项决策），待实施
关联任务：T-085
参考组件：https://components.espressif.com/components/davemaks/robot_face/versions/0.2.3/readme
上游仓库：https://gitlab.com/daveroboclub/robot-face （采用 **v0.3.1**，23 种情绪；registry 上的 0.2.3 只有 16 种）

## 1. 目标

把第三方库 robot-face 的 23 种程序化表情动画作为一个**特殊表盘**接入系统：切到该表盘后，圆屏中央显示一张表情脸，每 10 秒按洗牌顺序换一种表情；表情自带眨眼/扫视/形变过渡，不用预存图片。

## 2. 用户已确认的 4 项决策（19:26）

| 问题 | 决策 |
|---|---|
| 布局 | **纯表情，不显示时间/日期**。128×64 放大 3× = 384×192，居中；上下留黑。状态栏 `drawStatus()` 是否保留见 §5.4 |
| BLE 编号 | **id=11**，`DIAL_COUNT` 扩到 12；`#DIAL,10` 旧别名（→渐变速度）保持不动，零破坏 |
| 功能范围 | **仅 23 种情绪 emotions**；不引入 5 种语音状态和 7 种 idle 活动（App 无推送渠道，用不上） |
| 切换策略 | **洗牌轮播，每 10 秒换一次**。23 种打乱顺序不重复，播完一轮重新洗牌 |

## 3. 库的实现原理（决策依据，非预存帧）

读上游源码确认（这是选型关键）：

- `face_render()`（`src/face.c`）每帧 `memset(fb,0,1024)` 后**实时程序化绘制**：两只眼睛（圆角矩形/弧/心形/螺旋/× 等参数化形状）+ overlay + 嘴。没有帧表、没有图片数组。
- 动画来自 `face_t` 里的弹簧状态量（位置/速度/目标）+ 绝对时间 `t`；`face_tick(dt)` 推进物理（眨眼、扫视、Perlin 漂移、形变过渡）。
- 唯一的位图是 22 个微型 1bpp 精灵（`SPR_HEART[6]`、`SPR_Z[5]` 等，每行一个 `uint32_t`，最大竖中指 26×32=128B），**合计约 1.5KB**。
- 参数表 `face_presets.c` 约 45KB 文本（961 行 float 常量），编译进 Flash 的常量数据远小于文本。

**结论**：Flash 增量预计 < 50KB；运行时 `face_t` ≈ 512B + 帧缓冲 1024B；无 PSRAM 大缓冲需求。远小于招财犬的 1.38MiB RLE。

## 4. 集成方式

### 4.1 取源码（vendored，不走组件管理器）

从 GitLab 拉取 v0.3.1 的库核心文件，放进项目 `main/app/libraries/robot_face/`：

```
libraries/robot_face/
  include/robot_face.h          # 公开 API（自带 extern "C" 包裹）
  include/robot_face_ids.h      # 枚举 + FACE_W/H/FB_SIZE 宏
  src/face_presets.c            # 参数表（生成物）
  src/face_noise.c
  src/face_draw.c
  src/face_model.c
  src/face_overlays.c
  src/face.c
  src/face_emoji.c
  LICENSE                       # MIT © 2026 MaksV，必须随源码保留
```

**不取** `face_ssd1306.c` / `face_ssd1306.h` —— 那是 SSD1306 I²C 适配器，我们用自己的屏和 Painter，且它能避免引入 `esp_lcd`/`esp_driver_i2c` 依赖。
**不取** `face_internal.h` 等私有头中未被 core 引用的部分，按实际 include 闭包取全。

版本号用 v0.3.1（tag 存在，`ROBOT_FACE_VERSION "0.3.1"`），不用 registry 的 0.2.3（只有 16 情绪，不满足"23 种"）。

### 4.2 CMake 接入（参照项目独立 TU 惯例）

`main/CMakeLists.txt` 的 `idf_component_register(SRCS ...)` 增加 7 个 core `.c`；`INCLUDE_DIRS` 增加 `app/libraries/robot_face/include` 和 `app/libraries/robot_face/src`（私有头互相 include 用）。

- 不新增 `REQUIRES`：core 只用 `<math.h>`/`<string.h>`/`<stdbool.h>`/`<stdint.h>`。ESP-IDF 的 newlib 默认带 libm（`powf/cosf/fmodf/sqrtf` 等可链接）。**若链接报 undefined reference to powf/cosf，在顶层 `CMakeLists.txt` 的链接选项加 `-lm`**（本项目顶层已有 `--wrap` 链接选项，加一项即可）。
- 库头文件自带 `#ifdef __cplusplus extern "C"`，单编译单元里 `#include "robot_face.h"` 无需再包一层。

### 4.3 include 位置

`HomePage.h` 表盘 include 区末尾（`:37` 之后）加 `#include "robot_face.h"`。此时 `gfx`、CnFont、Painter 均已就位，无顺序冲突。

## 5. 表盘接入（改 `DeviceContext.h` / `HomePage.h` / `CommandReceiver.h`）

### 5.1 枚举与编号（`DeviceContext.h:38-40`）

```cpp
enum DialStyleId { ..., DIAL_MINIMAL = 7, DIAL_GRADIENT_SPEED = 8, DIAL_DOG = 9,
                   DIAL_ROBO_FACE = 11, DIAL_COUNT = 12 };   // 10 保留给旧别名，不占枚举名
```

- `dialStyleName()` 的 `names[]` 补到 12 项：`names[10] = "Gradient(legacy)"`（占位，BLE 别名用），`names[11] = "Robot Face"`。
- 注意 `names[10]` 必须有值，否则选择器滑到 id=10 会读到未初始化指针。

### 5.2 四处 switch 加 case（都在 `HomePage.h`）

| 函数 | 位置 | 新增 |
|---|---|---|
| `dialStyleName` `:151` | names 数组 | 第 11、12 项（见上） |
| `drawDialMini` `:158` | switch | `case DIAL_ROBO_FACE:` 画个卡通眼缩略图（两圆圈+两瞳），不调用 face_render（缩略图要静态确定性） |
| `dialPickerCapture` `:190` | switch | `case DIAL_ROBO_FACE:` 见 §5.5 |
| `drawHomeClock` `:419` | switch 前分支 | `case DIAL_ROBO_FACE:` 见 §5.4 |

### 5.3 BLE `#DIAL,11`（`CommandReceiver.h:118-125`）

现有 `else if (id >= 0 && id < DIAL_COUNT) dialStyleSet(id);` 在 `DIAL_COUNT=12` 后**自动支持 11**，无需改动。`#DIAL,10` 别名分支保持原样。回 ACK 与 NVS 持久化沿用现链路（`dialStyleSave` 存 "dialstyle"）。

### 5.4 表情表盘渲染分支（`drawHomeClock`）

参照 `DIAL_DOG` 分支（`:388-407`）的写法，在 `drawHomeClock` 里、`DIAL_DOG` 分支之前插一段：

```cpp
if (dialStyle == DIAL_ROBO_FACE) {
  roboFaceTick(now);        // 内部限帧 33ms；face_tick + 洗牌换表情 + 渲染 + 上屏
  return;                   // roboFaceTick 内部置 needFlush
}
```

`roboFaceTick()` 逻辑（新函数，声明进 `FunctionDeclarations.h`）：

1. 33ms 限帧（30fps），未到直接 return。
2. `face_tick(&gFace, 1.f/30)`。
3. 洗牌切换：`if (now - gFaceSwitchAt >= 10000) { face_set_emotion(&gFace, gShuffle[gShuffleIdx++]); ... }`；一轮播完（idx>=23）重新 Fisher-Yates 洗牌，idx 归零。
4. `face_render(&gFace, gFb)` → 1024B 页格式。
5. 清屏 `gfx->fillScreen(C_BLACK)`，逐像素转到 RGB565 放大 3× 写帧缓冲（见 §6）。
6. `drawStatus()`（保留状态栏，与其他表盘一致——若用户要求纯脸可去掉此行）。
7. `needFlush = true`。

休眠/离页：参照 `dialDogRelease`，在 `drawHomeClock` 的 asleep/离页判断里对 ROBO_FACE 不做特殊资源释放（face_t 是静态的，无堆内存），但要停 tick（靠现有 `if(!onWaitScreen||sliding||page!=0||inNav)return;` 和 asleep 分支自然停）。

### 5.5 缩略图 (`dialPickerCapture`)

`case DIAL_ROBO_FACE:` 用独立的静态 `face_t`（固定 seed、固定 happy）跑一帧 `face_render`，画进 `gfx`，让现有 capture 逻辑采样 260×260。必须与主 `gFace` 分开，避免选择器预览污染正在播放的表情。

### 5.6 状态变量与函数声明

- `HomePage.h` 定义：`static face_t gFace; static face_t gFaceThumb; static uint8_t gFb[FACE_FB_SIZE]; static uint8_t gShuffle[FACE_EMO_COUNT]; static int gShuffleIdx; static uint32_t gFaceSwitchAt; static uint32_t gFaceDrawAt;`
- 初始化：在 `setup()` 或首次进入表盘时 `face_init(&gFace, esp_random())` + 洗牌 + `face_set_emotion(第一张)`。
- 新函数 `roboFaceTick()` / `roboFaceEnter()` / `roboFaceShuffle()` 声明进 `src/core/FunctionDeclarations.h`（项目硬规矩）。

## 6. 1bpp 页格式 → RGB565 放大 3× 的转换

这是核心新代码。库帧缓冲 `fb[(y>>3)*128 + x]` 的 bit `(y&7)` = 该像素亮/灭。目标 384×192 居中于圆屏：`x0 = CX - 192, y0 = CY - 96`（CX=CY=233 → x0=41, y0=137）。

```cpp
for (int py = 0; py < FACE_H; ++py)
  for (int px = 0; px < FACE_W; ++px) {
    if (!(gFb[(py >> 3) * FACE_W + px] & (1u << (py & 7)))) continue;  // 灭：跳过（背景已清黑）
    int dx = x0 + px * 3, dy = y0 + py * 3;
    gfx->fillRect(dx, dy, 3, 3, FACE_COLOR);   // 亮：画 3×3 块
  }
```

- **只画亮像素**（背景 `fillScreen(C_BLACK)` 已清），每帧最多 128×64/2 ≈ 4096 次 `fillRect`，实测通常 < 1500 次。比先把整帧转成 RGB565 缓冲（144KiB）再 `draw16bitRGBBitmap` 更省内存、更省带宽。
- `FACE_COLOR` 建议 `C_WHITE`（0xFFFF）或偏青白 `0xF7FF`，可按观感调。
- 3× 是安全上限：384×192 的外接矩形四角到圆心距离 √(192²+96²)≈215 < 233 半径，整块落在圆内，不越界、不裁切。
- 若 3× 后 `fillRect` 帧率不达 30fps，降级为 2×（256×128，x0=105,y0=169）或改整帧 RGB565 缓冲 + `draw16bitRGBBitmap`。**先按 3× 实现，实测再调**。

## 7. 性能与资源预算

| 项 | 估算 |
|---|---|
| Flash（库 core 7 文件常量） | < 50 KB |
| RAM 静态 | `face_t` ~512B ×2 + `gFb` 1024B + 洗牌表 23B ≈ 2 KB |
| PSRAM | 0（不需要大缓冲） |
| 单帧 tick+render | 库作者标 ≤5ms@S3-240MHz（未实测）；PC 6.2µs |
| 单帧上屏 | ~1500 次 fillRect(3×3) 写 canvas 内存，远快于 QSPI 推屏 |
| 分区 | app0 31.875MiB 容器，当前镜像 ~3.57MiB，XIP 余量 12.4MiB，加 <50KB 无压力 |

## 8. 验收方法

1. 编译烧录后，长按主页弹选择器，滑到最后一页选中 "Robot Face"。
2. 圆屏中央出现表情脸（3× 像素风），观察眨眼、眼神游移、形变过渡。
3. 每 10 秒换一种表情；连续观察一轮（23 种 × 10s ≈ 4 分钟），确认不重复、第二轮重新洗牌。
4. BLE 发 `#DIAL,11` 直接切入；发 `#DIAL,10` 仍是渐变速度（兼容未破）。
5. 切到其他表盘再切回、休眠唤醒，表情继续正常播放，无花屏/残影。
6. 若出现链接错误 `undefined reference to powf/cosf` → 按 §4.2 加 `-lm`。

## 9. 回滚

- 代码层：`git diff` 中本次改动集中在 CMakeLists、DeviceContext.h、HomePage.h、CommandReceiver.h、FunctionDeclarations.h + 新增 `libraries/robot_face/`，逐文件回退即可。
- NVS：若已把拨盘存成 11 且想回退，BLE 发 `#DIAL,0` 或删除 "dialstyle" 键。

## 10. 范围外（本次不做）

- iOS App 侧的表情/语音状态推送（无渠道）。
- 5 种语音状态、7 种 idle 活动（用户选"仅 23 情绪"）。
- 表盘内时间/日期/天气/电量（用户选"纯表情"）。
- 刷屏路径、防烧屏偏移、亮度策略、其他的既有表盘。
