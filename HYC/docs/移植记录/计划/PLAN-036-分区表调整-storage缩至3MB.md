# PLAN-036 分区表调整：storage 缩至 3 MiB，余量并入 ota_0

## 1. 背景与请求

用户实测导航路名因中文字库缺字显示不全，评估中文字库扩容（`HarmonyOSSansSC-24.ttf`，每增 1 汉字约 225 B Flash）时发现 32 MiB 单 OTA 布局下 `ota_0` 仅 16 MiB、当前固件 12.42 MiB、余量 3.58 MiB，装不下 CJK 基本区全量（20,902 汉字，需 +3.73 MiB）。

用户决定：**`storage` 分区改为 3 MiB，释放出的空间全部给 `ota_0`**。

## 2. 新旧分区表（`partitions.csv`）

| 分区 | 旧偏移 | 旧大小 | 新偏移 | 新大小 | 变化 |
|---|---:|---:|---:|---:|---|
| nvs | `0x9000` | 24 KiB | `0x9000` | 24 KiB | 不变（永不移动） |
| otadata | `0xf000` | 8 KiB | `0xf000` | 8 KiB | 不变 |
| nvs_keys | `0x12000` | 4 KiB | `0x12000` | 4 KiB | 不变 |
| sysrec | `0x13000` | 8 KiB | `0x13000` | 8 KiB | 不变 |
| updmeta | `0x15000` | 8 KiB | `0x15000` | 8 KiB | 不变 |
| **ota_0** | `0x20000` | 16 MiB (`0x1000000`) | `0x20000` | **23.125 MiB** (`0x1720000`) | **+7.125 MiB** |
| coredump | `0x1020000` | 256 KiB | `0x1740000` | 256 KiB | 顺延 |
| **storage** | `0x1060000` | 10.125 MiB (`0xA20000`) | `0x1780000` | **3 MiB** (`0x300000`) | **−7.125 MiB** |
| model | `0x1A80000` | 3.5 MiB | `0x1A80000` | 3.5 MiB | 不变 |
| figstore | `0x1E00000` | 2 MiB | `0x1E00000` | 2 MiB | 不变 |

## 3. 地址验算

```
0x20000  + 0x1720000 = 0x1740000   (ota_0 尾 = coredump 起)
0x1740000 + 0x40000  = 0x1780000   (coredump 尾 = storage 起)
0x1780000 + 0x300000 = 0x1A80000   (storage 尾 = model 起，与原一致)
0x1A80000 + 0x380000 = 0x1E00000   (model 尾 = figstore 起，与原一致)
0x1E00000 + 0x200000 = 0x2000000   (32 MiB 末)
```

所有分区起止均 `0x1000` 对齐，无重叠、无新增空洞；原有 `otadata→nvs_keys` 的 `0x1000` 与 `updmeta→ota_0` 的 `0x9000` 两处保留空洞不变。

## 4. 32 位 Flash 地址映射前提

`ota_0` 由 16 MiB 增至 23.125 MiB，超过 24 位 XIP 的 16 MiB 窗口。已核实 `sdkconfig` 与 `sdkconfig.defaults` 中：

- `CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH=y`
- `CONFIG_IDF_EXPERIMENTAL_FEATURES=y`
- `CONFIG_SOC_SPI_MEM_SUPPORT_CACHE_32BIT_ADDR_MAP=y`

满足 24 位 mmap 铁律对「需 mmap 的分区 / 镜像 >16 MiB」的要求，`EMBED_FILES` 的字体、表盘资源、`fig_userbg` 等 XIP 读路径可继续工作（`figstore` 本身 2 MiB 且偏移未变）。

## 5. 数据保留与烧录注意

- **`storage` 起点变化且容量缩小**：旧设备原 `storage` 数据位于 `0x1060000`，新表中落入 `ota_0` 尾段；刷入新固件后会被覆盖，且旧数据若超过 3 MiB 也无法容纳。**须按整包全量烧录处理，旧 storage 中 apps' data 不保留**（可先备份/恢复设置）。
- `nvs`（设置、配对密钥）、`model`（语音模型）、`figstore`（用户巡航背景/开屏图）偏移与大小均不变，按分区单独烧录时可保留。
- 按铁律 **改 CSV 必 fullclean**：用户本地需 fullclean 后重新 build/flash；`tools/build_full_flash_bin.ps1` 从 `build/flash_args` 自动读取分区偏移，无需改脚本。

## 6. 对中文字库扩容的意义

扩容后 `ota_0` 余量：`0x1720000 − 13,018,432 = 11,229,888 B ≈ 10.71 MiB`（以当前 `build/HYC.bin` 12.42 MiB 为基准）。按 225 B/汉字计算：

- 理论可放约 **49,800 汉字**；预留 2 MiB 安全余量仍可加约 **41,000 汉字**。
- 本地源字库 `tools/fonts/HarmonyOS_Sans_SC_Regular.ttf` 含 CJK 基本区全量 20,902 汉字（GBK 全集）+ 扩展 A 6,582 字，全部补入（约 +25,961 字 ≈ 5.57 MiB）后固件约 18 MiB，仍余约 5 MiB。

具体补字范围待用户确认后另行实施。

## 7. 不受影响项

- `partitions-16mb.csv`（CrowPanel 16 MiB 板双 OTA 布局）保持原样。
- `components/figos/core/part.c` 的 HOST 模拟分区表 `SIZES[]` 是独立的 16 MiB layout-2 模拟值（`"storage", 0x620000`），`tools/host/src/sys_test.c` 的 9.6 MiB store 压测独立于真机分区表，均不改。
- `design/os/foundation.md` 描述的是早期 32 MiB 双 OTA 设计稿，历史文档不改。

## 8. 状态

代码/配置改动完成，静态验算通过；按铁律未编译、未烧录、未提交，待用户本地 fullclean + build/flash 验收。
