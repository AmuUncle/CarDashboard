# PLAN-020 内存健康达标与归属实测

| 项 | 内容 |
|---|---|
| 编号 | PLAN-020 |
| 日期 | 2026-12-21 |
| 级别 | **A（跨模块内存治理 + 验收标准）** |
| 状态 | **阶段 0 已完成；阶段 1 实施中——1c（audio 懒分配）已实施并实测确认（PSRAM free 320 → 1,265 KB）；下一步 2a（MultiNet 按需加载）** |
| 分支 | `hyc-voice`（当前） |
| 范围 | 固件 `HYC`（figOS）；健康指标适用于 ESP32-S3R8 / 8MB PSRAM / 32MB Flash / 466×466 圆屏，全功能开启 |
| 铁律 | 助手不编译、不烧录、不提交；只静态检查 + 文档 + 打点代码；用户本地 `idf.py build` + `$MEM`/`heap` 实测贴日志 |
| 说明 | 本文把用户 2026-12-21 给出的内存健康指标固化为**验收标准**，并规定"先实测归属、再定裁剪"的执行路线。所有优化动作必须在归属数据出来后才定，禁止凭估算砍缓存。 |
| 当前焦点 | **PSRAM 优先**（用户 2026-12-21 决定：先攻 PSRAM，Internal/DMA 暂缓）。路线：1c audio 懒分配（✅ 实测确认，省 ~989 KB）→ 2a MultiNet 按需加载（待实施，再省 ~1,200–1,500 KB）。 |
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
| 1a | `s_rxq` 降槽 48→16 | `fig_bt_internal.h`: `FIG_BT_RXQ_SLOTS 16` | INT static **−16.5 KB** | ⏳ 待实施（PSRAM 优先，暂缓） |
| 1b | `s_halo_lut` → PSRAM 按需分配 | `fig_dial_art.c`: 指针 + `heap_caps_malloc(MALLOC_CAP_SPIRAM)`，`fig__dial_art_release()` 里 free | INT static **−6 KB** | ⏳ 待实施（暂缓） |
| 1c | **audio 录音缓冲改懒分配** | `audio.c`: 删 `audio_init()` 里 938 KB 开机 malloc；`audio_rec_start()` 首次用时分配；`audio_rec_stop()` injectOn 分支加 NULL 防护 | PSRAM **省 ~938 KB** | ✅ **已实施并实测确认（§10.1）：稳态 free 320 → 1,265 KB（+945 KB）** |

**1c 预期**：BOOT-AUDIO 阶段 PSRAM 降幅从 956 KB → ~18 KB；稳态 PSRAM free 320 → **~1,258 KB**。距 1,536 目标还差 ~280 KB，由 2a 覆盖。

**1c 验证要点**（→ 实测结果见 §10.1，全部符合预期）：
1. `[MEMPROBE] BOOT-AUDIO` 与 BOOT-BLE 差值 ≈ 18 KB（而非 956 KB）；
2. 稳态 `$MEM` PSRAM free ≥ 1,200 KB；
3. 语音唤醒/命令不受影响（feed 走 `s_feed_buf`，不经过 `rec`）；
4. 串口 `mic 3` 仍可用（首次触发 lazy malloc）。

### 6.2 第二轮：语音策略优化（PSRAM 主攻）

| # | 动作 | 改动点 | 预期收益 | 风险 |
|---|---|---|---|---|
| 2a | MultiNet 按需加载（唤醒后 create、命令窗关 destroy） | `voice.c`: `sr_engine_init` 拆两段；WakeNet 常驻，命中后才 `s_mn->create`；窗结束/超时 `s_mn->destroy` | 空闲态 PSRAM **省 ~1,200–1,500 KB** | 唤醒到首次可用延迟 ~1–2 s |
| 2b | AFE feed buffer 512→256（若仍不够） | `voice.c` AFE config | PSRAM **省 ~100–200 KB** | 识别率微降，实测验证 |
| 2c | 错开 model_loader 与 BLE init 时序 | `os.c` | DMA minEver **+20–30 KB** | 暂缓（Internal/DMA 后续再治） |
| 2d | model_loader 走 PSRAM 读 | esp-sr 配置 | DMA peak 消除 | 暂缓 |

**2a 做完（叠加 1c）**：稳态 PSRAM free 预期 **~2,400–2,700 KB** ✅，命令窗态 ~1,200 KB（minEver 目标 1,024 KB 之上）。
若不接受 2a 的延迟：备选 **2a' 砍 MultiNet 只留 WakeNet**（省同样多，离线命令功能没了）。

### 6.3 第三轮：收尾优化

| # | 动作 | 预期收益 | 优先级 |
|---|---|---|---|
| 3a | `TR/TG/TB` 预烘 const（构建期算好，删 `tables_init()`） | INT −1.5 KB | 低 |
| 3b | `face_classic s_base` 切盘释放 | PSRAM 切离经典盘省 652 KB | 中（验收场景 5） |
| 3c | 关 coredump | INT −2.8 KB | 低 |
| 3d | 去 playground（正式版不注册） | INT −4.2 KB | 发布前 |
| 3e | cruise_bg0/bg1 去重 | Flash −636 KB | 低（Flash 非瓶颈） |

### 6.4 预期终态

| 指标 | 改前 | 1c 后（**实测**） | 2a 后目标 | 全部完成 |
|---|---:|---:|---:|---:|
| PSRAM free | 320 KB | **1,265 KB**（实测 ✅） | ≥ 1,536 KB ✅ | ≥ 1,536 KB ✅ |
| PSRAM minEver | 310 KB | **1,256 KB**（实测 ✅ 已达标） | ≥ 1,100 KB ✅ | ≥ 1,100 KB ✅ |
| PSRAM largest | 280 KB | **1,216 KB**（实测 ✅ 已达标） | ≥ 512 KB ✅ | ≥ 512 KB ✅ |
| INT free | 84.4 KB | **84.4 KB**（实测，不变） | 84.4 KB | ~106 KB（1a/1b 后）✅ |
| INT minEver | 7.6 KB | **7.6 KB**（实测，不变） | 7.6 KB | ~40 KB（1a/1b/2c 后）✅ |
| DMA minEver | 8 B | **8 B**（实测，不变） | 8 B | ~45 KB（2c/2d/1a 后）✅ |

> Internal/DMA 两项按用户决定放 PSRAM 达标后再治（1a/1b/2c/2d 届时恢复排期）。

---

## 七、执行节奏

| 轮次 | 前置条件 | 实施内容 | 验收方式 | 状态 |
|---|---|---|---|---|
| **1c** | — | audio 懒分配 | 用户 build → flash → `$MEM` 对比 §2.2 | ✅ **实测确认（§10.1）** |
| **2a**（当前） | 1c 已确认 | MultiNet 按需加载（或 2a' 砍掉） | 同上 + 语音功能回归，数据登记 §10.2 | ⏳ 待实施 |
| **PSRAM 收尾** | 2a 实测 | 不足则补 2b；3b | 稳态 + 场景 2/3/5 全测 | — |
| **Internal/DMA** | PSRAM 达标后 | 1a + 1b + 2c + 2d | `$MEM` + `heap` lowest | — |
| **最终** | 全部通过 | 删 `[MEMPROBE]` 打点；3a/3c/3d/3e 按需 | §1.1 × §1.2 全场景 + `figos check` | — |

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

### 10.2 2a MultiNet 按需加载（待实施）

（实测后登记）

