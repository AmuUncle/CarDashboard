# LOG-2026-12-11 板端主动退出巡航（T-092 / PLAN-069）

- 级别：B
- 状态：已实施，待用户本地验收
- 关联方案：`docs/plans/PLAN-069-cruise-exit-from-device.md`

## 需求与决策

用户反馈进入巡航后开发板侧无法主动退出，只能手机端退出。经交互确认：

1. 板端入口 = 巡航页**长按屏幕 3s**，圆环实时显示进度，松手/移动即取消；
2. **不要**二次确认（长按本身即防误触）；
3. 板子退出后**同步 App** 结束本次巡航会话，避免两端状态打架。

## 根因

巡航是双份状态：板子 `cruiseOn`/`inNav` + App `NaviBridge.cruising`。此前唯一完整退出路径是 App 发 `C` → `resetNavState()`。`#z,0` 只清 `cruiseOn` 不清 `inNav`、不回首页，单独使用会让板子卡在半巡航态。BOOT 键三档（夜景/触屏锁/唤醒）已占满；表盘长按选择器被 `!inNav` 挡住，巡航态该手势空闲。

## 改动（8 文件）

### 固件（6）

| 文件 | 改动 |
|---|---|
| `src/core/DeviceContext.h` | 新增 `float cruiseExitHold`（0~1 进度）与 `bool cruiseExitFired`（本次触摸已触发锁） |
| `src/core/FunctionDeclarations.h` | 声明 `cruiseExit()`、`drawCruiseExitProgress(float)` |
| `src/pages/IncomingCall.h` | `touchPoll` n>0 分支插入长按判定（cruiseOn && page==0 && 无 call/pair/fx/slide && 未锁屏 && 位移<12），满 3s 调 `cruiseExit()`；表盘选择器判定加 `!cruiseExitFired` 互斥；松手分支清零两量 |
| `src/pages/NavigationPage.h` | 新增 `drawCruiseExitProgress(float p)`，`drawCruiseDashboard()` 末尾在两套布局之上叠加 |
| `src/protocol/CommandReceiver.h` | 新增 `cruiseExit()`：`stopArriveFx`+`progReset`+`resetNavState`+`cruiseRoadResetScroll`+`drawWaiting`+`pendingEvt="T,CE"` |
| `src/power/DeviceControlRuntime.h` | `controlCancelGestures()` 清零长按两量（来电/唤醒/休眠打断路径） |

### iOS（2）

| 文件 | 改动 |
|---|---|
| `MotoNavApp.swift` | `onNotify` 的 `T,` switch 加 `case "CE": NaviBridge.shared.cruiseEndedByDevice()` |
| `NaviBridge.swift` | 新增 `cruiseEndedByDevice()`：`if !cruising return` 幂等 → `endCruiseQuietly()` → `resetState()` → `info="巡航已由圆屏结束"`；**不回发 `C`** |

## 实施修订（与方案伪代码的两处偏差，已回填 PLAN-069）

1. **绘制 API 与半径**：工程没有 `gfx->drawArc`；`fillRingBand` 的 RingLUT 只覆盖半径 212~236，画内圈会空白。改用 `fillAnnulus`（整圈暗灰轨道）+ `arcBand`（进度弧，每 120° 分段，顶部 0° 起顺时针）。半径由原拟 150~162 收到 **126~138**：150~162 顶部 y≈71~83 会压到路名胶囊/限速牌（y<88）；126~138 顶部 y≈95~107、底部 y≈359~371 避开里程胶囊（y>=390），且不与中心车速大字（r<97）相交。长按期间用 `dimRect` 压暗车速区再画环与文字，每帧全清重绘无残影。
2. **fired 锁保留到松手**：`cruiseExit()` 内若清 `cruiseExitFired`，因 `resetNavState()` 已使 `inNav=false`，同一根手指继续按住会被表盘长按选择器（条件 `!inNav`）误触发。故 `cruiseExit()` 只清 `cruiseExitHold`，`cruiseExitFired` 保留到 `touchPoll` 松手分支再清。

## 静态自检

- 全局量 `cruiseExitHold`/`cruiseExitFired` 在按下重算、松手、`controlCancelGestures`、来电/配对/特效打断四条路径均正确清零，无残留误退出；
- 长按判定含 `cruiseOn && page==0 && !locked && 位移<12`，与表盘选择器（`!inNav`+`!cruiseExitFired`）、来电接听（`callOn`）三态互斥；
- `cruiseExit()` 走 `resetNavState()` 完整清理（不止清 `cruiseOn`），`drawWaiting()` 回首页表盘；
- 圆环落在 r<233 安全区，不与红环/车速/胶囊打架；每帧全清无残影；
- `T,CE` 不与 `T,W/A/M/P` 冲突，App switch 分支完整，`cruiseEndedByDevice()` 不回发 `C`；
- 新函数声明进 `FunctionDeclarations.h`；无临时诊断代码残留；颜色均 RGB565（C_TRACK/C_CYAN/C_WHITE）；
- **助手未编译、未烧录**（项目铁律），全部改动仅静态检查。

## 待用户本地验收（PLAN-069 §8）

1. 巡航页长按出现进度环随时间增长；<3s 松手进度消失、画面无变化；
2. 满 3s 立即回首页表盘（非半巡航态），手指续按不重复触发、不误弹表盘选择器；
3. App 同步退出：按钮回「开始巡航」、控制卡未巡航态、模拟器停止、info 显示「巡航已由圆屏结束」；
4. 未连手机时长按退出仍生效；
5. 触屏锁定时长按无效；长按中来电解锁滑动均不误退；
6. 两种巡航布局下环与提示位置合理、无残影黑块。

---

# 改版：BOOT 短按确认框（T-093 / PLAN-070，2026-12-11 14:18）

用户反馈长按 3s 进度环方案「效果不好」，改为巡航页**短按 BOOT 弹确认框、点击大确认按钮才退出**；T-092 长按方案整体移除（标「已取消」，但其 iOS 侧 T,CE 同步成果被本方案复用）。详见 `docs/plans/PLAN-070-cruise-exit-boot-confirm-dialog.md`。

## 最终交互
- 巡航页短按 BOOT → 弹出确认弹层（全屏黑罩+居中卡片+警示图标+「结束巡航？」+两行说明+**单个大确认按钮 210×56px**）；
- 仅点「确认退出」才真正退出（走 `cruiseExit()`→`resetNavState()`+`drawWaiting()`+`T,CE`）；
- 取消三途径：再按一次 BOOT（toggle）/ 10s 超时自动取消 / 点卡片外遮罩；卡片内非按钮区不响应防误关；
- 弹层期间触屏锁/来电/唤醒 → `controlCancelGestures()` 清弹层直接消失；
- 仅巡航页覆盖 BOOT 短按（弹框），其他页短按仍是夜景切换；锁屏态不弹框（保留夜景原语义）。

## 改动固件 7 文件（iOS 零改动）
1. `DeviceContext.h`：删 `cruiseExitHold/cruiseExitFired`；加 `cruiseExitConfirm/cruiseExitConfirmAt/CE_CONFIRM_TIMEOUT(10000)/CE_BTN_W(210)/CE_BTN_H(56)`；
2. `DeviceControls.h`：`bootPoll(held,now,allowTunnel=true)`，巡航页传 false 跳过夜景翻转；
3. `DeviceControlRuntime.h`：`controlBootTick` 用 `onCruise(cruiseOn&&page==0&&!asleep&&!locked)` 判 event1→toggle 弹层+计时；`controlCancelGestures` 清弹层；
4. `IncomingCall.h`：删长按状态机与选择器 `!cruiseExitFired`；松手拦截确认按钮命中(x=CX±105,y=CY+34~90)+遮罩外取消；拖动时 `dragAbort()`；
5. `NavigationPage.h`：删进度环，加 `drawCruiseExitDialog()`（全屏 `blend565` 黑罩+卡片+大按钮），帧首 10s 超时、帧尾叠加；
6. `CommandReceiver.h`：`resetNavState()` 内清弹层（覆盖 App 发 C 与板端确认两条路径）；
7. `FunctionDeclarations.h`：`drawCruiseExitProgress` 声明改 `drawCruiseExitDialog`。

## 实施修订 3 处
- `dimRect` 的 r=0 圆角算法跳过内部像素、画不了实心 → 遮罩改直接遍历 framebuffer 做 `blend565(C_BLACK,px,96)`；
- 清弹层从 `cruiseExit()` 移到 `resetNavState()`，避免 App 发 C 分支残留；
- `onCruise` 排除 locked，锁屏态短按 BOOT 不弹点不了的框、保留夜景语义。

## 静态自检
旧符号全局零残留；绘制/命中坐标一致（CX±105、CY+34~90）；`blend565/aaDisc/C_GREY/page/cruiseOn` 均可见；RGB565 无 24 位色；**助手未编译未烧录**。待用户本地 `idf.py -p COM3 flash monitor` 按 PLAN-070 §8 六项验收。

---

# 修复：确认按钮点击无响应（T-093，2026-12-11 14:51）

用户烧录后反馈：巡航页短按 BOOT 能弹出确认框，但点击「确认退出」按钮没反应。

**根因**：确认按钮的触摸命中判定（`IncomingCall.h` 松手分支）直接用触摸芯片返回的原始坐标 `touchX0/touchY0` 与画布坐标 `CX±105 / CY+34~90` 比较。但硬件安装导致触摸坐标 X/Y 双向翻转（`TOUCH_FLIP_X=1`、`TOUCH_FLIP_Y=1`，另有 `screenRot` 旋转），所有绝对坐标点击命中都必须先经 `antiBurnTouchCompensate` + `touchVectorToCanvas` 转成画布坐标。确认按钮画在画布下半部 `y≈267~323`，原始触摸 y 却是翻转后的 `≈171`，永远落不进命中区，点击被当成「卡片内非按钮区」忽略——表现就是"点了没反应"。

**修复**：在命中判定前按项目统一范式转换坐标：

```cpp
int hx = touchX0, hy = touchY0;
antiBurnTouchCompensate(hx, hy);
float cdx = hx - CX, cdy = hy - CX;
touchVectorToCanvas(cdx, cdy);
hx = lroundf(CX + cdx); hy = lroundf(CX + cdy);
const bool inConf = hx >= CX-105 && hx <= CX+105 && hy >= CY+34 && hy <= CY+90;
const bool inCard = hx >= CX-128 && hx <= CX+128 && hy >= CY-96 && hy <= CY+96;
```

`still` 位移判定用 `abs(touchX1-touchX0)`，翻转不改变绝对值，无需转换。改动仅 `IncomingCall.h` 一处；PLAN-070 §4.5 已回填实施修订。

**经验**：板端任何绝对坐标点击热区都不能跳过坐标转换；此前 T-092 长按方案只判位移量、无坐标命中，故未暴露；T-093 改为确认框引入坐标命中才触发。T-093 仍待用户重新烧录验收。
