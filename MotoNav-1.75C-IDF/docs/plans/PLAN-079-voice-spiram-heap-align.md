# PLAN-079 语音 MultiNet 创建崩溃修复——SPIRAM 堆参数对齐 VoiceProbe

| 项 | 值 |
|---|---|
| 状态 | **已实施（2026-12-14），待用户本地重新编译烧录验收** |
| 级别 | C（配置级，但影响全局堆策略，故单列方案便于回退追溯） |
| 关联 | T-105 / T-103 / PLAN-077 / PLAN-078；崩点定位见 LOG-2026-12-14 §十 |
| 铁律 | 助手未编译、未烧录；临时 `[SRINIT]` 诊断保留至验收通过后统一删除 |

## 一、问题与崩点

T-105 的 ROM 直写打点已把静默重启（`rst:0xc`）精确定位到：

```
[SRINIT] [INIT] stage=3.2 mn->create pre (timeout=6000 ms)
[SRINIT] [INIT][mem] before mn create int=15687/7680 psram=2660760/2621440
→ ESP-ROM rst:0xc 静默重启
```

即崩在 `s_mn->create()`（MultiNet7 命令模型创建）内部。此刻**内部 RAM 最大连续块仅 7680 字节**，而 PSRAM 尚有 2.6MB 空闲。

## 二、静态排除项（库/模型/参数/栈全部一致）

| 检查项 | 结果 |
|---|---|
| `libmultinet.a` | md5 与 VoiceProbe 完全一致 |
| `srmodels.bin` | md5 与 VoiceProbe 完全一致 |
| `CONFIG_VP_CMD_WINDOW_MS` | 两边均 6000 |
| 主任务栈 | 主项目 8192 > VoiceProbe 3584 |
| panic 行为 | `PANIC_PRINT_REBOOT=y`，真 panic 必先打印文本；本次无任何文本 |

结论：唯一实质差异是**运行环境的内部 RAM 碎片化**——主项目有 LVGL 帧缓冲、BLE 协议栈、显示缓冲抢内部 RAM，VoiceProbe 是纯语音 demo，内部 RAM 充裕，故同样调用能成功。

## 三、改动内容（本方案唯一改动）

`sdkconfig` 与 `sdkconfig.defaults` **两处都改**（已有 sdkconfig 时 defaults 不生效，必须双改，否则下次 configure 被覆盖）：

| 配置项 | 改前 | 改后 | VoiceProbe 值 |
|---|---|---|---|
| `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` | 1024 | **4096** | 4096 |
| `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL` | 49152 | **4096** | 4096 |

未改 C 代码、分区表、Kconfig、组件、字库、iOS、BLE 协议。不改分区 → 无需 fullclean（但 fullclean 亦无害）。

## 四、原理与风险判断（如实记录）

- `SPIRAM_MALLOC_RESERVE_INTERNAL` 从 48KB 降到 4KB：把约 44KB 内部 RAM 从"预留给 DMA/栈专用"的池释放回普通分配池（IDF `heap_caps_malloc_default` 的 fallback 路径可触及），**预期对 MN create 的大块内部分配有利**。
- `SPIRAM_MALLOC_ALWAYSINTERNAL` 从 1024 提到 4096：≤4KB 的分配优先内部 RAM。VoiceProbe 同款值且实测 MN create 成功，故整体对齐。**但需如实标注**：此项单看会增加内部 RAM 占用，与主项目内部 RAM 紧张的事实存在张力，是本方案的主要不确定点。
- 因 `heap_caps_malloc_default` 在首选区失败后会 fallback 到 `MALLOC_CAP_DEFAULT` 再试（heap_caps.c:122-125），即使内部 RAM 分配失败也不会直接 NULL，配置调整的效果需实测确认。

## 五、验收（用户本地执行）

```bat
cd /d F:\develop\workbench\esp32\S3\CarDashboard\MotoNav-1.75C-IDF
idf.py -p COM3 flash monitor
```

1. 启动后 `MotoNav ready` → `[SRINIT] [INIT] stage=3.2 mn->create pre ...` 之后**应出现 `[SRINIT] [INIT] stage=3.2 mn->create -> 0x...`**（当前版本无此行即崩），随后继续出现 stage=4/5/6/7；
2. 出现 `SR engine ready. Wake word: 你好小鑫` 与 `voice UI ready: wake=你好小鑫, 11 words`；
3. 无 `rst:0xc` 重启，屏幕顶部胶囊「鑫」显示正常；
4. 通过后再接 PLAN-077 §六第 3~5 步：唤醒 + 60fps 不掉帧（go/no-go 闸门）→ 3 条命令胶囊 3 秒消失 → 静默 3min 无误唤醒。

若仍崩在 stage=3.2，把 `[SRINIT]` 全部贴回，转第六节备选路径。

## 六、备选路径（A 失败时，按风险递增）

- **A2**：只保留 `RESERVE_INTERNAL=4096`，把 `ALWAYSINTERNAL` 降回 1024（甚至 0，让小分配也走 PSRAM）——直接减小内部 RAM 压力，验证第四节的风险判断。
- **B**：把语音初始化提到 `setup()` 更早阶段（内部 RAM 尚充裕时先建 MN），需重排 BLE 校时时序，改动较大。
- **C**：降 AFE 内存占用（`CONFIG_VP_AFE_HIGH_PERF` 或 low-cost 档），可能牺牲唤醒率。

## 七、回滚

`sdkconfig` 与 `sdkconfig.defaults` 两处改回 `ALWAYSINTERNAL=1024` / `RESERVE_INTERNAL=49152` 即可，不影响分区与数据。

## 八、验收通过后收尾

按项目铁律**全局搜索 `[SRINIT]` 删除全部临时 ROM 诊断**（`sr_engine.c`），确认 `git diff --check` 干净后再标记 T-105 完成。
