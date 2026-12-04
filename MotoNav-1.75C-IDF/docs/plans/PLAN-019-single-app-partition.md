# PLAN-019 单 app 分区改造（去 OTA / 去 FAT）

- 级别：A（启动级配置）
- 日期：2026-12-03
- 状态：待验收（改动与静态验证已完成；编译/烧录由用户本地执行）
- 触发：用户 12-03「只要一个 app，不需要 ota，ffat 也不需要，三个空间完全并入 app0」；随后「直接修改，直接真机测试」

## 1. 诉求

现分区表 `partitions_motonav.csv` 是 arduino-esp32 官方 `large_fat_32MB.csv` 的原样复刻，
含 `otadata` + `app0(ota_0)` + `app1(ota_1)` + `ffat(22.9MiB)`。代码里 OTA / FAT / coredump
全部零调用，双 app 槽与 FAT 都是死空间。改为**单 app 槽**，把 `app1` 与 `ffat` 的空间全部并入 `app0`。

## 2. 新旧对照

| 分区 | 旧 | 新 | 说明 |
|---|---|---|---|
| nvs | `0x9000` 20K | **不变** | Preferences / BLE 绑定 / dialstyle / 日志等级，起始与大小都不动 |
| otadata | `0xE000` 8K | **删除** | 不再有 OTA |
| app0 | `0x10000` 4.5M `ota_0` | **`0x10000` 31.875M `factory`** | 合并 app1 + ffat |
| app1 | `0x490000` 4.5M `ota_1` | **删除** | 并入 app0 |
| ffat | `0x910000` 22.9M | **删除** | 并入 app0 |
| coredump | `0x1FF0000` 64K | **不变** | 末尾独立 data 分区，保留 |

新表（偏移经 `gen_esp32part.py --flash-size 32MB` 实跑验证）：

```
# Name,   Type, SubType, Offset,    Size,      Flags
nvs,      data, nvs,      0x9000,   0x5000,
app0,     app,  factory,  0x10000,  0x1FE0000,
coredump, data, coredump, 0x1FF0000, 0x10000,
```

- `app0 = 0x1FE0000` = 33,423,360 B = **31.875 MiB**，510 个 64K 块，满足 app 分区 0x10000 对齐
- `0x10000 + 0x1FE0000 = 0x1FF0000`，正好接上 coredump；`0x1FF0000 + 0x10000 = 0x2000000` = 32 MB
- `0xE000~0x10000` 的 8K 自然留空（分区允许 offset 不连续），无需处理

## 3. 关键决策

1. **subtype 必须改 `factory`，不能沿用 `ota_0`**：删掉 otadata 后 bootloader 不再有槽选择依据；
   `factory` 是官方 "Single factory app, no OTA" 的启动约定，bootloader 无条件启动它。
   先例：`PLAN-001 §5` 记录 HaloWatch-IDF 单槽 9M 方案用的就是 `factory`，已真机跑通。
2. **nvs 一个字节都不动**：保留用户设置与 BLE 绑定，本次不做整片擦除。
3. **coredump 保留**：不在用户要求合并的三段内，物理末尾仅 64K，去掉收益为零，保留利于诊断。
4. **代码零改动**：全工程 grep `esp_ota|ota_data|ffat|fatfs|esp_partition_find|CONFIG_APP_ROLLBACK`
   零命中，删分区不影响运行时。
5. **sdkconfig 不改**：`PARTITION_TABLE_CUSTOM_FILENAME` 仍指向同一 CSV，其它配置项无需变更。
6. **flasher_args 自动收敛**：`components/app_update/CMakeLists.txt` 仅当查得到 otadata 分区时才
   生成 `ota_data_initial.bin` 并挂到 flash 目标；删掉 otadata 后 `0xe000` 条目自动消失。
7. **必须 `idf.py fullclean`**：CMake configure 阶段缓存了分区表信息，改 CSV 后不清理会残留旧的
   partition-table.bin / ota_data_initial.bin / flasher_args.json（PLAN-000 §5.7 已明确此约束）。

## 4. 风险：16 MB XIP 边界（如实记录，不静默）

ESP-IDF v5.5 官方 `spi_flash_optional_feature.html#restrictions`：
> "By default, space over 16 MB on flash ... can be used for `data saving`, like file system.
> Furthermore, to map data/instructions to 32-bit physical address space (so as to be accessed by
> the CPU), please enable `IDF_EXPERIMENTAL_FEATURES` and `BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`.

- 当前 `motonav_175c.bin` = 2,295,472 B（2.19 MiB），XIP 段全落在 `0x10000~0x240000`，
  **远在 16 MB（0x1000000）以内** → 单 app 分区声明为 31.875 MiB 不会导致启动失败。
  分区 size 只是容器上限，镜像从分区起始连续写入，不会因 size 大就被放到高地址。
- GitHub esp-idf#8365 的 "invalid magic byte" 指的是 **app 分区起始地址位于 16MB 以上**，
  本方案 app 起始仍是 `0x10000`，不触发。
- **将来的边界**：若固件镜像涨到 16 MB 以上（例如把小财犬 5.9 MiB 动画帧编进 const 数组），
  需要评估 `BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`；该特性官方标注 experimental 且
  "can not be used on all flash chips stably"，本轮**不贸然开启**。
  当前 sdkconfig 已开 `IDF_EXPERIMENTAL_FEATURES=y` / `BOOTLOADER_FLASH_32BIT_ADDR=y` /
  `BOOTLOADER_FLASH_NEEDS_32BIT_ADDR_QUAD_FLASH=y`，仅 cache 映射那一项未开。

## 5. 影响面清单

| 项 | 变化 |
|---|---|
| `partitions_motonav.csv` | 7 行 → 4 行（含表头注释） |
| `sdkconfig` / `sdkconfig.defaults` | 不改 |
| 业务源码 / 库 | 不改 |
| 烧录文件 | 少一个 `ota_data_initial.bin @0xe000` |
| 烧录命令 | `idf.py -p COM3 flash monitor` 不变 |
| NVS 数据 | 保留（不 erase-flash） |
| OTA 能力 | 移除（用户明确不需要） |

## 6. 验收项

1. `gen_esp32part.py --flash-size 32MB` 验证新 CSV 无报错，反解析偏移/大小正确
2. `idf.py fullclean` → `idf.py build` 零错误；`build/flasher_args.json` 与分区表反解析确认 app0 为 `factory` / `0x10000` / 32640K
3. `idf.py -p COM3 flash` 成功，烧录参数不含 `0xe000`（不再生成 `ota_data_initial.bin`）
4. 真机正常启动到主界面，校时/配对链路不受影响，NVS 中 dialstyle 等设置保留
5. 其余页面无回归

## 7. 实施与验收记录

### 7.1 变更文件

| 文件 | 改动 |
|---|---|
| `partitions_motonav.csv` | 唯一代码改动：删 `otadata` / `app1` / `ffat`，`app0` 改 `factory` 且 size 扩到 `0x1FE0000`；`nvs` / `coredump` 一字未动；保留 UTF-8 BOM（`gen_esp32part.py` 走 `utf-8-sig`） |
| `docs/plans/PLAN-019-single-app-partition.md` | 本方案文档 |
| `TASKS.md` | T-017 状态 实施中 → 待验收 |
| `.workbuddy/memory/2026-12-03.md` / `MEMORY.md` | 流水日志与长期记忆 |

`sdkconfig` / `sdkconfig.defaults` / 业务源码 / 库 / CMakeLists **均未改动**。

### 7.2 静态验证（已完成，非编译）

`gen_esp32part.py --flash-size 32MB partitions_motonav.csv` 生成 3072 B 分区表 bin 并反解析：

```
nvs,      data, nvs,      0x9000,    20K,
app0,     app,  factory,  0x10000,   32640K,     ← 31.875 MiB
coredump, data, coredump, 0x1ff0000, 64K,
```

- 0x10000 对齐 ✓（510 个 64K 块）；`0x10000+0x1FE0000=0x1FF0000` 无缝接 coredump ✓；末端 `0x2000000`=32 MB ✓
- 生成器对 app 分区大小无 16 MB 上限校验 ✓
- sdkconfig 复核：`FLASHSIZE_32MB=y`、`PARTITION_TABLE_CUSTOM_FILENAME="partitions_motonav.csv"` 指向不变；`BOOTLOADER_FLASH_32BIT_ADDR=y` / `BOOTLOADER_FLASH_NEEDS_32BIT_ADDR_QUAD_FLASH=y` 已开，`BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` 未开（见 §4，本轮不贸然开启）
- 业务代码 grep `esp_ota|ota_data|ffat|fatfs|esp_partition_find` 零命中 ✓

### 7.3 编译与烧录

**按流程规范，助手不编译**：`idf.py fullclean` → `idf.py build` → `idf.py -p COM3 flash monitor` 由用户本地执行，报错贴日志再修。16:57 用户明确「不需要你编译」，本轮未执行任何构建/烧录/环境激活动作。

### 7.4 验收结论

**待验收**。待用户本地烧录后确认 §6 的 5 项（尤其 `flasher_args.json` 不含 `0xe000`、真机正常启动、NVS 设置保留）。未拿到烧录结论前，T-017 停在「待验收」，不标记完成。
