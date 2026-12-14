# PLAN-077 语音唤醒与命令词融入车载仪表盘（已实施，待验收）

| 项 | 内容 |
|---|---|
| 编号 | PLAN-077 / T-103 |
| 日期 | 2026-12-14 |
| 级别 | **A（新模块 + 分区调整 + 跨核任务调度 + 组件依赖）** |
| 状态 | **已实施（2026-12-14），首轮验收发现分区越界崩溃，修复见 PLAN-078，待重新 fullclean + flash 验收**（见 LOG-2026-12-14-voice-integration.md） |
| 范围 | 固件 `MotoNav-1.75C-IDF`；**不驱动业务、不涉及 App、不发 BLE 通知** |
| 铁律 | 助手不编译、不烧录；用户本地 `idf.py -p COM3 flash monitor` |
| 来源 | VoiceProbe-1.75C 已实测的 esp-sr 2.4.7 语音栈（唤醒词「你好小鑫」+ 10 命令词） |

> 用户已确认三项决策（§八）。**本轮只更新方案文档，不改任何代码。** 命令命中只做界面显示，不驱动业务。

---

## 一、背景与目标

把 VoiceProbe-1.75C 验证成功的离线语音链路（WakeNet9 唤醒 + MultiNet7 命令词）移植进主车载仪表盘，让用户能喊「你好小鑫」唤醒，再说「开启巡航 / 关闭巡航 / 切换表盘」，**屏幕顶部显示识别结果胶囊（3 秒自动消失）作为反馈**。

> **用户决策（§八）：命令只做界面显示，不驱动业务。** 不调 `cruiseExit()` / 进巡航 / `dialCycle()`，不发任何 BLE 通知，App 完全无感知。这是识别验证性质的功能，不是语音控制。

**验收标准（分两步，对应第六节实施步骤）**：

- 阶段一：板端唤醒成功并打日志、屏幕可显示唤醒态；**60fps 主循环帧率不掉**（这是 go/no-go 判据）。
- 阶段二：3 条命令命中后**屏幕顶部出现命令词胶囊，3 秒自动消失**；对应 `[CMD]` 日志正确；**巡航状态、表盘样式、App 状态一律不变**。

**明确不做的**：不搬 LVGL、不搬 VoiceProbe 的 UI；不重生成字库（主项目已有 3732 字 `cn24`）；不改唤醒词（沿用已选的「你好小鑫」）；**不抽 `cruiseEnter()`、不碰业务全局量、不发 BLE 通知**。

---

## 二、现状分析（关键事实，全部实测/核对于源码）

### 2.1 硬件：同一块板，几乎白捡

| 项 | VoiceProbe | 主项目 | 结论 |
|---|---|---|---|
| 板型 | ESP32-S3-Touch-AMOLED-1.75C | 同名 BSP / 同一块板 | 一致 |
| I2C | BSP `SDA=15 / SCL=14` | `WireCompat.cpp:20 begin(15,14)` | **同总线** |
| ES7210 双麦 | 已初始化、16kHz 实测跑通 | 未初始化 | 硬件在板上，只差驱动 |
| I2S | BSP duplex：SCLK9/MCLK16/LCLK45/DOUT8/DSIN10 | `es8311.c` 已编入但**全项目零调用** | **I2S 空闲，无冲突** |
| 播放参考 | 无（AEC 关） | ES8311 DAC 在板上（未启用） | 主项目更有条件将来开 AEC |

### 2.2 任务核分配（**纠正前一轮评估的判断**）

前一轮口头评估说「Arduino loopTask 默认在 core1、语音任务 prio5 抢占 UI」——**这是错的**。主项目是 IDF 原生入口，没有 Arduino loopTask：

| 任务 | 核 | 优先级 | 栈 | 依据 |
|---|---|---|---|---|
| `app_main`（含 `setup()`/`loop()`，UI 绘制全在这里） | **core0** | 1（默认） | 8192 | `app_main.cpp:92-106`、`sdkconfig:1725 CONFIG_ESP_MAIN_TASK_AFFINITY_CPU0=y` |
| `flushTask` 推屏 | **core0** | 2 | 4096 | `DisplayPipeline.h:424` |
| `helperLoop` 行worker | **core0** | 3 | 4096 | `RowWorker.h:27` |
| NimBLE host | **core0** | — | — | `sdkconfig:713 CONFIG_BT_NIMBLE_PINNED_TO_CORE=0` |
| **core1** | — | — | — | **无任何显式任务，空闲** |

VoiceProbe 语音栈：

| 任务 | 核 | 优先级 | 栈 |
|---|---|---|---|
| `vp_feed`（喂音频） | **core1** | 5 | 4096 |
| `vp_fetch`（AFE 推理 + 命令回调） | **core1** | 5 | 6144 |
| AFE preferred core | **core1** | — | `sr_engine.c:294 cfg->afe_perferred_core = SR_CORE`，`SR_CORE=1` |

**结论反转**：语音任务天然在 core1，而 core0 才是主战场（UI + 推屏 + 行worker + BLE 全挤在 core0）。所以**语音和 UI 不在同一个核，不存在 prio5 抢占 UI 绘制的问题**。这一条从「最大风险」降级为「几乎不用改」。真正要防的是第 5.2 节说的 **跨核共享状态的同步**，以及 core1 上 21ms/帧的 MultiNet 会不会把 `fetch` 自己堵死。

### 2.3 资源账

| 资源 | 主项目现状 | 语音需求 | 判断 |
|---|---|---|---|
| Flash | 32MB；app0 30.4MB；镜像 3.33MB（2026-12-11 build） | `srmodels.bin` **2,973,293 B**（2.83MiB） | 见第三节，切 3.5MB 够 |
| PSRAM | OCT 80MHz + XIP_FROM_PSRAM + RODATA/FETCH | AFE + 缓冲在 PSRAM，实测 240s 斜率 +1.7B/s 无泄漏 | 够 |
| 内部 RAM | — | feed 4096 + fetch 6144 栈 | 两任务栈固定，可控 |
| CPU core1 | 空闲 | `mn_us_max` 21ms < 32ms 帧预算（VoiceProbe 实测） | 需实机确认，但余量合理 |

### 2.4 组件依赖现状（**2026-12-14 实施前修正**）

> ⚠️ 草案原写「REQUIRES 加 `esp-sr` 即可」——**实施前核查发现此假设错误**：主工程没有 `idf_component.yml` / `managed_components/` / `components/`，esp-sr 及其依赖根本不在工程里；直接加 REQUIRES 只会报 component not found。用户已决策走 **vendor 本地组件** 路径。

**vendor 方案（用户 2026-12-14 确认）**：把 VoiceProbe 的 5 个组件以裁剪形式复制进主工程 `components/`，不引入 IDF 组件管理器、不引入 BSP/LVGL：

| 组件目录（保留 `espressif__` 前缀，CMake 按此名查） | 裁剪策略 | 体积 |
|---|---|---|
| `components/espressif__esp-sr/` | `lib/` 只留 `esp32s3`；`esp-tts/esp_tts_chinese/` 只留 `esp32s3`+include+voice data；`model/` 只留 `wakenet_model/wn9_nihaoxiaoxin_tts`、`multinet_model/mn7_cn`、`multinet_model/fst`；删 `ci/` | ~30MB |
| `components/espressif__esp_codec_dev/` | 全量（含 device/es7210） | 973KB |
| `components/espressif__esp-dsp/` | 全量 | 3.5MB |
| `components/espressif__dl_fft/` | 全量 | 331KB |
| `components/espressif__cjson/` | 全量 | 1.4MB |

**关键约束**：
- 目录名**必须保留 `espressif__` 前缀**——esp-sr 的 CMakeLists:68-70 用 `idf_component_get_property(... espressif__esp-dsp / espressif__dl_fft / espressif__cjson ...)` 按注册名找组件，改名则链接失败。
- `movemodel.py` 按 sdkconfig 勾选名拷模型目录；只勾 `CONFIG_SR_WN_WN9_NIHAOXIAOXIN_TTS` + `CONFIG_SR_MN_CN_MULTINET7_QUANT`，NS/VAD 走 WebRTC（不拷模型），故 model/ 三目录足够。
- esp-sr 是独立 IDF 组件、纯 C、不碰业务符号，以独立 TU 接入，不破坏单编译单元原则（如同 `robot_face`）。
- 主工程 `REQUIRES` 加 `esp-sr`（组件 CMake 自声明 cjson/dl_fft/esp-dsp/spiffs/esp_partition 依赖），根 `CMakeLists.txt` 无需额外注册——esp-sr 的 CMakeLists:102-125 检测 `model` 分区后自动 `flash_to_partition`。

---

## 三、设计方案之一：分区（**重点 1**）

### 3.1 约束

1. **`nvs` 必须保持 `0x9000 / 0x5000` 不变**——Preferences / BLE 绑定 / `dialStyle` / 日志等级都在里面，一动就丢配置（T-017 铁律）。
2. `app0` 必须用 `factory` subtype（无 otadata 时 bootloader 无条件启动）。
3. esp-sr 的 CMake **按分区 label = `model` 查找**，名字不对 `srmodels.bin` 不会被打包；VoiceProbe 的 `partitions.csv` 已验证 label/type 组合：`model, data, spiffs, , 8M`。
4. **改 CSV 后必须 `idf.py fullclean`**——CMake configure 缓存了分区信息，不清会写出错误分区表（PLAN-019 踩过）。

### 3.2 具体改法

当前表（`partitions_motonav.csv`）：

```
nvs,      data, nvs,      0x9000,   0x5000,
app0,     app,  factory,  0x10000,  0x1E60000,      # 30.4 MB，镜像只用了 3.33MB
userbg,   data, 0x41,     0x1E70000, 0x100000,
coredump, data, coredump, 0x1F70000, 0x10000,
dogres,   data, 0x40,     0x1F80000, 0x80000,
```

改为（**只动 app0 大小，其余分区偏移全部不动**）：

```
nvs,      data, nvs,      0x9000,   0x5000,          # 不变
app0,     app,  factory,  0x10000,  0x1AE0000,      # 30.4MB → 26.9MB，仍放得下 3.33MB 镜像
model,    data, spiffs,   ,         0x380000,       # 3.5MB，装 2.83MB 的 srmodels.bin
userbg,   data, 0x41,     ,         0x100000,       # 偏移由工具自动顺延，仍 = 0x1E70000
coredump, data, coredump, ,         0x10000,        # 仍 = 0x1F70000
dogres,   data, 0x40,     ,         0x80000,        # 仍 = 0x1F80000，收尾到 32MB
```

**验算**：`0x10000 + 0x1AE0000 = 0x1AF0000`（app0 尾 / model 起点）；`0x1AF0000 + 0x380000 = 0x1E70000` → **正好等于原 userbg 起点**；后续三段各 1MB/64KB/512KB 顺延：`0x1E70000→0x1F70000→0x1F80000→0x2000000`（32MB 边界）。**nvs 和所有数据分区偏移零漂移**，只压缩 app0 这个空容器（原本 30.4MB 只用了 3.33MB）。

> ⚠️ **app0 的 `0x1AE0000` 是精确值，不可取整成 `0x1A00000`**：后者会让 model 及以上所有分区前移 `0xE0000`（896KB），破坏「零漂移」承诺、导致 userbg 里已存的用户背景图偏移错位。改分区前请用上面三段等式复核。

> 🔧 **2026-12-14 勘误（PLAN-078 / T-104）**：本节布局已在首轮烧录中实测失败——`model` 落在 `0x1AF0000`（>16MB），而 `CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` 未开，IDF 24 位 mmap 拒绝映射，esp-sr `srmodel_mmap_init` 直接 abort。**最终布局以 PLAN-078 为准**：app0 `0xBF0000` + model 固定 `0xC00000/0x380000`（尾部 `0xF80000`），userbg/coredump/dogres 显式写回原偏移。上面「零漂移」验算思路仍有效，但 model 必须落在 <0x1000000 的 24 位窗口内。

### 3.3 Flash 写入机制

`flash` 全量烧录时，esp-sr 组件自动把 `build/srmodels/srmodels.bin` 写进 `model` 分区。**与 VoiceProbe 同理：换模型后不能用 `app-flash`，必须全量 `flash`**（否则模型不更新）。这一点要写进验收注意事项。

### 3.4 分区回退

回退时把 app0 改回 `0x1E60000`、删掉 `model` 行 → 必须再 `fullclean`。旧镜像不含语音代码，读到残留的 `model` 分区也无妨；nvs 从未动过，BLE 绑定和表盘设置全部保留。

---

## 四、设计方案之二：任务核绑定（**重点 2**）

### 4.1 结论：保持 VoiceProbe 的 `SR_CORE=1`，不改核绑定

依据第 2.2 节：core1 空闲、core0 满载。把语音 feed/fetch 留在 core1 是唯一正确选择——**不需要新增核绑定代码**，`sr_engine.c` 里 `SR_CORE=1` 和两个 `xTaskCreatePinnedToCore(..., SR_CORE)` 原样移植即可。

三条铁律：

1. **绝不能把语音任务放到 core0**——那里已有 UI（prio1）+ 推屏（prio2）+ 行worker（prio3）+ BLE，prio5 的 fetch 会直接掐断 60fps 绘制。
2. **绝不能在 core0 的绘制路径里做 AFE 推理**——21ms/帧会把 UI 帧预算吃光。
3. `afe_perferred_core` 必须与 feed/fetch 一致（都 =1），否则 esp-sr 内部钩子可能落到 core0。

### 4.2 跨核状态同步（真正的风险点）

`vp_fetch` 在 core1 命中命令后调回调，而所有显示状态在 core0 的单编译单元全局量里（无锁）。**不能让 core1 回调直接写 core0 的全局量。**

采用**队列单向传递**（FreeRTOS queue，任务上下文用 `xQueueSend`，非 ISR）：

```
core1 vp_fetch ──命中──> xQueueSend(gVoiceCmdQ, &id)
                              │
core0 loop() 帧首 ──xQueueReceive(..., 0)──> 只写显示状态：
                                              voiceCmd.resultId = id;
                                              voiceCmd.shownAt  = millis();
                                              （不调用任何业务函数、不发 BLE）
```

**与草案的关键差异**：用户已决定命令不驱动业务。core0 收到 id 后**只设置一个显示状态变量**，不再调用 `cruiseExit()` / 进巡航 / `dialCycle()`，也不发任何通知。

要点：

- 在 `setup()` 阶段 `xQueueCreate(4, sizeof(int))`；队列句柄放在 `DeviceContext.h`，其他文件 `extern`。
- core0 **帧首非阻塞取**（`xQueueReceive(q, &id, 0)`），取到只写 `voiceCmd`（词 id + 时间戳），不要在绘制中途处理。
- 显示结构（建议放 `DeviceContext.h`，注意新函数/新全局量按铁律进 `FunctionDeclarations.h` / `extern`）：
  ```c
  struct { int resultId; uint32_t shownAt; } voiceCmd = { -1, 0 };
  // resultId: -1=无显示；0..10=对应 VP_ID_* 的显示词
  // shownAt : 命中时刻，用于 3 秒自动消失
  ```
- **不再需要的**：`cruiseEnter()` 抽取、`#Z,1` 分支复用、`T,CE` / `#DIAL,n` 通知链核实——全部取消。（核实结论见 §5.6：板端切表盘本就不通知 App，本就不必补发。）
- 回调里只发队列、不打复杂日志；`ESP_LOGI` 在 core1 可用但别在 21ms 推理窗口里堆日志。

### 4.3 顶部胶囊显示（3 秒自动消失）

用户选定**顶部状态胶囊**作为唯一反馈形态，显示 3 秒后自动消失。

- **绘制位置**：屏幕顶部、避开 `drawStatus()` 占用的状态栏区域（蓝牙点/电量在顶部角上）。胶囊居中或略偏下，不遮挡速度主数字。
- **绘制方式**：每帧 `loop()` 里在 `drawStatus()` 之后调用 `drawVoiceResultCapsule()`；按 `voiceCmd.resultId` 映射到显示词与颜色（`g_vp_words[id].display` / `.color`），文字用 `cn24` + `cnTextCentered`（主项目字库已覆盖「开启巡航/关闭巡航/切换表盘/你好小鑫」全部汉字）。
- **3 秒消失**：帧首检查 `voiceCmd.resultId >= 0 && millis() - voiceCmd.shownAt >= 3000` → 置 `resultId = -1`。因为每帧全清重绘，不画即消失，**无需任何擦除动作**（符合"禁局部擦除"铁律）。
- **现成函数可用性**：`NavigationPage.h:51 drawCruisePillText()` 是 static + 带巡航滚动状态（`cruiseRoadScrolling/Offset`），**不直接复用**；在语音模块写一个独立简易版（圆角矩形 + 居中 cnText，无滚动），避免污染巡航路名状态。
- **显示词范围**：11 个 `VP_ID_*` 全部可显示（含唤醒词），命令 id=8/9/10 是本次新增。颜色沿用 `voice_words.c` 的定义（RGB565）。

### 4.4 C/C++ 桥接

esp-sr 回调是 C 函数指针（`on_command` 在 `.c` 里），队列句柄和 `xQueueSend` 是 C API，可直接用。core0 侧消费队列、写 `voiceCmd` 显示状态、画胶囊都在 C++ 里。**桥接面只有队列里的 `int id`**，不需要 `extern "C"` 包任何 C++ 业务函数。

### 4.5 音频链路接入（**实施前修正：必须脱离 BSP**）

> ⚠️ 草案原写「移植 `audio_hw.c` 直接用 BSP 音频初始化」——**实施前核查发现不可行**：`audio_hw.c` 依赖 `bsp/esp-bsp.h` + `bsp_i2c_init()` + `bsp_audio_init()`，会拉进整个 Waveshare BSP（LVGL + adapter + 显示组件），与主项目自有 GFX 显示栈冲突；且 BSP 的 `bsp_i2c_init()` 会二次 `i2c_new_master_bus()` 同一 I2C0（SDA15/SCL14），与主项目 `WireCompat.cpp:18` 冲突。

**改法**：主工程写一个自己的 `src/voice/audio_hw.c`（不 include 任何 bsp 头），复用主工程已有的 I2C0 bus 句柄 + esp_codec_dev 直驱 ES7210：

- I2C：ES7210 是 I2C0 从设备（地址 `BSP_ES7210_CODEC_ADDR`），主项目 `WireCompat` 已建好 bus——需要暴露 `Wire` 的 `i2c_master_bus_handle_t`（新增 `busHandle()` 访问器），用它建 `audio_codec_new_i2c_ctrl()`；**绝不能二次 `i2c_new_master_bus()`**。
- I2S：主项目未装 I2S 驱动，需自行 `i2s_new_channel()` + `i2s_channel_init_std_mode()`（duplex，16kHz/16bit，引脚照抄 BSP：SCLK9/MCLK16/LCLK45/DOUT8/DSIN10），建 `audio_codec_new_i2s_data()` 给 esp_codec_dev。ES8311 当前零调用，天然不冲突。
- ES7210：`es7210_codec_new()` + `esp_codec_dev_new(TYPE_IN)`，配置 16kHz/2ch/16bit，增益沿用 VoiceProbe 的 24dB。
- 音频自检（3s RMS）放 `setup()` 之后、不阻塞校时链路：`sendPendingAck()` + `pumpRx()` 的 0.3/1.5/4s 节奏不能被打断。
- `sr_engine.c` 大部分原样移植（纯 esp-sr API + es7210 无关），只去掉对 `stats.h` 的依赖（主项目无此模块）或一并 vendor 一个裁剪版 stats。

---

## 五、风险与边界

### 5.1 AEC 关闭（体验硬伤，非阻塞项）

VoiceProbe 因 ES7210 两路都是麦克风、无播放参考，AFE 用 `"MN"` 关 AEC。车内放音乐/导航播报时唤醒率会明显下降——**换唤醒词、加任务核都解决不了**。主项目有 ES8311 DAC，理论上可回环播放信号做参考，但那是独立的音频链路改造，本方案**不做**，只把它列为已知限制写进验收项 V6（摸底，不设达标线）。

### 5.2 core1 自身负载

`mn_us_max` 21ms 是 VoiceProbe 简单 UI 下测的。主项目 core1 空闲，但 `FREERTOS_HZ=1000`、tick 与 idle 也在 core1 上跑。若 `fetch` 任务被 21ms 推理 + 队列发送堵满，需实测 `uxHighWaterMark` 与 `vTaskGetRunTimeStats`；必要时把 `FETCH_PRIO` 从 5 降到 3~4（core1 无高优先级争抢，降了也不会被饿死）。

### 5.3 分区/fullclean 的一次性窗口

第 3.2 节的分区改动是**不可逆配置变更**：改完 CSV 必须 `fullclean`，否则分区表写错可能导致启动失败。实施时要一次做对，并按 3.4 留出回退路径。

### 5.4 字库（实施中发现遗漏，已补「鑫」）

> ⚠️ 草案原写「主项目 cn24 已覆盖全部新汉字」——**实施核验发现错误**：`3500+symbols.txt` 含「你好小启巡航表盘…」但**缺「鑫」**（U+946B 不在 3500 常用字集）。不补则唤醒词胶囊显示「你好小□」方框。

**已修复**：`tools/cn.conf` 的 cn24 行追加 `"鑫"`，用临时 venv（numpy+Pillow，已清理）重跑 `tools/cn_assets.py`，字库字符数 3732→**3733**（+1 字，文件仅 +1417B，结构稳定未整体变化），`cn24_codes` 含 37995（0x946B）。VoiceProbe 的 74 字精简库**不搬**。

### 5.5 命令不驱动业务（用户决策，边界核对）

- 已核实：板端长按选择器切表盘 `dialStyleSet()`（`HomePage.h:456-467`）**不通知 App**，只有 BLE 来的 `#DIAL,n` 才回 `DIAL,n` ACK（`CommandReceiver.h:171-174`）。因此语音切表盘即使将来改驱动也无需额外补发通知，本方案连业务都不碰，更无此问题。
- 已核实：`#Z,1` 开巡航分支（`CommandReceiver.h:524-530`）虽好抽，但本方案**不抽、不复用**。`#z,0`（小写）只清 `cruiseOn` 不清 `inNav` 的半巡航态坑与本方案无关（不碰该路径）。
- App 侧零改动、无状态分叉风险；BLE 协议零新增命令。

### 5.6 强制自检清单（实施时逐条过）

- [ ] 队列只在 core1 send、core0 帧首 receive，无跨核直接写全局量
- [ ] 语音任务核绑定 = 1，`afe_perferred_core` = 1，core0 无新增任务
- [ ] 分区改后 `fullclean`；nvs 偏移 `0x9000/0x5000` 未变；`model` label 正确
- [ ] 新函数进 `FunctionDeclarations.h`；跨文件队列句柄 `extern`
- [ ] **core0 收到 id 只写 `voiceCmd` 显示状态，不调任何业务函数、不发 BLE、不改 `cruiseOn/inNav/dialStyle`**
- [ ] **胶囊 3 秒靠 `millis()-shownAt>=3000` 置 -1 + 每帧全清实现，无局部擦除；不复用 `drawCruisePillText` 的滚动状态**
- [ ] 60fps 主循环未被阻塞；开机校时链路 `sendPendingAck()`/`pumpRx()` 未被音频自检卡住
- [ ] 颜色仍全 RGB565；无「先擦后画」局部擦除；无临时诊断代码残留
- [ ] 全量 `flash`（不能 `app-flash`），确认 `srmodels.bin` 写进 `model` 分区

---

## 六、实施步骤（每步一个验证点）

| 步 | 内容 | 验证点（用户本地） |
|---|---|---|
| 1 | 改分区 CSV + 根 CMakeLists 注册 model + 加 `esp-sr` 依赖；`idf.py fullclean` | 能编译、能烧录、启动日志正常、nvs 未丢（BLE 绑定还在） |
| 2 | 独立 TU 接入 `audio_hw.c` + `sr_engine.c`（沿用 `SR_CORE=1`），加 ES7210 初始化 | 启动日志出现 `wn9_nihaoxiaoxin_tts`、`AFE Pipeline`、`SR engine ready`；3s RMS 自检两通道上升 |
| 3 | **只做唤醒 + 屏幕显示，不接业务**（阶段一） | 喊「你好小鑫」→ `[WAKE]` 日志 + 屏幕显示；**同时观察 60fps 是否掉帧**——掉了就停，调 `FETCH_PRIO`/核绑定，不进第 4 步 |
| 4 | 建队列 + core0 帧首消费 + 顶部胶囊，接 3 条命令（阶段二） | 开启巡航/关闭巡航/切换表盘逐条命中 → 顶部胶囊显示词名、3 秒消失、`[CMD]` 正确；**巡航/表盘/App 状态全程不变** |
| 5 | 声音链路收尾 | 静默 3min 无误唤醒；播音乐时喊唤醒词记录成功率（**摸底，不设达标**） |

**go/no-go**：第 3 步是硬闸门（用户已同意）。帧率掉了就停在阶段一，不动第 4 步。

---

## 七、回滚方式

| 场景 | 回滚 |
|---|---|
| 帧率掉 / 识别不稳 | 保留分区，注释掉 `sr_engine.c` 初始化调用（任务不再创建），镜像功能回到原点 |
| 整体验证失败 | app0 改回 `0x1E60000`、删除 `model` 行 → `fullclean` → 全量 `flash` 旧镜像；nvs 未动，配置全保留 |
| 胶囊显示异常/不消失 | 检查 `voiceCmd.shownAt` 赋值与帧首 `millis()` 判定；停显只需置 `resultId=-1`，core1 与业务路径不受影响 |

**兼容性**：BLE 协议零变化（不新增命令），App 无需升级、**无状态分叉风险**；`nvs` 零变化；`model` 分区是新加的 data 分区，旧镜像忽略它即可。

---

## 八、用户决策（2026-12-14 已确认）

1. **AEC 关闭**：✅ **接受限制**。按本方案用 `"MN"` 关 AEC（VoiceProbe 已验证现状）；车内放音乐时唤醒率下降列为已知限制，V6 只摸底记录不设达标线。ES8311 回环改造不在本方案内。
2. **命令是否驱动业务**：✅ **不驱动业务，但界面要能显示效果**。具体形态用户选 **顶部状态胶囊 + 3 秒自动消失**（见 §4.3）。因此取消 `cruiseEnter()` 抽取、不调 `cruiseExit()`/进巡航/`dialCycle()`、不发 BLE 通知，App 零改动。这是识别验证功能，不是语音控制。
3. **第 3 步帧率闸门**：✅ **同意**。阶段一若 60fps 掉帧即停，调 `FETCH_PRIO`/核绑定，不硬上第 4 步。

> 三项决策已全部确认，方案定稿。实施仍按铁律：助手不编译不烧录，用户本地 build + flash 验收。

---

## 九、变更记录

| 日期 | 变更 |
|---|---|
| 2026-12-14 | 草案建立。核准核分配后**纠正前一轮口头评估**：主项目无 Arduino loopTask，UI 在 core0，core1 空闲，语音任务留 core1 即可，不抢 UI；风险从「CPU 抢占」改为「跨核状态同步」。分区定为压缩 app0（30.4→26.9MB，精确 `0x1AE0000`）+ 新增 `model` 3.5MB，nvs 与所有数据分区偏移零漂移；自检时发现初稿误写 `0x1A00000` 会让数据分区前移 896KB，已修正并加防呆说明。 |
| 2026-12-14 | **用户确认三项决策后定稿**：①AEC 关闭接受；②命令**不驱动业务**，反馈改为顶部状态胶囊 + 3 秒自动消失（新增 §4.3）——据此取消 `cruiseEnter()` 抽取 / `cruiseExit()`/`dialCycle()` 调用 / BLE 通知，跨核队列消费端只写 `voiceCmd` 显示状态；③掉帧闸门同意。§5.5 补入已核实事实（板端切表盘不通知 App、`#z,0` 半巡航态坑与本方案无关）。状态由「草案/讨论中」转「方案已确认，待实施」。 |
| 2026-12-14 | **实施前二次修正（用户选 vendor 路径）**：核查发现草案 §2.4「REQUIRES 加 esp-sr 即可」假设错误——主工程无组件管理器体系，esp-sr 不在工程里；且 `audio_hw.c` 依赖 Waveshare BSP 会带入 LVGL 第二显示栈 + I2C0 二次建 bus 冲突。用户决策 **vendor 本地裁剪组件**（§2.4）+ 改写 audio_hw 脱离 BSP（§4.5）。这是 A 级路径变更，先落文档再实施。 |
| 2026-12-14 | **实施完成（静态自检通过，待用户验收）**：vendor 5 组件到 `components/`（裁剪 272MB→45MB：esp-sr 只留 esp32s3 lib/tts + 3 个目标模型），manifest 改名 `.vendored` 防联网覆盖；分区压缩 app0+model（验算零漂移）；`main/Kconfig.projbuild` + sdkconfig/defaults 补齐 SR_* 与 VP_* 符号；新建 `src/voice/`（sr_engine 去 stats 依赖、audio_hw 脱离 BSP 用 Wire.busHandle()+自建 I2S 直驱 ES7210、voice_i2c_bridge C++ 桥、voice_ui 队列+胶囊）；MotoNav.ino 三处接入（setup 末尾 init / loop 帧首 tick / drawSysMenu 前画胶囊）。**实施中发现字库缺「鑫」**，cn.conf 追加后重生成，3732→3733 字。未编译未烧录（铁律）。 |
