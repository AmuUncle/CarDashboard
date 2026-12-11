# PLAN-071：App 动态合成 Robot Face 表情

- 日期：2026-12-11
- 任务：T-094
- 状态：**方案确认（待用户最终确认后实施）**
- 级别：A（固件协议 + iOS UI 双端）

## 1. 目标

让 App 在已连接圆屏时，直接下发参数“现场合成”Robot Face 表情，而不是只能从固件预置的 23 种里洗牌轮播。用户可以在 App 里选一个**基础表情模板**，再连续调节 **V-A 坐标（效价/唤醒度）**，立即看到圆屏上的表情随之变化；还可以把多个合成表情收进**一组表情队列**，按设定间隔依次播放。

不新增位图、不改 vendored 库、不重新生成预设表；表情组的排队与播放完全在 App 端完成。

## 2. 已确认方向

用户在 2026-12-11 15:24 从三条路径中选择：**App 动态合成**（另两条为“换一组现有表情”“新增表情外观”）。

## 3. 设计决策（待用户确认）

| 项 | 决定 |
|---|---|
| 参数模型 | `基础表情 id(0..22) + V/A(-100..100 整数) [+ 可选 motion/overlay]`，固件除以 100 得浮点并 clamp 到 [-1,1] |
| 合成方式 | 调用 `face_set_emotion_va(base, v, a)`：保留基础模板的眼形、特征覆盖、视线与动作，只替换 V-A 坐标；可选再调 `face_set_motion` / `face_set_overlays` |
| 生效模式 | **持久覆盖**：下发后固定显示该合成表情，直到 `#FACE,X` 复位或离开表情表盘；不进入原 neutral/插播状态机 |
| 自动切盘 | 收到有效 `#FACE,...` 时若当前不是表盘 10，自动 `dialStyleSet(DIAL_ROBO_FACE)` 再应用 |
| 屏保 | 不受影响：屏保用独立 `ssFace`，本方案只改 `roboFaceMain` |
| 持久化 | 不写 NVS；断连/重启回到固件默认自动轮播 |
| 表情组 | **App 端排队**：用户把当前合成参数加入列表，设播放间隔，Timer 依次发 `#FACE`；停止/进后台发 `#FACE,X` 恢复自动。固件不增加序列命令，BLE 单包保持短 |
| iOS UI | 在设置页新增「表情合成」页（复用 `ScreenSettings.swift` 同文件新增 struct + 枚举 case，免改 pbxproj） |

## 3.1 表情定义格式

固件侧一条表情 = 5 元组 `(base, v100, a100, motion, mask)`：

| 字段 | 范围 | 语义 |
|---|---|---|
| `base` | 0..22 | 基础模板 id，决定眼形 / `sig` 覆盖 / 视线 / 默认动作与 overlay |
| `v100` | -100..100 | 效价 V，固件除以 100 并 clamp 到 [-1,1] |
| `a100` | -100..100 | 唤醒度 A，同上 |
| `motion` | -1 或 0..21 | -1=沿用模板动作；显式值=完全替换 |
| `mask` | -1 或 0..(1<<27)-1 | -1=沿用模板 overlay；显式值=完全替换（不是追加） |

`face_set_emotion_va(base, v, a)` 会保留基础模板的 `sig`（含左右眼差异）、`gaze`、`motion`、`overlays`，只替换 V-A 坐标；因此同一模板沿 V-A 平面移动可以得到连续变化的同族表情。

基础模板 id：0 neutral、1 happy、2 laugh、3 sad、4 surprised、5 pensive、6 embarrassed、7 angry、8 wink、9 love、10 sleepy、11 dizzy、12 irritated、13 contempt、14 bored、15 smug、16 flip_off、17 swear、18 scared、19 disgusted、20 tender、21 salute、22 cool。

常用 motion id：0 VA、2 BREATHE、3 BREATHE_SLOW、4 BOUNCE、5 GIGGLE、6 DROOP、7 HOP、8 SWAY、9 SHY、10 TREMBLE、11 PULSE、12 WOBBLE、20 TILT、21 NOD。

常用 overlay 位：1 SPARKLE、2 TEAR、8 ZZZ、16 HEARTS、64 EXCLAIM、128 ANGER、256 BLUSH、524288 SHIVER、8388608 SHINE。

示例：`#FACE,1,75,45`（HAPPY+默认）、`#FACE,9,95,70`（LOVE 桃心眼+爱心）、`#FACE,10,0,-100`（SLEEPY 线眼+ZZZ）、`#FACE,3,-75,-45,5,258`（SAD+GIGGLE+TEAR|BLUSH）。

## 4. 协议

| 命令 | 含义 |
|---|---|
| `#FACE,<base>,<v100>,<a100>` | 应用合成表情。base=0..22，v100/a100=-100..100 |
| `#FACE,<base>,<v100>,<a100>,<motion>,<mask>` | 扩展形式：motion=-1 表示沿用模板；mask 为 overlay 位掩码（0..(1<<27)-1），-1 表示沿用模板 |
| `#FACE?` | 查询当前合成参数（未处于合成态回 `FACE,X`） |
| `#FACE,X` | 退出合成态，恢复原 neutral + 随机插播逻辑 |

ACK（与查询共用同一 `pendingFaceAck`）：

- `FACE,<base>,<v100>,<a100>,<motion>,<mask>`
- `FACE,X`（复位态或未启用）

严格解析：base/v/a 必须为整数且不超范围；motion/mask 可选且为整数；非法值不改状态，仍 ACK 当前生效值。避免浮点字符串解析与地区小数点问题。

## 5. 固件改动（6 个文件）

1. `src/core/DeviceContext.h`  
   新增 `String pendingFaceAck;`（放在 `pendingDialAck` 附近）。

2. `src/core/FunctionDeclarations.h`  
   新增声明：`void roboFaceApplyCustom(int base, int v100, int a100, int motion, int mask);` 与 `void roboFaceResetCustom();`

3. `src/pages/HomePage.h`  
   - 新增静态合成参数：`roboFaceCustomActive / CustomBase / CustomV / CustomA / CustomMotion / CustomMask`。
   - `roboFaceApplyCustom()`：若 `dialStyle != 10` 先切盘；`face_set_emotion_va()` 应用模板+V/A；可选 `face_set_motion()` / `face_set_overlays()`；置 `roboFaceCustomActive=true`、`roboFaceDrawAt=0`、`needFlush=true`，并立即 `roboFaceTick(millis())` + `drawHomeClock(true)` 保证当前帧立刻可见。
   - `roboFaceResetCustom()`：清 active，调用 `roboFaceEnter(millis())` 重启自动轮播。
   - `roboFaceTick()`：若 `roboFaceCustomActive`，只做 30fps 限帧、`face_tick()`、`face_render()`、blit、`drawStatus()`，**跳过** neutral/插播状态机。
   - `dialStyleSet()`：离开表盘 10 时清 custom；进入表盘 10 时保持既有 `roboFaceReady=false` 重置逻辑。

4. `src/protocol/CommandReceiver.h`  
   新增严格解析函数 `parseFaceCommand(...)` 与 `#FACE,` / `#FACE?` 分支；成功时调用 `roboFaceApplyCustom()` / `roboFaceResetCustom()`，填 `pendingFaceAck`。

5. `src/connectivity/Notifications.h`  
   在现有 ACK 段追加 `pendingFaceAck` 的 notify 发送。

## 6. iOS 改动（3 个文件，无新文件）

1. `NaviBridge.swift`  
   - `@Published` 当前合成参数（base/v/a/motion/mask），默认未启用态。
   - `sendFace(base:v:a:motion:mask:)`：校验范围后 `BleLink.shared.send("#FACE,...")`；不发乐观更新。
   - `sendFaceReset()` / `queryFace()` / `faceReply(...)`：解析 ACK 并以固件值为准。
   - 表情组状态：`@Published var faceGroup: [FaceSpec]`、`faceGroupIntervalMs`（默认 3000）、`faceGroupPlaying`。`FaceSpec` 为 `base/v/a/motion/mask` 的小结构体（同文件内定义）。
   - `addCurrentFaceToGroup()` / `removeFace(at:)` / `startFaceGroup()` / `stopFaceGroup()`：播放用 `Timer` 按间隔逐条发 `#FACE`；最后一条发完后自动 `stopFaceGroup()`；`scenePhase` 进后台或 BLE 断连时立即停表并下发 `#FACE,X`（iOS 后台 Timer 会被挂起，不能依赖后台播放）。

2. `MotoNavApp.swift`  
   在 ACK 分发链加 `if p.first == "FACE" { NaviBridge.shared.faceReply(p); return }`。

3. `ScreenSettings.swift`  
   - 设置页枚举加 `faceSynth` case，补标题/摘要/图标三处 switch。
   - 同文件新增 `FaceSynthSettings` 视图：基础表情 Picker（23 项，中文标签）、V 与 A 两个 Slider（-100~100）、「应用到圆屏」「加入表情组」「恢复自动」按钮；下方表情组列表（可删除单条）+ 播放间隔输入 + 「播放一组 / 停止」按钮；底部说明“固件 ACK 为权威、不持久化；进后台自动停止播放”。
   - `ContentView.swift` 的详情页 switch 加 `case .faceSynth: FaceSynthSettings()`（一行）。

## 7. 影响评估

- 不改 vendored `robot_face/` 任何文件；7 个 core TU 与 CMake 不变。
- 不改表盘编号/NVS/洗牌逻辑；屏保、巡航、校时链路零影响。
- RAM 增量：固件侧 6 个静态标量 + 1 个 String ACK，忽略不计；30fps 与 3× blit 不变。
- 表情组不增加固件状态机与 BLE 单包长度；代价是 App 端 Timer 仅前台有效，进后台必须收尾。
- 风险点：ACK 与状态机冲突——固件收到命令时若正处于屏保，屏保仍在最上层绘制；本方案不打断屏保，用户下一次人为操作退出屏保后即见合成表情（验收需覆盖）。

## 8. 验收步骤（用户本地 build + flash + Xcode）

1. 连接认证后进入设置 → 表情合成，选“爱心”并把 V/A 拖到不同位置，点应用。
2. 圆屏自动切到表情表盘并立即显示合成脸；继续调 V/A，表情即时变化。
3. App 收到 ACK，显示值与固件一致；非法输入（超范围）不改状态。
4. 点「恢复自动」后回到 neutral 待机 + 随机插播节奏。
5. 调出 3 个不同合成表情加入表情组，设间隔 3s 点播放：圆屏依次显示三个表情，播完自动恢复自动轮播；中途停止/切后台立即恢复。
6. 在合成态触发闲时屏保，退出后仍显示合成表情；重启固件后回到默认自动轮播。
7. 不影响 `#DIAL,10`、表盘选择器缩略图、自动关机与巡航。

## 9. 回滚

删除 `#FACE` 命令分支、`pendingFaceAck` 与通知发送、HomePage 合成状态与函数、iOS 三处接线；vendored 库与 CMake 不动。
