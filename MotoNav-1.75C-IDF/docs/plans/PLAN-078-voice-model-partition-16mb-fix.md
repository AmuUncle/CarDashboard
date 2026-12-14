# PLAN-078 语音 model 分区越界导致 mmap 崩溃修复

| 项 | 内容 |
|---|---|
| 编号 | PLAN-078 / T-104 |
| 日期 | 2026-12-14 |
| 级别 | **A（分区布局变更）** |
| 状态 | 已实施（2026-12-14），待用户重新 `fullclean` + 全量 `flash` 验收 |
| 来源 | T-103 / PLAN-077 首轮烧录失败 |

---

## 一、故障现象

用户本地 `idf.py fullclean` + `idf.py -p COM3 flash monitor` 后：

- 分区表正常打印：`model  data spiffs 01 82 01af0000 00380000`
- BLE、校时、开机动画正常，`I (6504) MotoNav ready, firmware v7.12.10-pages.175c.9` 已打出
- 紧接着崩溃并重启循环：

```
ESP_ERROR_CHECK failed: esp_err_t 0x102 (ESP_ERR_INVALID_ARG) at 0x42086cf4
--- 0x42086cf4: srmodel_mmap_init at .../components/espressif__esp-sr/src/model_path.c:328
expression: esp_partition_mmap(partition, 0, partition->size,
                               ESP_PARTITION_MMAP_DATA, &root, models->mmap_handle)
```

即：`voiceUiInit()` → `sr_engine_init()` → `esp_srmodel_init("model")` → `srmodel_mmap_init()` 中 mmap 失败，esp-sr 用 `ESP_ERROR_CHECK` 强断言直接 abort。

## 二、根因（源码级确认）

1. `sdkconfig:474`：`# CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH is not set`。
2. IDF `components/spi_flash/flash_mmap.c:56-57` 定义 `FLASH_MMAP_ADDR_24BIT_MAX = BIT(24) = 0x1000000`（16MB）；`:268-271` 在 32 位 flash 地址模式未开启时，拒绝 `src_addr >= 0x1000000` 的 mmap，返回 `ESP_ERR_INVALID_ARG`。
3. PLAN-077 把 `model` 放在 `0x1AF0000`（28.2MB），远超 24 位 mmap 上限；而 esp-sr 的 `srmodel_mmap_init()` 必须把整个分区映射到 XIP 空间读取模型文件。
4. 其他分区不受影响：`app0` 镜像段在 `0x10000~0x3AF0xx`（<16MB）正常加载；`userbg` / `dogres` 走 `esp_partition_read`，不需要 mmap。

**结论**：PLAN-077 §3 / MEMORY 中「镜像 >16MB 才需要评估 32 位地址模式」的判断是否不完整——**任何需要 mmap 的分区（本例 model）落到 16MB 以上同样会失败**。

## 三、修复方案（用户 15:03 选定）

**不开启 experimental 的 32 位 flash 地址模式**（那会改变全局 cache 映射，风险更高），改为把 `model` 分区整体挪回 16MB 以内：

```
nvs,      data, nvs,      0x9000,   0x5000,
app0,     app,  factory,  0x10000,  0xBF0000,   # 28.4MB → 11.94MB，仍远超 ~3.9MB 镜像
model,    data, spiffs,   0xC00000, 0x380000,   # 起点 0xC00000，尾部 0xF80000 < 0x1000000
userbg,   data, 0x41,     0x1E70000, 0x100000,  # 显式写回，保留原用户背景
coredump, data, coredump, 0x1F70000, 0x10000,
dogres,   data, 0x40,     0x1F80000, 0x80000,
```

验算：

- `0x10000 + 0xBF0000 = 0xC00000`（app0 终点 = model 起点）
- `0xC00000 + 0x380000 = 0xF80000 < 0x1000000`（mmap 全程在 24 位窗口内）
- `0x1E70000 + 0x100000 = 0x1F70000`；`0x1F70000 + 0x10000 = 0x1F80000`；`0x1F80000 + 0x80000 = 0x2000000`（32MB 收尾）
- `0xF80000 ~ 0x1E70000` 留空不用（约 14.9MB），不影响功能
- `nvs 0x9000/0x5000` 未变；`userbg/coredump/dogres` 绝对偏移与 PLAN-077 前一致 → BLE 绑定、表盘、用户背景、coredump 均不丢

## 四、改动范围

- `partitions_motonav.csv`：app0 size + model 显式偏移 + 后续三个分区显式偏移 + 头部注释勘误
- `docs/plans/PLAN-077-voice-integration.md`：§3.2 加勘误指引
- `docs/LOG-2026-12-14-voice-integration.md`：追加故障定位与修复记录
- `TASKS.md`：新增 T-104

**不改**：`sdkconfig` / Kconfig / C 代码 / 组件 / 字库 / iOS App / BLE 协议。

## 五、静态自检

- [x] app0 size 与 model 起点首尾相接，无重叠
- [x] model 起点/终点与 size 均为 64KB（MMU page）整数倍
- [x] model 区间 `< 0x1000000`，满足 24 位 mmap
- [x] nvs / userbg / coredump / dogres 偏移不变
- [x] 分区总数与 subtype 不变，仍为单 factory app
- [x] 未开启 `CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`
- [x] 助手未编译未烧录（项目铁律）

## 六、验收（用户本地）

```bat
cd /d F:\develop\workbench\esp32\S3\CarDashboard\MotoNav-1.75C-IDF
idf.py fullclean
idf.py -p COM3 flash monitor
```

1. 分区表打印 `model ... 01c00000 00380000`，`userbg ... 01e70000`，无 `srmodel_mmap_init` 崩溃
2. `MotoNav ready` 后依次出现：
   `sr_engine: model[N]: ...` / `wakenet model: wn9_nihaoxiaoxin_tts` / `AFE: ...` / `MultiNet mn7_cn: ...` / `SR engine ready. Wake word: 你好小鑫` / `voice UI ready: wake=你好小鑫, 11 words`
3. 屏幕胶囊「鑫」不是方框；BLE 绑定/用户背景仍在
4. 继续 PLAN-077 §六第 3~5 步：唤醒日志 + 60fps 不掉的 go/no-go、3 条命令胶囊 3 秒消失、静默 3min 无误唤醒

## 七、回滚

恢复 CSV 中 app0 `0x1AE0000`、model 用自动偏移、后面分区用自动偏移 → `fullclean` → 全量 `flash`。这会让设备回到本次崩溃状态，仅作布局对照，不建议作为长期状态。

## 八、变更记录

| 日期 | 变更 |
|---|---|
| 2026-12-14 | 首轮烧录在 `srmodel_mmap_init` 崩溃；定位 model 分区 0x1AF0000 超 24 位 mmap 上限且 32 位地址模式未开；用户选定挪分区回 16MB 内，方案建立并实施。 |
