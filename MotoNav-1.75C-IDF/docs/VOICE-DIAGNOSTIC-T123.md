# T-123 语音服务体检命令 `$VOICE`

用途：一条命令定位"喊了没反应"卡在语音链路的哪一环。用户反馈按 T-122 验收后显示/流畅性正常，但语音唤醒/指令"好像没反应"，故新增此命令，把链路拆成五段分别取证。

编译烧录由用户执行（助手只改代码，不提交、不编译、不烧录）。

> **T-124 增补**：实测 `wake=1` 但屏幕无变化 → 识别层已通，问题在 UI 显示链路。
> 本版新增 UI 三级打点（`$VOICE ui` 行）和 `$VP,n` 手动注入命令，见第 7 节。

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
