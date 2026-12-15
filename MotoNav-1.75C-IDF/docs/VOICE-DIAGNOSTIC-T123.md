# T-123 语音服务体检命令 `$VOICE`

用途：一条命令定位"喊了没反应"卡在语音链路的哪一环。用户反馈按 T-122 验收后显示/流畅性正常，但语音唤醒/指令"好像没反应"，故新增此命令，把链路拆成五段分别取证。

编译烧录由用户执行（助手只改代码，不提交、不编译、不烧录）。

> **T-124 增补**：实测 `wake=1` 但屏幕无变化 → 识别层已通，问题在 UI 显示链路。
> 本版新增 UI 三级打点（`$VOICE ui` 行）和 `$VP,n` 手动注入命令，见第 7 节。
>
> **T-125 增补**：用户确认唤醒/命令均可用，仅"没那么灵敏"。新增 `$VPSET` 命令族，
> 在运行时动态调节唤醒阈值、命令阈值、麦克风增益，无需重新编译烧录，见第 8 节。
>
> **T-127 增补**：「开启巡航 / 关闭巡航 / 切换表盘」三条命令已接入真实业务，不再只弹胶囊，见第 10 节。

---

## 1. 改了什么

| 文件 | 改动 |
|---|---|
| `main/app/src/voice/sr_engine.h` | 新增 `vp_sr_status_t` 快照结构 + `sr_engine_get_status()` 声明 |
| `main/app/src/voice/sr_engine.c` | 新增 6 个 `volatile` 计数/状态（init_done、wake/cmd/timeout、feed/fetch 帧），在对应事件点递增；`stage=7` 置 init_done；实现 getter |
| `main/app/src/voice/audio_hw.h` | 新增 `audio_hw_last_rms(double*)` 声明 |
| `main/app/src/voice/audio_hw.c` | 把已有每秒 `[RMS]` 电平缓存到 `s_live_last_rms[4]`，供命令读取（不改原日志） |
| `main/app/src/core/SerialConsole.h` | 引入两个语音头文件；`$HELP` 增加 `$VOICE`；`serialConsoleExec()` 增加 `$VOICE` 分支 |

设计约束：
- **只读不改写业务**：命令仅读取既有状态 + 新增计数，不改变唤醒/命令/显示行为，不影响 T-122 成果。
- **跨核安全**：计数在 core1 任务写、core0 console 读，用 `volatile`（读近似值，不追求严格原子）。
- **零内存开销风险**：无新增堆分配，不碰 internal RAM 水位。

---

## 2. 怎么测

```bash
idf.py -C F:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF -p COM3 -b 115200 flash monitor
```

在 monitor 里输入（**间隔 5 秒跑两次**）：

```
$VOICE
```
（等 5 秒）
```
$VOICE
```

为什么要两次：`feedFrames/fetchFrames` 是**累计值**，`rmsCh0/Ch1` 是**每秒滑动窗口**。只看一次无法区分"任务活着但计数是旧值"和"任务已死"。两次之间帧数应增长约 `16000/feed_chunk × 5` 量级；不增长即任务停摆。

>$VOICE 刚开机 1 秒内 RMS 会是 0（缓存尚未生成），等 1~2 秒再看。

---

## 3. 输出逐行含义

```
VOICE engine init=1 listen=0 ch=2 chunks feed=512 fetch=512 mn=512
VOICE tasks  feed=alive fetch=alive feedFrames=12345 fetchFrames=6789
VOICE mic    rmsCh0=12.3 rmsCh1=11.8 (speak now; value updates ~1s)
VOICE events wake=0 cmd=0 timeout=0
VOICE => <结论>
```

| 行 | 字段 | 含义 | 健康值 |
|---|---|---|---|
| engine | `init` | `sr_engine_init()` 是否走到 `stage=7` | **1** |
| engine | `listen` | 当前是否处于唤醒后 6 秒命令窗口 | 平时 0；喊完唤醒词短暂 1 |
| engine | `ch` | AFE 输入通道数 | 2（`"MN"` 双麦） |
| engine | chunks | feed/fetch/MultiNet 的样本块大小 | 非 0 |
| tasks | `feed/fetch` | 两个实时任务是否存活 | **alive / alive** |
| tasks | `feedFrames` | 成功喂给 AFE 的帧累计数 | 两次之间持续增长 |
| tasks | `fetchFrames` | 取到有效 AFE 结果的帧累计数 | 两次之间持续增长 |
| mic | `rmsCh0/Ch1` | 两路麦克风最近 1 秒电平（原始 int16 量纲） | 安静<5，说话几十~几千 |
| events | `wake` | 累计唤醒次数 | 喊「你好小鑫」后 +1 |
| events | `cmd` | 累计命令命中次数 | 喊命令词后 +1 |
| events | `timeout` | 累计窗口超时次数 | 唤醒后不说话会 +1 |
| 结论 | `VOICE =>` | 命令按前四行自动给出的下一步建议 | 见下 |

---

## 4. 五环节判读（"没反应"定位表）

链路顺序：`引擎启动 → 任务常驻 → 麦克风进料 → 唤醒触发 → 命令识别`。从上往下找第一个异常点即可。

| 环节 | 异常表现 | 结论行 | 根因方向 | 下一步 |
|---|---|---|---|---|
| ① 引擎 | `init=0` | engine NOT ready | 模型/内存/AFE 初始化失败 | 看完整启动日志 `[SRINIT]` 停在哪一个 `stage=`；对照 T-118/T-122 的内存与分区 |
| ② 任务 | `feed=DEAD` 或 `fetch=DEAD` | task dead | 任务被删或从未创建 | 看 `PANIC`/`[RST]`/backtrace；核对 `stage=6.0/6.1` 的 `rc` 与 handle |
| ③ 进料 | 帧数两次不变 | no frames | I2S/ES7210 没出数据 | 看 `[RMS] live` 是否每秒在打；查 ES7210 初始化、`audio_hw_init` 返回值、MCLK/SCLK 引脚 |
| ④ 麦克风 | 说话 `rms<5` | mic quiet | 拾音弱/静音/增益或接线 | 靠近 10–30cm 大声说；仍为 0 则查 `VP_ADC_GAIN_DB`（当前 24dB）与麦克风接线 |
| ⑤ 识别 | rms 正常但 `wake` 不涨 | pipeline healthy（提示喊唤醒词） | 发音/环境噪声/阈值 | 清晰说「你好小鑫」，避开外放；仍不涨再考虑调 WN9 灵敏度 |
| ⑥ 命令 | `wake` 涨但 `cmd` 不涨 | —（需人工看） | 未说命令/超 6 秒/拼音不匹配 | 唤醒后 6 秒内说词表原话；看 `[CMD]` 日志的 `prob` |

> 结论行只覆盖 ①~⑤；⑥ 需人工对比 `wake` 与 `cmd` 两个计数的差值。

---

## 5. 快速判据（GO/NO-GO）

**语音服务正常**（可继续按上一轮步骤测唤醒/命令）：
1. `init=1`
2. `feed=alive`、`fetch=alive`
3. 两次 `$VOICE` 之间 `feedFrames`、`fetchFrames` 都在增长
4. 说话时 `rmsCh0` 或 `rmsCh1` > 5
5. 喊「你好小鑫」后 `wake` ≥ 1；喊命令后 `cmd` ≥ 1

任一不满足 → 按第 4 节对应环节排障，并把 `$VOICE` 四行输出 + 相关日志贴回。

---

## 6. 贴日志时请包含

1. 两次 `$VOICE` 的完整输出（含 `VOICE =>` 结论行）。
2. 启动日志里 `[SRINIT]` 的 `stage=` 序列，特别是最后一行。
3. 若 `rms` 为 0，附 `[RMS] live` 与 `[RMS] 3000 ms` 自检两行。
4. 明确写出：喊唤醒词时 `wake` 是否 +1，喊命令时 `cmd` 是否 +1。

---

## 7. T-124：识别通了但屏幕不弹胶囊

### 背景

实测 `$VOICE`：`init=1`、任务 alive、帧数增长、`rms` 正常、`wake=1`、`listen=1`。
前五环节全通，但屏幕无任何胶囊。问题锁定在 UI 链路：

```
core1 回调 emit → xQueueSend ──cbEnq──> 队列
core0 loop voiceUiTick ───────uiDeq───> voiceCmd.resultId
绘制段 drawVoiceCapsule ─────draw─────> gfx → flush → 屏幕
```

### 7.1 一次实验定位断点（不用喊话）

编译烧录后，在 monitor 敲：

```
$VP,0
```

这是**手动把唤醒事件塞进 UI 队列**，完全绕过麦克风和识别。敲完立刻看屏幕顶部：

| 现象 | 结论 | 断点 |
|---|---|---|
| 弹出紫色「你好小鑫」胶囊 3 秒 | 显示链路完全正常 | 问题在识别回调→队列（真喊话时 `cbEnq` 没涨） |
| 仍然什么都不显示 | 显示链路有问题 | 队列消费 / 绘制 / 推屏，看 7.2 计数 |

> `$VP,8` 可注入「开启巡航」（青绿胶囊），`$VP,0..10` 对应词表所有 id。

### 7.2 `$VOICE ui` 行三级计数

T-124 起 `$VOICE` 多输出一行：

```
VOICE ui     cbEnq=1 cbDrop=0 uiDeq=1 draw=90 resultId=-1 ageMs=0
```

| 字段 | 含义 | 健康判读 |
|---|---|---|
| `cbEnq` | core1 回调成功入队次数 | 真喊话唤醒一次应 ≥1 |
| `cbDrop` | 回调被过滤/队列满丢弃 | 应为 0 |
| `uiDeq` | loop 消费队列次数 | 应 ≈ cbEnq |
| `draw` | 胶囊实际落笔次数 | 命中后持续 3 秒，`draw` 会涨几十次（每帧画一次） |
| `resultId` | 当前显示中的语音 id | 命中瞬间 0..10；-1=无显示；-2=未初始化 |
| `ageMs` | 已显示时长 | <3000 表示此刻应能看到胶囊 |

**逐级定位**（计数应逐级递减且都 >0）：

- `wake≥1` 但 `cbEnq=0` → 断点在**识别回调**：`emit()` 没调到 `voice_on_sr_event`，或回调里被过滤。查 `s_cb` 绑定。
- `cbEnq>0` 但 `uiDeq=0` → 断点在**loop 消费**：`voiceUiTick()` 没跑到（loop 卡死/休眠分支）或队列句柄异常。
- `uiDeq>0` 但 `draw=0` → 断点在**绘制**：`drawVoiceCapsule()` 被门控跳过（屏保/锁屏/系统菜单）或 `resultId` 越界。
- `draw` 在涨但屏幕没东西 → 断点在**推屏**：画到了 gfx 但 `needFlush` 没触发 flush，或 async-double 推的是另一块缓冲。

### 7.3 建议的最小实验序列

1. `$VP,0` → 看屏幕是否弹胶囊（分界实验）。
2. 紧接着 `$VOICE` → 看 `ui` 行的 `draw` 是否 >0、`resultId`/`ageMs`。
3. 若第 1 步能弹、真喊话不弹 → 再看真喊话后的 `cbEnq` 是否涨。
4. 把这三步的全部输出贴回，即可精确定位。

### 7.4 本轮新增改动

| 文件 | 改动 |
|---|---|
| `voice_ui.h` | 加 4 个只读计数 + `voiceUiProbe()` + `voiceUiInject()`；回调/消费/绘制三处递增 |
| `SerialConsole.h` | `$VOICE` 增加 `VOICE ui` 行 + 断点结论；新增 `$VP,n` 注入命令；`$HELP` 更新 |

---

## 8. T-125：运行时动态调节灵敏度 `$VPSET`

### 背景与结论

用户确认唤醒/指令都能用，只是"没那么灵敏"。查 esp-sr 底层：**三个参数的 setter 全是运行时 API**，
此前只是在 `sr_engine_init()` / `audio_hw_init()` 里读一次 sdkconfig 常量写死。因此完全可以不重编译、
不重烧录，直接在串口调。

| 参数 | 底层 API | 方向 | 范围 | 开机默认 |
|---|---|---|---|---|
| 唤醒阈值 | `s_afe->set_wakenet_threshold(afe,1,th)` | **越小越灵敏** | 0.40~0.9999 | 模型内置（未改过显示 `model-default`） |
| 命令阈值 | `s_mn->set_det_threshold(mn,th)` | **越小越灵敏** | 1%~99% | `CONFIG_VP_MN_THRESHOLD`=30 |
| 麦克风增益 | `esp_codec_dev_set_in_gain(mic,db)` | **越大越灵敏** | 0~48 dB | `VP_ADC_GAIN_DB`=24 |

> 关键：改动**只写 RAM，不落盘**。重启后恢复 sdkconfig 默认值——所以可以放心大胆试，调坏了重启即还原。
> 找到理想值后再告诉我，我把值固化进 sdkconfig（那样才永久生效）。

### 命令用法

```
$VPSET                      查看当前三个值
$VPSET,wake,0.55            设唤醒阈值（例：从默认调到 0.55，更灵敏）
$VPSET,cmd,20               设命令阈值 20%（比默认 30 灵敏）
$VPSET,gain,30              设麦克风增益 30 dB（比默认 24 灵敏）
```

每次设置返回 `rc=0` 表示底层已接受（ESP_OK）；非 0 表示引擎未就绪或底层拒绝，
同时串口会打印 `old -> new` 的 `ESP_LOGI`。

### 调灵敏度的推荐顺序

不要三个一起调，按顺序逐级试，每改一次喊 5~6 次看命中率：

1. **先调 `gain`**：24 → 28 → 32 dB。增益不够是"喊破嗓子也不灵"的最常见原因；
   但超过 ~32 dB 会连环境噪声一起放大、误唤醒变多。说话时盯 `$VOICE` 的 `rmsCh` 从 ~27 涨到 ~160 说明增益链路正常。
2. **再调 `wake`**：确认麦克风没问题后，把唤醒阈值往低调（如 0.7 → 0.6 → 0.5）。
   调太低会"没喊就自己唤醒"，以"喊 5 次中 4~5 次、不喊不误触"为准。
3. **最后调 `cmd`**：唤醒稳了但命令常漏，再把 30% 往低调（25 → 20 → 15）。
   太低会把相似音误判成命令。

### 判据

- 喊「你好小鑫」后 `$VOICE` 的 `wake` 稳定 +1 → 唤醒灵敏度到位。
- 唤醒后 6 秒内说「开启巡航」，`cmd` +1 且串口出 `[CMD] ... prob=0.9x` → 命令灵敏度到位。
- 若调低阈值后开始"自唤醒"/误命令 → 调过头了，往回退一档。

### 本轮改动文件

| 文件 | 改动 |
|---|---|
| `sr_engine.c/.h` | `s_wake_threshold`/`s_cmd_threshold` 缓存 + `sr_engine_set_wake_threshold()` / `set_cmd_threshold()` / `get_thresholds()` |
| `audio_hw.c/.h` | `s_gain_db` 缓存 + `audio_hw_set_gain()` / `audio_hw_get_gain()` |
| `SerialConsole.h` | 新增 `$VPSET` 命令族 + `$HELP` 四行 |
| `docs/VOICE-DIAGNOSTIC-T123.md` | 本第 8 节 |

编译烧录由用户执行；助手只改代码，不提交、不编译、不烧录。

---

## 9. T-126：iOS App 图形化调节灵敏度 + 设备端持久化

### 做了什么

把 T-125 的三个运行时参数接到 iOS App 设置页，手机上拖滑块即可调，**设备端 NVS 持久化，断电不丢**。
设备是权威值源：进页面 App 主动拉 `#VP?`，App 自己不存值。

| 端 | 文件 | 改动 |
|---|---|---|
| 设备 | `DeviceContext.h` | 加 `pendingVoiceAck` |
| 设备 | `Notifications.h` | notify 回 `VP,wake,x,cmd,y,gain,z` |
| 设备 | `CommandReceiver.h` | 加 `#VP?` 查询 / `#VP,wake,cmd,gain` 设置，写 NVS |
| 设备 | `voice_ui.h` | `voiceSettingsRestore()`（开机恢复）+ `voiceSettingsAck()`；引擎 ready 后恢复 |
| iOS | `VoiceSettings.swift`（新） | 单例：存值 + `request()` + `setWake/setCmd/setGain` + `reply()` |
| iOS | `MotoNavApp.swift` | `onNotify` 加 `VP` 分支 |
| iOS | `ScreenSettings.swift` | 加「语音灵敏度」分组 + `ScreenVoiceSettings` 三个滑块页 |
| iOS | `ContentView.swift` | `screenGroupPage` 加路由，进页 `request()` 拉值 |

### 协议

```
App -> 设备:  #VP?                     查询
App -> 设备:  #VP,wake,0.5500          设唤醒阈值（0.40~0.9999）
App -> 设备:  #VP,cmd,20               设命令阈值（1~99）
App -> 设备:  #VP,gain,30.0            设麦克风增益（0~48 dB）
设备 -> App:  VP,wake,0.5500,cmd,20,gain,30.0    （设置/查询都回当前生效值）
```

NVS 键（`"motonav"` 命名空间）：`vpwake`(float,0=模型默认)、`vpcmd`(int,0=编译默认)、`vpgain`(float,0=24dB)。
重启后 `voiceSettingsRestore()` 在 `sr_engine_init()` 成功后应用——所以 App 设的值掉电仍在。

### 怎么用

1. 烧录设备固件 + 安装 iOS App（需重新编译两端）。
2. iPhone 连接圆屏 → 我的 / 设置 → 圆屏设置 → **语音灵敏度**。
3. 进页面自动读取当前值；拖滑块**松手时**才下发（拖动中不狂发 BLE）。
4. 直接喊「你好小鑫 → 开启巡航」验证，不满意再调。
5. 串口 `$VPSET` 仍然可用（但只写 RAM，重启丢失；App 的值才是持久的）。

### 判据与注意

- 拖滑块后 App 数字应立即回显设备 ACK 值；若不更新，确认 BLE 已连接且设备已烧录 T-126 固件。
- 唤醒阈值显示「模型默认」= 从未通过 App 设过（NVS 里 wake=0）。
- 三个参数方向不同：wake/cmd 越小越灵敏，gain 越大越灵敏（详见第 8 节调优顺序）。
- 设备端的阈值范围钳制在 `sr_engine_set_*` / `audio_hw_set_gain` 内，即使 App 发越界值也安全。

## 10. T-127：三条语音命令接入真实业务

### 做了什么

此前「开启巡航 / 关闭巡航 / 切换表盘」命中后**只弹胶囊、不改业务状态**（`voice_ui.h` 顶部注释明确写了"命令不驱动业务"）。本次把三条接到现有业务入口，不新造逻辑：

| 语音 id | 说出来的词 | 调用的业务入口 | 与哪条现有路径共用 | 实际效果 |
|---|---|---|---|---|
| 8 | 开启巡航 | `cruiseStart()` | BLE `#z,1` | 进巡航：置 `cruiseOn/inNav`，方向 S，清空路名/里程/计时 |
| 9 | 关闭巡航 | `cruiseExit()` | 板端主动退出 | 完整清理 + 通知 App `T,CE` + 回 waiting 页 |
| 10 | 切换表盘 | `dialCycle()` | 主页点按循环 | `dialStyle = (dialStyle+1)%DIAL_COUNT`，写 NVS 持久化 |

其余 id（唤醒、灯光、颜色、内存、测试、待机）仍只显示胶囊，行为不变。

### 关键设计点

- **核约束**：core1 的识别回调依旧只 `xQueueSend`；业务函数在 core0 的 `voiceUiTick()` 里执行，与触摸/BLE 命令同核，绝不跨核写 `cruiseOn/dialStyle`。
- **复用而非复制**：`CommandReceiver.h` 里 `#z,1` 原是一段内联代码，本次抽成公共 `cruiseStart()`（声明在 `FunctionDeclarations.h`），BLE 与语音走同一函数——App 发 `#z,1` 的行为完全不变。
  - 注意：原逻辑先赋 `cruiseOn=true` 再进判断块，抽取时把赋值搬进了函数；否则语音在巡航关闭状态调用会空转。
- **include 顺序**：`voice_ui.h`(23) 早于 `HomePage.h`(37) 和 `CommandReceiver.h`(64)，因此靠 `FunctionDeclarations.h`(12) 的前向声明解决可见性，不打乱主编译单元顺序。
- **表盘在巡航中**：`dialStyleSet()` 只在首页待机时重绘，所以巡航中喊「切换表盘」会保存新样式，退出巡航后生效——这是既有行为，不是 bug。

### 怎么测（两条路径，推荐先用串口）

**路径 A：不喊话，直接注入（最快，排除识别灵敏度干扰）**
```
$VP,8      → 屏幕弹「开启巡航」胶囊 + 立刻进入巡航仪表
$VP,10     → 弹「切换表盘」胶囊 + 表盘换成下一个（持久化）
$VP,9      → 弹「关闭巡航」胶囊 + 退出巡航回待机页
```
注入命令现在会在回显末尾附 `+ REAL business applied`（仅 8/9/10）。

**路径 B：真实语音（验证完整链路）**
```
你好小鑫 → 开启巡航
你好小鑫 → 切换表盘
你好小鑫 → 关闭巡航
```
每轮间隔 1~2 秒，让 6 秒命令窗口收尾。

### 判据（`$VOICE` 新增 `act` 计数）

```
VOICE ui     cbEnq=.. cbDrop=.. uiDeq=.. draw=.. act=2 resultId=8 ageMs=..
```

- `act` 只在业务真正执行时 +1（仅 8/9/10 计入）。喊一次「开启巡航」后 `act` 应从 0 变 1。
- 串口同步打印 `[VPACT] id=8 act=1 cruise=1 inNav=1 dial=..`——`cruise`/`inNav`/`dial` 是执行后的**真实业务状态**，可直接确认业务是否变了。
- 若 `[CMD]` 有命中、`uiDeq` 涨了但 `act` 不涨 → 命令 id 不在 8/9/10（检查 `[CMD] id=`），或业务函数没被链接进来。
- 若 `act` 涨了但屏幕没进巡航 → 问题在页面渲染/推屏，不在语音链路，按 T-122 的显示判据查。

### 改动文件

| 文件 | 改动 |
|---|---|
| `FunctionDeclarations.h` | 新增 `cruiseStart()` 声明 |
| `CommandReceiver.h` | 抽出 `cruiseStart()`；`#z,1` 分支改为调用它（BLE 行为不变） |
| `voice_ui.h` | 新增 `voiceApplyBusiness()` / `s_vp_act_cnt` / `voiceUiActionCount()`；`voiceUiTick()` 消费点调用；`[VPACT]` 日志 |
| `SerialConsole.h` | `$VOICE ui` 行加 `act=N`；`$VP,n` 帮助与回显说明更新 |

助手只改代码，未编译、未烧录、未提交；两端编译与安装由用户执行。
