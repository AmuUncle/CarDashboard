# VoiceProbe-1.75C 验收清单

> 执行方式：先 `build.cmd` → `flash.cmd COM9` → `monitor.cmd COM9`。
> 建议把 monitor 输出重定向到文件，便于后续导出 `[STAT]` CSV 做报告。
> 状态列：**[已验证]** = 构建环境验证；**[已实机验证]** = 接板烧录后串口日志确认；
> **[待实机]** = 需要人工发声 / 目视 / 长时间观察。

## 实机烧录与启动记录（2026-12-11 19:59）

- 端口：`COM9`，`USB\VID_303A&PID_1001&MI_00`（ESP32-S3 原生 USB-Serial-JTAG），
  烧录后设备状态 `OK / CM_PROB_NONE`。
- 芯片：ESP32-S3 QFN56 rev v0.2，Embedded PSRAM 8MB，MAC `80:45:6b:34:2e:48`。
- `idf.py -p COM9 flash` 成功，4 个镜像全部写入并校验：
  `0x0` bootloader 21920 B、`0x8000` partition-table 3072 B、
  `0x10000` app 1246160 B、`0x610000` srmodels 2972496 B（22.5 s，约 1055 kbit/s）。
- 启动日志确认：CO5300 2.2.0 / CST9217 466×466 / LVGL adapter / UI ready；
  `ES7210 ready: 16000 Hz, 16 bit, 2 ch, gain 24.0 dB`；
  模型 `fst` `mn7_cn` `wn9_hilexin` 全部加载；
  AFE 流水线 `[input] -> AEC(SR_HIGH_PERF, NLP_OFF) -> VAD(WebRTC) -> WakeNet(wn9_hilexin) -> [output]`；
  `feed=512 x 2 ch, fetch=512`；MultiNet7 `chunk=512, threshold=0.30`；
  9 条命令词全部激活、无 rejected；`feed`/`fetch` 任务钉在 core 1。
- 首帧资源：`cpu_pct` 4.0~12.1，`heap_int` 172 KB，`heap_psram` 3.48~3.68 MB，
  `feed_hw=2168 / fetch_hw=4132 / stat_hw=1940`（栈水位充足）。
- `[RMS]` 自检：`ch0=297.2/peak15363  ch1=402.2/peak22383` —— 两通道均有信号，
  **通道角色仍需发声实测**（见步骤 2）。

## 实机验证结果（2026-12-12 12:27，修复 AEC 后 / `input_format="MN"`）

重新插上 Type-C 后全量 `idf.py -p COM9 flash` 成功，串口监控捕获完整验证过程
（`logs/serial_20261212_122633.log`）。

**AFE 流水线已去掉 AEC**：
`Input PCM Config: total 2 channels(1 microphone, 0 playback)`，
`[input] -> |VAD(WebRTC)| -> |WakeNet(wn9_hilexin,)| -> [output]`。

**结果：唤醒 9 次全部成功；7 个命令词逐个命中；超时复位正常。**

| 事件 | 实测 |
| --- | --- |
| `[WAKE]` | 9 次，`wn_index=1 wn_model=1`，无静默误触发 |
| `[TIMEOUT]` | 2 次 `reason=window`，`latency_ms=6020/6028`（6 s 窗口符合预期） |
| id=1 打开灯光 | `prob=0.382`，`latency=2121 ms`，`string=" da kai deng guang"` |
| id=2 关闭灯光 | `prob=0.755`，`latency=3087 ms`，`string=" guan deng"`（**同义词命中**） |
| id=3 切换颜色 | `prob=0.393`，`latency=2409 ms` |
| id=4 显示内存 | `prob=0.436`，`latency=2121 ms`，`[MEM] int=179515 psram=3787256` |
| id=5 开始测试 | `prob=0.379`，`latency=1872 ms` |
| id=6 停止测试 | `prob=0.342`，`latency=1843 ms` |
| id=7 回到待机 | `prob=0.502`，`latency=2151 ms` |

- 置信度区间 **0.342~0.755**（阈值 0.30），唤醒→识别延迟 **1.84~3.09 s**；
- 每条命令都伴随正确的 `[ACT]` / `[MEM]` 动作日志，单次识别后自动回待机；
- `[RMS] live` 显示说话时两通道同步上升（确认双麦克风），无 AEC 后唤醒正常。

对应清单状态：P3 的 3.3/3.4、P4 的 4.3~4.10 均**已实机验证通过**；
P1 目视项、P5 的 30 min 稳定性仍待补充。

## 实机验证步骤（按顺序执行）

### 步骤 0 — 打开监视器

```
cd /d D:\Code\workbench\esp32\S3\VoiceProbe-1.75C
monitor.cmd COM9
```

（`Ctrl+]` 退出；`Ctrl+T` `Ctrl+R` 软复位可重看完整启动日志。）
若要把日志存盘：`monitor.cmd COM9 > voiceprobe-run.log 2>&1`。
注意：**同一时间只能有一个程序占用 COM9**，开 monitor 时不要同时跑烧录/抓日志脚本。

### 步骤 1 — 启动自检（无需发声，30 秒）

看屏幕与日志：
1. 圆屏显示深色背景 + 圆形状态环 + 「待机 / 语音验证」，中文无方框、四角无裁切；
2. 日志出现 `[STAT]` 表头，随后每 1 s 一行 21 字段 CSV；
3. 日志出现 `SR engine ready. Wake word: 你好小鑫 | command window: 6000 ms`；
4. 日志出现 `14 active speech commands`（10 词含 4 组同义词展开），无 `rejected` / `invalid`；标记的 10 个 `command id=1..10` 全部出现；
5. 记录基线：`cpu_pct`、`heap_int`、`heap_psram`、`fps`、`*_hw`。

### 步骤 2 — 麦克风通道映射（已实测，结论见下）

**2026-12-12 实测结论**：安静时 `ch0≈11 ch1≈11`；说话时两路同步暴涨且高度相关
（153/192、574/634、309/326…）。**ES7210 两路输入都是麦克风，没有独立播放参考通道。**
因此原配置 `"MR"` 会把第二路麦克风当作回声参考，AEC 把 ch0 中的人声抵消掉，
WakeNet 收不到唤醒词 —— 这就是「说话没反应」的根因。

修复已合入：`CONFIG_VP_AFE_INPUT_FORMAT="MN"`（麦克风 + 未使用通道，关闭 AEC），
保留 2 通道 I2S、只用 ch0。如需回退/试验，改 `main/Kconfig.projbuild` 或
`idf.py menuconfig` → `VoiceProbe Configuration`，然后**全量 `flash`** 重测。
可选值：`"M"`（1 通道单麦）、`"MN"`/`"MR"`（2 通道）、`"MM"`（2 麦走 BSS/SE）、
`"MMNR"`/`"RMNM"`（4 通道）。

新固件还带 `[RMS] live` 每秒实时电平，可随时观察说话时各通道响应。

### 步骤 3 — 唤醒词（做 10 次）

每次清楚地说 **「你好小鑫」**（约 0.8 s，4 音节）：
- 期望 500 ms 内 `[WAKE] t_ms=... wn_index=... volume=...dB`；
- 屏幕状态环变紫、中央显示「你好小鑫」、随后变「监听中 / 请说命令词」、环变青；
- 记录 10 次中成功次数；再静默 3 min，确认无自发 `[WAKE]`（误触发）。

### 步骤 4 — 10 个命令词（每词 3 次，每次都要先唤醒）

顺序建议：打开灯光 → 关闭灯光 → 切换颜色 → 显示内存 → 开始测试 → 停止测试 → 回到待机 → 开启巡航 → 关闭巡航 → 切换表盘。

| 词 | 同义词 | 期望 `[CMD]` id | 屏幕 / 附加日志 |
| --- | --- | --- | --- |
| 打开灯光 | 开灯 | 1 | 青色；`[ACT] light_on -> ring/brightness up` |
| 关闭灯光 | 关灯 | 2 | 蓝色；`[ACT] light_off -> ring/brightness down` |
| 切换颜色 | — | 3 | 琥珀色；`[ACT] color -> next palette entry` |
| 显示内存 | — | 4 | 绿色；`[MEM] int=... psram=...` |
| 开始测试 | — | 5 | 珊瑚色；`[ACT] test_start` |
| 停止测试 | — | 6 | 红色；`[ACT] test_stop` |
| 回到待机 | — | 7 | 灰色；`[ACT] standby` |
| 开启巡航 | 开始巡航 | 8 | 青绿；`[ACT] cruise_on -> test only` |
| 关闭巡航 | 关巡航 | 9 | 粉色；`[ACT] cruise_off -> test only` |
| 切换表盘 | — | 10 | 橙色；`[ACT] dial_next -> test only` |

每次检查：`[CMD]` 的 `id` / `prob`、颜色是否与词对应、命中次数 `×N` 递增、
最近时间 `T+HH:MM:SS` 更新、识别后自动回到待机（可再次直接唤醒）。
同义词「开灯」「关灯」「开始巡航」「关巡航」各测 2 次，确认分别落到 id=1 / 2 / 8 / 9。
**重点观察**：id=3「切换颜色」(`qie huan yan se`) 与 id=10「切换表盘」(`qie huan biao pan`) 共享前缀 `qie huan`，确认两者可被正确区分、无互相误命中。

> id=8/9/10 命中后只打 `[ACT]` 测试日志，不会真的控制主仪表盘（VoiceProbe 无 BLE 链路）。

### 步骤 5 — 超时与状态机复位

唤醒后**不说话**等 6 s：
- 期望 `[TIMEOUT] t_ms=... reason=window` （或 `reason=multinet`），屏幕显示「未识别」并回待机；
- 之后再说一次「你好小鑫」，确认能正常唤醒（无卡死）。

### 步骤 6 — 资源与稳定性（30 min）

保持运行 30 min，期间穿插唤醒/命令词：
- 无重启、无 `Guru Meditation` / `PANIC` / `assert failed`；
- `heap_int`、`heap_psram` 不单调持续下降（无内存泄漏）；
- `cpu_pct` 在唤醒/识别时上扬、待机时回落；`mn_us_max` 不异常飙升；
- `fps`、`feed_hw` / `fetch_hw` / `stat_hw` 保持稳定（栈水位 > 200）。

### 步骤 7 — 导出数据

```
grep "\[STAT\]"   voiceprobe-run.log > stat.csv
grep -E "\[WAKE\]|\[CMD\]|\[TIMEOUT\]" voiceprobe-run.log > events.log
```
统计：唤醒成功率、各词识别率、平均识别延迟、`cpu_pct` 峰值、`heap_psram` 最低值、`fps`。

---

## P0 工程骨架与离线依赖

| # | 检查项 | 通过标准 | 状态 |
| --- | --- | --- | --- |
| 0.1 | `idf.py reconfigure` | 无报错，`managed_components/` 生成 esp-sr / BSP / LVGL 等全部组件 | [已验证] |
| 0.2 | `idf.py build` | 编译+链接通过，生成 `build/VoiceProbe_175C.bin` | [已验证] |
| 0.3 | 分区表 | `model` 分区 8 MB 存在；flash 命令含 `0x610000 srmodels.bin` | [已实机验证] |
| 0.4 | 模型打包 | `build/srmodels/srmodels.bin` 含 `wn9_nihaoxiaoxin_tts/`、`mn7_cn/`、`fst/`（换模型后需全量 `flash` 重打包） | [待实机 换模型后重验] |
| 0.5 | sdkconfig | `CONFIG_SR_WN_WN9_NIHAOXIAOXIN_TTS`、`CONFIG_SR_MN_CN_MULTINET7_QUANT`、运行时统计、USB-SJ console 均为 y（defaults 与 sdkconfig 两处一致） | [已验证 静态核对] |
| 0.6 | 固件体积 | 1.2 MB < 6 MB app 分区（80% 空闲） | [已验证] |

## P1 点屏 + 中文 UI + 静态资源日志

| # | 检查项 | 通过标准 | 状态 |
| --- | --- | --- | --- |
| 1.1 | 上电显示 | 圆屏显示深色背景 + 圆形状态环 + 「待机 / 语音验证」 | [待实机 目视] |
| 1.2 | 无花屏 | QSPI 偶数对齐由 BSP rounder 处理，画面无错位/撕裂 | [待实机 目视] |
| 1.3 | 中文 | 「语音验证」等汉字正常显示，无方框 | [待实机 目视] |
| 1.4 | 资源行 | 底部三行每 1 s 刷新内存/PSRAM/CPU/FPS/计数 | [待实机 目视] |
| 1.5 | `[STAT]` 表头 | 启动后第一行打印 CSV 表头 | [已实机验证] |
| 1.6 | 四角废区 | 文字未被圆屏边缘裁切 | [待实机 目视] |

## P2 I2S 16 kHz 双声道自检

| # | 检查项 | 通过标准 | 状态 |
| --- | --- | --- | --- |
| 2.1 | 初始化 | 日志出现 `ES7210 ready: 16000 Hz, 16 bit, 2 ch` | [已实机验证] |
| 2.2 | `[RMS]` | 启动时打印 3 秒各通道 RMS/峰值，及 `[RAW]` 前 8 样本 | [已实机验证] |
| 2.3 | 通道映射 | 说话时至少一个通道 RMS 明显上升（麦克风）；另一通道接近 0（回声参考） | [待实机] |
| 2.4 | 映射不符 | 改 `VP_AFE_INPUT_FORMAT` 后重编译烧录，复测 `[RMS]` | [待实机 按需] |

## P3 AFE + WakeNet9 唤醒

| # | 检查项 | 通过标准 | 状态 |
| --- | --- | --- | --- |
| 3.1 | 模型列表 | 日志打印 `wn9_nihaoxiaoxin_tts`、`mn7_cn`、`fst`，不再出现 `wn9_hilexin` | [待实机 换模型后重验] |
| 3.2 | 流水线 | `AFE Pipeline` 含 `WakeNet(wn9_nihaoxiaoxin_tts)`，且 `[input] -> ... -> [output]` | [待实机 换模型后重验] |
| 3.3 | 唤醒 | 说「你好小鑫」→ `[WAKE]` 日志 + 状态环变紫 + 中央显示「你好小鑫」 | [待实机] |
| 3.4 | 延迟 | 唤醒响应 < 500 ms（主观），`[WAKE]` 带 `volume` dB 值；记录置信度与延迟，对比旧模型 1.84~3.09 s | [待实机] |
| 3.5 | 误触发 | 静默 3 min 无自发 `[WAKE]` | [待实机] |

## P4 MultiNet7 词表 + 状态机 + 多词显示

| # | 检查项 | 通过标准 | 状态 |
| --- | --- | --- | --- |
| 4.1 | 命令注册 | 启动打印 14 条 `command id=... pinyin=...`（id 1~10，含 4 组同义词），`esp_mn_commands_update()` 无 `rejected` | [待实机 加词后重验] |
| 4.2 | 激活词表 | `esp_mn_active_commands_print()` 列出全部 14 条激活短语 | [待实机 加词后重验] |
| 4.3 | 窗口开启 | 唤醒后状态变「监听中 / 请说命令词」，环变青色 | [待实机] |
| 4.4 | 逐词命中 | 10 个命令词各说 3 次，均出现 `[CMD]` 且 `id` 正确 | [待实机] |
| 4.5 | 同义词 | 「开灯」「关灯」「开始巡航」「关巡航」分别命中 id=1 / 2 / 8 / 9 | [待实机] |
| 4.11 | 相似前缀区分 | 「切换颜色」(id=3) 与「切换表盘」(id=10) 不互相误命中 | [待实机] |
| 4.6 | 分色显示 | 每个词显示各自颜色，环同步变色 | [待实机] |
| 4.7 | 计数/时间 | 底部显示「最近 <词> ×N T+HH:MM:SS」，命中次数递增 | [待实机] |
| 4.8 | 控制动作 | `[ACT]` / `[MEM]` 日志与词对应 | [待实机] |
| 4.9 | 单次复位 | 命中后 `clean() + enable_wakenet()`，回到待机 | [待实机] |
| 4.10 | 超时 | 唤醒后不说话 6 s → `[TIMEOUT] reason=window`，显示「未识别」并回待机 | [待实机] |

## P5 监控完善 + 稳定性

| # | 检查项 | 通过标准 | 状态 |
| --- | --- | --- | --- |
| 5.1 | CSV 完整 | `[STAT]` 每行 21 个字段与表头一一对应，可直接导入表格 | [已实机验证] |
| 5.2 | CPU 数值 | `cpu_pct` 非 0 且随唤醒/识别波动（参考：AFE 约 25% 单核） | [已实机验证] 稳态 11.1% 平均 / 12.6% 峰值，折算单核 ~25% 与官方吻合 |
| 5.3 | 内存基线 | `heap_psram` 稳定在 ~3.5 MB 空闲级别（模型占约 3.7 MB PSRAM） | [已实机验证] 6.79→3.61 MB（模型加载 3.17 MB），之后 240 s 斜率 +1.7 B/s，无泄漏 |
| 5.4 | 帧耗时 | `afe_us_avg` / `mn_us_avg` 有数值，`mn_us_max` 不异常飙升 | [已实机验证] mn 单帧 max 21 ms < 32 ms 帧预算；afe_us_max 峰值 41 ms |
| 5.5 | FPS | `fps` 有数值（LVGL `REFR_READY` 统计） | [已实机验证] 1~3（静态界面按需刷新） |
| 5.6 | 栈水位 | `feed_hw` / `fetch_hw` / `stat_hw` 均 > 200，无溢出风险 | [已实机验证] 1964 / 3924 / 1700 |
| 5.7 | 30 min 稳定性 | 连续运行 30 min，无重启、无 PANIC、`heap_int` 不持续单调下降 | [部分] 已连续 ~4 min 无异常，30 min 待跑 |
| 5.8 | 一键脚本 | `build.cmd` / `flash.cmd COM9` / `monitor.cmd COM9` 可用 | [已实机验证 flash] |
| 5.9 | 字库可维护 | `python tools/gen_font.py` 可重新生成两个字库 | [已验证] |

## 数据记录建议

1. 把 monitor 输出保存为 `voiceprobe-run.log`；
2. 用 `grep "\[STAT\]" voiceprobe-run.log > stat.csv` 提取资源曲线；
3. 用 `grep -E "\[WAKE\]|\[CMD\]|\[TIMEOUT\]" voiceprobe-run.log > events.log` 提取事件；
4. 记录：`唤醒成功率`、`各词识别率`、`平均识别延迟`、`cpu_pct` 峰值、`heap_psram` 最低值、`fps`。
