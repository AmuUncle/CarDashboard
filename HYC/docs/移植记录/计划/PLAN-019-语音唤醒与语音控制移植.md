# PLAN-019 语音唤醒与语音控制移植（已实施，待编译验收）

| 项 | 内容 |
|---|---|
| 编号 | PLAN-019 |
| 日期 | 2026-12-20 |
| 级别 | **A（新模块 + 分区调整 + 跨核任务 + 组件依赖 + 音频链路改造）** |
| 状态 | **已实施（阶段 0–5 代码+文档完成；编译验证进行中，未烧录）** |
| 分支 | `hyc-voice`（从 `voice` 分支 HEAD `748f950` 切出） |
| 范围 | 固件 `HYC`（figOS）；来源 = `MotoNav-1.75C-IDF` 已实施的 PLAN-077/078 + LOG-2026-12-14（T-103~T-122） |
| 铁律 | 助手不编译、不烧录；用户本地 `idf.py fullclean && idf.py -p COM3 flash monitor`；改 CSV/链接布局必 `fullclean`；全量 `flash`（不能 `app-flash`，否则 model 不更新） |
| 说明 | 本文为**现状对比 + 架构决策 + 实施阶段 + 已确认口径**；§12 七项开放项已于 2026-12-20 逐项确认（全部采纳建议），方案定稿，可进入实施。 |

> ⚠️ 这不是照搬 PLAN-077。HYC 与 MotoNav 在音频驱动、核分工、组件体系、flash 地址模式、构建方式上都有实质差异；MotoNav 花了 T-105~T-122 近 20 轮才把语音调稳，那些坑的根因在 HYC 上有的是天然免疫、有的换了形态。方案必须先讲清差异再定做法。

---

## 一、目标与范围

把 VoiceProbe 已验证的离线语音链路（WakeNet9 唤醒「你好小鑫」+ MultiNet7 命令词）移植到 HYC，在圆屏顶部显示识别结果胶囊。

**分两步**（沿用 MotoNav 的 go/no-go 闸门）：

- **阶段一（唤醒 + 显示）**：能唤醒、屏幕有反馈、**主循环不掉帧**。这是硬闸门，掉了就停。
- **阶段二（命令 + 控制）**：命令命中后显示胶囊；**已定（Q1）分阶段驱动**——阶段二先逐条开放驱动，走 HYC 的 OS 级接口（`fig_cruise` 进/出巡航、`face` 切表盘、`fig_nav` 开 app），不碰 BLE、App 零改动。阶段一仅显示不驱动。

**明确不做**：不搬 LVGL / VoiceProbe UI；不改唤醒词（模型固定为「你好小鑫」）；不碰 BLE 协议（语音不发通知、App 零改动）；不改 iOS。

---

## 二、两侧现状对比（关键事实，全部核对于源码）

| 维度 | MotoNav（源，已实施） | HYC（目标，现状） | 影响 |
|---|---|---|---|
| 应用框架 | IDF 原生入口，单编译单元 `app_main.cpp` include `MotoNav.ino`；无 Arduino loopTask | figOS 组件化，`app_main()` → `fig_run()`，UI 在 app_main 任务（core0，prio3） | 接入点不同：MotoNav 改 `.ino`，HYC 在 `fig_run()` + 一个独立组件 |
| 音频驱动 | **没有**音频子系统；`audio_hw.c` 自己建 I2C0 + duplex I2S 直驱 ES7210（16k/24dB） | **已有完整 `audio.c`**：ES7210 麦 + ES8311 喇叭，`board_mic()`/`board_speaker()` 返回 `esp_codec_dev_handle_t`；但为**按需录音独占模式**（`audio_rec_start/stop` → `mic_open/close`） | **不需重写 audio_hw**；但要解决"语音常开 feed"与"录音独占"的互斥（§6） |
| I2C | 暴露 `Wire.busHandle()` 给 C 侧（C++ 桥） | `board_i2c()` 直接给 `i2c_master_bus_handle_t`（纯 C） | HYC 更简单，C 侧可直接用 |
| core 分配 | 语音 feed/fetch 在 **core1，prio5**；core1 完全空闲；core0 挤满 UI/推屏/BLE | core1 **不空闲**：gfx `sender` 任务（prio6，推屏 DMA）常驻；BLE host/core0；rec/sfx core0；主循环 core0 | 语音放 core1 要与 gfx sender 分时；掉帧闸门必做（§7） |
| Flash 地址 | `CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` **未开** → mmap 分区必须 <16MB（PLAN-078 踩坑） | `CONFIG_BOOTLOADER_FLASH_32BIT_ADDR=y` **已开**——但这只是芯片能力，**不等于** cache 能 mmap >16MB | ~~天然免疫~~ **判断错误（2026-12-21 实机崩溃证实）**：`FLASH_32BIT_ADDR` 与 `CACHE_32BIT_ADDR_QUAD_FLASH` 是两个不同符号。MotoNav 也没开后者，靠把 model 放 `0xC00000`（12MB）规避。HYC model 放 27.5MB 触发 abort，最终开 experimental 的 `CACHE_32BIT_ADDR_QUAD_FLASH=y` 修复（见 §14 编译补记） |
| 组件体系 | 无组件管理器，vendor 5 组件到 `components/`（保留 `espressif__` 前缀，manifest 改 `.vendored`） | **有 `managed_components/`**，已有 `cjson`、`esp_codec_dev`；缺 `esp-sr`、`esp-dsp`、`dl_fft` | 只需补 3 个组件；已存在的两个不能重复 vendor（撞名）（§5） |
| 分区 | 单 app factory + model 3.5MB + userbg/coredump/dogres | `ota_0`/`ota_1` 各 10MiB（固件 8.67MiB，余 1.3MiB）+ storage 10MB + figstore 2MB；**无 model 分区** | model 3.5MB 需从 `storage` 尾部腾（§4），不动 nvs/ota/coredump/figstore |
| PSRAM / XIP | XIP-from-PSRAM 预占 3.5MB → T-118 关掉才腾出 heap | `SPIRAM_FETCH_INSTRUCTIONS=y`、`SPIRAM_RODATA=n`（已关 RODATA，省 ~3MB）；BLE 后 PSRAM free≈3.1MB / largest≈3.1MB | HYC 已先一步避开 XIP 大坑；但语音常驻 ~3MB 仍要盯 `$MEM`（§10） |
| 内部 RAM | 最紧张时 int free≈15KB / largest≈7.6KB，语音任务栈挪 PSRAM 才稳 | BLE 后 int8 free≈127KB / largest≈62KB（比 MotoNav 健康得多） | HYC 余量充足；但 BLE controller 仍要一次性拿 internal DMA，顺序仍是先决条件（§7.3） |
| 中文字库 | 点阵 `cn24` 3732 字，缺「鑫」，补后 3733 | **TTF `HarmonyOSSansSC-24.ttf`（3734 字）+ `FIG_TYPE_CN_*` 角色** | 已静态确认（Q3）：TTF cmap **缺「鑫」U+946B**（「你/好/小」均有）；实施时 `3500+symbols.txt` 加「鑫」重跑 `build-fonts.py` 补字 |
| 显示反馈 | 自写 `drawVoiceCapsule()`，`cn24` + `cnTextCentered`，RGB565 | `fig_notify` 通知体系 + `draw_all()` 里 `fig__mic_draw()` 之前的 overlay 钩子；framebuffer **RGB888** | 胶囊插 overlay 钩子，用 `FIG_TYPE_CN_*` 角色；词表色值 `0xRRGGBB` 可直接用 `fig_hex()`（§8） |
| 诊断命令 | `$VOICE`（T-123）、`$VOICE THRESH`（T-125） | `fig_console_add()` 命令体系（`$MEM`/`$STAT` 等） | 已定（Q6）：阶段一加 `voice` **只读**命令；阈值调节（T-125）暂不做，识别不稳时再补（§8.3） |
| HOST 构建 | 无 | **有**（`part.c` 的 SIZES 表、golden 测试、`make test`） | esp-sr 是 IDF 原生组件，HOST 编不过 → 语音 TU 在 HOST 下必须给空实现（§5.3） |
| 词表 | 11 条（唤醒 + 灯光/颜色/内存/测试/待机/巡航/表盘 10 命令），`vp_word_t` + 拼音 | 无 | 已定（Q2）：按 HYC app 集重设命令词（打开/关闭巡航、切换表盘、开计时器/番茄钟/天气、显示内存、回到待机），每条配拼音同义词；唤醒词固定「你好小鑫」 |

---

## 三、核心差异与架构决策（逐条给建议）

### 3.1 总原则：复用"已验证的语音内核"，重写"平台接入层"

- **照搬（几乎原样）**：`sr_engine.c/.h`（esp-sr API + 任务 + 跨核队列）、`voice_words.c/.h`（词表结构）、`voice_ui.h` 的状态机思路。
- **重写**：`audio_hw.c` → 改为复用 HYC `audio.c` 的 `board_mic()`（§6）；`voice_ui.h` → 改为 figOS 的 overlay 钩子 + `FIG_TYPE_CN_*`（§8）；接入点 → `fig_run()`（§7.1）。
- **不搬**：MotoNav 的临时诊断代码（`[SRINIT]`/`[ASSERT]`/`[RST]`/`PLAN078_*` 宏）——那些是排障遗留，HYC 从干净版本起步。

### 3.2 音频链路（头号难点，见 §6）

MotoNav 为语音单独写了一套 I2S + ES7210 驱动；HYC 已有 `audio.c` 管着同一块 ES7210/ES8311，且两个 codec **共享一个 duplex I2S 端口**。两个驱动同时开同一 I2S 会冲突。因此**不建议**照搬 `audio_hw.c` 自建 I2S；建议在 `audio.c` 上加一个"常开流"模式，与现有录音互斥。

### 3.3 核绑定（见 §7）

MotoNav 的前提是 core1 空闲；HYC 的 core1 有 gfx sender（prio6）。语音 feed/fetch 仍放 core1（prio5），但要用 `$STAT` 的 `flushAvgMs` 做掉帧闸门。内部 RAM 顺序沿用 T-121 教训：**BLE init 必须在语音 init 之前**（controller 先拿 internal DMA）。

### 3.4 分区（见 §4）

不新增 C 数组、不动 nvs/ota/coredump/figstore；从 `storage` 尾部压缩出 3.5MiB 给 `model`，所有关键分区起点零漂移。~~已开 32 位地址，model 放 16MB 以上无 mmap 风险~~ **更正（2026-12-21）**：原以为 `FLASH_32BIT_ADDR=y` 就够，实机证明不够——cache 侧的 `CACHE_32BIT_ADDR_QUAD_FLASH` 没开时 mmap >16MB 直接 abort。已在 sdkconfig.defaults/sdkconfig 开启 experimental 的 `CACHE_32BIT_ADDR_QUAD_FLASH=y`（见 §14）。

### 3.5 组件（见 §5）

只 vendor `esp-sr` + `esp-dsp` + `dl_fft` 三个（`cjson`/`esp_codec_dev` 用 HYC 已有的 managed_components），保留 `espressif__` 前缀，manifest 改 `.vendored`。HOST 构建下语音 TU 给空实现。

---

## 四、分区与资源方案

### 4.1 当前表（`partitions.csv`，PLAN-018 后）

```
nvs        data nvs       0x9000    0x6000
otadata    data ota       0xf000    0x2000
nvs_keys   data nvs_keys  0x12000   0x1000
sysrec     data 0x41      0x13000   0x2000
updmeta    data 0x42      0x15000   0x2000
ota_0      app  ota_0     0x20000   0xA00000     # 10 MiB，固件 8.67MiB
ota_1      app  ota_1     0xA20000  0xA00000     # 10 MiB
coredump   data coredump  0x1420000 0x40000
storage    data 0x44      0x1460000 0x9a0000     # 9.9 MiB，transactional store，实际用量极小
figstore   data 0x40      0x1e00000 0x200000     # 2 MiB
```

### 4.2 建议改法（只压缩 storage，其余零漂移）

```
storage    data 0x44      0x1460000 0x620000     # 9.9MiB → 6.1MiB（仍远超实际用量）
model      data spiffs    0x1A80000 0x380000     # 新增 3.5MiB，装 2.83MiB srmodels.bin
figstore   data 0x40      0x1e00000 0x200000     # 不变
```

**验算**：`0x1460000 + 0x620000 = 0x1A80000`（storage 尾 = model 起点）；`0x1A80000 + 0x380000 = 0x1E00000` = figstore 起点（不变）。nvs / otadata / ota_0 / ota_1 / coredump / figstore 偏移**全部不变**，设置、配对、表盘、app 数据、core dump 全部保留。

### 4.3 配套

- `part.c` 的 HOST SIZES 表加 `{ "model", 0x380000 }`（HOST golden 需要能模拟）。
- esp-sr 的 CMake 按 label=`model` 自动 `flash_to_partition` 打包 `srmodels.bin`，label 必须精确。
- 换模型后必须全量 `flash`；改 CSV 后必须 `fullclean`。
- `bin/figos-board` 的 layout 检查、`build_full_flash_bin.ps1` 合并脚本需同步（model 偏移）。
- 16MB 板（CrowPanel）：无音频、无 model 分区，语音功能按 `FIG_BOARD_CROWPANEL` 条件编译掉（§5.3）。

---

## 五、组件与构建

### 5.1 vendor 三个组件

从 `MotoNav-1.75C-IDF/components/` 复制到 `HYC/components/`：

| 组件 | 体积 | 说明 |
|---|---|---|
| `espressif__esp-sr` | 39MB（已裁剪：lib 只留 esp32s3；model 只留 `wn9_nihaoxiaoxin_tts`/`mn7_cn`/`fst`） | 核心语音栈 |
| `espressif__esp-dsp` | 3.5MB | esp-sr 依赖 |
| `espressif__dl_fft` | 331KB | esp-sr 依赖 |

- **不拷** `cjson` / `esp_codec_dev`：HYC 的 `managed_components/` 已有，且注册名相同，重复会撞名导致 CMake 报错。
- 目录名**保留 `espressif__` 前缀**：esp-sr CMake 用 `idf_component_get_property(... espressif__esp-dsp ...)` 按注册名找库。
- manifest 改名 `idf_component.yml` → `idf_component.yml.vendored`，防组件管理器联网覆盖。
- `main/CMakeLists.txt` 的 REQUIRES 加 `esp-sr`；`main/Kconfig.projbuild`（HYC 当前没有，需新建）加 `VP_*` 四个符号（照抄 MotoNav）。

### 5.2 模型配置

Kconfig 勾选 `CONFIG_SR_WN_WN9_NIHAOXIAOXIN_TTS=y` + `CONFIG_SR_MN_CN_MULTINET7_QUANT=y`（`MN_CN_NONE` 取消）；NS/VAD 走 WebRTC 不拷模型。

### 5.3 HOST 构建隔离

HYC 有 HOST 构建（`part.c` SIZES + golden 测试），esp-sr 在 HOST 下编不过。语音模块在 HOST 下须提供空实现：

- `voice_port.c`（HOST 版）：`voiceUiInit()` 直接返回、`voiceUiTick()` 空、状态结构零值。
- 非 HOST 才编 `sr_engine.c` + 真实 `voice_ui.c`；CMake 用 `if(NOT HOST)` 分支，参照 `fig_dial_art.c` 的 HOST 回退处理。
- 确保 `make test` / golden 不因新增符号链接失败（用户本地有 `make` 时验证）。

---

## 六、音频链路方案（§3.2 展开）

### 6.1 不建议照搬 `audio_hw.c`

MotoNav 的 `audio_hw.c` 自建 I2C0 + duplex I2S（SCLK9/MCLK16/LCLK45/DOUT8/DSIN10）+ esp_codec_dev 直驱 ES7210。HYC 的 `audio.c` 已经用 `board_mic()` 做了同样的事，**且两个 codec 共享一个 duplex I2S 端口**——再建一路会冲突。

### 6.2 建议：在 `audio.c` 加"常开流"模式

新增内部接口（只对语音模块开放）：

```c
// audio.h（内部）
esp_codec_dev_handle_t audio__voice_mic(void);   // 返回 board_mic()，语音 feed 从它 read
void audio__voice_stream(bool on);               // on: 常开 mic（不做录音、不转发 sfx）；off: 恢复
```

要点：

1. `voiceUiInit()` 里 `audio__voice_stream(true)`，让 mic 常开；语音 feed 任务直接 `esp_codec_dev_read(board_mic(), ...)` 取 2ch/16bit/16k 帧，送 AFE。
2. 与现有录音互斥（已定 Q4：**语音优先、录音让位**）：语音常开期间，`audio_rec_start()` 拒绝并提示「语音占用中」；语音未启用时录音照常。`perm.c` 的 mic 权限流程要协调。
3. 帧格式对齐：`FS = { 16000, 2ch, 16bit }` 与 MotoNav `audio_hw.c` 一致，AFE `"MN"` 配置可直接用；增益（已定 Q5）阶段一**沿用 HYC `mic_open()` 30dB** 不动（MotoNav 24dB），实测误唤醒率偏多再下调。
4. `mic_open()` 会连带 `spk_open()`（共享 I2S 的既有处理），常开时喇叭也保持 open——注意功耗与 `pm` 的 light sleep（语音常开期间屏幕关了也别让它睡死）。
5. 保留 `audio.c` 现有 sfx/播放/录音全部功能不变；语音只加一个消费者。

### 6.3 备选（若复用冲突难解）

退路（备用，Q4 已定"语音优先录音让位"时的极端情况）：语音 init 时接管 mic、禁用 `audio_rec_*`（牺牲录音 app），用 `board_mic()` 独占到底。代价是录音功能在语音启用时不可用——若常开流方案冲突难解才启用。

---

## 七、任务、核绑定与跨核同步

### 7.1 接入点

- `fig_run()` 里 BLE init 之后、`audio_init()` 之前调 `voiceUiInit()`（顺序见 §7.3）。
- 每帧 overlay：`draw_all()` 里 `fig_notify_draw()` 之后、`fig__mic_draw()` 之前调 `voiceUiDraw()`（§8）。
- 状态推进：`fig_run()` 的 step 段（与 `fig_notify_step(dt)` 同处）调 `voiceUiStep(dt)`。

### 7.2 跨核队列（照搬 MotoNav 的核心设计）

```
core1 vp_fetch ──命中──> xQueueSend(gVoiceCmdQ, &id)
core0 fig_run step ──xQueueReceive(..., 0)──> 只写 voiceCmd 显示状态（resultId/shownAt）
```

- **绝不**让 core1 回调直接写 core0 的全局显示状态。
- core0 收到 id 只写显示状态；驱动业务（已定 Q1）**分阶段**：阶段一仅显示（MotoNav 原案），阶段二经 OS 级接口逐条驱动，不碰 BLE。
- 队列在 `voiceUiInit()` 创建，句柄放语音模块内部（不进 `DeviceContext.h`——HYC 没有这个文件）。

### 7.3 内部 RAM 顺序（T-121 教训）

`fig_run()` 现有顺序：`board(gfx)` → weather/cruise/userbg → **bt** → pm/audio → nav。BLE controller 在 `fig_bt_init()` 一次性拿 internal DMA。语音 init 插在 **bt 之后、audio 之前**，让 controller 先吃饱，避免重演 broadcast `HCI 0x07 MEM_CAPACITY`（MotoNav T-121）。

### 7.4 核绑定与掉帧闸门

- feed/fetch 钉 core1、prio5、栈 4K/6K（栈用 `xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)`，省 internal——T-122 教训）。
- gfx sender 在 core1 prio6，是短任务（推 DMA 即睡），与 fetch 的 21ms 推理分时。
- **go/no-go**：阶段一唤醒时看 `$STAT` 的 `flushAvgMs` / 帧间隔；若推屏明显变慢，先把 fetch prio 降到 4，仍不行则评估换核。掉了就停在阶段一，不进阶段二。

---

## 八、UI 反馈与词表

### 8.1 胶囊

在 `draw_all()` 的 overlay 段（`fig_notify_draw()` 后、`fig__mic_draw()` 前）插入：

- 圆角胶囊 + 中文文字，用 `FIG_TYPE_CN_BODY_MEDIUM` / `FIG_TYPE_CN_TITLE_SMALL` 角色。
- 颜色：`vp_word_t.color` 是 `0xRRGGBB`，HYC framebuffer 是 RGB888，`fig_hex(color)` 直接用。
- 3 秒消失：`voiceUiStep(dt)` 里按 `shownAt` 计时，超时置 `resultId=-1`；每帧全清重绘，不画即消失（无局部擦除）。
- 抑制条件：锁屏 / 系统菜单 / 屏保时不画（参照 MotoNav `drawSysMenu` 前的判断）。

### 8.2 词表（Q2 已定：按 HYC app 集重设）

MotoNav 词表偏 VoiceProbe demo（灯光/颜色/内存/测试/待机），与 HYC 的 app 集（timer/lamp/pomodoro/tiles/level/weather/cruise/tiltmaze/playground）不匹配。已定：保留 `vp_word_t` 结构 + 拼音同义词机制，按 HYC 能力重设命令词——建议「打开巡航 / 关闭巡航 / 切换表盘 / 打开计时器 / 打开番茄钟 / 打开天气 / 显示内存 / 回到待机」，每条配拼音同义词（小写空格分音节、无音调数字标点、`;` 分隔同义词，规则照 `voice_words.c` 注释）；唤醒词沿用「你好小鑫」（模型固定）。

### 8.3 诊断命令

加 `fig_console_add("voice", cmd_voice)`：只读输出 `init_done / feed_alive / fetch_alive / wake_cnt / cmd_cnt / listening`，照搬 MotoNav `$VOICE`（T-123）。已定（Q6）：阶段一**不做阈值输出与调节**；识别不稳时再补 T-125 `$VOICE THRESH`。

---

## 九、风险与血泪教训清单（MotoNav 踩过，HYC 要盯）

| # | MotoNav 的坑 | HYC 现状 | 对策 |
|---|---|---|---|
| 1 | model 分区 >16MB 触发 mmap abort（PLAN-078） | 只开了 `FLASH_32BIT_ADDR`（芯片能力），**没开** `CACHE_32BIT_ADDR_QUAD_FLASH` | ~~天然免疫~~ 2026-12-21 实机证实会 abort；已开 experimental `CACHE_32BIT_ADDR_QUAD_FLASH=y` 修复，待实机验证稳定性 |
| 2 | `mn->create` 静默挂死：PSRAM 大客户先占，权重搬不进连续块（T-117） | 中文字库是 TTF 按需、dial bank 是 EMBED_FILES 按需 load，启动 PSRAM 相对干净；但语音常驻仍 ~3MB | 语音 init 提前到 PSRAM 大客户之前；阶段一必须过掉帧闸门；`$MEM` 盯 largest |
| 3 | XIP-from-PSRAM 预占 3.5MB（T-118） | `SPIRAM_RODATA` 已关，只剩 FETCH_INSTRUCTIONS | 已先一步避开；若仍紧张，评估关 FETCH_INSTRUCTIONS |
| 4 | BLE controller internal DMA 不足（T-121） | BLE 用 `MEM_ALLOC_MODE_EXTERNAL`，controller 仍一次性拿 internal DMA | 语音 init 放在 BLE init 之后（§7.3） |
| 5 | 显示 fastBuf 不够 → 卡顿拖影（T-122） | HYC 有自己的双缓冲/推屏管线 | 语音栈用 WithCaps 把任务栈放 PSRAM；盯 `$STAT` |
| 6 | app 阶段 `ESP_LOGI` 被吞，诊断打点要 `esp_rom_printf` / `Serial.printf` | HYC 有 console + `@OK` 输出体系，$MEM/$STAT 可见 | 诊断走 console 命令 + `esp_rom_printf`，别只靠 ESP_LOGI |
| 7 | 命令驱动业务引入状态分叉 | HYC 有现成 OS 级接口（face set / fig_cruise / app open），比 MotoNav 好接 | 已定（Q1）分阶段驱动；阶段二驱动也走 OS 接口，不碰 BLE |

---

## 十、实施阶段（每步一个验证点）

| 步 | 内容 | 验证点（用户本地） |
|---|---|---|
| 0 | 用户审核本文 + §12 七项逐项确认（**2026-12-20 已完成，全部采纳建议**） | 方案定稿 ✅ |
| 1 | vendor 3 组件 + 改分区 CSV + 新建 `main/Kconfig.projbuild` + model 打包；`fullclean` | 能 configure/build/flash；nvs 未丢（BLE 绑定/表盘还在）；分区表含 `model 01a80000 00380000` |
| 2 | 独立 TU 接入 `sr_engine.c` + `voice_words.c` + `voice_ui.c`，audio.c 加常开流；HOST 空实现 | 启动日志出现 `wn9_nihaoxiaoxin_tts` / `SR engine ready`；`$MEM` 无告警；无 mmap 崩溃 |
| 3 | **只做唤醒 + 胶囊，不接业务**（阶段一 go/no-go） | 喊「你好小鑫」→ 胶囊显示 + 命令通道就绪；**同时 `$STAT` 看推屏是否掉帧**——掉了就停 |
| 4 | 建队列 + core0 step 消费 + 命令词表 + 胶囊 3 秒消失（阶段二） | 逐条命令命中 → 胶囊显示词名 + 颜色、3 秒消失、`[CMD]` 正确；按 Q1 逐条开放业务驱动（OS 接口、不碰 BLE） |
| 5 | 诊断命令 + 收尾 | `voice` 命令输出状态；静默 3min 无误唤醒；播音乐唤醒率摸底（不设达标）；清理临时诊断 |

**go/no-go**：第 3 步是硬闸门。掉了停在阶段一，不硬上第 4 步。

---

## 十一、回滚

| 场景 | 回滚 |
|---|---|
| 掉帧 / 识别不稳 | 注释掉 `voiceUiInit()` 调用即可（任务不创建），分区/组件保留 |
| 整体失败 | 删 `model` 行、`storage` 恢复 `0x9a0000`、`fullclean` + 全量 `flash` 旧镜像；nvs 未动配置全保留 |
| 音频互斥影响录音 | `audio__voice_stream(false)` 或禁用语音，录音恢复 |
| HOST golden 受影响 | 用户 `make update-goldens && make test` 重生成 |

**兼容性**：BLE 协议零变化、App 零改动、无状态分叉；nvs 零变化；model 是新 data 分区，旧镜像忽略即可。

---

## 十二、已确认口径（2026-12-20 用户逐项确认，全部采纳建议）

> 7 项开放项已逐项询问，用户 7/7 采纳建议。正文中的 Q 引用均已同步为下列结论。

**Q1 —— 命令是否驱动业务？→ 分阶段：先显示后驱动**
阶段一仅显示、不驱动（稳住掉帧闸门）；阶段二逐条开放驱动，走 HYC 的 OS 级接口（`fig_cruise` 进/出巡航、`face` 切表盘、`fig_nav` 开 app），**不碰 BLE**、App 零改动。

**Q2 —— 命令词表怎么定？→ 按 HYC app 集重设**
唤醒词沿用「你好小鑫」（模型固定）；命令词按 HYC 能力重设：「打开巡航 / 关闭巡航 / 切换表盘 / 打开计时器 / 打开番茄钟 / 打开天气 / 显示内存 / 回到待机」，每条配拼音同义词。拼音规则照 `voice_words.c` 注释（小写空格分音节、无音调数字标点、`;` 分隔同义词）。

**Q3 —— 「鑫」字 → 补字到字体子集**
已静态确认：HYC `HarmonyOSSansSC-24.ttf` cmap **缺 U+946B「鑫」**（「你/好/小」均有；3734 字子集）。实施时 `tools/fonts/3500+symbols.txt` 加「鑫」，重跑 `tools/fonts/build-fonts.py` 重新生成字体；不改唤醒模型。

**Q4 —— 语音与录音互斥策略 → 语音优先、录音让位**
语音常开期间 `audio_rec_start()` 拒绝并提示「语音占用中」；语音未启用时录音照常。避免两路同时读同一 I2S。

**Q5 —— 麦克风增益 → 沿用 30dB，实测后再调**
阶段一沿用 HYC `mic_open()` 30dB（录音已验证可用）不动；实测误唤醒率偏多再下调到 24dB。

**Q6 —— 阈值运行时调节 → 阶段一不做，先只读诊断**
阶段一加 `voice` 只读命令（init_done/feed_alive/fetch_alive/wake_cnt/cmd_cnt/listening）；T-125 `$VOICE THRESH` 识别不稳时再补。

**Q7 —— 组件获取方式 → vendor 已裁剪验证版**
从 MotoNav 拷 `esp-sr` / `esp-dsp` / `dl_fft` 三个组件到 `HYC/components/`（cjson/codec_dev 已有，不重复）；保留 `espressif__` 前缀、`idf_component.yml` 改名 `.yml.vendored` 防联网覆盖。

---

## 十四、实施记录（2026-12-20）

**改动文件清单**（未提交）：

| 文件 | 改动 |
|---|---|
| `components/espressif__esp-sr/`（+esp-dsp、+dl_fft） | 从 MotoNav vendor 三个组件；manifest 均为 `.vendored`，保留 `espressif__` 前缀 |
| `partitions.csv` | `storage` 0x9a0000→0x620000，新增 `model 0x1a80000/0x380000`；nvs/ota/coredump/figstore 零漂移 |
| `main/Kconfig.projbuild` | 新建，`VP_AFE_INPUT_FORMAT`/`VP_CMD_WINDOW_MS`/`VP_MN_THRESHOLD`/`VP_AFE_HIGH_PERF` 四符号 |
| `sdkconfig.defaults` | 追加 `CONFIG_MODEL_IN_FLASH` + 5 个 SR 模型符号（对齐 MotoNav） |
| `components/figos/core/part.c` | HOST SIZES 表：`storage` 改 0x620000，加 `model 0x380000` |
| `components/figos/core/audio.h/.c` | 加常开流接口 `audio__voice_mic/stream/read/channels`；`mic_close()` 语音时 no-op；`audio_rec_start()` 语音占用时拒绝 |
| `components/figos/sys/voice.h/.c` | 新建语音模块：词表（9 条）+ SR 引擎（feed/fetch 钉 core1 prio5，栈 PSRAM）+ 跨核队列 + 胶囊状态机 + OS 级业务驱动 + `voice` 只读诊断；HOST/CrowPanel 下空实现 |
| `components/figos/sys/os.c` | include voice.h、`fig_run()` 里 bt+audio 之后 `voiceInit()`、`frame()` services 段 `voiceStep()`、`draw_all()` overlay `voiceDraw()`、注册 `voice` 命令 |
| `components/figos/CMakeLists.txt` | 加 `sys/voice.c`；非 CrowPanel 板 REQUIRES 加 `esp-sr` |
| `tools/fonts/3500+symbols.txt` + `HarmonyOSSansSC-24.ttf` + `MANIFEST.txt` | 补「鑫」U+946B（已验证 cmap glyph 3325）；字体 3734→3735 glyphs |
| `tools/fonts/build-fonts.py` | 修复既有 bug：`SPD80_NAME` 等常量在 `EXTERNAL` 引用前未定义（定义顺序前移），否则补字脚本无法运行 |

**与方案的偏差**（实现时细化）：
1. `voiceInit()` 放在 `audio_init()` **之后**（方案 §7.3 写的是"bt 之后、audio 之前"）——因为 `audio__voice_stream(true)` 要调 `mic_open()`，它依赖 `audio_init()` 里创建的 `outLock`；BLE 仍在语音之前，T-121 顺序约束不变。
2. 语音模块合为单个 `voice.c`（方案写的是 sr_engine/voice_words/voice_ui 多 TU）——便于 HOST 用一个 `#if` 整体隔离，减少构建分支。
3. 胶囊用实色圆角矩形 + 内缩黑底描边，中文文字用 `FIG_TYPE_CN_TITLE_SMALL`；3 秒到期整帧重绘消失（无局部擦除）。

**go/no-go**：烧录后喊「你好小鑫」→ 胶囊出现；`voice` 命令看 wake/cmd/enq/deq/draw 计数逐级递减；`$STAT` 看推屏是否掉帧（掉帧则注释 `voiceInit()` 调用回退）。

**静态审查补记（2026-12-21）**：交付前逐行静态审查 `voice.c`，修复一处确定的编译错误——`emit()` 函数体引用了 `s_cb` / `s_cb_ctx`，但两者在其后才声明，C 不允许先使用后声明，会报 `undeclared identifier`；已将 `static vp_sr_cb_t s_cb;` 与 `static void *s_cb_ctx;` 前移到 `emit()` 之前。随后与 MotoNav 已编译通过的 `sr_engine.c` 逐项对照：`xTaskCreatePinnedToCoreWithCaps`（`freertos/FreeRTOS.h` 隐式含 `idf_additions.h`）、`s_mn->create(..., s_cmd_window_ms)`、`set_det_threshold`、`afe_config_init(..., AFE_TYPE_SR, mode)`、`WAKENET_DETECTED`、`process_multinet` 进料/回卷逻辑、`get_feed_channel_num` 全一致；Kconfig 四个 `VP_*` 默认值与 MotoNav 相同。`git diff --check` 干净（仅 CRLF→LF 提示）。本次未编译、未烧录。

**用户本地编译补记（2026-12-21）**：用户本地 `idf.py build` 报两个错误，均已修复：
1. `voice.c:323 implicit declaration of fig__lock_now`——`fig__lock_now()` 定义在 `os.c:198` 但**未写进 `figos.h`**（私有 OS hook），`qs.c:38` / `power.c:67` 都是先局部 `extern` 再调用。在 `voice.c` include 段后补同样的 `extern void fig__lock_now(void);`。
2. `voice.c:5 unterminated #if`——文件开头 `#if !defined(HOST) && !defined(FIG_BOARD_CROWPANEL)` 到结尾缺 `#endif`，已在末尾补上（HOST/CrowPanel 下整个 TU 为空，接口由 `voice.h` 的 static inline 提供）。
- 顺带系统核对：`voice.c` 其余 `fig__` 调用（`fig__app_request_open/close`、`fig__cruise_exit`、`fig__face_set`）均在公共头文件声明；`audio__voice_*`（`core/audio.h`）、`settings_get`（`core/settings.h`）均已声明；`#if/#endif` 现 1:1 配平。

**实机首跑崩溃（2026-12-21，mmap 越界）**：编译通过后烧录，开机约 3.6 s 时 `esp_srmodel_init` 直接 abort：
```
E flash_mmap: Address 0x01a80000 is out of range for 24bit flash mapping
ESP_ERROR_CHECK failed: 0x102 (ESP_ERR_INVALID_ARG)
  srmodel_mmap_init at esp-sr/src/model_path.c:328
  esp_srmodel_init → sr_engine_init (voice.c:228) → voiceInit → fig_run (os.c:1056)
```
- **根因**：方案核对时把两个 Kconfig 符号搞混——`CONFIG_BOOTLOADER_FLASH_32BIT_ADDR=y` 只是 **flash 芯片支持** 32 位地址（SOC 能力），而真正决定 cache 能否 mmap >16MB 的是 `CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`，后者**没开**。MotoNav 也没开它，是靠把 model 放在 `0xC00000`（12MB <16MB）规避；HYC 的 model 在 `0x1a80000`（27.5MB），故触发 abort。§1 对比表 / §3.4 / §9 风险表原写"天然免疫"是**错误判断**，已逐条更正。
- **修复（用户确认方案 A）**：`sdkconfig.defaults` 与 `sdkconfig` 同时加两行——`CONFIG_IDF_EXPERIMENTAL_FEATURES=y`（先开实验特性总开关，否则 CACHE 符号隐藏）+ `CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH=y`。依赖链 `SOC_SPI_MEM_SUPPORT_CACHE_32BIT_ADDR_MAP=y` / `BOOTLOADER_FLASH_NEEDS_32BIT_ADDR_QUAD_FLASH=y` 原本已满足。
- **代价/回退**：该开关 Espressif 标 experimental（"不是所有 flash 都稳定"），GD25Q256 在 IDF 支持的 32 位地址芯片列表内。若实机异常，删这两行回退到方案 B（重排分区把 model 塞进 <16MB，代价是牺牲 OTA 或大幅重排）。
- **未采纳方案 B**：ota_0/ota_1 各 10MB 已占满到 20MB，app 实际 9.2MB；要腾 3.5MB 给 model 需缩 ota 或改单 app 分区，破坏 OTA 升级能力，代价大。
- 状态：改了 sdkconfig.defaults + sdkconfig，用户需重新 `idf.py build` 并全量 `flash`（**非 app-flash**——model 分区随全量烧录写入，且这次 bootloader 配置也变了）。烧录后 voice 启动不再 abort 即为 go。

---

## 十三、变更记录

| 日期 | 变更 |
|---|---|
| 2026-12-20 | 草案建立。核对于 `MotoNav-1.75C-IDF` 的 PLAN-077/078 + LOG-2026-12-14（T-103~T-122）与 `HYC` 的 `fig_run()`/`audio.c`/`board.c`/`CMakeLists.txt`/`partitions.csv`/`sdkconfig`/字体与组件体系，形成现状对比 + 架构建议 + 分区方案 + 实施阶段 + 7 项开放项。 |
| 2026-12-20 | 用户逐项确认 §12 七项，7/7 采纳建议：Q1 分阶段（先显示后驱动）、Q2 按 HYC app 集重设词表、Q3 补「鑫」字（已静态确认字体缺 U+946B）、Q4 语音优先录音让位、Q5 沿用 30dB 实测后再调、Q6 阶段一只只读诊断、Q7 vendor 三组件。正文 Q 引用已全部同步；方案定稿，进入待实施。**仍未改代码、未编译、未烧录、未提交**。 |
| 2026-12-20 | **阶段 0–5 实施完成**（详见 §14 实施记录）：vendor 3 组件、分区表加 `model`、Kconfig、`voice.c/h` 内核+UI、audio.c 常开流、os.c 四处接入、补「鑫」字重烘焙字体。编译验证进行中，未烧录、未提交。 |
| 2026-12-21 | 静态审查修复 `voice.c` 中 `emit()` 引用 `s_cb`/`s_cb_ctx` 未先声明的编译错误（声明前移）；与 MotoNav `sr_engine.c` 逐项对照 API/Kconfig/逻辑一致，`git diff --check` 干净。编译改由用户本地执行，未烧录、未提交。 |
| 2026-12-21 | 用户本地 build 报两错并修复：`fig__lock_now` 隐式声明（补局部 `extern`，与 qs.c/power.c 同法）、`voice.c:5 unterminated #if`（末尾补 `#endif`）。系统核对其余 `fig__`/`audio__voice_*`/`settings_get` 符号均有声明。未烧录、未提交。 |
| 2026-12-21 | 编译通过、实机首跑在 `esp_srmodel_init` abort：model 分区 27.5MB 超 16MB，`CACHE_32BIT_ADDR_QUAD_FLASH` 没开。更正 §1/§3.4/§9 中"天然免疫"的错误判断（混淆了 FLASH_32BIT_ADDR 与 CACHE_32BIT_ADDR_QUAD_FLASH）。用户确认方案 A：sdkconfig.defaults + sdkconfig 开启 experimental `IDF_EXPERIMENTAL_FEATURES` + `BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`。待用户全量 flash 实机验证。 |
