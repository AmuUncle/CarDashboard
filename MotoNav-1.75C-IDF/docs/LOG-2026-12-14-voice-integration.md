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
