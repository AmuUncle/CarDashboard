# PLAN-080 语音修复方案 B：MultiNet 提前到 AFE 之前创建

| 项 | 值 |
|---|---|
| 状态 | **已实施（2026-12-14），待用户本地编译烧录验收** |
| 级别 | C（单函数内顺序调整，可回退） |
| 关联 | T-107 / T-105 / T-103 / PLAN-077；前置方案 A 失败见 LOG §十二 |
| 铁律 | 助手未编译、未烧录；临时 `[SRINIT]` 诊断保留至验收通过后统一删除 |

## 一、为什么方案 A 失败

方案 A 把 `SPIRAM_MALLOC_ALWAYSINTERNAL` 1024→4096、`RESERVE_INTERNAL` 49152→4096 对齐 VoiceProbe，实测崩点不变且内部 RAM 连续块更小（AFE 后 7680→3072）。原因：`ALWAYSINTERNAL` 提高让 LVGL/BLE 的小分配滞留在内部 RAM，挤占了 MN create 的可用空间。VoiceProbe 是纯语音 demo、内部 RAM 充裕才扛得住 4096，主项目不成立。**已回滚两处配置到原值**。

## 二、根因（静态排查结论）

崩点精确定位在 `s_mn->create()`（MultiNet7 创建）内部，静默重启无 panic 文本：

- 库/模型 md5 与 VoiceProbe 完全一致；命令窗口、panic 配置、初始化顺序均一致。
- 唯一实质差异是内部 RAM 碎片化：进入 `sr_engine_init` 时内部连续块约 23552B，**AFE create 之后骤降到 7680B**。`mn->create` 内部有多块连续内存分配（`libmultinet.a` 含 12 处 `__assert_func`、22 处 `assert`），7680B 装不下 → assert/abort 静默路径。
- `libmultinet.a` 无 `esp_restart`/`abort` 符号；主项目 5 处 `ESP.restart()` 均需 App 写命令或 UI 操作触发，开机自检时段无对应命令，主动重启基本排除。

## 三、改动内容（唯一改动：sr_engine.c 顺序）

把原 stage3（MultiNet filter/create/threshold/chunksize）+ stage4（register_commands）**整块前移**到 stage2（AFE create）之前：

```
原顺序：srmodel → AFE create → MN create → commands → buffers → tasks → done
新顺序：srmodel → MN create → commands → AFE create → buffers → tasks → done
```

依据：
- MN create 只依赖 `s_models`（模型分区）和 `s_cmd_window_ms`，**不依赖 AFE**；
- `s_mn_chunksize` 在 MN 段设置、缓冲段（stage5.1）才用；`s_feed_chunksize`/`s_fetch_chunksize` 在 AFE 段设置、缓冲段才用——各自都在使用点之前赋值；
- `register_commands()` 只操作 MN 命令表，与 AFE 无关。

收益：MN create 在内部 RAM 最充裕时执行（连续块 ~23552B vs AFE 后 ~7680B）。AFE 配置了 `AFE_MEMORY_ALLOC_MORE_PSRAM`，主体走 PSRAM，后移仍能创建。

未改配置/分区/Kconfig/组件/字库/iOS/BLE。`mn_name` 与 `mn->create` 各仅 1 处，括号内平衡，`git diff --check` 干净。

## 四、验收（用户本地执行）

```bat
cd /d F:\develop\workbench\esp32\S3\CarDashboard\MotoNav-1.75C-IDF
idf.py -p COM3 flash monitor
```

看 `[SRINIT]` 顺序应为：`enter` → `stage=1.0 srmodel` → **`stage=3.0/3.1/3.2 mn->create`（现在在前，且应有 `-> 0x...`）** → `stage=4.x commands` → `stage=2.0/2.1/2.2 AFE` → `stage=5/6/7`。

通过标准：
1. `stage=3.2 mn->create -> 0x...` 出现（关键——上次断在这里）；
2. 后续 AFE、buffers、tasks 全部完成，出现 `SR engine ready. Wake word: 你好小鑫` 和 `voice UI ready: wake=你好小鑫, 11 words`；
3. 无 `rst:0xc` 重启，顶部胶囊「鑫」显示正常；
4. 再接 PLAN-077 §六第 3~5 步（唤醒 go/no-go → 3 命令胶囊 → 静默误唤醒）。

## 五、若仍失败

- **看新崩点在哪**：若崩在 `stage=2.2 afe->create`（MN 成功后 AFE 反而失败），说明 MN 占用了 AFE 需要的内部 RAM，转方案 C（`CONFIG_VP_AFE_HIGH_PERF` y→n 降 LOW_COST）或 B+C。
- 若仍崩在 `stage=3.2 mn->create`（23552B 都不够），则是 MN 需要超大连续块，需在 vendor 库侧换 loader mode（`CONFIG_VP_MN_LOADER_MODE=2` 最少内存）或进一步释放内部 RAM。
- 把全部 `[SRINIT]` 贴回，按最后一条定位。

## 六、回滚

把 stage3+stage4 整块放回 stage2 之后即可（git 可一键还原该文件到改动前）。配置已回滚到原值，无需额外操作。

## 七、收尾

验收通过后按铁律全局搜索 `[SRINIT]` 删除全部临时 ROM 诊断，确认 `git diff --check` 干净后标记 T-107 完成。
