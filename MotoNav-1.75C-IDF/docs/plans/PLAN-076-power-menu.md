# PLAN-076 电源键长按系统菜单（重启 / 关机）

| 项 | 内容 |
|---|---|
| 编号 | PLAN-076 / T-099 |
| 日期 | 2026-12-11 |
| 级别 | B（全局弹层 + 硬件按键语义 + 触摸命中坐标转换） |
| 状态 | 已实施待验收（2026-12-11 17:20） |
| 范围 | **只改固件**，iOS 零改动 |
| 铁律 | 助手不编译、不烧录；用户本地 `idf.py -p COM3 flash monitor` |

## 一、背景与现状

用户要求：长按 power 3s 弹出一个界面，只有几个按钮，点击执行操作。经两轮澄清后确定为 **重启 / 关机两个按钮**（锁定按钮用户明确去掉，锁定仍保留在 BOOT 键长按 1.2s）。全局任意页可弹；重启/关机需二次确认。

### 1.1 两颗物理按键的分工（现状）

| 按键 | 检测代码 | 现状行为 |
|---|---|---|
| BOOT（GPIO0） | `DeviceControls::bootPoll`（`DeviceControls.h:47`）、`controlBootTick`（`DeviceControlRuntime.h:31`） | 短按切夜景（巡航页弹退出确认）、长按 1.2s 锁定/解锁、休眠唤醒 |
| PWR（AXP2101 PMIC） | `AxpPowerKey`（`AxpPowerKey.h`）、`controlPowerKeyTick`（`DeviceControlRuntime.h:65`） | **只有短按** = 熄屏/唤醒；无软件长按语义 |

用户明确选 **PWR 键** 作为触发键。

### 1.2 三个动作的现成实现（本次只用两个）

| 动作 | 现成入口 | 说明 |
|---|---|---|
| 锁定 | `deviceControls.locked` 翻转 | **本次不用**（用户去掉） |
| 重启 | `delay(100); ESP.restart();`（`CommandReceiver.h:365`、`SerialConsole.h:199`） | 直接复用 |
| 关机 | `idlePowerOffShutdown()`（`Shutdown.h:5`、`SerialConsole.h:200`） | 直接复用：PMIC 断电 + 深睡回退 |

### 1.3 弹层现成范本

`drawCruiseExitDialog()`（`NavigationPage.h:241`）：全屏 `blend565(C_BLACK, px, 96)` 逐像素黑罩 + 居中卡片 + 矢量图标 + 按钮，帧尾叠加；几何宏 `CE_CARD_*/CE_BTN_*` 集中在 `DeviceContext.h:166-173`，绘制与命中共用。这是本方案的直接范本。

## 二、关键技术结论：PWR 长按 3s 怎么做

### 2.1 AXP2101 的按键硬件行为（查证 datasheet / X-Powers 排查指南）

PWRON 按下按时长分三段：

| 阶段 | 时长 | 行为 |
|---|---|---|
| 短按 IRQ | `IRQLEVEL`（寄存器 `0x27` bit5:4，可配 1/1.5/2/2.5s，默认 1s） | 达到该时长给一次 IRQ |
| 长按关机 | `OFFLEVEL`（`0x27` bit3:2，可配 4/6/8/10s，**默认 6s**） | **PMIC 主动断电**，RTC 不掉电，串口无打印，软件拦不住 |
| 超长按 | 16s | 硬件强制掉电（默认关闭，`0x10` bit2 配置） |

**硬约束**：用户要的"3s"落在 PMIC 长按关机窗口（默认 6s）之内，且软件拿不到"当前按住电平"的实时读数（`AxpPowerKey::poll` 只读 `0x49` 的按键 IRQ 标志位）。因此**不能用软件 `millis()` 精确计 3s**——软件只在按下/松开两个 IRQ 时刻被通知，中间无连续反馈。

### 1.2 现状的 IRQ 位（已确认可用）

`AxpPowerKey::begin` 使能 `0x41 |= 0x0c`，`poll` 读 `0x49 & 0x0c`，返回 `(status & 0x0c) == 0x08` 判为短按。即 **bit3(0x08) = PWRON 松开/短按中断** 已在用；bit2(0x04) 是按下沿等其它 PWRON 事件，当前被一并清标志但未用。

### 2.3 采用方案：硬件 IRQLEVEL 触发（不碰 OFFLEVEL）

**不在软件里计 3s**，改用 AXP2101 原生"中长按 IRQ"：

1. 在 `controlPowerKeyBegin()` 里把 `0x27` 的 `IRQLEVEL`（bit5:4）设为 **2.5s**（值 `0b11`），保持 `OFFLEVEL`（bit3:2）默认 6s 不变、超长按 bit2 不动。
   - 写寄存器采用读-改-写，只改 bit5:4，其它位保留。
2. 扩展 `AxpPowerKey` 增加"IRQLEVEL 到达"事件识别：`0x49` 对应 IRQLEVEL 的中断位（**实施时打日志确认具体 bit**——见 §6 待验证项）。
3. `controlPowerKeyTick()` 检测到到达 2.5s 的事件 → 置 `sysMenuOn=true` 弹菜单；同时**吞掉这一次按键**，避免随后松开又被判成短按触发熄屏。
   - 菜单弹出后用户松手（远早于 6s 关机阈值），不会触发 PMIC 关机。
   - 若用户一直按住超过 6s，PMIC 仍会强制关机——这是硬件行为，属预期边界，写入验收说明。

**为什么不选别的**：
- 软件 `millis()` 计时中途无 IRQ 反馈，拿不到"已按 3s"的可靠信号 → 弃用。
- 改 BOOT 键 → 用户已明确要 PWR，且 BOOT 长按锁定语义要保留 → 弃用。
- 把 OFFLEVEL 调小当触发 → 那会真关机，不是弹菜单 → 弃用。

> 时长是 **2.5s（硬件档上限）** 而非字面 3s。这是 AXP2101 能保证"弹菜单且远早于 6s 关机"的唯一可靠档位。若用户坚持精确 3s，需外部按键 GPIO（本板 PWRON 接 PMIC，无此条件），方案不成立——已在方案确认时向用户说明。

## 三、总体设计

### 3.1 状态机

```
任意页面，PWR 按住达 2.5s (IRQLEVEL IRQ)
        ↓ 吞掉按键，sysMenuOn=true
   ┌─────────────────────┐
   │  系统菜单（全局弹层） │  ← 全屏黑罩 + 卡片 + 两按钮
   │  [重启]  [关机]      │
   └─────────────────────┘
     点按钮           点卡片外 / 再长按 PWR
        ↓                    ↓
   二次确认层             sysMenuOn=false（取消）
   [确认][取消]
   确认↓
   ESP.restart() / idlePowerOffShutdown()
```

### 3.2 两级弹层

- **一级（菜单）**：标题「系统菜单」+ 副标题「长按电源键唤出」+ 重启/关机两按钮 + 底部提示「点按钮执行 · 点外围取消」。
- **二级（确认）**：点重启/关机后，弹出同款卡片，文案「确定重启？/ 确定关机？」+「确认」「取消」两按钮。取消返回一级菜单（不直接关，便于改选）。

### 3.3 几何（圆内安全区，CX=CY=233，半径 233）

| 元素 | 参数 | 四角距圆心（验算） |
|---|---|---|
| 卡片 | 260×240 居中 → x103..363, y113..353 | sqrt(130²+120²)=177 < 233 ✓ |
| 菜单-重启按钮 | 200×52，中心 (CX, CY−40) | 角距 max ≈ sqrt(100²+66²)=120 < 233 ✓ |
| 菜单-关机按钮 | 200×52，中心 (CX, CY+40) | 同源 ✓ |
| 确认-确认按钮 | 200×52，中心 (CX, CY+30) | ✓ |
| 确认-取消按钮 | 200×52，中心 (CX, CY+90) | sqrt(100²+147²)=178 < 233 ✓ |

颜色：菜单按钮重启=琥珀、关机=红（危险色醒目）；黑罩 `blend565(C_BLACK, px, 96)` 同巡航确认框。

## 四、固件改动清单（6 文件）

| 文件 | 改动 |
|---|---|
| `AxpPowerKey.h` | `poll()` 增返回值语义：区分「短按」与「IRQLEVEL 中长按」两类事件；`begin()` 配置 0x27 的 IRQLEVEL=2.5s（读-改-写，只动 bit5:4） |
| `DeviceControlRuntime.h` | `controlPowerKeyBegin()` 初始化 0x27；`controlPowerKeyTick()` 处理中长按事件 → 弹菜单并吞掉后续松开；短按逻辑保持原样 |
| `DeviceContext.h` | 新增 `sysMenuOn`、`sysMenuConfirm`（0=无/1=重启/2=关机）、`sysMenuAt`（超时基准）、菜单与确认层几何宏（绘制/命中共用） |
| `FunctionDeclarations.h` | 声明 `drawSysMenu()`、`sysMenuTap()`、`sysMenuCancel()`（照抄 `drawCruiseExitDialog` 位置 :229 附近） |
| `IncomingCall.h`（touchPoll 松手分支） | 加 `sysMenuOn` 优先分支：转画布坐标后命中一/二级按钮；点卡片外取消；菜单期间 `dragAbort()` 禁换页（照抄 `cruiseExitConfirm` 分支 :103-128） |
| `MotoNav.ino` | 帧尾（`screenSaverDraw` 之后、推屏之前，`controlDrawLock` 附近）叠加 `drawSysMenu()`；主循环检测菜单超时 |

新增绘制函数放哪里：`drawSysMenu()` 实现放在 `NavigationPage.h`（与 `drawCruiseExitDialog` 同处，复用同款黑罩/卡片范式），不新建文件。

## 五、执行动作与防护

| 动作 | 调用 | 防护 |
|---|---|---|
| 重启 | `delay(100); ESP.restart();` | 二次确认后才调；调用前关屏不必要（重启很快） |
| 关机 | `idlePowerOffShutdown()` | 二次确认后才调；函数内部已设 `powerOffPending`、关屏、PMIC 断电 + 深睡回退 |

- 两动作都在**触摸松手判定**里调用，不在绘制里调（绘制每帧执行，不能触发副作用）。
- 执行前先 `sysMenuOn=false`，避免重启前菜单残留。
- 来电 / 配对 / 屏保期间：`controlCancelGestures()`（来电/唤醒/休眠路径）需一并清 `sysMenuOn`，防止菜单卡死在状态里。

## 六、中断位查证（实施阶段静态完成，原待验证项已消解）

1. **AXP2101 IRQLEVEL 中断位：已静态查证，无需烧录试错**。查 X-Powers AXP2101 排查指南 + nanoFramework `Axp2101Irq` 枚举确认：
   - `0x49` INTSTS2：**bit3(0x08)=PowerKeyShortPress**（短按松开）、**bit2(0x04)=PowerKeyLongPress**（按住达 IRQLEVEL 时产生）。现有代码 `0x41|=0x0c` 早已同时使能两位、`(status&0x0c)==0x08` 只识别短按——即 bit2 一直是现成的长按中断，只是被当"未用标志"清掉。方案编写时误判为"语义未明待实测"。
   - `0x27` REG27：bit5:4=IRQLEVEL（00=1s/01=1.5s/10=2s/**11=2.5s**，POR=01）；bit3:2=OFFLEVEL（01=6s 关机，POR=01）；bit1:0=ONLEVEL。设 IRQLEVEL=0b11 即 2.5s 弹菜单。
   - 因此实现改为：`poll()` 返回事件码（0 无/1 短按/2 长按），`begin()` 读-改-写 0x27 bit5:4=0b11，**未加任何临时日志**（原 §6.1 的 `$LOG,2` 方案作废）。
2. **松开不误触发短按**：弹菜单后松手，确认不会调用 `powerShortPress()` 熄屏（已用 `sysMenuSwallowUntil` 时间窗吞掉尾随 ShortPress）。
3. **2.5s < 6s 关机窗口**：确认弹出菜单后正常松手不会 PMIC 断电（2.5s 弹菜单远早于 OFFLEVEL 6s）。
4. **恢复出厂默认**：0x27 是运行时寄存器（RAM），掉电恢复 POR 默认；每次开机 `controlPowerKeyBegin()`（`MotoNav.ino:273`）在 `AxpPowerKey::begin()` 里重配 IRQLEVEL=2.5s。

## 七、静态自检清单（实施时执行）

- [x] 只改固件 7 文件（方案正文写 6，绘制函数按 §四说明落在第 7 个 `NavigationPage.h`）；零 iOS / CMake / 协议 / pbxproj 改动
- [x] 0x27 读-改-写只改 bit5:4（IRQLEVEL=2.5s），OFFLEVEL(bit3:2) 与 ONLEVEL(bit1:0) 保持默认
- [x] `AxpPowerKey::poll` 改返回事件码(0/1/2)，唯一调用点 `controlPowerKeyTick` 已适配；原短按熄屏/唤醒语义保留
- [x] 菜单/确认层几何宏绘制与命中共用（SM_* 在 DeviceContext.h），圆内四角距圆心 max 153 < 233
- [x] 命中前 `antiBurnTouchCompensate` + `touchVectorToCanvas` 转画布坐标（项目铁律，见 T-093 踩坑）
- [x] 菜单期间 `dragAbort()` 禁换页（按住+松手两处）+ 排除表盘选择器长按（实施补修）；`controlCancelGestures()` 清菜单状态
- [x] 执行动作在松手判定里调用（`sysMenuTap`），不在绘制帧里调；执行前 `sysMenuCancel()` 清 `sysMenuOn`
- [x] 每帧全清重绘 + 帧尾叠加（drawSysMenu 在 screenSaverDraw 之后），无局部擦除；颜色全 RGB565
- [x] 新函数进 `FunctionDeclarations.h`；菜单状态变量在 DeviceContext.h 全局可见；无临时日志残留
- [x] 括号全平衡（7 文件）、`git diff --check` 干净；`DeviceContext.h` 的 `()` 差 -1 系原文件注释，HEAD 与 WORK 一致
- [x] **不编译、不烧录**（用户铁律）

## 八、验收清单（用户 build + flash 后）

1. 任意页面（主页/巡航/天气/音乐/来电/配对/屏保）长按 PWR 约 2.5s 都能弹出系统菜单。
2. 弹出后松手不熄屏、不关机；短按 PWR 仍是熄屏/唤醒（原行为零回归）。
3. 菜单只有「重启」「关机」两按钮；点「重启」弹二次确认→确认后设备重启；点「关机」弹二次确认→确认后断电/深睡。
4. 二次确认点「取消」返回一级菜单；点卡片外或再长按 PWR 关闭整个菜单。
5. 命中准确：点按钮执行对应动作，不因屏幕 X/Y 翻转错位（T-093 坑）。
6. 菜单期间滑动不换页；来电/唤醒/休眠能清掉菜单不残留。
7. 一直按住超过 6s 会 PMIC 强制关机（硬件边界，见 §2.1）——属预期，弹菜单后松手即可避免。
8. 掉电重启后 IRQLEVEL 由开机重新配置，长按仍能弹菜单（§6.4）。
9. 主页弹菜单后触摸按钮（>650ms 按住）不会误触发表盘选择器（实施中补修，见 §6.6）。
10. **锁定态（BOOT 长按已锁）长按 PWR 弹菜单时自动解锁**：菜单按钮可点（原状态触摸被 touchGate 吞掉点不到）；解锁保持，取消/超时菜单不自动恢复，需重新锁定走 BOOT 长按 1.2s（本次变更，见 §九 17:22）。

## 六.6 实施记录（2026-12-11 17:20）

落地时对方案做了三处精确化，用户三项决策（PWR 触发/全局任意页/重启关机二次确认、去掉锁定）与界面几何均不变：

1. **IRQLEVEL 中断位静态查证替代烧录试错**：方案 §6.1 原计划加临时 `$LOG,2` 实测 0x49 哪位置位。查证 X-Powers AXP2101 排查指南与 nanoFramework `Axp2101Irq` 后确认 bit2=LongPress、bit3=ShortPress 早已在 `0x41|=0x0c` 使能，bit2 只是被原 `poll()` 当未用标志清掉。故直接改 `poll()` 返回事件码识别长按，未加临时日志（无残留需清理）。
2. **菜单期间表盘选择器误触发（真实 bug，已修）**：`IncomingCall.h` 主页长按 650ms 弹表盘选择器的守卫原只看 `!dialPickerActive && page==0...`；菜单弹出后触摸按钮若按住超过 650ms 会同时弹选择器。已在守卫加 `!sysMenuOn` 排除。
3. **实际改动 7 文件**：方案 §四标题写"6 文件"但正文已说明绘制函数落 `NavigationPage.h`，实施按 7 文件计（AxpPowerKey / MotoNav.ino / DeviceContext / FunctionDeclarations / DeviceControlRuntime / IncomingCall / NavigationPage）。

长按关闭菜单走 `sysMenuOn=!sysMenuOn` toggle；菜单超时 15s（`SM_TIMEOUT`）；松手尾随 ShortPress 用 `sysMenuSwallowUntil` 时间窗吞掉，避免弹菜单/关菜单瞬间误熄屏。

## 九、变更记录

- 2026-12-11 17:05 方案落地。用户决策：PWR 键触发、全局任意页、重启/关机二次确认、**去掉锁定按钮**。
- 关键取舍：因 AXP2101 无"实时按压电平"且默认 6s 硬件长按关机，"3s 长按"改为硬件 IRQLEVEL 档位 2.5s 触发（唯一干净可靠路径），已向用户说明。
- 2026-12-11 17:22 变更（用户新需求，并入本任务）：**锁定态长按 PWR 弹菜单时自动解锁**。根因——`controlTouchGate`→`DeviceControls.touchGate` 在 `locked` 时吞掉全部触摸，而菜单命中 `sysMenuTap` 在该门控之后，故锁定态菜单按钮永远点不到。改法：`controlPowerKeyTick` 的 `pwrEvt==2` 分支打开菜单时若 `deviceControls.locked` 则置 false + `physicalChange()` 同步 App。用户决策：保持解锁（取消/超时菜单都不恢复），重新锁定仍走 BOOT 长按 1.2s。只改 `DeviceControlRuntime.h` 一处；静态自检 diff/括号/符号可见性全过；未编译未烧录。验收见 §八第 10 条。
