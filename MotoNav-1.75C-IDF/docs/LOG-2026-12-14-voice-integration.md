# LOG-2026-12-14 离线语音栈融入主仪表盘（PLAN-077）

- 日期：2026-12-14
- 关联任务：T-103（PLAN-077，A 级）
- 状态：实施完成，待用户本地 `fullclean` + `flash` 验收

---

## 一、背景与需求

把 `VoiceProbe-1.75C` 已实测跑通的离线语音链路（WakeNet9 唤醒 + MultiNet7 命令词）融入主车载仪表盘。用户三项决策：

| 决策点 | 结论 |
|---|---|
| AEC | 关闭（板载 ES7210 两路都是麦克风，无播放参考通道）；车内放音乐唤醒率下降属已知限制，V6 摸底不设达标 |
| 命令是否驱动业务 | **不驱动**。命中后只在屏幕顶部显示识别结果胶囊（3 秒自动消失），App 零改动 |
| 掉帧闸门 | 同意。阶段一只做唤醒 + 显示，60fps 掉了即停，不进阶段二 |

关键简化：砍掉原方案的 `cruiseEnter()` 抽取 / `cruiseExit()`/`dialCycle()` 调用 / `T,CE`+`#DIAL,n` 通知链，跨核队列消费端只写一个显示状态。

## 二、实施前的方案修正（先改文档再动手）

核查推翻草案 §2.4 两个假设：

1. **组件不在主工程**。主工程无 `idf_component.yml` / `managed_components/` / `components/`，esp-sr 及其传递依赖根本没被下载，加 REQUIRES 只会报 "component not found"。
2. **`audio_hw.c` 离不开 Waveshare BSP**。BSP 会带进第二套 LVGL 显示栈，且 `bsp_i2c_init()` 会与 `WireCompat.cpp:18` 的 `i2c_new_master_bus()` 重复建 I2C0。

用户选定 **vendor 本地裁剪组件** 路径。

## 三、实施内容

### 3.1 组件（vendor 到 `components/`，45MB）

| 组件 | 裁剪 |
|---|---|
| `espressif__esp-sr` | 272MB → 39MB：`lib/` 只留 `esp32s3`；`esp-tts/esp_tts_chinese/` 只留 `esp32s3`+`include`+语音 `.dat`；`model/` 只留 `wn9_nihaoxiaoxin_tts` / `mn7_cn` / `fst` |
| `espressif__esp_codec_dev` / `espressif__esp-dsp` / `espressif__dl_fft` / `espressif__cjson` | 原样复制 |

**两个必须遵守的坑**：目录名保留 `espressif__` 前缀（esp-sr CMake 用 `idf_component_get_property(... espressif__esp-dsp ...)` 按注册名找库）；manifest 改名 `idf_component.yml.vendored`，防组件管理器联网重新解析覆盖 vendor 版本（保留内容供溯源）。

### 3.2 分区（`partitions_motonav.csv`）

```
app0,     app,  factory,  0x10000,  0x1AE0000,   # 30.4MB → 26.9MB
model,    data, spiffs,   0x1AF0000, 0x380000,   # 3.5MB 装 2.83MB srmodels.bin
userbg,   data, 0x41,     0x1E70000, 0x100000,
coredump, data, coredump, 0x1F70000, 0x10000,
dogres,   data, 0x40,     0x1F80000, 0x80000,
```

防呆等式：`0x10000 + 0x1AE0000 + 0x380000 = 0x1E70000`。nvs（`0x9000/0x5000`）、userbg、coredump、dogres 偏移零漂移，收尾正好 32MB。改 CSV 后必须 `fullclean`；换模型必须全量 `flash`（不能 `app-flash`）。

### 3.3 配置

- `main/Kconfig.projbuild`（新建）：`VP_AFE_INPUT_FORMAT="MN"` / `VP_CMD_WINDOW_MS=6000` / `VP_MN_THRESHOLD=30` / `VP_AFE_HIGH_PERF`
- `sdkconfig` + `sdkconfig.defaults`：生效 `CONFIG_SR_WN_WN9_NIHAOXIAOXIN_TTS=y` + `CONFIG_SR_MN_CN_MULTINET7_QUANT=y`（`MN_CN_NONE` 取消），NS/VAD 走 WebRTC；VP_* 符号同步补入 `sdkconfig`

### 3.4 代码（新增 `main/app/src/voice/` 7 文件）

| 文件 | 内容 |
|---|---|
| `sr_engine.c/.h` | 去 `stats.h` 依赖（改 `[PERF]` 日志宏），保留 `SR_CORE=1` / `afe_perferred_core=1` |
| `audio_hw.c/.h` | **脱离 BSP**：`voice_i2c_bus()` 复用主工程 Wire 的 I2C0；自建 duplex I2S（SCLK9/MCLK16/LCLK45/DOUT8/DSIN10）+ esp_codec_dev 直驱 ES7210（16kHz/2ch/24dB，地址 0x80） |
| `voice_i2c_bridge.cpp/.h` | `extern "C"` 暴露 `Wire.busHandle()` 给 C 侧 |
| `voice_words.c/.h` | 词表（「你好小鑫」+ 10 条命令），沿用 T-102 版本 |
| `voice_ui.h` | **就地定义在单编译单元**（不进 DeviceContext.h）：`voiceCmd{resultId,shownAt}` + `QueueHandle_t` + 回调 `voice_on_sr_event`（core1 只 `xQueueSend`）+ `voiceUiInit`/`voiceUiTick`（core0 帧首消费、3 秒清显、置 `needFlush`）+ `drawVoiceCapsule`（顶部圆角胶囊，24 位色转 RGB565） |

`MotoNav.ino` 三处接入：

1. setup 末尾（`animateBoot` 之后）`voiceUiInit()` —— 不阻塞校时链路
2. loop 帧首 `voiceUiTick()`
3. 绘制段 `drawSysMenu()` 前：`if (!screenSaverOn && deviceControls.locked == false && !sysMenuOn) drawVoiceCapsule()`

命令命中**只显示不驱动业务**，不发 BLE，App 零改动、无状态分叉。

### 3.5 字库补字

实施中发现主项目 `cn24` 缺「鑫」（U+946B 不在 3500 常用字集），会让胶囊显示方框。`tools/cn.conf` 追加 `"鑫"`，用临时 venv（numpy+Pillow，用完已删）重跑 `cn_assets.py`：字库 3732 → **3733 字**，仅 +1417 字节（一个 24px 字的 4bit 掩码），codes 表含 37995。

## 四、静态自检

- 分区验算零漂移；组件名映射与 `idf_component_get_property` 一致；manifest 已改名
- 所有配置符号在 Kconfig / sdkconfig 有定义；vendor + IDF 头文件均存在
- 回调签名 `vp_sr_cb_t` 匹配；core1 只 send / core0 帧首 receive；`SR_CORE=1`
- `voice_ui.h` 无 `cruiseExit`/`dialCycle`/`dialStyleSet`/`T,CE`/`#DIAL` 调用
- 全 RGB565；无局部擦除；校时链路未被音频初始化阻塞
- `git diff --check` 干净
- **助手未编译未烧录**（项目铁律）

## 五、验收要点（用户本地，按 PLAN-077 §六 5 步）

```bat
cd /d F:\develop\workbench\esp32\S3\CarDashboard\MotoNav-1.75C-IDF
idf.py fullclean
idf.py -p COM3 flash monitor
```

1. configure 通过（vendor 组件被本地解析，`srmodels.bin` 打进 `model` 分区）
2. 启动日志出现 `wn9_nihaoxiaoxin_tts`、`Wake word: 你好小鑫`
3. 屏幕胶囊「你好小鑫」无方框（字库补字生效）
4. **go/no-go**：喊唤醒词观察 60fps 主循环是否掉帧；掉了即停在阶段一，不硬上
5. 阶段二：唤醒后说「开启巡航 / 关闭巡航 / 切换表盘」，顶部胶囊显示对应词名 + 颜色，3 秒后自动消失；确认无业务动作、App 无异常

注：VoiceProbe 的 `test-tone` 用 TTS 外放给麦克风听的测法同样适用（见 TEST-PLAN）。

## 六、回滚

- 功能回退：注释掉 `MotoNav.ino` 里 `voiceUiInit()` 调用即可（任务不再创建），分区/组件保留
- 整体回退：分区表 app0 改回 `0x1E60000`、删除 `model` 行 → `fullclean` → 全量 `flash` 旧镜像；nvs 偏移未动，BLE 绑定与设置全保留
- 字库回退：`tools/cn.conf` 删 `"鑫"`、重跑 `cn_assets.py`（旧文件备份在临时目录，仅本次会话有效）

---

## 七、首轮烧录失败与修复（PLAN-078 / T-104）

### 7.1 现象
用户本地 `fullclean` + 全量 `flash` 后，分区表、BLE 连接/配对/校时、开机动画均正常，`MotoNav ready, firmware v7.12.10-pages.175c.9` 已打出，随后：

```
ESP_ERROR_CHECK failed: esp_err_t 0x102 (ESP_ERR_INVALID_ARG) at 0x42086cf4
--- srmodel_mmap_init at components/espressif__esp-sr/src/model_path.c:328
expression: esp_partition_mmap(partition, 0, partition->size, ESP_PARTITION_MMAP_DATA, &root, models->mmap_handle)
```

设备反复重启。前 6.5 秒日志无异常，说明启动流程、BLE、分区写入都成功。

### 7.2 根因
`sdkconfig:474` 中 `CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` 未开启；IDF `spi_flash/flash_mmap.c:56-57` 的 24 位 mmap 上限是 `0x1000000`（16MB），`:268-271` 对 `src_addr >= 0x1000000` 直接返回 `ESP_ERR_INVALID_ARG`。PLAN-077 把 model 放在 `0x1AF0000`（28.2MB），esp-sr 的 `srmodel_mmap_init()` 又要整分区 mmap，故 `ESP_ERROR_CHECK` abort。

**纠正原判断**：「镜像 >16MB 才需评估 32 位地址模式」不完整——**任何需要 mmap 的分区落到 >16MB 都会失败**，与本分区是否存镜像无关。app0 镜像在 0x10000~0x3AF0xx 正常；userbg/dogres 用 read 不受限。

### 7.3 修复（用户选定「挪分区回 16MB 内」）
`partitions_motonav.csv`：app0 size `0x1AE0000`→`0xBF0000`；model 从自动偏移改为固定 `0xC00000`，size `0x380000`（尾部 `0xF80000 < 0x1000000`）；userbg/coredump/dogres 显式写回 `0x1E70000/0x1F70000/0x1F80000`；0xF80000~0x1E70000 留空不用。nvs 未动，用户背景/绑定/配置保留。C 代码、Kconfig、sdkconfig、组件、字库、iOS 全未改。

方案文档 `docs/plans/PLAN-078-voice-model-partition-16mb-fix.md`，台账 T-104。静态自检：首尾相接无重叠、64KB 对齐、mmap 区间 <16MB、三个数据分区偏移不变、32 位地址模式仍未开、助手未编译未烧录。

### 7.4 待用户验证
`fullclean` + 全量 `flash` 后确认：分区表 `model ... 01c00000 00380000`；无 mmap 崩溃；`MotoNav ready` 后出现 `wakenet model: wn9_nihaoxiaoxin_tts` / `SR engine ready. Wake word: 你好小鑫`；再按 §五 第 3~5 步完成唤醒 go/no-go 与命令胶囊验收。

---

## 八、二次烧录仍重启：补音频初始化 + 阶段日志（T-105）

### 8.1 现象
用户重新 `fullclean` + 全量 `flash` 后，分区表已确认是目标布局（`model 00c00000 00380000`、`userbg 01e70000`），但 `MotoNav ready` 后仍立即 `rst:0xc (RTC_SW_CPU_RST)` 重启，且 `MotoNav ready` 与 `ESP-ROM` 之间**没有任何日志文本**（无 ESP_ERROR_CHECK、无 Guru Meditation）。静态核验 `build/flash_project_args`、`build/partition_table/partition-table.bin`、`build/srmodels/srmodels.bin` 均正确，排除分区写错/模型未打包。

### 8.2 静态审查发现的实现遗漏
对照 VoiceProbe `main/app_main.c:111-117` 的原始顺序：`audio_hw_init(channels)` → `audio_hw_selftest(3000)` → `sr_engine_init()`。主项目 `voiceUiInit()` 只调用了 `sr_engine_init()`，**全项目无任何 `audio_hw_init()` 调用** → `s_mic` 恒为 NULL，`feed_task` 的 `audio_hw_read()` 永远返回 `ESP_ERR_INVALID_STATE`，即使不重启也没有麦克风输入。

### 8.3 本轮改动（C 级补救，未编译未烧录）
- `main/app/src/voice/voice_ui.h`：补 `<string.h>` + `audio_hw.h`；`voiceUiInit()` 中在 `sr_engine_init()` 前按 `strlen(CONFIG_VP_AFE_INPUT_FORMAT)`（当前 "MN" → 2）调 `audio_hw_init()`，失败只打日志并返回，不用 `ESP_ERROR_CHECK` 硬断言；随后 `audio_hw_selftest(3000)` 打 3 秒两通道 RMS。
- `main/app/src/voice/sr_engine.c`：加**临时诊断** `[INIT] stage=1..7 ...` 分级日志（srmodel / afe / multinet / commands / buffers / tasks / done），用于下次烧录定位重启点。定位完成后必须按铁律全局搜索删除。
- 未改分区、Kconfig、sdkconfig、组件、字库、iOS、BLE 协议。`git diff --check` 干净。

### 8.4 待用户验证
重新 `fullclean` + 全量 `flash`。看 `MotoNav ready` 后最后一条 `[INIT] stage=N`：若停在 stage1 → srmodel/模型读取；stage2 → AFE；stage3 → MultiNet；stage4 → 命令注册；stage5 → 缓冲分配；stage6 → 任务创建；stage7 → 任务运行后。同时应看到 `audio_hw: ES7210 ready ...` 和 `[RMS] 3000 ms, ...`。把最后 30 行日志贴回，据此做下一步修复。

## 九、三次烧录阶段日志仍不显示：改 ROM 直写（T-105 续）

### 9.1 现象与关键洞察
用户三次烧录：`MotoNav ready` → `voice UI: init begin`(31536) → `voice UI: audio_hw_init channels=2`(31536) → `voice UI: sr_engine_init begin`(34617，间隔正好 3000ms=自检) → `rst:0xc` 静默重启。**关键**：日志里项目自己的 `Serial.printf`（`[I][xxx]` 与 `voice UI: ...`）全部可见，但 `audio_hw:` / `sr_engine:` 的 ESP_LOGI（含 8.3 加的 `[INIT] stage=N`）**一条都没有**。故「看不到 stage」不等于没执行——ESP_LOGI 在本固件 app 阶段被吞（bootloader 阶段的 `I (xxx) boot:` 可见，属另一 logger 上下文）。崩点已锁定在 `sr_engine_init()` 内部（自检跑完、进入即重启）。

### 9.2 版本证据
- 当前 `sr_engine.c` mtime 15:27（含 15:20 后加的 LOG_STAGE/log_heap 细打点），`build/motonav_175c.elf` mtime 15:20:04 且 `strings` 已含 `[INIT] stage=1..7` 与 `voice UI: audio_hw_init channels=%d`。用户三次贴的日志 app compile time 15:08:42 / 15:19:03，晚于加字符串时间——但 ESP_LOGI 被吞，故仍看不到。

### 9.3 本轮改动（C 级诊断增强，未编译未烧录）
`sr_engine.c`：① 加 `esp_rom_sys.h` + `SR_DIAG` 宏（`esp_rom_printf("[SRINIT] ...\r\n")`，ROM 同步直写串口、绕开 esp_log 过滤/缓冲）；② 把 `LOG_STAGE` 与 `log_heap` 的实现从 `ESP_LOGI` 换成 `SR_DIAG`（一处改、覆盖全部 30+ 打点）；③ `stage=7 done` 同样换 ROM 直写。未改业务逻辑/分区/Kconfig/sdkconfig/组件/字库/iOS/BLE。静态自检：宏唯一、括号平衡、`git diff --check` 干净。

### 9.4 待用户验证
重新 `fullclean` + 全量 `flash`。这次 `MotoNav ready` 后应看到 `[SRINIT] [INIT] ...` 系列 ROM 直写行（不再被吞）。把 `voice UI: sr_engine_init begin` 之后到重启前的所有 `[SRINIT]` 行贴回：**最后一条 `[SRINIT]` 即为崩点**（stage1=srmodel/mmap、stage2=AFE、stage3=MultiNet、stage4=命令注册、stage5=缓冲分配、stage6=任务创建、stage7=完成）。若一条 `[SRINIT]` 都没有则崩在进函数前的调用栈（另查栈溢出）。定位后按铁律全局搜索 `[SRINIT]` 删除临时诊断。

## 十、精确崩点锁定：s_mn->create()（T-105）

### 10.1 ROM 直写打点结果（决定性的）
用户三次/四次烧录后，[SRINIT] ROM 直写全部显示，崩点精确定位：
```
[SRINIT] [INIT] stage=3.2 mn->create pre (timeout=6000 ms)
[SRINIT] [INIT][mem] before mn create int=15687/7680 psram=2660760/2621440
ESP-ROM ... rst:0xc (RTC_SW_CPU_RST) / Saved PC: esp_restart_noos
```
即崩在 `s_mn->create(mn_name, s_cmd_window_ms)`（MultiNet7 命令模型创建）内部，且 create 后无 `-> %p` 打点。

### 10.2 排除项（静态核验，全部一致/更优）
- `libmultinet.a` md5 两边一致（b2d05366...），`srmodels.bin` md5 一致（458a9c9c...）→ 库/模型完全相同。
- `CONFIG_VP_CMD_WINDOW_MS` 两边均 6000。
- 主任务栈主项目 8192 > VoiceProbe 3584 → 不是栈不够。
- `CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT=y` → panic/abort 必先打印文本再重启；本次无任何文本 → **不是 panic/abort，是显式 esp_restart() 或静默机制**。TWDT 在 `CONFIG_ESP_TASK_WDT_PANIC` 未设时只打印 backtrace 不重启，也已排除。

### 10.3 唯一实质差异：内部 RAM 碎片化
- 崩点前内存 `int free=15687 / largest=7680`，`psram=2660760/2621440`。
- 关键配置差异：主工程 `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=49152`（48KB）vs VoiceProbe `4096`（4KB）；`ALWAYSINTERNAL` 主 1024 vs 声 4096。
- 库符号表含 `__assert_func`/`heap_caps_malloc`/`heap_caps_calloc`/`_esp_mn_malloc_`/`dl_lib_calloc_psram`，`mn->create` 内部多块分配 + assert。内部最大连续块 7680 不足以承载 create 的大块连续分配 → 触发内部 assert/restart（静默）。
- VoiceProbe 是纯语音 demo，无 LVGL/BLE/显示缓冲/地图，内部 RAM 充裕，同样调用成功。

### 10.4 待修复方向（下一步，需用户确认）
优先：让 MultiNet create 的大块分配走 PSRAM（提高 SPIRAM 使用、降低 reserve），或在 setup 更早阶段（内部 RAM 尚充裕时）创建 MultiNet，或降低 AFE 内存占用（`CONFIG_VP_AFE_HIGH_PERF=y` 改 low-cost）。尚未改动配置/代码，等用户确认方向。

## 十一、方案 A：SPIRAM 堆参数对齐 VoiceProbe（T-105 续）

用户 15:48 确认「先 A」。按 PLAN-077/078 讨论的修复方向 A，把主项目 SPIRAM malloc 参数对齐到已验证能成功创建 MultiNet 的 VoiceProbe 配置。

### 11.1 改动（sdkconfig + sdkconfig.defaults 双改）
- `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`: 1024 → **4096**
- `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL`: 49152 → **4096**
- 两文件必须同步改：已有 sdkconfig 时 defaults 不生效，但下次 configure 会用 defaults 覆盖，故双改防回退。

### 11.2 方向核对（改前静态验证）
- IDF Kconfig 语义：`RESERVE_INTERNAL`=给 DMA/栈专用预留的内部 RAM 池（默认 32768，主项目被设 49152）；`ALWAYSINTERNAL`=malloc 优先放内部 RAM 的 size 阈值（默认 16384，主项目 1024）。
- `heap_caps.c:107-125`：`heap_caps_malloc_default` 对 size≤ALWAYSINTERNAL 走 INTERNAL、否则走 SPIRAM，首选失败再 fallback `MALLOC_CAP_DEFAULT`。
- **如实标注风险**：ALWAYSINTERNAL 提高单看会增加内部 RAM 占用，与主项目内部 RAM 紧张存在张力；但 VoiceProbe 同款 4096/4096 在同板同 esp-sr 版本下 MN create 成功，经验证据最强，故整体对齐。若失败转 A2（只降 RESERVE、ALWAYSINTERNAL 降回 1024/0）。

### 11.3 现状与约束
- 未改 C 代码/分区/Kconfig/组件/字库/iOS/BLE；不改分区故无需 fullclean。
- 保留 `[SRINIT]` ROM 诊断至验收通过再全局删除（铁律）。
- 助手未编译未烧录。方案文档 PLAN-079 落地。
- 待用户 `idf.py -p COM3 flash monitor`：看 stage=3.2 后是否出现 `mn->create -> 0x...` 及 stage=4~7、`SR engine ready`；若仍崩则贴 `[SRINIT]` 行转 A2。

## 十二、方案 A 实测失败并回滚；compile time 疑问澄清（T-106）

### 12.1 用户疑问：compile time 为何仍是 15:37:25
- 该行 `I (24) boot: compile time Dec 14 2026 15:37:25` 是 **bootloader** 编译时间，重启后 bootloader 重新打印；改 SPIRAM malloc 参数不影响 bootloader（其 elf mtime 15:37:34 未变），属正常。
- app 实际已重编：`build/motonav_175c.elf` mtime 16:02:28；`build/config/sdkconfig.h` 内 `ALWAYSINTERNAL 4096`/`RESERVE 4096` 证明配置进了固件。app 的编译时间要看日志更下方 `app_init: Compile time:`（本次未贴到）。

### 12.2 方案 A 实测结果：失败且更糟
- 崩点仍在 `stage=3.2 mn->create pre`，无 `-> 0x`。内存对比：
  - 原始 1024/49152：进入 int=31303/23552，AFE 后 int=15523/7680
  - A 4096/4096：进入 int=27687/15360，AFE 后 int=10095/3072
- `ALWAYSINTERNAL` 提高让 LVGL/BLE 小分配滞留内部 RAM，挤掉 MN create 可用连续块（7680→3072）。VoiceProbe 内部 RAM 充裕才扛得住 4096，主项目不成立。**结论：靠对齐 malloc 配置无解。**

### 12.3 已回滚
`sdkconfig`+`sdkconfig.defaults` 双改回 `ALWAYSINTERNAL=1024`/`RESERVE=49152`；未编译未烧录，`git diff --check` 干净。build/config/sdkconfig.h 仍是旧值属正常（下次 build 更新）。

### 12.4 本轮静态排查新增结论
- mn loader mode（`CONFIG_VP_MN_LOADER_MODE=1`）仅 VoiceProbe 有，但其 sr_engine.c 未调用 `switch_loader_mode`，是死配置，**非根因**（曾误判，已纠正）。
- esp-sr 自身 MN 内存配置两边一致；panic 配置两边一致（PRINT_REBOOT）。
- 主项目有 5 处 `ESP.restart()`（BLE/SerialConsole/NavigationPage/CommandReceiver #q/#f），VoiceProbe 0 处；但均需 App 写特定命令或 UI 操作触发，开机自检时段无对应命令，主动重启**基本排除**。
- libmultinet.a 无 `esp_restart`/`abort` 符号，但有 12 处 `__assert_func`、22 处 `assert` → MN create 内部内存分配失败触发 assert→abort 的静默路径最可能（assert 文本或被本项目 app 阶段日志过滤吞掉，与 ESP_LOGI 被吞现象一致）。

### 12.5 下一步方向（待用户确认，未实施）
- **B（推荐）**：把 stage3 MN create + stage4 register_commands 挪到 stage2 AFE create 之前——MN 只依赖 s_models，进入时内部连续块 23552（AFE 后仅 7680），在内存最充裕时创建；buffers 仍在两者之后。
- **C**：`CONFIG_VP_AFE_HIGH_PERF` y→n 降 LOW_COST，省 AFE 内部 RAM。
- B+C 组合最保险。待用户选方向后再改，仍保留 `[SRINIT]` 至验收通过。

## 十三、方案 B：MN create 提前到 AFE 之前（T-107）

### 13.1 用户决策
16:05 用户看了方案 A 失败分析后，从 B/B+C/C/加诊断四选项中选 **B：MN 提前创建**。

### 13.2 改动（唯一改动 sr_engine.c，PLAN-080）
把原 stage3（MultiNet filter/create/threshold/chunksize）+ stage4（register_commands）整块前移到 stage2（AFE create）之前。新顺序：`srmodel → MN create → commands → AFE create → buffers → tasks → done`。
- 依据：MN create 只依赖 s_models + cmd window，不依赖 AFE；s_mn_chunksize 在 MN 段赋值、缓冲段才用；s_feed/s_fetch_chunksize 在 AFE 段赋值、缓冲段才用；register_commands 只操作 MN 命令表。
- 收益：MN create 在内部 RAM 最充裕时（连续块 ~23552B）执行，而非 AFE 之后（~7680B）。
- 静态自检：mn_name 定义 1 处、mn->create 调用 1 处、括号平衡、git diff --check 干净。未改配置/分区/Kconfig/组件/字库/iOS/BLE。

### 13.3 待用户验证
重新编译烧录（`idf.py -p COM3 flash monitor`，改 C 代码后需 build，非 fullclean）。看 [SRINIT] 顺序应变为 stage=3.x(MN) 在前、stage=2.x(AFE) 在后，且 `mn->create -> 0x...` 出现。若新崩点变 stage=2.2 AFE，转 C（AFE 降 LOW_COST）；若仍崩 stage=3.2，转 vendor loader mode。保留 [SRINIT] 至验收后全局删除。助手未编译未烧录（铁律）。

## 十四、方案 B 实测失败 → 内存假设证伪；5 处 ESP.restart() 加 ROM 标记（T-107 续）

### 14.1 方案 B 生效但失败，内存假设被证伪（决定性）
用户烧录方案 B 后日志：`before mn create (EARLY, before AFE) int=30711/22528 psram=3055520/3014656`，stage 顺序 3.x 在 2.x 前、AFE 未创建 → 方案 B 确实生效。但**仍崩在 stage=3.2 mn->create**，且连续块 22528B（三次最大）、PSRAM 3MB 全空。
三轮崩点对比：原始(7680) / 方案A(3072) / 方案B(22528) —— 内存最宽裕时照样崩。**结论：内部 RAM 连续块不足不是根因**，此前 §十~§十三「碎片化致 MN create assert」的推断被实验证伪；方案 A/B 均基于错误前提，白烧三轮。MN 只需约 10KB，22528 远超。

### 14.2 崩点性质重新界定
- 停 `stage=3.2 mn->create pre` 后无 `-> 0x` → 崩在库函数 `s_mn->create()` 内部。
- `rst:0xc` + `Saved PC: esp_restart_noos`：esp_restart_noos 也是 panic handler 打印后的最终重启地址，**不能区分"显式 esp_restart"与"assert 后重启"**；本项目 app 阶段日志不显示，assert 文本可能被吞。
- 库/模型/参数/栈/panic 配置与 VoiceProbe 全一致，均已排除。剩两方向：库内部 assert（内容未知）vs 主项目 5 处显式 esp_restart() 被间接触发。

### 14.3 本轮改动：5 处 ESP.restart() 加 ROM 直写标记（C 级诊断）
- `MotoNav.ino` 顶层加 `#include "esp_rom_sys.h"`（单编译单元全局提供 esp_rom_printf）。
- 5 处调用点 `ESP.restart()` 前加唯一 `[RST]` 标记：CommandReceiver.h:366(#q)/:379(#f)、Bluetooth.h:150(saveAndRestart)、NavigationPage.h:322(系统菜单 reboot)、SerialConsole.h:199($REBOOT)。
- 静态自检：5 标记齐全、5 重启点全覆盖、括号平衡、git diff --check 干净。未改配置/分区/语音逻辑；助手未编译未烧录。

### 14.4 待用户验证（一次定性）
重新 build + flash。看重启前最后一条 `[RST]`：
- 出现任一 `[RST] xxx` → 业务主动重启，锁定具体调用点（重点 CommandReceiver/Bluetooth，开机 BLE 会推命令流）。
- 无任何 `[RST]` → 库内部 assert，转反汇编 libmultinet.a create 或换 esp-sr 源码版。
定位后按铁律全局搜索 `[RST]` / `[SRINIT]` 删除临时诊断。

## 十五、断 BLE 后现象翻转：从「主动重启」变成「完全挂死」（T-108）

### 15.1 用户环境变化
- 用户主动断开手机 BLE，排除 CommandReceiver `#q/#f`、Bluetooth saveAndRestart、NavigationPage 菜单重启、SerialConsole `$REBOOT` 这 4 个已埋日志的业务触发路径。
- 上一轮日志：`rst:0xc (RTC_SW_CPU_RST) + Saved PC: esp_restart_noos`，属正常 panic → 重启。
- 本轮日志：`voice UI: sr_engine_init begin` → `[SRINIT] [INIT] stage=3.2 mn->create pre` → 然后**直接断片**，既无 panic、也无 `ESP-ROM:` 重启头、也无 `rst:0x` 行，更无第二次开机日志。

### 15.2 现象分类
这不是「esp_restart 把 UART 冲掉」，而是「CPU 停在 mn->create 里出不来」。T-107 §14.2 判定的「assert → abort → esp_restart_noos」路径已不适用。

### 15.3 结论
**mn->create 是凶手，且崩溃方式已从「显式重启」翻转为「静默挂死」**。之前 memory 记录「voiceUiInit 前移后 mn->create 不再复位」= **不准确**：前移只是把「复位」变成了「挂死」，问题本身没解决。

## 十六、T-109：PANIC_PRINT_HALT + SR_DIAG ROM 直写（诊断基础设施）

### 16.1 假设
「日志静默」可能有两个非硬件原因：
1. `CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT` 让 panic 打一半就重启，UART 冲掉后续行；
2. app 阶段 `ESP_LOGI` 被本项目日志过滤器吞（VoiceProbe 无此问题，MotoNav 有）。

### 16.2 改动（三处 sdkconfig + sr_engine.c）
- `sdkconfig` L1814 + `sdkconfig.defaults` L49：`CONFIG_ESP_SYSTEM_PANIC_PRINT_HALT=y`（崩后 halt，不冲 UART）。
- `sr_engine.c`：`LOG_STAGE` / `log_heap` 宏底层从 `ESP_LOGI` 改为 `SR_DIAG(...)` = `esp_rom_printf`（同步无缓冲，绕过 VFS/日志过滤器）。

### 16.3 实测结果
日志仍然**一个字都没多**：`before mn create (EARLY, before AFE) int=86503/47104 psram=...` 之后完全静默。既没有 Guru Meditation，也没有 panic 表头。**PANIC 路径未启动 = 不是 CPU 异常**。

### 16.4 结论
- 排除「panic 打印被重启冲掉」；
- 排除「ESP_LOGI 被过滤」；
- 剩下：CPU 真的停在 mn->create 里没返回，且没进 panic。

## 十七、T-110：HB 心跳任务判定冻结范围

### 17.1 假设
「CPU 停在 mn->create」有两种粒度：
- **只 main task 卡住** → core 0 上其它任务仍能跑；
- **整颗 CPU 冻** → core 0 上任何任务都跑不动，多半是 cache / 总线级死锁。

### 17.2 改动（sr_engine.c）
`sr_engine_init` 入口起一个独立任务 `vp_hb`，**钉 core 0**、优先级 1（与主任务同级）、栈 1536 B，每 200 ms 用 `esp_rom_printf` 打一条 `[SRINIT][HB] n=X t=Y ms`。`stage=7 done` 和 `stage=3.2 SKIPPED` 分支里都调 `hb_stop()` 自杀以免刷屏。

### 17.3 实测结果（首轮，voiceUiInit 在 BLE 之前）
```
[SRINIT][HB] n=0 t=4211 ms
[SRINIT] ... stage=3.2 mn->create pre
[SRINIT][mem] before mn create (EARLY, before AFE) int=86503/47104 ...
[SRINIT][HB] n=1 t=4417 ms
[SRINIT][HB] n=2 t=4617 ms
（此后 UART 完全静默，用户拔插 USB 复现相同）
```

### 17.4 结论
**mn->create 前 ~400 ms 内 core 0 调度器还活着**（HB 抢到 2 次时间片），之后 HB 完全停摆 → **不是简单死循环**，而是**双核全冻**（否则 core 0 idle 会喂 Task WDT 打警告）。Task WDT 5 s 应打印、INT WDT 800 ms 应触发 panic —— **两者均无**，说明中断也不响应了，只剩 cache 关死 / PSRAM 总线锁死 / MMU 页表错乱这类硬件级挂死。

## 十八、T-111：ESPClass::restart 加 backtrace（未来 trip-wire）

### 18.1 与本次问题的关系
本次挂死不走 `ESP.restart()` 路径，加日志对**当前**没诊断价值。但作为全局 trip-wire，未来任何 Arduino 门面层的 `ESP.restart()`（Bluetooth / CommandReceiver / NavigationPage / SerialConsole）都能被 backtrace 定位。

### 18.2 改动
[main/compat/ArduinoCompat.h](file:///f:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF/main/compat/ArduinoCompat.h) L23-L25 加 `esp_rom_sys.h` + `esp_debug_helpers.h` include；L115-L124 `ESPClass::restart()` 体改为：
```cpp
void restart() {
    esp_rom_printf("[ESP.restart] backtrace:\r\n");
    esp_backtrace_print(20);
    esp_restart();
}
```

## 十九、T-112（方案 A）：跳过 mn->create 定位凶手

### 19.1 假设
`sr_engine_init` 里 mn->create 是唯一凶手，其它 stage（srmodel_init / filter / handle_from_name / AFE create）清白。

### 19.2 改动（sr_engine.c）
新增 `PLAN078_SKIP_MN_CREATE` 宏（默认 1）。为 1 时 stage=3.2 打 `SKIPPED (A)` 后立即 `hb_stop(); return ESP_OK;`。register_commands / AFE create / buffer malloc / feed / fetch task 全部不走。

### 19.3 实测结果
**启动完全正常，无重启、无挂死，BLE / gfx / boot animation 都跑起来。**

### 19.4 结论
- **mn->create 是唯一挂死触发点**（其它 stage 全清白）；
- 排除「srmodel_init mmap 已经破坏了系统状态」→ 排除 MMU 页表在 srmodel_init 阶段就错乱；
- 排除「BLE / gfx / helperInit / boot animation 的分配把 create 需要的资源抢走」→ 因为 create 一被跳过，一切照常。

## 二十、T-113（方案 D1）：helperInit 后移，排除 core 1 gfx 干扰

### 20.1 假设
`helperInit()`（v5.7 起另一个 core 1 任务画底图）会让 mn->create 内部 `esp_ipc_call_blocking(core 1, fn)` 等不到 core 1 空闲 → 双核死锁。

### 20.2 改动（两处）
- [MotoNav.ino](file:///f:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF/main/app/MotoNav.ino) L189：`helperInit()` 从 `voiceUiInit()` 之前搬到之后（`const bool animateBoot` 之前）。
- [sr_engine.c](file:///f:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF/main/app/src/voice/sr_engine.c) L44：`PLAN078_SKIP_MN_CREATE` 从 1 改回 0，让 create 重新执行。

### 20.3 实测结果
日志仍然：`before mn create (EARLY, before AFE) int=89219/47104 ...` → HB n=1 t=4417、n=2 t=4617 → 静默。**跟 D1 前完全一致**。

### 20.4 结论
**D1 假设证伪**：helperInit 不是元凶。core 1 上此时几乎肯定是空的（BLE 未起、helper 未起、sr task 未起）。

## 廿一、T-114（方案 B）：mn->create 派 core 1 worker，排除核亲和

### 21.1 假设
create 有 core 0 上下文依赖（可能是 main task 的 DROM 视图 / 栈位置 / 全局状态），换到 core 1 就能过；若换核仍挂 → 是 create 本身跟核无关的硬件死锁。

### 21.2 改动（sr_engine.c）
- 新增 `PLAN078_MN_ON_CORE1=1` 和 `PLAN078_MN_WORKER_TIMEOUT_MS=10000`。
- 新增 `struct mn_create_job` + `mn_create_worker()`：core 1、优先级 6、栈 8192；`SR_DIAG` 打 start/done + 前后 heap。
- stage=3.2 三分支：`#if SKIP` 早退 / `#elif MN_ON_CORE1` 派 worker（job 堆分配，10 s 超时保护） / `#else` 原调用。
- 主任务 `xSemaphoreTake(done, 10 s)`；超时故意 spin 5 秒让 HB 可观测。

### 21.3 实测结果
```
[SRINIT] [INIT] stage=3.2 dispatch mn worker to core 1
[SRINIT] [INIT] stage=3.2 worker create rc=1
[SRINIT] [mnworker] start core=1 model=mn7_cn
[SRINIT] [INIT][mem] mnworker before create int=80559/47104 psram=3085512/3080192
[SRINIT][HB] n=1 t=4417 ms
[SRINIT][HB] n=2 t=4617 ms
（此后 UART 完全静默，等 60 s 仍无 mn worker wait=TIMEOUT、无 task_wdt 警告、无 Guru Meditation）
```

### 21.4 结论
- worker **确实起在 core 1** 并跑到 `mnworker before create`；
- create 内部约 400 ms 之后 → **双核全冻**：HB（core 0）停、worker（core 1）不打 done、主任务 10 s 超时不打、Task WDT 5 s 不打、INT WDT 800 ms 不打；
- **核亲和不是原因**，跟哪个核执行 create 无关。

## 廿二、T-115：sdkconfig 全面对比（排除配置差异）

| 域 | 关键项 | MotoNav | VoiceProbe | 一致？ |
|---|---|---|---|---|
| Flash | FLASHMODE_QIO / FREQ 80M / SIZE 32MB / AUTO_DETECT | 同 | 同 | ✅ |
| PSRAM | MODE_OCT / XIP_FROM_PSRAM / FETCH_INSTRUCTIONS / RODATA / SPEED 80M / MEMTEST / PRE_CONFIGURE_MEMORY_PROTECTION | 全一致 | 全一致 | ✅ |
| Compiler | OPTIMIZATION_PERF / ASSERTION_LEVEL 2 / STACK_CHECK_NONE | 同 | 同 | ✅ |
| Bootloader | OFFSET 0 / SIZE_OPT / LOG_LEVEL 3 / FLASH_32BIT_ADDR / XMC_SUPPORT | 同 | 同 | ✅ |
| Panic / WDT | 之前均 PRINT_REBOOT，MotoNav 本轮改 PRINT_HALT | 略不同 | 略不同 | 影响打印，不影响挂死 |
| MAIN_TASK_STACK | 8192 | 3584 | MotoNav 更大仍挂 → 排除栈溢出 |

**结论**：esp-idf / esp-sr / 编译参数 / 硬件初始化配置层面找不到差异。问题一定在**运行时环境**上，而运行时环境差异里，T-113/T-114 已排除 BLE / gfx / helperInit / 核亲和，剩下的唯一显著差异是**镜像本身的大小和内存布局**（见 §廿四）。

## 廿三、当前领先假设：DROM 大小触发 mmap 页表冲突

### 23.1 观察到的关键差异
- MotoNav 启动日志：`esp_image: segment 0: paddr=00010020 vaddr=3c120020 size=26248ch (2499724) map` → **DROM ≈ 2.4 MB**；
- 单编译单元 [main/app_main.cpp](file:///f:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF/main/app_main.cpp) L25 直接 `#include "app/MotoNav.ino"`，把 [BrandLogos.h](file:///f:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF/main/app/src/resources/BrandLogos.h) 648 KB + [CameraIconPixels.h](file:///f:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF/main/app/src/resources/CameraIconPixels.h) 250 KB + [CarBootLogo.h](file:///f:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF/main/app/src/resources/CarBootLogo.h) 130 KB 等大 const 数组全塞进 DROM；
- VoiceProbe 是原生 IDF 分文件工程，DROM 应该 < 500 KB（未直接测量，需用户提供 boot log 里 segment 0 那行确认）。

### 23.2 可能的挂死机制
`CONFIG_SPIRAM_RODATA=y + CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y` → app 的 .rodata 从 flash 拷到 PSRAM 再 MMU 映射；`.text` 同理。mn->create 内部调 `esp_partition_mmap("model", ...)` 修改 DROM MMU 表项 → 需要 cache invalidate 到另一核 → invalidate 用 `esp_ipc_call_blocking` → IPC 通知中断在双核 `CONFIG_SPIRAM_XIP_FROM_PSRAM` 场景下的时序如果撞车，取指路径挂死 → 双核全停。

### 23.3 待验证项
1. **VoiceProbe 的 DROM 实际多大**：请用户从 VoiceProbe 工程 `build/*.map` 里 grep `espressif__esp-sr` + `esp_image segment 0`，或直接把 VoiceProbe 启动日志的 `esp_image: segment 0: ... size=...` 那一行贴出来；
2. **是否 60 s 内真的完全无输出**：T-114 已确认；再复现一次以防 monitor 截断。

## 廿四、备选方案池（尚未实施）

| 方案 | 内容 | 成本 | 若成立的价值 |
|---|---|---|---|
| **B'** | 把 `voiceUiInit()` 挪到 `setup()` 最开头，gfx->begin / initDoubleBuffer 都往后放 | 3 行 | 若通过 → 锁定「gfx/双缓冲的 PSRAM 分配把 mn 需要的 cache 状态搞坏」 |
| **A'** | 把三大 bitmap 资源从 app_main.cpp 拆到独立 TU 或走 userbg 分区 `esp_partition_read` | 中 | 直接减 DROM 大小，从根上避开 MMU 冲突（同时解决 §cc1plus 编译期内存溢出的老问题） |
| **Z** | 临时禁用语音：`voiceUiInit()` 首行 return | 1 行 | 承认当前不修，先把 MotoNav 主线发出去 |
| **D** | 换 mn5 / mn1 模型（不同库版本） | 改 sdkconfig + 重打包 model 分区 | 若 mn5 能过 → 定位到 mn7_cn 库本身；若 mn5 也挂 → 是 esp_partition_mmap 层面问题 |
| **E** | 打开 `CONFIG_ESP32S3_DATA_CACHE_LINE_64B` 或反切换到 32B | 一行 | 若 mn7 create 有 cache line 假设，可能翻转现象 |

## 廿五、当前代码里的临时诊断残留（定位结束后按铁律全局删）

| 文件 | 位置 | 用途 |
|---|---|---|
| `main/app/MotoNav.ino` | L194-L204 | `voiceUiInit()` 前移到 BLE 之前 + `heap_caps_get_*` 打印 |
| `main/app/MotoNav.ino` | L208 | `helperInit()` 后移到 voiceUiInit 之后（D1） |
| `main/app/src/voice/sr_engine.c` | L35 | `SR_DIAG` 宏（esp_rom_printf） |
| `main/app/src/voice/sr_engine.c` | L37-L54 | `PLAN078_SKIP_MN_CREATE` / `PLAN078_MN_ON_CORE1` / `PLAN078_MN_WORKER_TIMEOUT_MS` 三宏 |
| `main/app/src/voice/sr_engine.c` | L52-L62 | `LOG_STAGE` / `log_heap` 辅助 |
| `main/app/src/voice/sr_engine.c` | L328-L361 | `hb_task` + `hb_stop` |
| `main/app/src/voice/sr_engine.c` | L340-L361 | `mn_create_job` + `mn_create_worker`（B） |
| `main/app/src/voice/sr_engine.c` | L296-L488 | `sr_engine_init` 全流程 stage=1.0~7 前后打点 |
| `main/app/src/connectivity/Bluetooth.h` | L144 | `saveAndRestart` 首行 LOGI |
| `main/app/src/protocol/CommandReceiver.h` | L366 / L379 | `#q,` / `#f,` 分支 ESP.restart 前 LOGI |
| `main/compat/ArduinoCompat.h` | L23-L25 / L115-L124 | `esp_rom_sys.h` / `esp_debug_helpers.h` include + `ESPClass::restart` 加 backtrace |
| `sdkconfig` / `sdkconfig.defaults` | PANIC_PRINT_HALT | 崩后 halt 不 reboot |

**回归条件**：mn->create 稳定通过后，全部 revert；只保留 `voiceUiInit` 前移到 BLE 之前（对**旧版 esp_restart 现象**有效，可避免 BLE 已消耗内部 RAM 时的 create 失败）和 `ESPClass::restart` backtrip-wire（对未来任何 Arduino 层重启有用）。

## 廿六、变更记录追加

| 日期 | 变更 |
|---|---|
| 2026-12-14 早 | §一~§九：PLAN-077 实施、T-101 单编译单元 cc1plus OOM、T-102 partition 崩溃（PLAN-078 修 mmap 越界） |
| 2026-12-14 中 | §十~§十四：T-105 [SRINIT] ROM 直写、T-106 SPIRAM malloc 对齐失败回滚、T-107 MN 前置到 AFE 之前（PLAN-080）+ 5 处 ESP.restart [RST] 标记 |
| 2026-12-14 晚 | §十五~§廿六：现象从 esp_restart 翻转为完全挂死；PANIC 改 HALT、SR_DIAG 全面替换 ESP_LOGI、HB 心跳证双核全冻；方案 A 锁定 mn->create 是唯一凶手；D1 helperInit 后移证伪；方案 B worker 派 core 1 也挂死；sdkconfig 全维度对齐 VoiceProbe；当前领先假设是 DROM 2.4 MB 触发 mmap 页表冲突，等待用户回验 VoiceProbe DROM 大小 + 60 s 静默确认。备选方案池：B' / A' / Z / D / E。 |

## 廿七、T-116：库内部 assert 拦截（编译通过，未烧成）

### 27.1 静态证据
`readelf/nm/objdump` 反汇编 `libmultinet.a:multinet7_quantized.c.obj`：
- `model_create$constprop$0` 调用序列含 `calloc → malloc → get_model_base_path → get_static_srmodels → read_model_params → cJSON_Parse → dl_lib_calloc_psram / dl_matrixq8_copy_to_psram_spiffs … → dl_nn_assert`；
- `libdl_lib.a:dl_nn_args_t.c.obj:dl_nn_assert` 失败时直接调 `__assert_func(file="dl_nn_args_t.c", line=138)`；
- `libfst.a:symbol.c.obj:_esp_mn_malloc_` 只是 `heap_caps_malloc(size, 0x400)`，不会死循环。
→ 库内部失败路径最终走 `__assert_func`，此前看不到文本只是因为本项目 app 阶段 `ESP_LOG` 被吞。

### 27.2 改动
- 新增 `main/compat/AssertDiag.c`：`__wrap___assert_func()` 用 `esp_rom_printf` 同步打印 file/line/func/表达式 + `esp_backtrace_print(24)`，再转真实 handler。
- 顶层 `CMakeLists.txt` 追加 `-Wl,--wrap=__assert_func`。
- `main/CMakeLists.txt` 把 `compat/AssertDiag.c` 编进 main。
- `idf.py build` 成功（2026-12-14，见 `docs/build-T116.log`）。

### 27.3 烧录受阻（硬件侧）
多轮 `idf.py -p COM3 flash` / 直接 esptool 均在 `Connecting...` 阶段 `SerialTimeoutException: Write timeout`。
诊断事实：
1. COM3（USB\VID_303A&PID_1001&MI_00）PnP 状态 OK、无错误码；MI_02 是 WinUSB JTAG 口。
2. 设备禁用/重新枚举后**只有第一次写成功**，之后任何写都超时（含最简 `write(b'X')`）。
3. 按 esptool `USBJTAGSerialReset` 时序手动拉 DTR/RTS、延长到 1s 长按，均无法让芯片回到下载模式；打开只读 monitor 4~5 s 得到 0 字节，说明芯片确实没有在跑（不是日志被吞）。
4. OpenOCD `esp32s3-builtin.cfg` 报 `libusb_open() LIBUSB_ERROR_NOT_FOUND`；MI_02 是微软 inbox WinUSB 驱动，OpenOCD 需要 Zadig 版驱动，本会话未改动系统驱动。
**结论：板端需要一次物理断电/按 EN 复位，远程通路已无法自行恢复。**

## 廿八、T-117：方案 B'（语音初始化提到全部 PSRAM 大客户之前）

### 28.1 新证据：srmodels 与配置完全同款
- MotoNav / VoiceProbe 的 `build/srmodels/srmodels.bin` 均 2,973,293 B，MD5 均 `458A9C9C7850C4FCDDE96CEE20A1CD91`。
- `libmultinet.a` / 关键 sdkconfig（wn9/mn7/AFE 格式/窗口/阈值/XIP/RODATA/HZ/优化/assert）全一致。
- `CONFIG_VP_MN_LOADER_MODE=1` 只在 VoiceProbe 存在，但全仓源码无引用，是死配置，不是差异根因。
- 全 sdkconfig 对比 712 项差异，绝大多数来自 LVGL(316)、BT/NimBLE(256) 这些 MotoNav 独有组件；内存/调度相关仅 `SPIRAM_MALLOC_ALWAYSINTERNAL`(1024 vs 4096)、`SPIRAM_MALLOC_RESERVE_INTERNAL`(49152 vs 4096)、`PANIC_PRINT_HALT`（诊断用）三项，A/B 两轮实验已证伪内部 RAM 假设。

### 28.2 改动
- `main/app/MotoNav.ino`：`voiceUiInit()` 从 `initDoubleBuffer()` 之后搬到 `batInit()` 之后、所有 PSRAM 大客户之前（gfx->begin、iconBuf、imgs[].show/recv、initDoubleBuffer、BLE、boot 动画）。`helperInit()` 恢复原始位置（GFX 之后、voice 之后已是历史遗留，现 voice 在更前面，helperInit 仍在 GFX 之后）。
- `main/app/src/voice/sr_engine.c`：`PLAN078_MN_ON_CORE1` 1→0，mn->create 回到主任务，与 VoiceProbe 调用上下文一致（T-114 已证换核无效）。
- 保留 `[SRINIT]` / `[ASSERT]` 诊断直到真机复验通过。

### 28.3 假设与验收
`mn->create` 会把 mn7 权重逐块 `dl_matrixq8_copy_to_psram_spiffs()` 搬进 PSRAM。原顺序下 gfx 双缓冲 + 图标缓存 + 图片收发缓冲先吃掉数 MB，create 时 PSRAM 仅剩约 3.08 MB，极可能在某次 PSRAM 分配失败后触发 `dl_nn_assert` → `__assert_func`（以前日志被吞，表现为静默挂死/重启）。VoiceProbe 无这些显示缓冲，余量充足，因此同库同模型不挂。
T-117 让 create 拿到开机瞬间最大 PSRAM 后再分配显示资源。
**待硬件恢复后一次性验收**：
1. 物理断电或按 EN 复位开发板；
2. `idf.py -p COM3 -b 115200 flash monitor` 全量烧录（build 已完成，无需 fullclean）；
3. 看 `[SRINIT] stage=3.2 mn->create -> 0x...` 是否出现、`[ASSERT]` 是否打印；
4. 若仍挂且出现 `[ASSERT] ... dl_nn_args_t.c:138`，按打印的调用栈定位具体模型参数；
5. 若仍静默挂且无 assert，则转 A'（把大 bitmap 拆独立 TU / 走 userbg 分区）或 D（换 mn5 模型）。

### 28.4 2026-12-14 18:55 用户决定：重启 PC 以恢复 USB 通路
所有软件层面复位（esptool default_reset / usb_reset / custom 序列、DTR/RTS 长按、OpenOCD、WMI Reset、禁用重枚举 CDC 接口）均失败，COM3 写入从第 2 次起一律 timeout，只读 4~5 s 得 0 字节。工作区已全部 commit（`538162a` / `1786f86` / `c93c240`，两仓库 status 干净）。用户要求重启整机，尝试通过断电重枚举让板子回到下载模式。

**重启后恢复步骤**（会话若中断，按此继续）：
1. 确认 COM3 重新枚举、`Get-PnpDevice -Class Ports` 可见；
2. `idf.py -C MotoNav-1.75C-IDF -p COM3 -b 115200 flash monitor`（build 已完成，`538162a` 之后的注释清理已重编进 `build-T117-final.log`，无需 fullclean）；
3. 若仍 `Connecting ... Write timeout`，则问题在板载 USB-JTAG-Serial 固件而非 PC，需物理断电/按 EN；
4. 烧录进去后按 §28.3 的 3~5 步判断，诊断代码 `[SRINIT]` / `[ASSERT]` 仍保留。

### 28.5 2026-12-15 09:10 重启 PC 后复验：软件路径全部失效，需物理 EN
用户重启整机后继续。逐项复验结果（全部已提交）：

**硬件/枚举层：正常**
- `Get-PnpDevice`：COM3（MI_00 CDC）、MI_02 JTAG、复合父设备全部 Status=OK；`lsusb` 可见 `303a:1001`，描述符完整。
- USB 描述符 `bmAttributes 0xc0 (Self Powered)`；无论板子是否真外部供电，当前都停在同一个 app 死锁态。

**串口层：间歇性、非下载模式**
- `com3_diag.py`：释放 DTR/RTS 后写 4 字节**成功**，但读 3 秒 0 字节。
- `com3_len.py`：同一脚本连写 1/4/8/.../128 字节**全部 SerialTimeoutException**。
- `reset_and_listen.py`：USB-JTAG 精确复位时序 + HardReset（RTS 拉低 EN）后各读 8 秒，均 **0 字节** —— ROM bootloader 无输出，说明复位没把芯片拉回下载模式。
- `sync_burst.py`：6 轮 × 2 时序 × 高频 sync，无响应。

**底层工具层：均打不开**
- `libusb_probe.py`：`libusb_open` 返回 `LIBUSB_ERROR_NOT_FOUND`（Windows inbox 驱动占用，非 libusb 兼容绑定）。
- OpenOCD `esp32s3-builtin.cfg`：`capabilities descriptor set to 0x2000`（找到设备）但 `libusb_open() failed LIBUSB_ERROR_NOT_FOUND`。
- `esptool --before usb_reset/default_reset --trace flash_id`：均在 `Connecting...` 阶段 `Write timeout`。
- 清理了所有残留 python/idf_monitor/esptool 进程，排除占用。

**关键结论（死锁闭环）**
app 卡在 `mn->create` → USB-Serial-JTAG 端点停止服务 → 所有软件复位都要经 USB 控制传输下发 → 复位命令自己也送不进去 → 无法烧录 → 无法修复 app。这是自锁循环，PC 重启打断不了（要么板子没断电，要么断电后又跑回同一死锁点）。

**唯一出路：一次物理 EN 复位**（我无法远程执行）
请用户对板子**按一下 EN/RST 键**，或**拔插一次板子电源/USB**（若自供电需断开其外部电源）。按完后我立即烧录 T-117 固件（含 `[SRINIT]` / `[ASSERT]` 诊断，已编译好在 `build/`）。

若按 EN 后仍 `Write timeout`，则按住 **BOOT(IO0)** 再按 EN、松开 EN 后进下载模式，我再烧录。

T-117 代码与固件保持就绪，未回退、未删除诊断。

---

### 28.6 2026-12-15 10:00 T-117 烧录成功：语音合入达成，暴露显示连锁降级

**T-117 验证结果：核心目标达成。** 用户物理 EN 后烧录成功，日志证据：
```
[SRINIT] [INIT] stage=3.2 mn->create -> 0x3fcee7f0     ← 之前挂死点，这次返回有效句柄
[SRINIT] [INIT] stage=4.2 mn_commands_update -> OK
[SRINIT] [INIT] stage=2.2 afe->create_from_config -> 0x3fceec2c
[SRINIT] [INIT] stage=6.0 feed rc=1 / stage=6.1 fetch rc=1
[SRINIT] [INIT] stage=7 done
[I][32413] MotoNav ready, firmware v7.12.10-pages.175c.9
```
- 7 个 stage 全部走完，feed/fetch 任务创建成功，语音链路 `voice_on_sr_event`→队列→`voiceUiTick`→胶囊显示完整。
- 全程无 `rst:0xc`、无 `[RST]`、无 `[ASSERT]`——不重启不卡死。用户原始诉求「合入语音环境+语音指令到固件、平稳运行」**已满足**。
- 结论：**T-117 根因判断成立**——把 `voiceUiInit()` 提前到所有 PSRAM 大客户之前，`mn->create` 就能拿到足够连续内存。此前 T-104~T-116 的挂死是「显示/图标缓冲先占了 PSRAM，mn7_cn 搬权重时拿不到连续块」。
- 代价：显示 backbuffer 分配失败，退化单缓冲：
  ```
  [E][5687] ALLOC fail resource=display-backbuffer bytes=434312 arena=psram free=183132 largest=163840 stage=boot
  [W][5687] DISPLAY using synchronous single-buffer mode
  ```

### 28.7 用户补充的两个功能异常（同源）

用户 `$MEM` + 实测反馈：
```
MEM display=sync-single mapStorage=lazy/unavailable mapInitFailed=0
MEM psram free=152308 total=4709188 largest=147456 minEver=13040
MEM int   free=5663  total=216899  largest=4096  minEver=30
```
1. 主页无法左右滑到天气/音乐页，无任何反应。
2. 长按主页能弹表盘选择器、也能滑动，但每张卡片显示的是矢量示意图（`drawDialMini`），不是之前改好的真实表盘缩略图。

**两处代码根因（已定位到行）：**
- `PageNavigation.h:205`：`bool slidePrepare(...) { if (!fbBuf[1]) return false; ... }` —— 单缓冲下 `fbBuf[1]==nullptr`，横向滑动在入口直接被拒，所以「完全无反应」。
- `HomePage.h:367`：`dialPickerEnsureThumbs()` 用 `heap_caps_malloc(135200, MALLOC_CAP_SPIRAM)` 申请 2 张缩略图，`largest=147456` 只够一张或都失败 → `dialPickerReleaseThumbs()` 全部释放 → `drawDialPicker()` 的 `drawCard()` 走 `else drawDialMini()` 回退矢量示意图。

### 28.8 真正根因：XIP-from-PSRAM 预占 3.51MB（不是碎片，是总量）

关键数字对账：
- 物理 PSRAM = 8MB = 8388608 B（`CONFIG_SPIRAM_MODE_OCT`）
- `$MEM total` = 4709188 B = 4.49MB → **差额 3679420 B ≈ 3.51MB 去向成谜**
- 查 `esp_psram.c:s_xip_psram_placement()`：`CONFIG_SPIRAM_RODATA` / `CONFIG_SPIRAM_FETCH_INSTRUCTIONS` 会在启动时把 flash 的 `.rodata`/`.text` **复制进 PSRAM**，并从 malloc heap 中扣除对应 MMU page。
- map 文件实测：`.flash.text = 0x11f680`（1.17MB）+ `.flash.rodata = 0x26239c`（2.50MB，大头是 `cn24_bits=0xe4708≈935KB`/`cn24_ext`/巡航背景/字库）≈ 3.5MB —— 与差额精确吻合。

**完整因果链：**
```
8MB 物理 PSRAM
 → XIP 预映射 .text(1.17M)+.rodata(2.5M) = -3.51MB
 → malloc heap 仅剩 4.49MB（$MEM 实测 4709188 ✓）
 → 语音 mn7_cn 常驻 -3.18MB（日志 4700328→1363088）
 → 剩 1.3MB：backbuffer(424K)+缩略图(2×135K)+slideOut(424K)+iconBuf(259K)+imgs(208K) 全要连续块
 → backbuffer 拿不到 → 单缓冲 → 滑动被 :205 拒绝 + 缩略图回退示意图
```
- **`free=152308` 与 `largest=147456` 接近，证明不是碎片，是总量根本不够**（此前「内存碎片」假设第三次被证伪，这次是彻底证伪）。
- **为什么 VoiceProbe 正常**：它同样开了 XIP 三项，但镜像极小（无 1.14MB 字库、无 1.8MB×3 巡航背景），XIP 只吃掉很小一块，heap 接近满额 8MB，mn7_cn + 显示缓冲都能满足。差异不在配置，在**镜像体积**。

### 28.9 T-118 修复：关闭 XIP，把 3.51MB 还给 heap（已改配置，待用户 fullclean+编译烧录）

改动（2 个文件）：
- `sdkconfig.defaults`：`CONFIG_SPIRAM_FETCH_INSTRUCTIONS` / `CONFIG_SPIRAM_RODATA` / `CONFIG_SPIRAM_XIP_FROM_PSRAM` 三项改为 not set，附注释说明。
- `sdkconfig`：同步三项改为 `# ... is not set`。

预期效果：heap 从 4.49MB → 约 8MB，backbuffer/缩略图/slideOut 均拿到连续块，双缓冲恢复 → 主页滑动 + 真实缩略图同时恢复；语音因内存更宽裕仍稳定。代码/常量改为 flash XIP 执行（ESP-IDF 默认方式），速度略降但本项目瓶颈在刷屏不在取指。

**注意：XIP 配置改变涉及链接布局，必须 `idf.py fullclean` 后重新编译 + 全量 flash（含 model 分区）。** 这是记忆里「改分区/链接布局必 fullclean」铁律的延伸。

**验证清单（用户执行）：**
```
idf.py -C ... fullclean
idf.py -C ... -p COM3 -b 115200 flash monitor
```
烧录后确认：
1. `$MEM` → `psram total` 应从 4709188 升到约 8000000；`display=async-double`。
2. 无 `ALLOC fail resource=display-backbuffer`。
3. 主页左右滑 → 天气/音乐页正常切换。
4. 长按主页 → 表盘选择器显示真实表盘缩略图、可滑动。
5. 语音仍正常：`stage=7 done`、无重启。
6. `[SRINIT]`/`[ASSERT]` 诊断仍在，本次验证通过后统一清理。

**备选方案（若关 XIP 后语音/绘制性能不达标）**：只关 `SPIRAM_RODATA`（还 2.5MB）保留 `FETCH_INSTRUCTIONS`（指令仍在 PSRAM 执行），heap 约 7MB，兼顾性能；再不行则把字库/巡航背景从 `.rodata` 挪到独立分区 mmap（改动大，最后手段）。

---

### 28.10 T-120 广播失败诊断 + 内部 RAM 排查手段（当前固件：日志加打点，待用户编译抓日志）

**背景**：T-118 固件日志出现 `[BLEE] adv set fields rc=519 (EMSGSIZE=too many bytes)`，手机搜不到设备。这句 `(EMSGSIZE=too many bytes)` 是**写死的错误文案**，与实际 rc 无关，是误导。

**根因定位（读 IDF v5.5.6 源码坐实）**：
- `ble_gap_adv_set_fields()`（`nimble/host/src/ble_gap.c:5576`）两条返回路径：
  1. `ble_hs_adv_set_fields()` host 侧字段编码超 31B → `BLE_HS_EMSGSIZE=4`；
  2. `ble_gap_adv_set_data()` 下发 HCI `LE Set Advertising Data` → controller 拒绝，经 `BLE_HS_HCI_ERR(x)=0x200+x` 包装。
- rc=519=`0x207`=`0x200+0x07` → **HCI 0x07 = BLE_ERR_MEM_CAPACITY**（controller RAM/ACL 缓冲不足），与包长完全无关。字段实测仅 25B（flags 3 + appearance 4 + 128bit UUID 18），远没超 31，不可能走路径 1。
- 关键：旧代码在 set_fields 失败后直接 `return`，跳过扫描应答和 `ble_gap_adv_start()` → 设备彻底不广播。这是手机搜不到的直接原因。

**已落地的改动（5 个文件，均未提交，等用户验收）**：

1. `main/compat/ble_nimble_core.cpp`（独立 TU）
   - 新增 `ble_hs_err_name(rc)`：按 NimBLE 错误码解码，明确区分 `EMSGSIZE(4,host)` 与 `HCI0x07 MEM_CAPACITY(controller RAM不足)`。
   - 新增 `ble_mem_probe(tag)`：`esp_rom_printf` + `Serial.printf` 双出，打印 internal/free/largest/min/DMA/int32/RTC/PSRAM 水位（192→320 字节缓冲避免截断）。
   - `adv_log_rc()` 改用新解码器 + ROM 直写，失败必刷出。
   - `start_advertising()` 在 enter / L1.pre / L1.post / start.pre / start.post 五处打内部 RAM 水位。
   - 广播字段已有三级降级（完整→去 128bit UUID→只留 flags），本次保留不动，确保即使 controller 拒绝也继续走 `ble_gap_adv_start()`。

2. `main/app/src/diagnostics/ResourceDiagnostics.h` + `FunctionDeclarations.h`
   - 新增 `resourceMemProbe(tag)`：按 int8/intDMA/int32/RTC 维度拆开打印内部 RAM，`Serial.printf` 直出（monitor 可见）。

3. `main/app/MotoNav.ino`：setup 五个节点插入 `resourceMemProbe` 时间线——`setup.baseline` → `after.voiceUiInit` → `after.displayInit` → `after.bleInit` → `before.advStart`，一次开机看清内部 RAM 被哪一步吃掉。

4. `main/app/src/core/SerialConsole.h`
   - `$MEM` 补 intDMA/int32/RTC 三行细分（走 consoleOutf，USJ 可见）。
   - 新增 `$MEMDUMP`：逐块打印内部 RAM（heap_caps_dump，仅 UART0 console 可见）。

**复现实验的根因假设**：BLE controller 的 HCI/ACL 缓冲需要内部 RAM（DMA-capable），而 `$MEM` 实测 `int free=1999 largest=1920`——内部 RAM 见底。`BLE controller` 在 `nimble_port_init()` 时静态预留，若此时内部 RAM 已被语音/IPC 栈/mbuf 挤占，controller 拿不到 ACL 缓冲 → HCI 0x07。本次打点就是要在 `after.bleInit` 和 `adv.L1.pre/post` 坐实这一水位。

**给用户的编译/抓日志步骤（无需 fullclean，普通 build 即可——本次未动配置/分区/链接布局）：**
```
idf.py -C ... -p COM3 -b 115200 flash monitor
```
烧录后抓三段：
1. 开机时间线：过滤 `[MEMPROBE]`——看 baseline → voice → display → bleInit → advStart 每一步 internal free/largest 掉多少。
2. 广播诊断：过滤 `[BLEMEM]` 和 `adv set fields`——L1.pre/post 水位是否变化、`rc=` 解码是不是 `HCI0x07 MEM_CAPACITY`、三级降级 L2/L3 是否成功、`ADVERTISING STARTED` 是否出现。
3. 串口手输 `$MEM` 看细分维度、`$MEMDUMP` 看逐块（需 UART0 monitor）。

**判读要点**：
- 若 `adv.L1.pre` 的 intDMA free 几百字节、largest 更小 → 坐实 controller 缓冲不足；下一步方向是把 BLE mbuf 池 / NimBLE host 从 PSRAM 挪走一部分给 controller，或降低 `CONFIG_BT_NIMBLE_TRANSPORT_ACL_*` 缓冲数。
- 若三级降级后 `ADVERTISING STARTED` 出现 → 说明广播起来只是 UUID 触发 controller 拒绝，可长期用降级方案（但 NUS UUID 不在广播包里，App 靠扫描应答识别，需验证 iOS）。
- 临时诊断代码（`[BLEMEM]`/`[MEMPROBE]`/`[SRINIT]`）在排障收尾后统一清理。

---

### 28.11 T-121 抓日志结果 + 两处根因修复（当前固件，待用户编译验收）

**用户抓日志的两大发现（坐实 T-120 假设 + 暴露新崩溃）：**

1. **内部 RAM 时间线（过滤 [MEMPROBE]）**：
```
setup.baseline      int8=133875/218027 intDMA=126143
after.voiceUiInit   int8=72599         intDMA=64867    （语音 −61KB）
after.displayInit   int8=45723         intDMA=37991    （显示 −27KB）
after.bleInit       int8=2319          intDMA=91       （BLE −43KB！最大块仅 24B）
before.advStart     int8=2163          intDMA=15       largest=0
```
BLE 初始化一步吃掉 43KB internal（其中 DMA 从 37991→91），坐实 **controller 缓冲在 internal DMA 见底时无法分配**。三级降级 L1/L2/L3 全部 rc=519、adv rsp 也 519 —— 连只留 flags 都失败，证明与包长无关，纯粹是 controller 侧 `HCI 0x07 MEM_CAPACITY`。`ble_gap_adv_start()` 仍返回成功（空默认数据广播），所以手机能扫到机器但**广播包无 NUS UUID/设备名 → App 按 UUID 过滤扫不到 → 连不上**。

2. **断连后崩溃（backtrace 坐实）**：
```
ServerCB::onDisconnect (Bluetooth.h:138)
 → BLEDevice::startAdvertising → start_advertising → ble_gap_adv_set_fields
 → ble_gap_adv_set_data → ble_hs_hci_cmd_tx → ble_hs_hci_lock
 → npl_freertos_mutex_pend → xQueueTakeMutexRecursive → vPortEnterCritical
 → spinlock_acquire ASSERTrace lock->count==0
```
调用链在 **NimBLE host 任务处理 DISCONNECT HCI 事件的回调栈**内，host 已持 HCI 锁，再同步发广播命令 → 锁重入崩溃。iPhone 断连 reason=0x213=HCI 0x13 远端主动终止（配对未走完，全程无 PASSKEY_ACTION/ENC_CHANGE/PARING_COMPLETE 事件；三个 unhandled 事件 38/34/18 是 LINK_ESTAB/DATA_LEN/PHY_UPDATE，与配对无关）。

**修复（T-121，5 个文件，均未提交）：**

1. **`MotoNav.ino`：BLE 初始化前置**。`BLEDevice::init(bleName)` 从 setup 中段（GATT 注册前）提到 `Wire.begin()` 之后、语音/显示/BLE 大客户之前。controller 在 baseline 的 126KB intDMA 里拿满 ~37KB ACL/RX/HCI 缓冲；之后广播数据只是**写已分配缓冲**，不再需要新的大块，即使 intDMA 后来见底也不影响。依赖核对：init 只用 NVS+Serial，`on_sync` 由 host task 异步跑且 `s_adv_requested` 初值 false 不会抢跑广播，GATT 服务表在 init 内注册、业务 createServer 仍在原位。

2. **`ble_nimble_core.cpp` + `BLEDevice.h`：断连重广播异步化**。新增 `s_adv_restart_co`（`ble_npl_callout`）绑定 `nimble_port_get_dflt_eventq()`，回调 `adv_restart_cb` 在 host 事件循环里执行（不持 HCI 锁）再调 `start_advertising()`。三处原同步调用点改为 `adv_restart_schedule()`：`gap_event` CONNECT 失败分支、`gap_event` DISCONNECT 分支、`BLEDevice::startAdvertisingAsync()`。

3. **`Bluetooth.h:138`**：`ServerCB::onDisconnect` 的 `BLEDevice::startAdvertising()` 改为 `BLEDevice::startAdvertisingAsync()`（保留 `powerOffPending` 判断）。

**原理依据**：对齐 IDF 官方 `examples/bluetooth/nimble/blecsc` 的 `ble_npl_callout_init(..., nimble_port_get_dflt_eventq(), ...)` 模式——回调在 `nimble_port_run()` 事件循环里跑，不在 HCI 事件回调栈内，无 HCI 锁。

**静态自检**：括号平衡（core 151/151、MotoNav 70/70）；callout/eventq 符号链 `nimble_port.h→nimble_npl.h→nimble_npl_os.h` 已确认；`nimble_port_get_dflt_eventq` 声明在 nimble_port.h:73；`startAdvertisingAsync` 声明与实现各一处；BLESecurity 配对 setter 写 `ble_hs_cfg`，与前置 init 不冲突。

**用户编译/抓日志（无需 fullclean）：**
```
idf.py -C ... -p COM3 -b 115200 flash monitor
```
验收点：
1. `[MEMPROBE]` 顺序应变为 baseline → **after.bleInit（此时 intDMA 应充足，非 91B）** → after.voiceUiInit → after.displayInit → before.advStart。
2. `adv set fields L1(full) FAIL` 应消失（或 L1 成功），广播包含 NUS UUID+设备名；`ADVERTISING STARTED` 后 iPhone 应能在 App 里发现设备。
3. 断连后不再有 `[ASSERT] spinlock.h:142`，改为出现 `adv restart callout fired (host event loop, no HCI lock)` + `ADVERTISING STARTED`。
4. 配对：若仍无 PASSKEY_ACTION，进入 28.11 后续——处理 iOS 忽略 Slave Security Request（此固件 DisplayOnly+MITM+SC，App 侧可能需主动发起 pairing）。
5. 语音仍 `stage=7 done`、主页滑动/缩略图正常（前置 BLE 不应影响 T-117/T-118）。

---

## 廿十二、T-122：BLE 修好后显示卡顿拖影 —— 内部 RAM 三家争抢的第二波连锁（12-15）

**用户烧录 T-121 后日志判读（三项同时出现）：**
- ✅ 广播修好：`after.bleInit intDMA=86363`（旧 91B），`adv fields ok` + `adv scan-rsp set name='HYC-2E4A'` + `ADVERTISING STARTED`，App 能发现设备。
- ✅ 崩溃修好：断连走 `adv restart callout fired (host event loop, no HCI lock)`，无 `spinlock.h:142` 断言。
- ❌ 显示退化（用户主诉"时间跳、严重拖影、非常卡顿"）：
  ```
  [E] ALLOC fail resource=display-dma bytes=8192 arena=internal free=19763 largest=7680 stage=boot
  [W] DISPLAY fast DMA unavailable; using panel fallback
  ```
  `fastBuf` 要 2×8192 字节连续 internal DMA，此时最大连续块只有 7680（差 512B）→ `fastFlushInit()` 失败 → `flushTask` 退回 `panel->draw16bitRGBBitmap()` 逐行同步绘制 → 卡顿拖影。

**内存时间线（BLE 前置后，抓日志坐实）：**

| 阶段 | int8 free | intDMA | largest | 事件 |
|---|---|---|---|---|
| setup.baseline | 133875 | 126143 | 57344 | — |
| after.bleInit | 94095 | 86363 | 47104 | BLE controller 吃 ~40KB internal DMA |
| after.voiceUiInit | 33839 | 26107 | 17408 | 语音吃 ~60KB，**瞬时 min=12**（几近见底） |
| gfx/iconBuf 后 | 19763 | — | **7680** | 又吃 14KB 并碎片化 |
| display-dma 分配 | — | — | 7680 < 8192 | **失败 → panel fallback** |

**根因**：internal RAM 三家（BLE ~40KB + 语音 ~60KB + 显示 16KB DMA）抢约 131KB 可用量。分配顺序决定谁拿到连续块——BLE 后置则广播失败（T-121），BLE 前置则显示 DMA 失败（本次）。是同一总量矛盾的两面，非独立 bug。

**修复（用户选"两者都做 + 语音内存一起优化"，4 文件，未提交）：**
1. **FAST_PIX 4096→2048**（`DisplayPipeline.h`）：fastBuf 每块 8KB→4KB、两块 16KB→8KB，largest=7680 足够。
2. **displayFastBufReserve() 前置**：把 fastBuf 的 heap 分配从 `fastFlushInit()`（gfx->begin 之后）拆出，新增独立函数幂等预留，在 `MotoNav.ino` setup 最前面 baseline 打点后立刻调用——此时 internal DMA 最充裕（largest=57344），2×4KB 拿到并锁定，之后谁都挤不走。`fastFlushInit()` 只做 SPI 设备注册 + 兜底检测。声明进 `FunctionDeclarations.h`。
3. **隐藏溢出修复**：`fastPush()` 的 shifted / 90°/270° 路径块大小原本是 `LCD_WIDTH*8`=3728 像素 > 新 fastBuf 容量 2048，会写爆缓冲。新增 `FAST_ROW_BLOCK (LCD_WIDTH*4)`=1864 像素（整行对齐且 <2048），两处引用同步替换。rotFree / 0° / 180° 路径仍用 FAST_PIX=2048，均 ≤ 容量。
4. **语音任务栈挪 PSRAM**（`sr_engine.c`）：feed(4KB)+fetch(6KB) 常驻任务栈改 `xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)`，省 10KB internal 峰值；二者从不删除，无需 `vTaskDeleteWithCaps` 配对；心跳任务（临时、1.5KB、普通删除）保持不动。`idf_additions.h` 由 `FreeRTOS.h` 隐式包含，WithCaps 声明可见。

**静态自检**：括号平衡（4 文件）；`displayFastBufReserve` 声明/定义/2 处调用一致；`LCD_WIDTH*8` 无残留（仅注释）；WithCaps 8 参数签名核对；`FreeRTOS.h` 隐式包含链确认；全部 API 在 IDF 5.5.6 存在。

**待验证的独立问题**：`pairing_complete smp_status=8`（配对失败）+ `enc_change status=1288`，但 App 已能订阅 CCCD / 读特征、连接保持。此固件 DisplayOnly+MITM+SC，日志无 PASSKEY_ACTION——疑似 iOS 忽略设备发起的 Slave Security Request，需 App 侧主动发起 pairing。与卡顿无关，后续单独处理。

**用户编译/抓日志（无需 fullclean，未动配置/分区）：**
```
idf.py -C ... -p COM3 -b 115200 flash monitor
```
验收点：
1. `[MEMPROBE]` 顺序：baseline → **after.dmaReserve（intDMA 应掉 ~8KB）** → after.bleInit → after.voiceUiInit → after.displayInit。**不应再有** `ALLOC fail resource=display-dma`。
2. 显示：`$MEM` 的 `display=async-double`、`$MEMDUMP` 无 display-dma 失败；时间走动连续、无拖影。
3. 旋转/防烧屏：手动转 90°/270°、任意角度，或开启 antiBurn 偏移，确认花屏/撕裂/重启（验证 FAST_ROW_BLOCK 溢出修复）。
4. 语音：`stage=7 done`，唤醒「你好小鑫」+ 命令仍灵（验证 PSRAM 栈不影响实时采集）。
5. 广播/断连保持 T-121 成果：ADVERTISING STARTED、断连 callout fired 无 ASSERT。

### 廿十二·验收结果（12-15 用户烧录，静态判据全通过）
- **编译**：通过（前向声明已补，无 not declared）。
- **内存时间线**（int8 free / intDMA free / intDMA largest）：baseline 133875/126143/57344 → `after.dmaReserve` 125675/117943/57344（预留吃 8KB，intDMA −8200）→ `after.bleInit` 85883/78151/47104（BLE 吃 ~40KB）→ `after.voiceUiInit` 35911/28179/20480 → `after.displayInit` 25411/17679/**16384** → `before.advStart` 17287/9555/8704。
- **显示 DMA 达标**：全程**无** `ALLOC fail resource=display-dma`、**无** `DISPLAY fast DMA unavailable; using panel fallback`；after.displayInit intDMA largest=16384（旧失败时 7680 < 8192）；`$MEM display=async-double`、intDMA largest=8704 > 新 fastBuf 4KB。T-122 核心目标达成。
- **语音**：`stage=6.0/6.1 xTaskCreatePinnedToCoreWithCaps(feed/fetch) rc=1` 生效；`after tasks create psram=5005204`（旧 5015496，多占 ~10KB PSRAM = 两栈挪走）；`stage=7 done`。注：`min=12` 仍在（boot 早期瞬时见底），稳态 largest=8704，未造成分配失败，留作长期观察。
- **BLE**：`adv fields ok` + `ADVERTISING STARTED name='HYC-2E4A'`，无 rc=519。
- **配对意外成功**（本轮新现象）：`pairing_complete smp_status=0 (0=ok)`、`enc_change status=0 enc=1 auth=1 bonded=1`、`onAuthenticationComplete status=0`；App 持续 notify/读特征、校时 `CLOCK sync 13:17` 正常。注意本轮 peer `04:BC:6D:B1:CD:18 type=0` 与之前失败 iOS 的 `type=1` 不同、且 `stored bonds=1`，不能据此断言 iOS `smp_status=8` 已解决，仅记录本轮链路通过。
- **新问题（噪音，不影响功能）**：App 持续推送期间 `gap event type=13 (unhandled)`（NOTIFY_TX 完成事件）刷屏达数十行，`notify OK` 同理。二者是 host 任务里的 info 级打点，后续可做静默过滤降低日志噪音与 host 任务开销。
- **待用户肉眼确认**（日志无法判定）：走时连续无拖影、90°/270°/任意角度旋转不花屏、表盘缩略图真实、主页滑动正常。
- `$STAT` 判读（`STAT heap=16979/218027 psram=3388640/8388608 uptime=141213 flushFrames=7 flushAvgMs=24 psramLargest=3276800`）：①internal 16979（旧固件 1999，健康）；②`flushFrames=7` **不是累计帧数**——`flushCnt` 被 `updateStats()` 每 2 秒清零（MapFrame.h:171），这是最近 2 秒窗口的刷屏次数，静止画面按需刷（非固定 60fps），7 帧不构成卡顿证据；③`flushAvgMs=24` 是单次刷屏耗时（fastPush 路径），合理；④psramLargest=3276800 连续块充裕。
- 结论：**T-122 静态判据 GO**，待主观体验确认后即可按用户决策评估是否做 BLE 精简（本轮不动 HID/AMS/ANCS）。
