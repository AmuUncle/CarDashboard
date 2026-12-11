# PLAN-070 板端退出巡航改版：BOOT 短按弹确认框（替代 PLAN-069 长按方案）

- 日期：2026-12-11
- 级别：B（固件交互重构 + BLE 通知复用；iOS 侧零改动）
- 关联任务：T-093（替代 T-092）
- 状态：方案待用户确认（尚未实施，助手不编译/不烧录）

---

## 1. 目标与背景

PLAN-069 / T-092 已实施「巡航页长按屏幕 3s + 圆环进度退出」，但用户反馈**效果不好**。本方案改为：**巡航界面短按 BOOT 键 → 弹出确认弹层 → 触摸大号「确认退出」按钮才退出**。弹层**只有一个确认按钮**（用户 14:18 要求放大、不要取消按钮，避免难操作）。取消有三种途径：再按一次 BOOT、**超时 10s 未确认自动取消**、**点击遮罩外区域取消**。

保留 PLAN-069 里所有已验证的基础设施——`cruiseExit()` 统一退出、BLE `T,CE` 通知、iOS `cruiseEndedByDevice()` 同步清理——**iOS 侧完全不动**，只改固件交互层。

## 2. 用户已确认的决策

| # | 决策点 | 结论 |
|---|---|---|
| 1 | 触发方式 | **巡航界面短按 BOOT**（<1.2s 那档），弹出确认框；点「确认退出」才真正退出 |
| 2 | 夜景切换冲突 | **仅巡航页覆盖**：巡航页短按 BOOT = 弹确认框，不再切夜景；非巡航页短按仍是夜景切换（T-074 语义保留） |
| 3 | 旧长按方案 | **移除长按 3s 进度环**：删掉 T-092 引入的 `cruiseExitHold/cruiseExitFired` 与 `drawCruiseExitProgress()`，两套不并存 |
| 4 | 取消方式 | **三种**：①再按一次 BOOT（toggle） ②**超时 10s 未确认自动取消** ③**点击遮罩外区域取消**（用户 14:14 追加） |
| 5 | 按钮设计 | **只要一个确认按钮、不要取消按钮**，且按钮尽量大（用户 14:18 追加，避免难操作）；取消走上述三种途径 |
| 6 | 弹层期间触屏锁 | 弹层开着时若触屏锁定/来电/唤醒等打断，弹层直接消失返回巡航（用户 14:18 确认） |

## 3. 现状链路（改动前）

| 位置 | 现状 |
|---|---|
| `DeviceControls.h:46-63` | `bootPoll()` 短按(<1200ms 松开)=内部 `tunnel=!tunnel; physicalChange()` 后返回 1；长按(≥1200ms)=返回 2 触屏锁；休眠中按下=返回 3 唤醒 |
| `DeviceControlRuntime.h:31-37` | `controlBootTick()` 只处理 event==2（锁）/3（唤醒）；**event==1 未接管**，夜景翻转由 `bootPoll` 内部自包含完成 |
| `IncomingCall.h:76-82` | 主页表盘长按选择器：`!inNav` 挡住巡航态；带 `!cruiseExitFired` 互斥（本方案移除） |
| `IncomingCall.h:83-95` | PLAN-069 长按退出状态机（本方案整段删除） |
| `IncomingCall.h:107-133` | 触摸松手分支：依次判定 music/gInstrument/weather tap，再 `dragEnd()`；弹层按钮命中需插在此处 |
| `NavigationPage.h:183-205` | `drawCruiseExitProgress()` 进度环（本方案整段删除） |
| `NavigationPage.h:210-231` | `drawCruiseDashboard()` 每帧全清重绘：贴背景→红环→`drawStatus()`→layout0/1→叠加层→`needFlush=true` |
| `CommandReceiver.h` | `cruiseExit()` 已实现：完整 `resetNavState()` + `drawWaiting()` + 发 `T,CE`（复用，不动） |
| iOS `MotoNavApp.swift` / `NaviBridge.swift` | `case "CE"` + `cruiseEndedByDevice()` 已实现（复用，不动） |

## 4. 设计方案

### 4.1 总体思路

移除长按交互，改为 BOOT 短按驱动的一个**两态确认弹层**（开/关）。`cruiseExit()` 与 iOS 同步链路完全复用。核心改动三块：①BOOT 短按在巡航页改走弹层 toggle；②新增弹层绘制叠加层（**单个大确认按钮**）；③触摸松手拦截确认按钮命中 + 遮罩外区域取消。

### 4.2 全局变量（`DeviceContext.h`）

删除 `cruiseExitHold` / `cruiseExitFired`，新增：

```
bool cruiseExitConfirm = false;          // 巡航退出确认弹层是否显示
unsigned long cruiseExitConfirmAt = 0;    // 弹层打开时刻，用于 10s 超时自动取消
#define CE_CONFIRM_TIMEOUT 10000          // 超时毫秒数（用户确认 10s）
```

确认按钮命中区用坐标常量（放 `NavigationPage.h` 顶部，`IncomingCall.h` 通过移动计算访问）：

```
#define CE_BTN_W 210    // 大按钮宽 210px（用户要求尽量大、好操作）
#define CE_BTN_H 56     // 高 56px
// 命中区：x = CX-105 ~ CX+105, y = CY+34 ~ CY+90
```

单个按钮居中于圆心下方，宽 210×高 56px，四角距圆心约 sqrt(105²+90²)=138px <233，稳落圆形安全区。卡片加宽到 x=CX-128~CX+128 以容纳大按钮。

### 4.3 BOOT 短按覆盖（`DeviceControlRuntime.h` 的 `controlBootTick()`）

给 `bootPoll` 增加 `allowTunnel` 参数，默认 true 保持其他调用（含 native 回归测试）不变：

```
int bootPoll(bool held,uint32_t now,bool allowTunnel=true) {
  ...
  if(!bootConsumed) { if(allowTunnel){ tunnel=!tunnel; physicalChange(); } return 1; }
  ...
}
```

`controlBootTick()` 里按页面决定是否允许夜景翻转，并在巡航页把 event==1 转成弹层 toggle：

```
const bool onCruise = cruiseOn && page == 0 && !deviceControls.asleep && !deviceControls.locked;
const int event = deviceControls.bootPoll(digitalRead(0)==LOW, millis(), /*allowTunnel=*/!onCruise);
if (event) idlePowerOffReset(&idlePowerOffTimer, millis());
if (event == 1 && onCruise) {
  cruiseExitConfirm = !cruiseExitConfirm;   // 再按一次 BOOT = 取消
  if (cruiseExitConfirm) cruiseExitConfirmAt = millis();   // 每次打开都重新计时
  controlWakeFrame = true;
}
if (event==2){ controlCancelGestures(); ... }   // 长按锁屏：controlCancelGestures 会清弹层
if (event==3){ controlWake(); }
```

要点：
- 巡航页短按**不翻转 tunnel**、不 `physicalChange()`，夜景不受影响；非巡航页行为完全不变。
- 弹层开着时再次短按 BOOT → `!cruiseExitConfirm` = false，弹层关闭，返回巡航。
- 长按 1.2s 仍锁屏，`controlCancelGestures()` 会一并清弹层（见 4.6）。

### 4.4 确认弹层绘制（新增 `drawCruiseExitDialog()`，放 `NavigationPage.h`）

在 `drawCruiseDashboard()` 末尾（layout0/1 之后、`needFlush=true` 之前）叠加，并在开头处理 10s 超时：

```
if (cruiseExitConfirm && millis() - cruiseExitConfirmAt >= CE_CONFIRM_TIMEOUT) {
  cruiseExitConfirm = false;                 // 超时自动取消，下面全清重绘自然消失
}
...
if (cruiseExitConfirm) drawCruiseExitDialog();
```

> 超时检测放绘制帧首：巡航页每帧全清重绘（`drawCruiseDashboard()` 在巡航态持续调用），无需额外 tick。`cruiseExitConfirmAt` 每次打开时重置（见 4.3），关闭时不清除也无害（下次打开会重设）。

绘制内容（全部 RGB565、每帧全清重绘、无局部擦除）：

1. **整屏压暗（实施修订）**：方案原拟 `dimRect(0,0,466,466,0,128)`，但 `dimRect` 的 r=0 圆角算法会把内部像素全判为角外而跳过，画不出实心矩形。改为直接遍历 framebuffer 做 `blend565(C_BLACK, px, 96)`（约 62% 黑罩），与 `dimRect`/`CruiseGlow::overlay()` 同性质——非擦除、每帧全清后叠加。`blend565` 定义在 `ProgressRings.h`（include 顺序在本文件之前），可见。
2. **卡片**：`gfx->fillRoundRect(CX-128, CY-96, 256, 192, 12, RGB565(24,26,30))` 深色圆角底；`drawRoundRect(..., RGB565(90,96,104))` 细描边。
3. **警示图标**：圆心上方 `CY-62` 处 `fillCircle(CX, CY-62, 19, RGB565(255,170,40))` + `printCentered("!", CX, CY-62, 2, C_BLACK)`（琥珀警示色）。
4. **标题**：`cnTextCentered(cn24, "结束巡航？", CX, CY-20, C_WHITE)`。
5. **说明两行**：`cnTextCentered(cn24, "结束后返回表盘主页", CX, CY+8, C_GREY, 0.72f)`；`cnTextCentered(cn24, "并同步手机停止导航", CX, CY+28, C_GREY, 0.72f)`。
6. **唯一确认按钮（大）**：`fillRoundRect(CE_BTN_X0, CE_BTN_Y0, CE_BTN_W=210, CE_BTN_H=56, 10, RGB565(200,52,48))` + `cnTextVisualCenter(cn24, "确认退出", CX, CE_BTN_Y0+CE_BTN_H/2, C_WHITE, 1.0f)`。

> **几何宏（2026-12-11 用户调位后重构）**：卡片/按钮坐标统一抽到 `DeviceContext.h` 的 `CE_CARD_X0/Y0/W/H`、`CE_BTN_X0/Y0/W/H`，**绘制（NavigationPage）与命中（IncomingCall）共用同一组宏**，以后调位置只改宏一处，杜绝两处不同步。当前值（用户手动调位后）：卡片 `CX-128, CY-96, 256×232`（底 CY+136），按钮 `CE_BTN_Y0=CY+54`（原 CY+34 下调 20px，底 CY+110），感叹号 `CY-62` 圆 + `CY-42` 字（字号 3）。按钮命中区 x=CE_BTN_X0~+210, y=CE_BTN_Y0~+56。
>
> 卡片上方空间放图标/标题/说明，下方一整块留给大按钮；用户明确不要取消按钮。坐标实施时按实际字号微调，文字不与按钮重叠、全部落在 r<233 圆内；颜色一律 RGB565。

### 4.5 触摸按钮命中（`IncomingCall.h` 的 `touchPoll()`）

在松手分支（`touchDown=false` 之后、music/gInstrument/weather tap 之前）插入弹层拦截：

```
if (cruiseExitConfirm) {
  if (abs(touchX1-touchX0) < 36 && abs(touchY1-touchY0) < 36) {
    // ★ 触摸芯片原始坐标 → 画布坐标（TOUCH_FLIP_X/Y=1 + 可选旋转）
    int hx = touchX0, hy = touchY0;
    antiBurnTouchCompensate(hx, hy);
    float cdx = hx - CX, cdy = hy - CX;
    touchVectorToCanvas(cdx, cdy);
    hx = lroundf(CX + cdx); hy = lroundf(CX + cdy);
    // 命中区用 CE_BTN_*/CE_CARD_* 宏，与绘制共用同一组坐标（见 DeviceContext.h）
    const bool inConf = hx >= CE_BTN_X0 && hx <= CE_BTN_X0+CE_BTN_W && hy >= CE_BTN_Y0 && hy <= CE_BTN_Y0+CE_BTN_H;
    const bool inCard = hx >= CE_CARD_X0 && hx <= CE_CARD_X0+CE_CARD_W && hy >= CE_CARD_Y0 && hy <= CE_CARD_Y0+CE_CARD_H;
    if (inConf) {
      cruiseExitConfirm = false;
      cruiseExit();                      // 唯一确认按钮：复用统一退出（含 T,CE 同步）
    } else if (!inCard) {
      cruiseExitConfirm = false;         // 点卡片外遮罩区域 → 取消
      needFlush = true;
    }
    // 点卡片内非按钮区（标题/说明/图标）不响应，防误关
  }
  dragAbort();                           // 弹层期间禁止换页
} else if (dialPickerActive) { ...原有逻辑... }
```

> **实施修订（2026-12-11，点击确认无响应 bug）**：初版直接用原始 `touchX0/touchY0` 与画布坐标 `CX±105` 比较，导致点击确认按钮无反应——屏幕 X/Y 双向翻转（`TOUCH_FLIP_X/Y=1`），按钮画在画布下半部 `CY+34~90≈267~323`，但芯片读出的原始 y≈171，永远落不进命中区。必须与 `musicButtonAt`/`gInstrumentTap` 一致，先做 `antiBurnTouchCompensate` + `touchVectorToCanvas` 转成画布坐标再判定。`still` 位移判定用绝对值、不受翻转影响，无需转换。

同时在 `n>0` 的拖动分支里，弹层开着时用 `dragAbort()` 替代 `dragMove()`：

```
} else if (callOn || pairOn || touchEat || fxOn || cruiseExitConfirm) dragAbort();
else dragMove(...);
```

> 弹层期间 `pendingEvt = "T,P,..."`（按下即发）仍会发给 App，但 App 的 `T,P` 分支无副作用（`T,W/A/M` 才处理），无需特别屏蔽。

### 4.6 打断清理（`DeviceControlRuntime.h` 的 `controlCancelGestures()`）

把 T-092 的 `cruiseExitHold/cruiseExitFired` 清零改为 `cruiseExitConfirm = false`，覆盖来电/配对/唤醒/休眠/触屏锁等所有打断路径。这样弹层不会在界面切换后残留。

### 4.7 移除 T-092 长按残留（逐文件）

| 文件 | 删除内容 |
|---|---|
| `DeviceContext.h` | `cruiseExitHold` / `cruiseExitFired` 两行 |
| `FunctionDeclarations.h` | `drawCruiseExitProgress()` 声明（保留 `cruiseExit()`） |
| `IncomingCall.h` | 选择器条件里的 `!cruiseExitFired`；长按状态机整段（83-95）；松手清零行（115） |
| `NavigationPage.h` | `drawCruiseExitProgress()` 整段（183-205）；`drawCruiseDashboard()` 里的 `if(cruiseExitHold>0)` 叠加调用 |
| `CommandReceiver.h` | `cruiseExit()` 内 `cruiseExitHold = 0;` 行（及注释） |
| `DeviceControlRuntime.h` | `controlCancelGestures()` 内长按清零行（改为 `cruiseExitConfirm=false`） |

删除后用全局搜索确认 `cruiseExitHold` / `cruiseExitFired` / `drawCruiseExitProgress` **零残留**。

> 实施修订：清弹层 `cruiseExitConfirm=false` 放在 `resetNavState()` 内（而非只在 `cruiseExit()`），这样 App 发 `C`（line 240 也调 `resetNavState()`）与板端确认两条清理路径都能清掉弹层，避免只走其一残留。

### 4.8 iOS 侧（零改动）

`MotoNavApp.swift` 的 `case "CE"` 与 `NaviBridge.swift` 的 `cruiseEndedByDevice()` 已在 T-092 实施，本方案完全复用，不新增/不修改任何 iOS 代码。

## 5. 影响面与不改动项

**改动文件清单（全部固件，7 个）：**

| 文件 | 改动 |
|---|---|
| `src/core/DeviceContext.h` | 删长按两变量、加 `cruiseExitConfirm` |
| `src/power/DeviceControls.h` | `bootPoll` 加 `allowTunnel` 参数（默认 true） |
| `src/power/DeviceControlRuntime.h` | `controlBootTick` 拦截巡航短按 + `controlCancelGestures` 清弹层 |
| `src/pages/IncomingCall.h` | 删长按状态机 + 弹层按钮命中 + 拖动拦截 |
| `src/pages/NavigationPage.h` | 删进度环 + 新增 `drawCruiseExitDialog()` + 帧尾叠加 |
| `src/protocol/CommandReceiver.h` | `cruiseExit()` 删长按变量清零 |
| `src/core/FunctionDeclarations.h` | 删进度环声明、视需要加弹层绘制声明 |

**不改动**：iOS 两端文件、`cruiseExit()` 主体、`T,CE` 通知、`#z,1/#z,0` 命令、长按 1.2s 触屏锁、BOOT 唤醒、表盘选择器、滑动换页、两套巡航布局数据绘制、地图/栅格生命周期、GPS 遥测。

## 6. 边界场景

| 场景 | 处理 |
|---|---|
| 弹层开着时再按 BOOT 短按 | toggle 关闭，返回巡航（用户确认的取消方式） |
| 弹层开着时点卡片外遮罩区域 | 关弹层，返回巡航（位移<36 视为点击；卡片内非按钮区不响应防误关） |
| 弹层开着超 10s 无任何操作 | 帧首检测超时自动关闭，返回巡航；中途若再按 BOOT 开关弹层则重新计时 |
| 弹层开着时触屏锁/来电/唤醒 | `controlCancelGestures()` 清弹层，直接消失返回原界面（用户 14:18 确认） |
| 弹层开着时长按 BOOT 1.2s | 触屏锁路径 `controlCancelGestures()` 清弹层，进入锁屏 |
| 弹层开着时来电/配对/到达特效 | `controlCancelGestures()` 清弹层，显示来电/配对/特效页 |
| 弹层开着时滑动屏幕 | `dragAbort()`，不换页、不误关弹层 |
| 未连手机时确认退出 | `cruiseExit()` 本地独立完成，`T,CE` 发不出，不影响板端 |
| App 侧先退出（发 `C`） | 板子 `resetNavState()` 时应一并清 `cruiseExitConfirm`（在 `cruiseExit()` 与 `C` 分支共用清理处加一行，避免弹层残留） |
| 巡航页短按 BOOT 但触屏锁已开 | `onCruise` 排除 `deviceControls.locked`，锁屏态短按 BOOT **保持夜景切换原语义**（不弹框）；用户需先长按 BOOT 解锁再退出 |
| 弹层开着时被触屏锁打断 | `controlCancelGestures()` 清弹层直接消失（用户 14:18 确认）；不会因触摸禁用留下点不了的框 |

## 7. 自检项（实施后逐条核对）

- [ ] `cruiseExitHold` / `cruiseExitFired` / `drawCruiseExitProgress` 全局搜索零残留
- [ ] `bootPoll` 新增参数有默认值，其他调用点（含 native 测试）不受影响；`physicalChange()` 在非巡航页仍执行
- [ ] 巡航页短按 BOOT 不切夜景（tunnel 不变），弹层 toggle 正确；非巡航页短按仍是夜景切换
- [ ] 弹层期间 `dragAbort()` 生效，滑动不换页；按钮命中区坐标与绘制坐标一致
- [ ] 弹层只有一个大确认按钮（210×56px）、无取消按钮；三种取消途径齐全且互斥正确：再按 BOOT / 10s 超时 / 点遮罩外；超时计时每次打开重置，卡片内非按钮区不误关
- [ ] 确认后走 `cruiseExit()` 完整 `resetNavState()` + `T,CE`，非半巡航态；iOS `T,CE` 链路零改动
- [ ] 所有打断路径经 `controlCancelGestures()` 清 `cruiseExitConfirm`，弹层无残留
- [ ] 颜色均 RGB565、新函数声明/前向可见、无临时诊断代码、**助手不编译/不烧录**

## 8. 验收项（用户本地）

1. 巡航中短按 BOOT → 弹出确认框（遮罩+标题+**一个大号确认按钮**），**夜景不切换**；按钮够大易点。
2. 三种取消都回到巡航：再按一次 BOOT、点卡片外遮罩区域、静置 10s 超时自动关闭。
3. 点「确认退出」→ 板子回首页表盘（非半巡航态）；手机 App 同步结束巡航。
4. 非巡航页短按 BOOT → 仍是夜景切换（T-074 语义保持）；长按 1.2s 仍是触屏锁。
5. 弹层开着时滑动/来电/配对/到达特效/触屏锁 → 弹层直接消失返回原界面，无误退出、无换页；超时途中重按 BOOT 会重新计时。
6. 未连手机时确认退出仍生效（本地清理独立）；两种巡航布局下弹层位置合理、无残影/黑块。
