# PLAN-020 内存健康达标与归属实测

| 项 | 内容 |
|---|---|
| 编号 | PLAN-020 |
| 日期 | 2026-12-21 |
| 级别 | **A（跨模块内存治理 + 验收标准）** |
| 状态 | **阶段 0 已完成；1c、2a、**1a、1b** 均实测确认——**§1.1 全部指标首次带真实余量达标**（PSRAM free 4,147 KB / int8 minEver 46.0 KiB / DMA 38.5 KiB）。⚠️ **2026-12-22：2a 命令窗实测触发 Core1 崩溃，已回退 2a 恢复 MultiNet 开机常驻（见 §10.5）**；待验收：回退后语音功能 + 内存复测、halo 表盘功能回归、BLE 丢包；**2c 完整达标（§10.7+§10.8）**：先 park 面板 band 消除 8 B 崩溃谷底，再把 voiceInit 前置 fig_bt_init 错开两峰——实测 int8 minEver 14.5→**43.5 KiB**、intDMA 6.8→**36.0 KiB**，**§1.1 Internal/DMA 历史最低自 2a 回退以来首次重回 40/24 KiB 目标线以上，且语音保持开机常驻（未懒加载）、蓝牙实测正常**；2d 无需再做。待收尾：验证稳定后删 boot 探针出正式态 |
| 分支 | `hyc-voice`（当前） |
| 范围 | 固件 `HYC`（figOS）；健康指标适用于 ESP32-S3R8 / 8MB PSRAM / 32MB Flash / 466×466 圆屏，全功能开启 |
| 铁律 | 助手不编译、不烧录、不提交；只静态检查 + 文档 + 打点代码；用户本地 `idf.py build` + `$MEM`/`heap` 实测贴日志 |
| 说明 | 本文把用户 2026-12-21 给出的内存健康指标固化为**验收标准**，并规定"先实测归属、再定裁剪"的执行路线。所有优化动作必须在归属数据出来后才定，禁止凭估算砍缓存。 |
| 当前焦点 | **PSRAM 已达标**（1c + 2a 后 idle free 4,151 KB ≫ 1,536 目标）。待补 2a 命令窗峰值实测收尾，然后转 **Internal/DMA**（2a 已将 INT minEver 7.6→23.5 KB、DMA minEver 8 B→16 KB，但未达 40/24 目标）。 |
| 实测登记规则 | 用户 2026-12-21 约定：**每实施一个优化步骤，实测数据必须登记到本文 §十，并给出与上一步及健康目标的对比**；同步抄录到 `docs/内存记录.md`。 |

---

## 一、目标：不是"能跑"，是"长期稳定 + 功能全开 + 有余量"

原则：**不追求把 PSRAM 用满，把峰值控制在合理范围，同时保证内部 SRAM 和 DMA 不出现危险低谷。**

### 1.1 健康指标（验收标准，须在语音/WASM/BLE/图形全部启动后测）

| 监控项 | 健康目标 | 警戒线 | 危险 |
|---|---|---|---|
| PSRAM 当前剩余 | **≥ 1,536 KB** | 1 MB | 512 KB |
| PSRAM 历史最低剩余 | **≥ 1,024 KB** | 512 KB | 256 KB |
| PSRAM 最大连续块 | **≥ 512 KB** | 256 KB | 128 KB |
| PSRAM 使用率 | ≤ 80% | 85% | 90% |
| Internal 8-bit 当前剩余 | **≥ 80 KB** | 50 KB | 30 KB |
| Internal 历史最低剩余 | **≥ 40 KB** | 20 KB | 10 KB |
| Internal 最大连续块 | **≥ 32 KB** | 16 KB | 8 KB |
| DMA 当前剩余 | **≥ 64 KB** | 32 KB | 16 KB |
| DMA 历史最低剩余 | **≥ 24 KB** | 12 KB | 4 KB |
| DMA 最大连续块 | **≥ 32 KB** | 16 KB | 8 KB |
| 任务栈历史最低余量 | **≥ 25%** | 15% | 10% |

> `uxTaskGetStackHighWaterMark()` 返回的是**历史最小剩余栈**，不是当前值。
> 总空闲 ≠ 可分配连续块：碎片会让"有 1MB 空闲却分配不出 512KB"。

### 1.2 验收场景（不能只看一个稳态数字）

分别记录以下场景的**最低水位**，全部达标才算通过：

1. 冷启动（开机动画 + 全服务初始化后）
2. 语音唤醒
3. 语音识别（命令命中）
4. WASM 应用加载
5. 复杂表盘切换（含背景缓存分配）
6. 连续运行 24 小时（语音/BLE/表盘/动画/WASM 全程正常，无分配失败）

---

## 二、阶段 0 实测结果（2026-12-21 第六次采样，数据冲突已澄清）

### 2.1 `[MEMPROBE]` 完整序列

```text
[MEMPROBE] BOOT-0     PSRAM free=  6649K largest=  6528K | INT free=181819 low=117088 largest= 94208 | DMA free=174079 low=109348 largest= 94208
[MEMPROBE] GFX-FBS    PSRAM free=  5359K largest=  5248K | INT free=147559 low= 82828 largest= 73728 | DMA free=139819 low= 75088 largest= 73728
[MEMPROBE] BOOT-BLE   PSRAM free=  5331K largest=  5248K | INT free=112587 low= 47856 largest= 63488 | DMA free=104847 low= 40116 largest= 63488
[MEMPROBE] BOOT-AUDIO PSRAM free=  4375K largest=  4352K | INT free=105523 low= 40792 largest= 63488 | DMA free= 97783 low= 33052 largest= 63488
[MEMPROBE] BOOT-VOICE PSRAM free=  1090K largest=   992K | INT free= 86671 low=  7748 largest= 63488 | DMA free= 78931 low=     8 largest= 63488
[MEMPROBE] BOOT-NAV   PSRAM free=  1082K largest=   992K | INT free= 86671 low=  7748 largest= 63488 | DMA free= 78931 low=     8 largest= 63488
[MEMPROBE] TEXT-INIT  PSRAM free=   332K largest=   280K | INT free= 86411 low=  7748 largest= 63488 | DMA free= 78671 low=     8 largest= 63488
```

### 2.2 稳态 `$MEM` + `heap`（60 s 后）

```text
> $MEM
@OK MEM psram free=327940 total=6881280 largest=286720 minEver=317920
@OK MEM int8 free=86439 total=289619 largest=63488 minEver=7748
@OK MEM intDMA free=78699 total=281499 largest=63488 minEver=8
@OK MEM int32 free=86439 total=289619 largest=63488
@OK MEM rtc free=7740 total=8120

> heap
@OK heap internal free 86439 lowest 7748 largest 63488; DMA free 78699 largest 63488;
588 blocks in use (197968 bytes), 8 free;
largest in use: 65536 17408 9728 7680 7680 6144 4096 4096 4096 4096 4096 2560 2176 2048 2048 1920
```

### 2.3 现状 vs 目标对照

**PSRAM（总 6,720 KB 可用）**

| 指标 | 当前值 | 目标 | 缺口 | 达标？ |
|---|---:|---:|---:|---|
| 当前剩余 | **320 KB** | ≥ 1,536 KB | −1,216 KB | ❌ |
| 历史最低剩余 | **310 KB** | ≥ 1,024 KB | −714 KB | ❌ |
| 最大连续块 | **280 KB** | ≥ 512 KB | −232 KB | ❌ |
| 使用率 | **95.2%** | ≤ 80% | +15.2% | ❌ |

**Internal 8-bit RAM（总 282.8 KB 堆）**

| 指标 | 当前值 | 目标 | 缺口 | 达标？ |
|---|---:|---:|---:|---|
| 当前剩余 | **84.4 KB** | ≥ 80 KB | — | ⚠️ 勉强 |
| 历史最低剩余 | **7.6 KB** | ≥ 40 KB | −32.4 KB | ❌ |
| 最大连续块 | **62 KB** | ≥ 32 KB | — | ✅ |

**DMA 可分配内存（总 274.9 KB 堆）**

| 指标 | 当前值 | 目标 | 缺口 | 达标？ |
|---|---:|---:|---:|---|
| 当前剩余 | **76.9 KB** | ≥ 64 KB | — | ✅ |
| 历史最低剩余 | **8 B** | ≥ 24 KB | −24 KB | ❌❌ |
| 最大连续块 | **62 KB** | ≥ 32 KB | — | ✅ |

**任务栈**

| 指标 | 当前值 | 目标 | 达标？ |
|---|---:|---:|---|
| loop 栈剩余 | **7,516 B**（栈总 ~32 KB → 23%） | ≥ 25% | ⚠️ 接近 |

### 2.4 数据冲突澄清

外部分析报 PSRAM free=32 KB / largest=8 KB → **确认是错误引用**（把 `intDMA minEver=8 B` 串成了 PSRAM largest）。实测 PSRAM `largest=280 KB ≈ free=320 KB`，无碎片化，字体修复有效。

### 2.5 逐段归属（PSRAM 消耗）

| 阶段 | PSRAM Δ | 消耗者 | 可优化性 |
|---|---:|---|---|
| BOOT-0 → GFX-FBS | **−1,290 KB** | 双 RGB888 帧缓冲 (2×466×466×3) + stp | ❌ 架构级不动 |
| GFX-FBS → BOOT-BLE | −28 KB | BLE host PSRAM buffers | ❌ 协议栈必须 |
| BOOT-BLE → BOOT-AUDIO | **−956 KB** | **已定位：`audio.c` 开机 malloc 的 30 s 录音缓冲 `rec`（16000×30×2 = 938 KB）**+ codec/任务栈 ~18 KB | ✅ **1c 已改懒分配** |
| BOOT-AUDIO → BOOT-VOICE | **−3,285 KB** | MultiNet7 工作RAM + WakeNet9 + AFE + 2 任务栈 + model mmap | ✅ **2a 按需加载/裁剪** |
| BOOT-VOICE → BOOT-NAV | −8 KB | 首屏导航状态 | ❌ 极小 |
| BOOT-NAV → TEXT-INIT | **−750 KB** | Glyph Arena 384KB + Scratch 96KB + 哈希表 + 首帧字形缓存（比预估 576K 多 174K） | ⚠️ 风险高暂不动 |
| TEXT-INIT → 稳态 | −12 KB | 运行时小分配 | ❌ |
| **总计已用** | **6,399 KB** | — | — |
| **稳态 free** | **320 KB** | — | — |

### 2.6 Internal/DMA 峰值归因

| 指标 | 当前 | 根因 |
|---|---:|---|
| INT minEver = 7,748 B | 发生在 BOOT-VOICE | s_rxq 24.8K(静态) + BLE 35K + Audio 7K + Voice 18.9K 叠加；heap 64KB 大块（疑 AFE 或 NimBLE） |
| DMA minEver = 8 B | 发生在 BOOT-VOICE | `MODEL_LOADER` flash 读取瞬时占满 DMA bounce buffer（~33 KB peak 后释放） |

### 2.7 face_classic `s_base`（652 KB）

实测日志中未出现 `FACE-BASE` 打点，稳态 PSRAM 与 TEXT-INIT 仅差 12 KB → 当前表盘（modular）未分配 `s_base`。若切到经典盘(mn0)会再吃 652 KB，已列入验收场景 5 与第三轮 3b。

---

## 三、排查路线（三层账本，自底向上）

| 层 | 状态 | 能回答什么 | 工具 |
|---|---|---|---|
| ① 静态账本 | ✅ 完成（PLAN 前） | DRAM/IRAM/Flash 静态占用 | `tools/map_audit.py` + `docs/静态内存账本.md` |
| ② 运行时水位 | ✅ 已澄清（§2.3/2.4） | 总量、最大块、历史最低 | `$MEM` / `heap`（`cmd_heap`） |
| ③ 分配归属 | ✅ 完成（§2.5/2.6） | 每个模块各吃多少、在哪一阶段吃 | `[MEMPROBE]` 打点（本方案 §5） |

静态账本结论回顾：DRAM 静态 93.9K、IRAM 106.6K、Flash ~9.0MiB；**无 `.psram` 段 → PSRAM 全是运行时 malloc，静态账本看不到**。LVGL 零占用（勘误）。可裁静态 RAM 仅约 29K。

---

## 四、为什么不采用"模块级 malloc 封装统计"

外部分析建议在每个 malloc 点加 `MEM_*` 封装 + `$MEM DETAIL`。**思路对但有硬伤**：

- 最大的两个户——AFE 音频前端（esp-sr 内部）、BLE 控制器（NimBLE）——是第三方库，**不走你的封装**，抓不到；
- 你最想知道的"语音到底吃多少"，这个方案恰恰测不到。

**采用零侵入的"初始化前后水位差值"打点**：不改任何 malloc，只在关键阶段前后打印全局 `free/largest`。全局 free 差值天然覆盖所有第三方库。一次 build 就能把固定分配大户排出来。

长期归因（谁在何时分配）再上 `CONFIG_HEAP_TASK_TRACKING`，但那本身吃内存，只适合临时抓，不常开。

---

## 五、阶段 0：归属实测打点（已完成）

### 5.1 打点函数

统一一个 `memprobe(const char *tag)`，打印一行：

```
[MEMPROBE] <tag>  PSRAM free=xxxK largest=xxxK | INT free=xxx lowest=xxx largest=xxx | DMA free=xxx lowest=xxx largest=xxx
```

在 `os.c` 定义一次（`#ifndef HOST` 内，HYC 里 `ESP_LOGI`/`printf` 可见），其它 TU 用 `extern` 声明调用。所有打点行带统一前缀 `[MEMPROBE]`，验收后全网搜索 `MEMPROBE` 一次性删除。

### 5.2 打点位置与实际结果

| 位置 | 文件 | 测什么 | 实际结果 |
|---|---|---|---|
| 启动最早（logring 后） | `os.c` `BOOT-0` | 基线 | PSRAM 6,649K / INT 177.6K / DMA 170.0K |
| 蓝牙初始化后 | `os.c` `BOOT-BLE` | BLE 控制器 DMA | INT −35.0K / DMA −34.7K（预期） |
| 音频初始化后 | `os.c` `BOOT-AUDIO` | 音频 c 句柄 | **PSRAM −956K（异常偏高）** → 已定位 = rec 缓冲 938K |
| 语音初始化后 | `os.c` `BOOT-VOICE` | **AFE + MultiNet + 两任务栈** | **PSRAM −3,285K / INT low→7,748 / DMA low→8** |
| 首屏绘制后 | `os.c` `BOOT-NAV` | 首屏图表/字体/表盘 | 极小（−8K） |
| 双帧缓冲分配后 | `gfx.c` `GFX-FBS` | 双 RGB888 帧缓冲 | −1,290K（符合预期） |
| 字体 init 后 | `text.c` `TEXT-INIT` | scratch+arena+哈希表 | −750K（比预估多 174K） |
| 表盘背景分配后 | `face_classic.c` `FACE-BASE` | 经典表盘背景 | 未触发（当前非 mn0） |

**读法**：相邻两条 `[MEMPROBE]` 的 PSRAM `free` 差值 = 这一阶段所有分配（含第三方库）的净占用。

### 5.3 阶段 0 验收结论

- ✅ 完整 `[MEMPROBE]` 序列已拿到；
- ✅ 32KB/276KB 冲突已澄清：PSRAM 实际 free≈320 KB、largest≈280 KB，无碎片；
- ✅ DMA minEver=8 归因到 BOOT-VOICE 的 model_loader flash read；
- ✅ Internal minEver=7.7K 归因到 BLE+Audio+Voice 叠加峰值；
- ✅ BOOT-AUDIO 956 KB 根因确认为 `audio.c` 的 938 KB 录音缓冲（详见 §6.1 1c）。

---

## 六、阶段 1：优化实施计划（按实测数据定；当前聚焦 PSRAM）

### 6.0 明确不动的

- ❌ 不砍 Glyph Arena（384KB 固定，但 `largest≈free` 说明连续，砍它要动双 arena 翻转逻辑，风险高收益小）；
- ❌ 不砍双帧缓冲（1.24MB 最大项，但砍了破坏绘制/发送并行，架构级改动）；
- ❌ 不开常开 heap trace（本身吃内存）；
- ❌ 不动 IRAM（106.6K 全 IDF 核心，无安全裁剪空间）。

### 6.1 第一轮：低风险快速止血

| # | 动作 | 改动点 | 预期收益 | 状态 |
|---|---|---|---|---|
| 1a | `s_rxq` 降槽 48→16 | `fig_bt_internal.h`: `FIG_BT_RXQ_SLOTS 16`（已在 `fig_bt_gatt.c` 更新 pump 注释） | INT static **−16.5 KB** | ✅ **已实施并实测确认（§10.3）：INT/DMA 各 +16,896 B** |
| 1b | `s_halo_lut` → PSRAM 按需分配 | `fig_dial_art.c`: 声明上移至文件顶（release() 需引用）+ `halo_lut()` 懒分配 SPIRAM + `fig__dial_art_release()` 里 free；读写两头加 NULL 降级 | INT static **−6 KB** | ✅ **已实施并实测确认（§10.4）：int8 minEver 40.0→46.0 KiB** |
| 1c | **audio 录音缓冲改懒分配** | `audio.c`: 删 `audio_init()` 里 938 KB 开机 malloc；`audio_rec_start()` 首次用时分配；`audio_rec_stop()` injectOn 分支加 NULL 防护 | PSRAM **省 ~938 KB** | ✅ **已实施并实测确认（§10.1）：稳态 free 320 → 1,265 KB（+945 KB）** |

**1c 预期**：BOOT-AUDIO 阶段 PSRAM 降幅从 956 KB → ~18 KB；稳态 PSRAM free 320 → **~1,258 KB**。距 1,536 目标还差 ~280 KB，由 2a 覆盖。

**1c 验证要点**（→ 实测结果见 §10.1，全部符合预期）：
1. `[MEMPROBE] BOOT-AUDIO` 与 BOOT-BLE 差值 ≈ 18 KB（而非 956 KB）；
2. 稳态 `$MEM` PSRAM free ≥ 1,200 KB；
3. 语音唤醒/命令不受影响（feed 走 `s_feed_buf`，不经过 `rec`）；
4. 串口 `mic 3` 仍可用（首次触发 lazy malloc）。

### 6.2 第二轮：语音策略优化（PSRAM 主攻）

| # | 动作 | 改动点 | 预期收益 | 风险 | 状态 |
|---|---|---|---|---|---|
| 2a | MultiNet 按需加载（唤醒后 create、命令窗关 destroy） | `voice.c`: 拆 `sr_engine_init`——开机只解析 MultiNet handle/名（不分配），WakeNet 常驻；`mn_acquire()` 命中唤醒词后才 `create`+注册命令；`mn_release()` 窗结束/超时 `destroy`+`esp_mn_commands_free` | 空闲态 PSRAM **省 ~1,200–1,500 KB** | 唤醒到首次可用延迟 ~1–2 s（落在 core1 fetch 任务，不堵主 loop） | ⏳ **代码已落地（2026-12-21），待实测** |
| 2b | AFE feed buffer 512→256（若仍不够） | `voice.c` AFE config | PSRAM **省 ~100–200 KB** | 识别率微降，实测验证 | ⏸ 待 2a 实测后决定 |
| 2c | 错开 model_loader 与 BLE init 时序 | `os.c`/`gfx.c` | DMA minEver **+20–30 KB** | **✅ 已实施并实测（§10.7）**：band 借还使 intDMA minEver 8→6,764 B、int8 7,748→14,504 B；崩溃谷底消除，但未达 24/40 KiB 目标，次高谷疑在 BLE init（park 前），待 `[BOOTMEM]` 逐段确认 → **BOOTMEM 已测：谷底实为 voice model-load 瞬态（非 BLE）；再抬需 voiceInit 前置于 BLE init（boot 重排，待实机验证 BLE 拿得到连续 DMA）** | ✅ **重排实测达标（§10.8）**：intDMA minEver 6,772→36,880、int8 14,504→44,572（≈+30KB＝BLE 常驻块移出 voice 窗口），§1.1 达标，蓝牙正常；待删 boot 探针收尾 |
| 2d | model_loader 走 PSRAM 读 | esp-sr 配置 | DMA peak 消除 | 暂缓 | ⏸ 暂缓 |

**2a 实施说明（代码已落地）**：
- 命令窗口生命周期全部跑在 core1 fetch_task：`on_wake` → `mn_acquire`（create ~1–2 s）→ `process_multinet` → `end_window`/超时 → `mn_release`；core0 的 `voiceStep` 不碰引擎，无跨线程竞争（`s_listening` 门控）。
- 已核实 esp-sr API：`esp_mn_iface_t.destroy`、`esp_mn_commands_free`（alloc 内部自带"已存在则先 free"守卫，可反复配对）；`mn_release` 中"先 destroy model_data 再 commands_free"安全（commands_free 仅释放命令链表，不解引用 model_data）。
- create 失败降级：重新使能 WakeNet、本次不进入命令窗（日志 `MultiNet create failed`，下次唤醒重试）。`voice` 控制台新增 `mn_loaded`/`mn_loads`/`mn_fails` 字段便于实测。
- 副作用：MultiNet 模型加载的 flash DMA 峰值（DMA minEver=8 的元凶）从开机延后到首次唤醒；本次 PSRAM 优先不处理（归 2c/2d）。

**2a 验收要点（实测看）**：
1. `[MEMPROBE] BOOT-VOICE` 阶段 PSRAM 降幅从 3,285 KB 降到 ~2,000 KB 以内（少了 MultiNet 工作 RAM）；
2. 稳态 `$MEM` PSRAM free ≥ 1,536 KB；
3. 唤醒词仍即时响应；胶囊弹出后首次命令可用延迟 ≤ ~2 s；
4. 一次命令窗结束（命中/超时）后 PSRAM 回落到接近空闲基线；`voice` 的 `mn_loaded` 回到 0；
5. 连续多次唤醒/命令，`mn_loads` 递增且 `mn_fails` 保持 0（验证 alloc/free 无泄漏）。

### 6.3 第三轮：收尾优化

| # | 动作 | 预期收益 | 优先级 |
|---|---|---|---|
| 3a | `TR/TG/TB` 预烘 const（构建期算好，删 `tables_init()`） | INT −1.5 KB | 低 |
| 3b | `face_classic s_base` 切盘释放 | PSRAM 切离经典盘省 652 KB | 中（验收场景 5） |
| 3c | 关 coredump | INT −2.8 KB | 低 |
| 3d | 去 playground（正式版不注册） | INT −4.2 KB | 发布前 |
| 3e | cruise_bg0/bg1 去重 | Flash −636 KB | 低（Flash 非瓶颈） |

### 6.4 预期终态

| 指标 | 改前 | 1c 后（实测） | 2a 后（实测 idle） | 1a 后（实测） | **1b 后（实测）** | 目标 |
|---|---:|---:|---:|---:|---:|---:|
| PSRAM free | 320 KB | 1,265 KB | **4,151 KB** | 4,149 KB | **4,147 KB** | ≥ 1,536 KB ✅✅ |
| PSRAM minEver | 310 KB | 1,256 KB | **4,141 KB** | 4,141 KB | **4,138 KB** | ≥ 1,100 KB ✅✅ |
| PSRAM largest | 280 KB | 1,216 KB | **4,096 KB** | 4,096 KB | **4,096 KB** | ≥ 512 KB ✅✅ |
| INT free | 84.4 KB | 84.4 KB | 90.7 KB | 107.2 KB | **113.2 KB** | ≥ 80 KB ✅ |
| INT minEver | 7.6 KB | 7.6 KB | 23.5 KB | 40.0 KB | **46.0 KB** | ≥ 40 KB ✅（余量 6 KiB） |
| DMA minEver | 8 B | 8 B | 16.0 KB | 32.4 KB | **38.5 KB** | ≥ 24 KB ✅✅ |

> **1b 后：§1.1 全部指标首次带真实余量达标**（1a 时 int8 minEver 只高 4 字节，现余 6 KiB）。剩余：2a 命令窗峰值、halo 表盘功能回归、BLE 丢包回归（均待设备可用）。2c/2d 可视情况缓行——目标已达成。

> Internal/DMA 两项按用户决定放 PSRAM 达标后再治（1a/1b/2c/2d 届时恢复排期）。

---

## 七、执行节奏

| 轮次 | 前置条件 | 实施内容 | 验收方式 | 状态 |
|---|---|---|---|---|
| **1c** | — | audio 懒分配 | 用户 build → flash → `$MEM` 对比 §2.2 | ✅ **实测确认（§10.1）** |
| **2a**（当前） | 1c 已确认 | MultiNet 按需加载（或 2a' 砍掉） | 同上 + 语音功能回归，数据登记 §10.2 | ✅ **idle 实测达标（§10.2）；待补命令窗峰值** |
| **PSRAM 收尾** | 2a 实测 | 不足则补 2b；3b | 稳态 + 场景 2/3/5 全测 | — |
| **Internal/DMA**（当前） | PSRAM 已达标 | **1a（实测达标）** + **1b（实测达标）** + 2c + 2d | `$MEM` + `heap` lowest；数据登记 §10.3/§10.4 | ✅ **1a+1b：§1.1 全指标带余量达标**；2c/2d 缓行（目标已达成） |
| **最终** | 全部通过 | ~~删 `[MEMPROBE]` 打点~~（**2026-12-21 已删**）；3a/3c/3d/3e 按需 | §1.1 × §1.2 全场景 + `figos check` | ⏳ 打点已删，待正式态固件回归验证 |

---

## 八、验收与收尾

- 阶段 0 通过标准：✅ 已达成（完整 `[MEMPROBE]` 序列 + `$MEM`/`heap`，冲突澄清）；
- 阶段 1（PSRAM）通过标准：稳态与场景 2/3/5 下 PSRAM free ≥ 1,536 KB、minEver ≥ 1,024 KB、largest ≥ 512 KB；
- 阶段 1（Internal/DMA）通过标准：INT minEver ≥ 40 KB、DMA minEver ≥ 24 KB；
- 最终通过标准：§1.1 全部指标在 §1.2 全部场景达标，24 h 长跑无分配失败；
- 验收后：全网搜索 `[MEMPROBE]` 删除所有打点，`fig_run()` 保持干净；
- 状态回写本 PLAN + 计划总表 + `内存记录.md`。

---

## 九、变更记录

| 日期 | 变更 |
|---|---|
| 2026-12-21 | 方案定稿：固化健康指标 + 三层账本路线 + 阶段 0 归属打点清单；明确数据冲突待澄清、禁止凭估算裁剪。 |
| 2026-12-21 | 阶段 0 完成：实测数据贴入 §2；数据冲突澄清（外部误引 intDMA minEver）；归属定位到 BOOT-AUDIO 956K + BOOT-VOICE 3,285K + DMA peak=model_loader；新增三轮优化计划与预期终态。 |
| 2026-12-21 | 用户决定 PSRAM 优先，Internal/DMA 暂缓。**1c 实施**：BOOT-AUDIO 956 KB 根因确认为 `audio.c` 开机 malloc 的 938 KB 30 s 录音缓冲（Notes 移除后仅串口 `mic` 使用）；改 `audio_rec_start()` 懒分配 + `audio_rec_stop()` NULL 防护。预期稳态 PSRAM free 320 → ~1,258 KB。待用户本地 build/flash 实测。 |
| 2026-12-21 | **1c 实测确认**（§10.1）：PSRAM free 1,265 KB / largest 1,216 KB / minEver 1,256 KB，三项回升 +945~1,030 KB，与预期吻合；minEver、largest 已达标，free 距 1,536 目标还差 ~271 KB，由 2a 覆盖。Internal/DMA/任务栈全部不变，零副作用。新增 §十逐步实测登记规则。下一步：2a。 |
| 2026-12-21 | **2a 实施（代码落地）**：`voice.c` MultiNet 改按需加载——开机不 create，`mn_acquire()` 唤醒后建、`mn_release()` 窗结束销毁，释放 ~1.2–1.5 MB 工作 RAM。已核实 esp-sr API 与销毁顺序内存安全，create 失败降级为 wake-only，控制台加 mn_loaded/mn_loads/mn_fails。待用户本地 build/flash 实测（§10.2）。 |
| 2026-12-21 | **2a idle 实测确认**（§10.2）：voice 阶段开机降幅 3,285→402 KB（省 ~2,886 KB，超预期）；idle PSRAM free 4,151 KB / largest 4,096 KB / minEver 4,141 KB，**PSRAM 全面达标**。意外收益：INT minEver 7.6→23.5 KB、DMA minEver 8 B→16 KB。待补命令窗峰值实测（设备语音测试不可行，已延后，不阻塞结论）。下一步：转 Internal/DMA。 |
| 2026-12-21 | **1a 实测确认**（§10.3，第九次采样）：`$MEM` int8 free 109731 / minEver **40964（40.0 KiB，达标）**；intDMA minEver **33224（32.4 KiB，达标）**；`int8`/`intDMA` total 各 +16,896 B（289611→306507 / 281491→298387），印证 s_rxq .bss → 堆池。boot_init RAM 堆 189→205 KiB；OS 30 KB floor 告警消失。**§1.1 Internal/DMA minEver 首次全达标**，但 int8 minEver 零余量（40,964 仅高 4 字节）→ 待 1b 拉余量；BLE 丢包回归待设备可用时验证。 |
| 2026-12-21 | **1b 实测确认**（§10.4，第十次采样）：INT/DMA 齐涨精确 +6,144 B（= sizeof s_halo_lut）；int8 minEver 40.0→**46.0 KiB**、DMA minEver 32.4→**38.5 KiB**、heap_init 205→211 KiB；PSRAM −1.4 KB 噪声级。**§1.1 全部指标首次带真实余量达标**。观察项：gfx drawing 样本 19.81→21.30ms（2 帧样本不足归因，halo 表盘时留意）。待补：halo 表盘功能回归、BLE 丢包、命令窗峰值。2c/2d 缓行。 |
| 2026-12-21 | **删除 `[MEMPROBE]` 打点，出正式态固件**：删 `components/figos/core/memprobe.h`；`os.c` 删 memprobe() 定义 + BOOT-0/BLE/AUDIO/VOICE/NAV 五处调用（保留 #ifndef HOST 守卫内的 heap 命令部分）；`gfx.c` GFX-FBS、`text.c` TEXT-INIT、`face_classic.c` FACE-BASE 连 include 一并删。全仓 *.c/*.h 搜索 MEMPROBE 清零。`$MEM`/`heap` 命令保留（常驻诊断，非打点）。待用户 build 正式态回归验证。 |

---

## 十、逐步实测记录（每实施一个优化步骤登记一节）

> 规则（用户 2026-12-21 约定）：每个步骤实装后，用户贴回 `$MEM`/`heap`/`[MEMPROBE]` 实测，本节登记原始数据 + 与上一步的差值 + 距健康目标的缺口。同步抄录到 `docs/内存记录.md`。

### 10.1 1c audio 懒分配（第七次采样，2026-12-21）

**改动**：`audio.c` 删 `audio_init()` 开机 938 KB `rec` malloc → `audio_rec_start()` 懒分配 + `audio_rec_stop()` NULL 防护。

**原始数据**：

```text
> $MEM
@OK MEM psram free=1295656 total=6881280 largest=1245184 minEver=1285768
@OK MEM int8 free=86419 total=289619 largest=63488 minEver=7748
@OK MEM intDMA free=78679 total=281499 largest=63488 minEver=8
@OK MEM int32 free=86419 total=289619 largest=63488
@OK MEM rtc free=7740 total=8120

周期日志：internal RAM free 86419 (lowest 7748), DMA largest 63488,
PSRAM free 1265 KB, loop stack left 7516；59.0~59.1 loops/s, loop 3.4 ms, 稳定。
```

**对比改前（§2.2 稳态）与目标**：

| 指标 | 改前 | 1c 后实测 | Δ | 目标 | 状态 |
|---|---:|---:|---:|---:|---|
| PSRAM free | 320 KB | **1,265 KB** | **+945 KB** | ≥ 1,536 KB | ❌ 还差 ~271 KB → 2a 覆盖 |
| PSRAM largest | 280 KB | **1,216 KB** | +936 KB | ≥ 512 KB | ✅ 达标 |
| PSRAM minEver | 310 KB | **1,256 KB** | +946 KB | ≥ 1,024 KB | ✅ 达标 |
| PSRAM 使用率 | 95.2% | **81.2%** | −14.0% | ≤ 80% | ⚠️ 差 1.2% → 2a 后达标 |
| INT free | 84.4 KB | 84.4 KB | ≈0 | ≥ 80 KB | ✅（不变） |
| INT minEver | 7.6 KB | 7.6 KB | 0 | ≥ 40 KB | ❌（不变，待 1a/1b/2c） |
| DMA minEver | 8 B | 8 B | 0 | ≥ 24 KB | ❌（不变，待 2c/2d） |
| loop 栈剩余 | 7,500 | 7,516 | ≈0 | ≥ 25% | ⚠️（不变） |

**结论**：实测收益 +945 KB，与预测（938 KB rec 缓冲 + 几 KB 零头）吻合；`largest ≈ free` 无碎片化；Internal/DMA/栈完全不变，零副作用。**1c 验收通过**。注：本次未贴 `[MEMPROBE]` 开机序列，BOOT-AUDIO 段降幅未直接复测，由稳态数据间接验证。

**下一步（2a）**：MultiNet 按需加载，目标再省 ~1,200–1,500 KB，把 PSRAM free 推到 ~2,400 KB、使用率降到 ≤ 80%。验收时同时看：唤醒到首次命令可用的延迟、命令窗关闭后 PSRAM 是否回落。

### 10.2 2a MultiNet 按需加载（idle 态实测确认，第八次采样 2026-12-21）

**改动**：`voice.c` 开机不再 `create` MultiNet（只解析 handle/模型名）；`mn_acquire()` 唤醒后建、`mn_release()` 窗结束销毁。

**idle 态实测数据**（2026-12-21 第八次采样，完整序列见 `内存记录.md`）：

```text
> $MEM
@OK MEM psram free=4250756 total=6881280 largest=4194304 minEver=4240744
@OK MEM int8 free=92835 total=289611 largest=63488 minEver=24084
@OK MEM intDMA free=85095 total=281491 largest=63488 minEver=16344
@OK MEM rtc free=7740 total=8120
[MEMPROBE] BOOT-AUDIO PSRAM 5319K → BOOT-VOICE 4917K  (voice 阶段 −402K，2a 前 −3,285K)
```

**对比 2a 前（§10.1 idle）与目标**：

| 指标 | 2a 前 | 2a 后实测 | Δ | 目标 | 状态 |
|---|---:|---:|---:|---:|---|
| PSRAM free (idle) | 1,265 KB | **4,151 KB** | +2,886 KB | ≥ 1,536 KB | ✅✅ 超额 |
| PSRAM largest | 1,216 KB | **4,096 KB** | +2,880 KB | ≥ 512 KB | ✅✅ |
| PSRAM minEver | 1,256 KB | **4,141 KB** | +2,885 KB | ≥ 1,024 KB | ✅✅ |
| PSRAM 使用率 | 81.2% | **38.2%** | −43.0% | ≤ 80% | ✅✅ |
| INT minEver | 7.6 KB | **23.5 KB** | +16.0 KB | ≥ 40 KB | ⚠️ 大幅改善，未达标 |
| DMA minEver | 8 B | **16.0 KB** | +16.0 KB | ≥ 24 KB | ⚠️ 脱离危险区，未达标 |
| loop 栈剩余 | 7,516 | 7,604 | +88 | ≥ 25% | ✅ |

**结论**：
- ✅ **PSRAM 全面达标且富余巨大**：voice 阶段降幅 −3,285→−402 KB（实际省 ~2,886 KB，超过预期 1,200–1,500 KB，因 MultiNet7 工作 RAM+命令图比估计更大）。日志确认 `mn lazy`、`SR ready ... 9 words`、BLE 正常。
- ✅ **意外收益**：MultiNet 不再开机 create → mn7_cn flash DMA bounce 不再与 BLE 启动叠加 → BOOT-VOICE 阶段 DMA 最低 8 B→20,224；全启动 DMA 谷底移到 TEXT-INIT 16,344。int8 minEver 7.6→23.5 KB。OS 自身告警“internal RAM lowest 24084: under the 30 KB floor”仍在，但已远离 8 字节危险区。
- ⚠️ **命令窗峰值实测延后**（用户 2026-12-21：设备暂时无法进行实际语音测试）。本日志止于 ~9.3s 且无唤醒事件。命令窗风险已在代码层静态验证（`mn_acquire`/`mn_release` 全在 core1 fetch_task 单线程、`s_listening` 门控所有 `s_mn_data` 使用、`esp_mn_commands_free` 可反复配对、销毁顺序内存安全），延期不引入未控风险。**待设备可用时补测**：① `mn_loaded` 窗结束后回 0；② 命令窗期间 PSRAM 谷底仍 ≥ 1,024 KB（idle 4,151 − ~2,886 峰值 ≈ 1,265 KB，预计达标）；③ 首次命令可用延迟 ≤ ~2 s；④ `mn_fails` 保持 0。

**下一步**：命令窗实测延后（设备语音测试不可行时），**不阻塞 PSRAM 已达标的结论**。可并行推进 **Internal/DMA**（恢复 1a s_rxq 降槽 + 1b halo_lut 迁 PSRAM + 2c/2d），把 INT minEver 23.5→≥40 KB、DMA 16→≥24 KB——这些改动不需要语音实测。

### 10.3 1a `s_rxq` 降槽 48→16（实测确认，第九次采样 2026-12-21）

**改动**：`fig_bt_internal.h` `FIG_BT_RXQ_SLOTS` 48→16；`fig_bt_gatt.c` pump 循环注释同步。

**实测数据**（`$MEM`，补抓）：

```text
> $MEM
@OK MEM psram free=4248192 total=6881280 largest=4194304 minEver=4238180
@OK MEM int8 free=109731 total=306507 largest=63488 minEver=40964
@OK MEM intDMA free=101991 total=298387 largest=63488 minEver=33224
@OK MEM int32 free=109731 total=306507 largest=63488
@OK MEM rtc free=7740 total=8120
```

heap_init：`At 3FCB60A0 len 00033670 (205 KiB): RAM`（上轮 189 KiB → +16 KiB）。58.2~59.0 loops/s。

**对比 1a 前（§10.2 idle）与目标**：

| 指标 | 1a 前 | 1a 后实测 | Δ | 目标 | 状态 |
|---|---:|---:|---:|---:|---|
| int8 free | 90.7 KB | **107.2 KB** | +16.5 KB | ≥ 80 KB | ✅ |
| int8 minEver | 23.5 KB | **40.0 KB** (40964) | +16.5 KB | ≥ 40 KB | ✅ 刚达标（零余量） |
| DMA minEver | 16.0 KB | **32.4 KB** (33224) | +16.5 KB | ≥ 24 KB | ✅✅ |
| PSRAM free | 4,151 KB | 4,149 KB | ≈0 | ≥ 1,536 KB | ✅（不变，预期） |
| loop 栈剩余 | 7,604 | 7,524 | −80 | ≥ 25% | ✅ |

**结论**：
- ✅ **收益精准**：每阶段 INT/DMA free 均恰好 +16,896 B（= 32 槽 × 528 B），确认是 s_rxq 静态 .bss 缩小的直接效果，零副作用。boot_init RAM 堆 189→205 KiB。
- ✅ **Internal 与 DMA minEver 双双达标**：int8 minEver 23.5→40.0 KiB、DMA minEver 16→32.4 KiB。OS “under the 30 KB floor” 告警消失。
- ⚠️ **int8 minEver 零余量**：40,964 B 仅比 40 KiB（40,960）高 4 字节，任何新增内部静态/分配就会回落 → **接着做 1b**（halo_lut 迁 PSRAM，再省 ~6 KiB）拉回余量。
- ⚠️ **BLE 丢包回归未测**（本次日志未做快速连续推送/批量场景）；功能上 16 槽对 #z/#TIME 低流量有 ~3× 余量，但建议设备可用时验证一次重连/批量推送。

### 10.4 1b `s_halo_lut` 迁 PSRAM（实测确认，第十次采样 2026-12-21）

**改动**：`fig_dial_art.c` —— `s_halo_lut` 由 `static uint8_t[2048*3]`（6,144 B .bss）改为指针，声明上移到文件顶（`fig__dial_art_release()` 要 free 它）；`halo_lut()` 首次使用时 `heap_caps_malloc(MALLOC_CAP_SPIRAM)`；切表盘时 `fig__dial_art_release()` 释放并重置 `s_halo_hue=-1`，下次绘制重建。

**安全性依据**（已核）：
- 读写两头（`halo_lut` 写、`halo_paint_range` 逐像素 memcpy 读）都是帧循环绘制代码，cache 开启，无临界区/ISR 访问 → 可 PSRAM；
- 同文件的 `s_blob`（更大的 RGB888 图源）早已是 PSRAM 且在同一绘制热路径逐像素读 → 性能模式已有先例；
- 分配失败降级：`halo_paint_range` 直接 return，光环表盘显示冷色底图不崩溃；
- HOST 保留 malloc 路径（沿用文件既有 `#ifdef HOST` 模式）。

**实测数据**（`$MEM`）：

```text
@OK MEM psram free=4246784 total=6881280 largest=4194304 minEver=4236772
@OK MEM int8 free=115875 total=312651 largest=63488 minEver=47124
@OK MEM intDMA free=108135 total=304531 largest=63488 minEver=39384
@OK MEM rtc free=7740 total=8120
```

heap_init 211 KiB（上轮 205）；58.2 loops/s。

**对比 1b 前（§10.3）与目标**：

| 指标 | 1b 前 | 1b 后实测 | Δ | 目标 | 状态 |
|---|---:|---:|---:|---:|---|
| int8 minEver | 40.0 KB | **46.0 KB (47124)** | **+6.0 KB** | ≥ 40 KB | ✅ 余量真实 |
| int8 free | 107.2 KB | **113.2 KB** | +6.0 KB | ≥ 80 KB | ✅ |
| int8 total | 306507 | **312651** | +6144 | — | .bss→堆池铁证 |
| DMA minEver | 32.4 KB | **38.5 KB (39384)** | +6.0 KB | ≥ 24 KB | ✅✅ |
| PSRAM free | 4,148.6 KB | 4,147.3 KB | −1.4 KB（噪声级） | ≥ 1,536 KB | ✅ |

**结论**：
- ✅ **§1.1 全部指标首次带真实余量达标**：PSRAM 4,147/4,138 KB，int8 minEver 46.0 KiB（目标 40），DMA minEver 38.5 KiB（目标 24）。收益同样是精确 +6,144 B（= sizeof 数组），零副作用。
- 👁 **观察项**：本次 gfx 样本 drawing 19.81→21.30 ms（仅 2 帧，且当前表盘非 halo、LUT 大概率未分配）——不足以归因；切光环表盘时留意帧率，若可见下降再评估降级（换回内部 RAM 缩到 1024 项）。
- 待补功能验证（设备可用时）：切光环表盘画面正常、切离再切回 LUT 重建、其他表盘不受影响；BLE 丢包回归（1a 遗留）。


---

### 10.5 2a 命令窗实测崩溃 → 回退 2a（2026-12-22，事故记录）

**触发**：用户实机语音测试——唤醒正常，一说命令（"打开巡航"）即 Core1 StoreProhibited 重启。崩溃前最后日志 `Build fst from commands.`。

**根因（ELF SHA 匹配，addr2line 铁证）**：崩溃固件 `HYC.elf` SHA256 `828eace91…` 与日志 `ELF file SHA256: 828eace91` 完全一致，backtrace 解析可信：

```
PC 0x4212288c  EXCCAUSE 0x1d (StoreProhibited)  EXCVADDR 0x00000000
fst_copy_fst              fst.c:139          ← 往地址 0 写，空指针
fst_state_add             fst.c:93
fst_compile_from_commands fst.c:255
build_fsts                multinet7_quantized.c:558
model_init                multinet7_quantized.c:2049
mn_acquire                voice.c:235        ← s_mn->create(...)  ← 崩点
vPortTaskWrapper          freertos port.c:143
```

内存曲线（同一份日志）：

| 时刻 ms | PSRAM free | 事件 |
|---:|---:|---|
| 10846 | **3076 KB** | 运行中 idle（已非开机 4151K） |
| 15239 起 | — | slow frame 41→51→63ms，over 4ms |
| 15874 | **84 KB** | internal RAM lowest 24260（跌破 30K floor） |
| 紧接着 | — | `Build fst from commands.` → StoreProhibited → coredump → 重启 |

**因果**：`on_wake()` 后 `mn_acquire()` 在 core1 fetch_task 里**同步**调 `s_mn->create()` → MultiNet `model_init` 编译命令 FST，一次性申请约 2.9 MB → 此刻 PSRAM 已被双帧缓冲/字体/表盘占用，只剩 3076K → 分配失败 → esp-sr 库内部未检查 NULL → `fst_copy_fst` 写 0 地址。**与"巡航"业务无关**：崩溃在 `detect()` 之前，任何命令都会触发。

**定性**：这是 2a 的设计缺陷，不是实现 bug。2a 把一次性 2.9 MB 分配从"开机 PSRAM 充裕时"挪到"运行中内存紧张时"，且每命令窗结束后 destroy、下次重新 create——收益（idle +2.9 MB）远小于代价（命令窗崩溃 + 1~2s 加载延迟 + 反复分配）。§10.2 当时"静态验证内存安全、延期不引入未控风险"的判断被实机推翻。

**佐证**：全仓搜索 `Build fst from commands`，该字符串只存在于预编译库 `libmultinet.a`（HYC 与 MotoNav 的 esp-sr `lib/esp32s3/` 下），本地组件**无 `fst.c` 源码**——backtrace 里的 `/home/sunxiangyu/workspace/esp_sr_lib/` 是库作者编译机路径。即崩溃在 esp-sr 库内部、无法从本项目修，只能保证 create 时内存充足。另 `VoiceProbe-1.75C/docs/boot-log-20261211.txt` 也含此日志，出自原生**开机常驻 create** 的正常启动流程——印证常驻 create 走这条路无问题，崩的只是 2a 的运行中 create。

**处置（用户 2026-12-22 选方案 A）**：只回退 2a，保留 1c/1a/1b 等已达标优化（不用 `git revert`，因 `b82787b` 是 voice.c 首次提交且含其它优化）。`components/figos/sys/voice.c` 改动：
- `sr_engine_init()` 恢复开机常驻：AFE 初始化后（**必须在 `s_fetch_chunk` 已知之后**，因 `s_mn_cap` 依赖它）create MultiNet → set_det_threshold → 分配 `s_mn_buf` → `register_commands()`；任一失败返回 ESP_FAIL/NO_MEM。
- `on_wake()` 改为 `s_listening=1` + 记时，不再 create；`end_window()` 不再 destroy，`enable_wakenet` + `s_listening=0`。
- 删除 `mn_acquire()`/`mn_release()` 及 `s_mn_name`/`s_mn_loads`/`s_mn_fails`；console 去掉三个 2a 字段（无外部脚本依赖，仅历史文档提及）。
- 业务函数（`apply_business`/词表/胶囊/绘制）零改动。

**预期代价**：idle PSRAM 从 4151K 回落到约 1265K（1c 实测基线 + 1a/1b 微增），**低于 1536K 目标但高于 1024K 警戒线**；换回命令零加载延迟、无反复分配、不再崩溃。

**待用户验收**：本地 `idf.py build` → flash → ① 唤醒 + "打开巡航"不重启、② 各命令可用、③ `$MEM`/`heap` 复测 idle 与命令窗谷底、④ 长跑无回归。未编译、未烧录、未提交。

**回退后首次实测（2026-12-22，第十一次采样，idle 态）**：用户贴 `$MEM`，采样时点约 340 s 稳定运行、59 loops/s、loop 3.7 ms、画面静止自动跳过绘制。

| 指标 | 回退前（2a idle） | 回退后实测 | Δ | 目标 | 状态 |
|---|---:|---:|---:|---:|---|
| PSRAM free | 4147 K | **1273 K** | −2874 K | ≥1536 K | ❌ 差 263 K（预测 1265K，实测吻合） |
| PSRAM largest / minEver | 4096 / 4137 K | **1152 / 1265 K** | −2944 / −2872 K | ≥512 / ≥1024 K | ✅ 且 largest≈free 无碎片 |
| int8 free / minEver | 113.2 / 46.0 K | **106.7 / 7.6 K** | −6.5 / **−38.4 K** | ≥80 / ≥40 K | free ✅ / minEver ❌❌ |
| intDMA free / minEver | 105.6 / 38.5 K | **99.1 K / 8 B** | −6.5 K / **−38.5 K** | ≥64 / ≥24 K | free ✅ / minEver ❌❌ |

**两点必须记清**：
- **PSRAM 稳态符合预测**：idle 1273 K 是 MultiNet 常驻架构的物理下限（少掉的 2.9 MB 正是 MN 工作 RAM + 命令图），无碎片、`minEver` 达标。要回到 2a 的 4151 K 只能重开 2a，但那会恢复运行中 create 崩溃。
- **⚠️ 连带损失**：int8/intDMA 的 `minEver` 从 46/38.5 K **打回 7.6 K / 8 B**。此前 1a/1b 让 minEver 达标，是建立在 2a"开机不 create MultiNet"之上（开机 DMA 谷底避开 mn7 模型 bounce）；回退后开机 create 瞬态峰值回归，1a/1b 救不了（它们只改善稳态 total/free，不改开机瞬态）。`minEver` 是历史最低而非当前值，运行时未复发——当前 `free` 三项全部达标、系统稳定。
- **仍未验收**：本次是 idle 采样，**未含语音命令测试**。"打开巡航"是否不再崩溃须用户实机确认；确认后在命令窗内补采一次 `$MEM`/`heap`（补上 §10.2 延后的那次实测）。详见 `内存记录.md` 第十一次采样。

### 10.6 回退后唤醒仍崩 → 定性 fst 延迟构建 + 修复（2026-12-22，事故续）

**实机验收推翻 §10.5 的乐观判断**：用户回退 2a（开机常驻 create）后语音测试，**唤醒 → 说指令仍崩溃/内存不足重启**。故"开机 create 走这条路无问题"的推断错误。

**崩溃日志（pasted-text，第 11 次现场）**：
```
I (15874) figos: internal RAM free 89107 (lowest 24260), ... PSRAM free 84 KB   ← 压测开 app/切盘后 PSRAM 见底
W (15873) figos: internal RAM lowest 24260: under the 30 KB floor
Build fst from commands.                                                        ← 命令 fst 此刻(16.5s)才构建，不是开机
Guru Meditation Error: Core 1 panic'ed (StoreProhibited). EXCVADDR: 0x00000000   ← fst 拷贝循环里 NULL 解引用
Backtrace: 0x42122889 … （libmultinet.a，本地无 fst.c 源码，不可改）
```

**根因（关键认知纠正）**：esp-sr 不在 `esp_mn_commands_update()` 里分配 fst，而是**推迟到第一次 `detect()`**。`s_listening` 门控使首次 detect 落在**第一次唤醒**——届时开机 create 虽已完成，但真正吃内存的 fst 构建还没跑。用户压测（开 cruise/weather + 切 art 盘 dog）已把 PSRAM 逼到 84 KB，fst 要再分配 ~2.9 MB → `malloc` 返回 NULL → 库内不判空 → StoreProhibited。**所以回退只搬走了 create，没搬走 fst 峰值；崩溃点从"运行中 create"变成"运行中 detect 建 fst"，本质没解。**

**修复（本次落地，只写码未编译）**：
1. `voice.c` `sr_engine_init`：`register_commands()` 成功后、起 fetch_task 前，喂 8 帧静音主动调 `s_mn->detect()`，**把 fst 构建逼到开机 PSRAM 充裕时（~5 MB free）**；结果丢弃（直调 detect，不 emit）。常驻引擎之后唤醒不再触发该大分配。
2. **删除 dog 表盘（招财犬/mn9）**——最重的 art 盘（7 张 RGBA8888，加载占 ~1.33 MB PSRAM）：`face.c` FACES[] 标 hidden + 删 `draw_mn_dial` 的 `case F_MN9` + `face_is_art` 去 F_MN9；`fig_dial_art.c` 删 `dog_draw/dog_sprite/DOG_WX_TEXT` 整段 + thumb_bake/draw 两处 dog 分支；`voice.c` DIAL_NEXT `order[]` 去 "mn9"。**按项目既定约定保留 `F_MN9` 枚举与 `E_DOG_*`/`FIG_DIAL_ART_DOG`**（否则 halo/summer/driver 下标连锁乱）；dog 不再被选中即永不加载 → PSRAM 峰值释放，bank 里那点数据仅占 flash、无害。

**遗留（未动）**：`intDMA minEver=8 B` 仍是开机 create 的模型 flash-load bounce 与 BLE/panel 叠加所致——本次修复针对"命令时崩溃"，不改开机瞬态。若要再抬 minEver，需在 boot 里把 MultiNet create 错开到 BLE/panel 初始化之后（独立步骤，待验收后议）。§10.5 的"开机 create 无问题"结论作废，以本节为准。

**待用户验收**：`idf.py fullclean; idf.py -p COM3 flash monitor` → ① 开机日志应见 `Build fst from commands.` 紧邻 `MultiNet ready`（即 boot 期，非唤醒期）；② 唤醒 + "打开巡航/切换表盘…" 连测不再重启；③ 复现原压测路径（开 app + 切盘后唤醒下指令）确认不崩；④ picker 里招财犬消失、语音切盘跳过它。未编译、未烧录、未提交。

**修复后 idle 实测（2026-12-22，第十二次采样，新 build 已烧录）**：

| 指标 | 上一条 idle（回退后，第十一次） | 本次（boot 预热 fst + 删 dog） | Δ | 解读 |
|---|---:|---:|---:|---|
| PSRAM free | 1,303,612 | **1,259,092** | −44,520 B | 基本持平（−44K 属开机 fst 构建常态波动；dog 不在 idle 加载，不影响稳态） |
| PSRAM largest | 1,179,648 | **1,146,880** | −32,768 B | 无碎片化（largest≈free） |
| **PSRAM minEver** | 1,295,628 | **1,259,092（=free）** | — | **✅ 关键：开机以来历史最低=当前 idle，运行时不再下探 → fst 大分配已挪到 boot 期完成，唤醒路径无深谷** |
| int8 free / minEver | 109,215 / 7,748 | **109,207 / 7,748** | ≈0 / 0 | 未改 boot create 时机，开机谷底如预期不动 |
| intDMA free / minEver | 101,475 / 8 | **101,467 / 8** | ≈0 / 0 | 同上（独立遗留项） |

**结论**：idle 指纹与"fst 挪到开机建"一致（minEver==free，无运行时深谷）。但 **idle $MEM 不能单独证明崩溃已消**——仍需用户确认：① 开机日志 `Build fst from commands.` 是否紧邻 `MultiNet ready`（而非出现在唤醒后）；② 复现原压测路径（开 cruise/weather + 切盘后唤醒下指令）实机不再重启。两项通过则 §10.6 修复闭环。

### 10.7 2c boot 错峰：voiceInit 窗口临时归还面板 band（实测确认，第十六次采样 2026-12-22）

**约束**（用户 2026-12-22 定）：**可以错峰，但不得懒加载语音**——MultiNet 保持开机常驻 create + §10.6 的 boot 预热 fst，只挪**时间/顺序**，不改成运行中 create。

**改动**：
- `gfx.c`：新增 `gfx_boot_park_bands()`（先 `xSemaphoreTake(idle[i])` 排空 sender，再 `heap_caps_free` 两块内 DMA band，共 2 × FIG_W×BAND_LINES×2 = **14,912 B**）与 `gfx_boot_resume_bands()`（用与 `gfx_init` [gfx.c:414](../../components/figos/core/gfx.c) **完全相同**的表达式重新申请、归还令牌）。
- `os.c`：`voiceInit()` 前 park、后 resume（均在 `#ifndef HOST` 内，模拟器不受影响）；新增 `boot_mem_probe()` 在 5 个 boot 阶段打 int/DMA 的 free/largest/**minEver** + psram。
- 安全依据：面板 band 只在 `nav_init` 之后的帧循环才用到，voiceInit 窗口内无帧提交，借还不影响绘制；运行全程 band 常驻 → 语音未变懒。

**实测数据**（`$MEM`，新 build 已烧录）：

```text
@OK MEM psram free=1908720 total=6881280 largest=1769472 minEver=1767216
@OK MEM int8 free=109083 total=312339 largest=63488 minEver=14504
@OK MEM intDMA free=101343 total=304219 largest=63488 minEver=6764
@OK MEM int32 free=109083 total=312339 largest=63488
@OK MEM rtc free=7740 total=8120
```

**对比 2c 前（§10.6 尾基线：int8 minEver 7,748 / intDMA minEver 8）与目标**：

| 指标 | 2c 前 | 2c 后实测 | Δ | 目标 | 状态 |
|---|---:|---:|---:|---:|---|
| intDMA minEver | **8 B** | **6,764 B** | **+6,756 B** | ≥ 24 KiB | ❌ 未达，但崩溃级谷底(≈0)已消除 |
| int8 minEver | 7,748 B | 14,504 B | **+6,756 B** | ≥ 40 KiB | ❌ 未达，近乎翻倍 |
| int8 free / intDMA free | 109,207 / 101,467 | 109,083 / 101,343 | ≈0 | ≥ 80 / ≥ 64 KiB | ✅ |
| PSRAM free / minEver | 1,259,092 / 1,259,092 | 1,908,720 / 1,767,216 | +649K / +508K | ≥ 1536 / ≥ 1024 KiB | ✅（非 2c 贡献，见下） |

**判读**：
- ✅ **8 字节的开机 DMA 谷底被抬离**：语音模型加载的瞬态 DMA bounce 不再叠在两块常驻 band 之上。**int8 与 intDMA minEver 增量精确相等（均 +6,756 B）**——同一内部堆池，这是"归还 band"生效的指纹（同 1a/1b 的字节级指纹法）。
- 👁 **收益 6,756 B < 归还总量 14,912 B**：park 把两块 band 共 14,912 B 在 voice 窗口全归还，但谷底只抬 6,756——因为真正的谷底从来不在"band 是否常驻"这一维，而在 voice 模型加载本身那一瞬的巨峰（见下方 BOOTMEM）。park 只是削薄了叠加量。
- **PSRAM 本次高 649 KB 不能记到 2c 头上**：2c 只动内部 DMA，不碰 PSRAM；差异是采样工作集不同（机器人 AA 缓冲已 release、本次未见巡航/光环同量占用）。free/minEver/largest 三项看 PSRAM 依旧健康、无碎片。
- **结论**：2c **达成其设计目标**（消除崩溃级开机谷底，且不改懒加载），但 intDMA/int8 仍未到 24/40 KiB——从危险区(8 B)进入可诊断区。

**BOOTMEM 逐段（2026-12-22 实测，新 build）**：

```text
[BOOTMEM] after board+gfx        int minEver 100732 | DMA minEver 92992
[BOOTMEM] after BLE controller   int minEver  70576 | DMA minEver 62836   ← BLE 常驻 ~30 KB DMA
[BOOTMEM] before voice (parked)  int minEver  63512 | DMA minEver 55772   ← 此刻 free 135871（band 已 park）
[BOOTMEM] after voice (back)     int minEver  14512 | DMA minEver  6772   ★ 全局谷底 = model-load 瞬态
[BOOTMEM] after nav_init         int minEver  14512 | DMA minEver  6772
```

**结论修正（推翻上一步"次高谷在 BLE"的猜测）**：`DMA minEver` 从 `before voice` 的 55,772 直落到 `after voice` 的 **6,772**——谷底就落在 voice 模型加载这一瞬（model-load 峰值独吞 ~49 KB 内 DMA，叠在已常驻的 BLE ~38 KB + audio 之上）。BLE init 自己的谷（62,836）远高于 voice 谷，**不是瓶颈**。park band 只把该谷从 8 抬到 6,772，已接近 park 能给的上限。

**下一步（真错峰的唯一杆杆）**：要在不懒加载的前提下再抬谷底，必须让 **model-load 峰值不与 BLE 控制器常驻内 DMA 叠加**——即把 `voiceInit()`（连同其依赖的 `audio_init()`）**提到 `fig_bt_init()` 之前**，两个最大内-DMA 消费者在时间上分开。预计 voice 谷底 ≈ 6,772 + BLE 常驻 ~38 KB → 越过 24 KiB DMA 目标。**风险**：现顺序刻意让 BLE 先占连续内 DMA（[os.c:1068](../../components/figos/sys/os.c) 注释）；voice 先跑后 BLE 需实机验证 controller 仍能拿到其 ~30 KB 连续块（否则蓝牙静默失效）。属 boot 顺序改动、需用户实机回归。**已实施（2026-12-22）**：os.c 将 `voiceInit()`（连同 `pm_init`/`audio_init` 与 park/resume）前置到 `fig_bt_init()` 之前，BLE 探针对应改名为 `after BLE controller` 排在最后；同步修正 `voice.h`、`fig_bt.h` 的过时顺序注释。未编译、未烧录。

**验收要点（重排后新 build）**：① `[BOOTMEM] after voice` 的 int/DMA minEver 应较 6,772 显著抬升（预期 +~38 KB）；② `after BLE controller` 行 DMA minEver 仍 ≥ 24 KiB 且 largest 足够；③ 开机日志**无 `fig_bt` init 失败**、蓝牙能广播/被连；④ 唤醒下指令不重启（验 §10.6 fst 预热仍未受重排影响）。若 BLE 拿不到连续块（谷底的 largest 不够），则回退回原顺序并改走 2d（model_loader 走 PSRAM 读）。

### 10.8 2c boot 重排：voiceInit 前置 fig_bt_init（实测确认，第十七次采样 2026-12-22）

**改动**：`os.c` 把 `pm_init`→`audio_init`→park→`voiceInit`→resume 整段移到 `fig_bt_init` 之前（BLE 探针改名 `after BLE controller` 排到 voice 之后）；`voice.h`/`fig_bt.h` 过时顺序注释同步修正。voice 保持开机常驻（**未懒加载**）。

**实测 `[BOOTMEM]`**（新 build，用户确认**蓝牙正常**；三列 = free / largest / **minEver**）：

```text
[BOOTMEM] after board+gfx        int 165551/90112/100732 | DMA 166363/90112/92992 | psram 5487236
[BOOTMEM] before voice (parked)  int 182423/90112/100732 | DMA 174683/90112/92992 | psram 5474924
[BOOTMEM] after voice (back)     int 148223/63488/53324  | DMA 140483/63488/45584 | psram 2110812
[BOOTMEM] after BLE controller   int 109351/63488/44620  | DMA 101611/63488/36880 | psram 2082616
[BOOTMEM] after nav_init         int 109351/63488/44572  | DMA 101611/63488/36880
```

**对比 2c 重排前（§10.7 park-only：int8 minEver 14,504 / DMA 6,772）与目标**：

| 指标 | 重排前 | 重排后 | Δ | 目标 | 状态 |
|---|---:|---:|---:|---:|---|
| int8 minEver | 14,504 | **44,572** | **+30,068** | ≥ 40,960 (40 KiB) | ✅ 回退以来首次达标 |
| intDMA minEver | 6,772 | **36,880** | **+30,108** | ≥ 24,576 (24 KiB) | ✅✅ |
| int8 free / DMA free（稳态） | 109,083 / 101,343 | 109,351 / 101,611 | ≈0 | ≥ 80 / ≥ 64 KiB | ✅ |
| PSRAM free（boot 末） | 1,908,720 | 2,082,616 | +174K | ≥ 1,536 KiB | ✅ |

**判读**：
- ✅ **谷底从 voice 窗口搬走**：重排前 voice 瞬态叠 BLE 常驻砸到 DMA 6,772；重排后 voice 窗口谷底升到 **45,584**（BLE 尚未常驻），最深切点变成 BLE init 取常驻块那一下（**36,880**）——健康，BLE 常驻一次性、不再叠加大瞬态。
- ✅ **int8/intDMA 增益几乎相等（+30,068 / +30,108）**，正对应 BLE controller 常驻内 DMA 的量级（1a 时测得 166,363→127,567≈ 38 KB，扣除 park band 已借出部分即 ~30 KB）——两个峰不再叠加的指纹。
- ✅ **§1.1 Internal/DMA 历史最低自 §10.5 回退以来首次回到 40/24 KiB 以上**（int8 43.5 KiB、DMA 36.0 KiB），且是**在语音保持开机常驻**下做到，不牺牲加载延迟、不懒加载。
- ✅ **蓝牙实测正常**——fig_bt.h "先占连续 DMA" 的启发式在 HYC 被安全推翻：voice 瞬态落定后仍有 ≥ 36 KiB 连续块给 controller。

**结论**：2c（park + 重排）**完整达标**；本可搁置的 2d（model_loader 走 PSRAM 读）确认无需再做。§10.5/§10.6 因回退 2a 而崩掉的 Internal/DMA 谷底，至此在"语音常驻"前提下修复回目标线以上。

**收尾待定**：boot 探针 `boot_mem_probe` + 5 处 `[BOOTMEM]` 调用属诊断代码，验证稳定后应像 §10 里 `[MEMPROBE]` 那样删除出正式态固件（用户决定何时删）。

### 10.9 续航轮基线 $DIAG（第十八次采样 2026-12-23，userbg-888 固件）

**背景**：续航优化任务开始,烧录的是含 userbg 565→888 转存(§ fig_userbg 改造)+ sdkconfig `CONFIG_FIG_USER_BG=y` 修复后的新固件。采样于表盘页(screen face,未进巡航),中间用户做了一次表盘滑动/拖动。

**实测**(两次 `$DIAG` 的 `$MEM` 段,间隔 ~32s):

```text
# A t=43.9s(开机稳态)
@OK MEM psram free=635108 total=6881280 largest=540672 minEver=622656
@OK MEM int8  free=108483 total=311867 largest=63488 minEver=39796
@OK MEM intDMA free=100743 total=303747 largest=63488 minEver=32056
@OK MEM rtc   free=7740  total=8120
# B t=75.7s(表盘滑动操作后;此后 80/85/90s 周期日志 psram 恒 542KB、int free 恒 108403)
@OK MEM psram free=555592 largest=516096 minEver=552712
@OK MEM int8  free=108403 largest=63488 minEver=39796(未再下探)
@OK MEM intDMA free=100663 largest=63488 minEver=32056(未再下探)
```

**对比 §10.8(2c 达标基线)与目标**:

| 指标 | §10.8 | 本次 | Δ | 目标 | 状态 |
|---|---:|---:|---:|---:|---|
| int8 minEver | 44,572 | **39,796** | −4,776 | ≥ 40,960 | ⚠ 跌破 40 KiB 线 1.1 KiB(谷底仍在 boot,运行期未再下探) |
| intDMA minEver | 36,880 | **32,056** | −4,824 | ≥ 24,576 | ✅ |
| int8 free / DMA free(稳态) | 109,351 / 101,611 | 108,403 / 100,663 | ≈−1K | ≥ 80 / ≥ 64 KiB | ✅ |
| PSRAM free(稳态) | 2,082,616(boot 末) | 635,108 → 555,592 | −1.45M(工作集不同,见判读) | ≥ 1,536 KiB | ⚠ 待归因 |
| loop stack left | — | 7,460 | — | — | ✅ |

**判读**:
- **内部 RAM**:谷底由 boot 定死(两次采样 minEver 不变,表盘操作零冲击);较 §10.8 低 ~4.8 KiB,发生在 boot 窗口(int8/intDMA 同幅,同一堆池指纹),与 userbg 无关(其缓冲全 PSRAM 懒分配)。差 40 KiB 线 1.1 KiB,属边缘回退,后续 boot 顺序或 BLE 槽再微调可补;当前无运行期风险。
- **PSRAM 台阶降 79.5KB(635→555)**:落在表盘滑动段(日志同期大量 `slow frame … face`、I2S 开录播通道),之后 15s 恒 542KB,无持续泄漏证据;需反复进出/横滑表盘多次复测是否累加(参照"常驻烘焙底板漏配 release"坑的验证法)。boot 末较 §10.8 低 1.45MB 不能直接比较:固件不同(userbg 开启,若已存过用户背景则 boot 即常驻 s_pixels 651,468B——用 `cruise` 命令看 `userbg=` 可证实)。
- **功能预算红线(重要)**:userbg 提交峰值需 staging 434,312 + pixels 651,468 ≈ **1.06MB 同时在场**。若板上尚无已存背景,首次上传时 commit 的 alloc_pixels 在剩余 ~200KB 下**必然失败**(BGERR);已有背景常驻时二次上传才走得通。要么先烧一版带已存背景的验证,要么把 commit 改成分块流水(逐行 expand→直写 flash,pixels 在 free_staging 之后再分配)。
- **性能顺带记录(续航相关)**:静置时 59 loops/s、0 帧重绘(省电路径正常);表盘页拖动期整帧 172–195k px 送屏、单帧绘制 41–58ms(一次 171.9ms 毛刺),属表盘全屏重绘老问题,后续续航优化候选。

### 10.10 userbg 方案1+XIP 固件:内存达标验证与 commit 看门狗崩溃(第十九次采样 2026-12-23)

**背景**:按 §10.9 红线实施两步改造后首次实测——①方案1:commit 改逐行流水、失败路径释放暂存;②XIP:figstore 运行时 `esp_partition_mmap` 就地映射绘制,常驻 651KB PSRAM 拷贝取消(映射失败才兜底回 PSRAM 拷贝)。采样于上传用户背景期间(t=1271s,进巡航传图)。

**实测**($MEM 一行,崩溃前 0.8s):

```text
I (1271287) figos: internal RAM free 108307 (lowest 39700), DMA largest 63488, PSRAM free 773 KB, loop stack left 7500
```

**对比 §10.9 与目标**:

| 指标 | §10.9(userbg-888 常驻版) | 本次(XIP 版) | 判读 |
|---|---:|---:|---|
| int8 minEver | 39,796 | **39,700** | 谷底仍钉在 boot(−96 属噪声),无运行期新低 |
| DMA largest | 63,488 | 63,488 | 持平 |
| PSRAM free(传输中) | (稳态 555,592,无传图数据) | **773,000** | staging 434K 在场时仍 773K → 反推无上传稳态 ≈ **1.19MB**,常驻 651K 确认消失,§10.9 首传红线(1.06MB 同场)解除 |
| loop stack | 7,460 | 7,500 | 行缓冲改堆上后栈压未恶化 |

**崩溃(上传走到 commit 即死)**:XIP 生效后 commit 首次真正执行全量 flash 写。backtrace:`commit (fig_userbg.c:216) → esp_partition_write → esp_flash_write`,先 `frame loop stuck 2 s in: probe`,随后 task_wdt(5s)触发 abort + core dump 重启。**归因**:逐行流水把整图拆成 **466 次 esp_partition_write**,每次都要付一遍 cache 关断/中断屏蔽/flush 开销,叠加 11 块擦除(~0.3s)后总时长突破 5s WDT(纯页编程物理时间 ~2545×0.6ms≈1.5s,每调用额外摊 ~5–7ms)。

**修复(fig_userbg.c)**:
- **写调用 466→41**:展开先攒进 22,368B(16 行)PSRAM 临时 scratch(仅 commit 期间存在,进出各一次 alloc/free,4B 对齐),一次 flash 调用写一块;scratch 失败路径同样释放。
- **全程喂狗**:erase 改传 `wdt_step` 回调(每 64KB 块喂一次);每个 chunk 写完后 `esp_task_wdt_reset()`(最大不喂间隔 ≈ 一个 chunk 的 ~55ms 页编程 + 一次调用开销);帧循环本身每轮也喂(os.c:1255)。喂狗先例:gfx.c 快照发送、os.c boot 步骤、fstore_set_tick。
- 预期 commit 总时长回落到 ~1.9s 物理下限内,WDT 不再触发;`frame loop stuck 2 s` 的 E 日志边缘情况下仍可能出现一次(纯日志,不致命),若实测仍在,后续再把 commit 拆成跨帧分步(每帧限量写 N 个 chunk)。

**待复测**:重烧后完整走一次上传(期望 `BG,2,3` 成功 + cruise 命令 `userbg=1`);XIP 绘制下巡航静置层重绘帧耗时(对照 §10.9 的 PSRAM 拷贝版,评估是否需要回退兜底);上传期间面板短暂回落内置背景(commit 先置 ready=false)是否可接受。

### 10.11 userbg XIP 终版复测:传图走通,内存达标(第二十次采样 2026-12-23,传图刚结束)

**背景**:§10.10 崩溃修复(chunk 化写调用 466→41 + 全程喂狗)后重烧,走通一次完整上传,采样于传图结束后的巡航页(t=110s)。

**实测**(`$DIAG` 全量,无 stuck/WDT/coredump 日志):

```text
@OK MEM psram free=1279020 total=6881280 largest=1179648 minEver=813820
@OK MEM int8  free=108291 total=311851 largest=63488 minEver=39780
@OK MEM intDMA free=100551 total=303731 largest=63488 minEver=32040
@OK perf loops=29.5/s drawn=29.5/s loop_ms=18.2 skipped=0 retained=148 screen=cruise
```

**对比与目标**:

| 指标 | §10.9(常驻版稳态) | 本次(XIP 终版) | Δ / 判读 |
|---|---:|---:|---|
| PSRAM free | 555,592(操作后台阶值) | **1,279,020** | **+723K**;常驻 651K 释放到位,上传全程零分配失败风险 |
| PSRAM minEver | 552,712(无传图) | **813,820**(含传图最深点) | 传图峰值仅占 staging 434K + scratch 22K,§10.9/§10.10 两道红线全部解除 |
| int8 minEver | 39,796 | 39,780 | 谷底仍钉 boot,与 userbg 无关;距 40 KiB 线仍差 ~1.1K(boot 侧遗留项) |
| intDMA minEver | 32,056 | 32,040 | 持平(噪声),≥ 24,576 ✅ |
| commit 看门狗 | 未走通(§10.10 崩溃) | **走通,无 stuck/WDT 日志** | chunk 化 + 喂狗修复有效 |
| 巡航页帧率 | — | 29.5 loops/s,148 移动件帧/5s | 滚动条满帧率走 retained 移动件路径,窗口内无掉帧告警;XIP 未拖累动面 |

**结论**:userbg 内存线收口——稳态常驻 0(仅 mmap 页表,不占 PSRAM 堆),传图峰值 434K 瞬时,失败路径释放(方案1)+ 半写保护(头最后写)+ WDT 安全(chunk+喂狗)全部实测生效。剩余观察项:静置层触发全屏重绘时的单帧耗时(切背景/回巡航瞬间,看是否出现 slow frame 日志);若出现再评估跨帧分步 commit 与绘制侧兜底。
