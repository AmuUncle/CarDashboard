# VoiceProbe-1.75C

面向 **ESP32-S3-Touch-AMOLED-1.75C** 的语音验证工程：离线语音唤醒（WakeNet9）+ 中文命令词识别（MultiNet7）+ 圆屏分色显示 + 实时内存/CPU/FPS/延迟监控。

全链路离线，不联网、不训练模型、不依赖云端 ASR。

---

## 1. 技术基线

| 项目 | 版本 / 位置 |
| --- | --- |
| ESP-IDF | v5.5.6，`D:\Software\Espressif\556`（由 `..\idf-env.cmd` 加载） |
| 芯片 | ESP32-S3R8，240 MHz，8 MB OPI PSRAM，32 MB Flash |
| 屏幕 | CO5300 QSPI AMOLED 466×466 圆屏；触摸 CST9217 |
| 音频 | ES7210（麦克风 ADC）+ ES8311（播放）+ 回声参考，16 kHz / 16 bit / `"MR"` 2 通道 |
| esp-sr | 2.4.7（`wn9_nihaoxiaoxin_tts` + `mn7_cn` + `fst`） |
| BSP | `waveshare/esp32_s3_touch_amoled_1_75c` 3.0.0 |
| LVGL | 9.5.0 + `esp_lvgl_adapter` 0.6.4 |

依赖全部由本机 Component Manager 缓存离线解析，首次 `reconfigure` 无需联网。

## 2. 快速开始

```bat
cd /d D:\Code\workbench\esp32\S3\VoiceProbe-1.75C
build.cmd                 :: 编译
flash.cmd COM9            :: 烧录（含 model 分区）
monitor.cmd COM9          :: 串口日志
```

> **必须 `flash`，不要用 `app-flash`。** `srmodels.bin`（2.9 MB）由 esp-sr 的 CMake 按 sdkconfig 自动打包并烧到 `model` 分区；改了任何模型选项都要全量 `flash`。

分区表：

| 分区 | 大小 | 说明 |
| --- | --- | --- |
| nvs | 24 KB | |
| phy_init | 4 KB | |
| factory | 6 MB | 应用程序（当前固件约 1.2 MB） |
| **model** | **8 MB** | `srmodels.bin`，标签必须是 `model` |
| storage | 2 MB | 预留 |

## 3. 词表

唤醒词由 WakeNet9 常驻检测；唤醒后打开 6 秒命令窗口，MultiNet7 只在此窗口内运行（省 CPU/PSRAM）。10 个命令词（ID 1~10）在 `main/voice_words.c` 中定义，同义词共用一个 ID；含同义词共 14 条注册短语。

| ID | 屏幕显示 | 注册拼音 | 颜色 | 动作日志 |
| --- | --- | --- | --- | --- |
| 0 | 你好小鑫 | `wn9_nihaoxiaoxin_tts` 模型（不进 MultiNet） | 紫 `#A78BFA` | `[WAKE]` |
| 1 | 打开灯光 | `da kai deng guang` / `kai deng` | 青 `#22D3EE` | `[ACT] light_on` |
| 2 | 关闭灯光 | `guan bi deng guang` / `guan deng` | 蓝 `#60A5FA` | `[ACT] light_off` |
| 3 | 切换颜色 | `qie huan yan se` | 琥珀 `#FBBF24` | `[ACT] color` |
| 4 | 显示内存 | `xian shi nei cun` | 绿 `#4ADE80` | `[MEM]` 详细快照 |
| 5 | 开始测试 | `kai shi ce shi` | 珊瑚 `#FB7185` | `[ACT] test_start` |
| 6 | 停止测试 | `ting zhi ce shi` | 红 `#EF4444` | `[ACT] test_stop` |
| 7 | 回到待机 | `hui dao dai ji` | 灰 `#94A3B8` | `[ACT] standby` |
| 8 | 开启巡航 | `kai xun hang` / `kai shi xun hang` | 青绿 `#2DD4BF` | `[ACT] cruise_on`（仅测试，无 BLE） |
| 9 | 关闭巡航 | `guan bi xun hang` / `guan xun hang` | 粉 `#F472B6` | `[ACT] cruise_off`（仅测试，无 BLE） |
| 10 | 切换表盘 | `qie huan biao pan` | 橙 `#FDBA74` | `[ACT] dial_next`（仅测试，无 BLE） |

> ID 8~10 是语音**识别测试指令**：命中后只打日志 + 分色显示，不会真的开关巡航/切表盘。VoiceProbe 是独立验证工程，不含主仪表盘的 BLE 链路。

拼音规则：全小写、空格分隔音节、不带声调/数字/标点。全部 25 个唯一音节已核对存在于 `mn7_cn/vocab`（408 音节）中。启动时 `esp_mn_commands_update()` 会拒绝非法词条并打印，若出现 `invalid pinyin` 请修正 `voice_words.c`。

改词表后若引入新汉字，需重新生成精简字库：

```
python tools/gen_font.py     :: 生成 main/ui/font_zh_24.c 与 font_zh_16.c
```

## 4. 识别状态机

```
IDLE (WakeNet 常驻)
  └─ WAKENET_DETECTED → disable_wakenet() → clean(MultiNet) → 打开 6 s 窗口
        LISTENING: 把 AFE fetch 出的增强单声道数据累积到 mn_chunksize 再 detect()
          ├─ ESP_MN_STATE_DETECTED → [CMD] + 分色显示 + clean() + enable_wakenet() → IDLE
          ├─ ESP_MN_STATE_TIMEOUT  → [TIMEOUT] + clean() + enable_wakenet() → IDLE
          └─ 墙钟超过窗口          → [TIMEOUT] + clean() + enable_wakenet() → IDLE
```

唤醒所在那一帧不喂 MultiNet，避免把唤醒词误当命令词。`feed`/`fetch` 两个任务钉在 core 1，UI 与 1 Hz 监控任务在 core 0。

## 5. 日志格式

USB-Serial-JTAG 输出（`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`），可直接导出到表格。

**1 Hz 资源行** — 表头由 `[STAT]` 首行给出：

```
[STAT] t_ms,heap_int,heap_psram,min_ever,largest_int,largest_psram,cpu_pct,
       afe_us_avg,afe_us_max,mn_us_avg,mn_us_max,frames,fps,wake,cmd,timeout,
       lat_ms,prob,feed_hw,fetch_hw,stat_hw
```

| 字段 | 含义 |
| --- | --- |
| heap_int / heap_psram | `heap_caps_get_free_size()` 空闲内部 RAM / PSRAM（字节） |
| min_ever | 内部 RAM 历史最低空闲 |
| largest_int / largest_psram | `heap_caps_get_largest_free_block()` 最大连续块 |
| cpu_pct | `vTaskGetRunTimeStats()`：`100 − IDLE%` |
| afe_us_* / mn_us_* | AFE fetch 帧 / MultiNet detect 单帧耗时（avg / max，微秒） |
| frames / fps | 周期内 AFE 帧数；LVGL `REFR_READY` 事件统计的刷新率 |
| wake / cmd / timeout | 累计事件数 |
| lat_ms / prob | 最近一次识别延迟与置信度 |
| feed_hw / fetch_hw / stat_hw | 任务栈高水位（words） |

**事件行**：

```
[WAKE]    t_ms=... wn_index=1 wn_model=1 volume=-32.0dB
[CMD]     t_ms=... id=1 text=打开灯光 cmd_id=1 prob=0.870 latency_ms=420 string="da kai deng guang"
[TIMEOUT] t_ms=... reason=window|multinet latency_ms=6000
[RMS]     3000 ms, 187000 frames/ch, ch0=123.4/peak2100 ch1=8.2/peak190 ...
[RAW]     前 8 个交错样本（判断 TDM 通道数用）
[ACT] / [MEM] 命令动作与内存快照
```

## 6. 可调配置

`idf.py menuconfig` → **VoiceProbe Configuration**（或直接改 `main/Kconfig.projbuild` 与 `sdkconfig.defaults`）：

| 选项 | 默认 | 用途 |
| --- | --- | --- |
| `VP_AFE_INPUT_FORMAT` | `"MR"` | AFE 输入布局；长度即 I2S 通道数 |
| `VP_CMD_WINDOW_MS` | 6000 | 唤醒后命令窗口 |
| `VP_MN_THRESHOLD` | 30 | MultiNet 阈值 = 值/100 |
| `VP_AFE_HIGH_PERF` | y | 关掉改 `AFE_MODE_LOW_COST` |
| `VP_SELFTEST_DURATION_MS` | 3000 | 0 = 跳过 P2 自检 |
| `VP_STAT_PERIOD_MS` | 1000 | 监控周期 |

模型选择（`sdkconfig.defaults` **和** `sdkconfig` 两处都要改）：`CONFIG_SR_WN_WN9_NIHAOXIAOXIN_TTS=y`、`CONFIG_SR_MN_CN_MULTINET7_QUANT=y`。本地 esp-sr 2.4.7 预置 50+ 个 WakeNet9 模型，换唤醒词只需改这个 symbol 并全量 `flash`。

> 坑：ESP-IDF 只在 `sdkconfig` 不存在时才读 `sdkconfig.defaults`。工程里已有 `sdkconfig`，**只改 defaults 不生效**——必须同步改 `sdkconfig` 里对应的 `CONFIG_SR_WN_*` 行（旧值改为 `is not set`，新值改为 `=y`），否则 configure 时会被覆盖回旧模型。

## 7. P2 音频通道实测

启动时 `[RMS]` 行打印各逻辑通道的 RMS 与峰值。对着板子说话时：

- 有信号且随语音起伏的是**麦克风通道**；
- 接近 0、只在扬声器播放时才有信号的是**回声参考通道**；
- 若所有通道都接近 0，说明 ES7210 / I2S 配置与硬件不匹配。

`"MR"` 假定 `ch0=mic, ch1=reference`（与 `xiaozhi` 对本板子的配置、官方 `05_Spec_Analyzer` 的 16 kHz / 2 声道一致）。若实测相反或发现是 4 通道 TDM，把 `VP_AFE_INPUT_FORMAT` 改为 `"RM"` / `"RMNM"`（4 通道，官方 `03_esp-brookesia` 用法）/ `"MMNR"` / `"M"`，重新编译烧录。通道数会自动跟随字符串长度。

> 改配置后请用 `[RMS]` 与 `[WAKE]` 复测，不要只看编译是否通过。

## 8. 目录结构

```
VoiceProbe-1.75C/
├── CMakeLists.txt, partitions.csv, sdkconfig.defaults
├── dependencies.lock, managed_components/   (组件管理器离线解析产物)
├── build.cmd / flash.cmd / monitor.cmd
├── main/
│   ├── app_main.c            入口 + 事件回调 + 命令动作
│   ├── voice_words.h/.c      词表（ID / 中文 / 拼音 / 颜色）
│   ├── Kconfig.projbuild     项目可调参数
│   ├── audio/audio_hw.c      I2C + I2S + ES7210，RMS 自检
│   ├── sr/sr_engine.c        AFE + WakeNet9 + MultiNet7 + 状态机
│   ├── ui/ui.c               圆屏 LVGL 界面（分色/次数/时间/资源行）
│   ├── ui/font_zh_16.c, font_zh_24.c   精简中文字库
│   └── stats/stats.c         1 Hz 资源监控 + CSV 日志
├── tools/gen_font.py         从源码中文自动重新生成字库
├── tools/idf-env.sh          Git-Bash 环境变量（可选）
└── docs/README.md, TEST-PLAN.md
```

## 9. 常见问题

| 现象 | 处理 |
| --- | --- |
| `esp_srmodel_init("model") found no models` | 用了 `app-flash`；改 `flash.cmd` 全量烧录 |
| 启动打印 `esp_mn_commands_update() rejected ...` | 拼音音节不在 `mn7_cn/vocab`，修正 `voice_words.c` |
| 唤醒无反应 | 看 `[RMS]` 是否有麦克风信号；检查 `VP_AFE_INPUT_FORMAT`；确认模型分区已烧 |
| 中文显示为方框 | 新增汉字后没重跑 `python tools/gen_font.py` |
| CPU 或 PSRAM 吃紧 | 关 `VP_AFE_HIGH_PERF`；`[STAT]` 里看 `cpu_pct` 与 `heap_psram` |
| 屏幕四角内容被切 | UI 元素已限制在内切圆内；新增元素请保持在中心 ±200 px |
| 想任意中文唤醒词（如"小土豆"） | 方案 A 不支持：WakeNet 只能用预置模型；需改走「MultiNet 常驻」方案或乐鑫定制 |

## 10. 已知边界

- 唤醒词只能从 esp-sr 预置 WakeNet 模型中选择，命令词无此限制。
- 面板资源行与状态行使用精简字库，只覆盖源码中出现的汉字。
- 工程已完成**编译验证**（`idf.py build` 通过、模型分区打包正确）；**实机验证**请按 `docs/TEST-PLAN.md` 逐项执行。
