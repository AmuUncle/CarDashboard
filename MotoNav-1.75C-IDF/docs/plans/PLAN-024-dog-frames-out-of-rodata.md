> **已作废（2026-12-03 18:40）**：未实施完毕即终止——用户选择「直接整体移除 DogPage」而非搬分区（等价效果：rodata 同样少 1.38 MB，且不必改分区表、不必多烧一个 bin）。分区表与 CMake 已全部回退至 T-017 状态。

# PLAN-024 把招财犬动画数据移出 rodata（独立分区 + 按帧读取）

- 日期：2026-12-03
- 级别：A（改分区表 + 构建系统 + 运行时数据源）
- 关联：T-023（栅格动态分配）、T-018（狗帧入库）、PLAN-019（单 app 分区）、PLAN-022（PSRAM 预算）
- 状态：待用户确认

## 1. 问题

T-023 把栅格缓冲改为按实际尺寸分配后，实测数据暴露出真正的天花板：

```
$MEM（未导航）   free=1466676  largest=1441792  minEver=1066552
[E] RASTER alloc front fail need=720000
$MEM（失败后）   free=745776   largest=442368   minEver=57640
```

三件事同时成立：

1. **need=720000，不是预期的 131072。** 实际地图是 1200×1200：
   `75 块 × 75 块 × 128 B = 720,000 B`（4bit 索引材质，16×16 像素/块）。
   T-023 的收益只有 `(860672 − 720000) × 2 = 281,344 B`，远低于预估的 1.4 MB。
2. **largest 1441792 与双缓冲需求 1440768 只差 1,024 B。** 扣除 ps_malloc 块头和对齐后不足，所以 front 分配失败；即使侥幸成功，剩余 26 KB 也无法承受导航期任何其他分配（`buildHexGrid` 临时 217 KB 等）。
3. **失败后没有回滚**：back 已分配 720,384 B 写进全局变量，front 失败直接 return，这块 720 KB 永久白占，`free` 从 1.47 MB 掉到 745 KB，并把 largest 打成 442 KB 的碎片。

第 3 点已在本轮修掉（`rasterEnsure` 改为「两块都拿到才提交，任何失败整体回滚」，日志补 `free/largest`）。但 1、2 点是容量问题，必须真正腾出空间。

## 2. 为什么不能靠「关 PSRAM rodata 配置」省空间

`sdkconfig` 里开着 `CONFIG_SPIRAM_RODATA=y`、`CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y`、`CONFIG_SPIRAM_XIP_FROM_PSRAM=y`，看起来像「把 rodata 搬进 PSRAM 占了一份」。链接脚本给出了否定的答案：

```
/* build/esp-idf/esp_system/ld/sections.ld:845 */
/* Dummy section to skip flash rodata sections.
 * Because `extern_ram_seg` and `drom0_0_seg` are on the same bus  */
.ext_ram.dummy (NOLOAD):
{
    . = ORIGIN(extern_ram_seg);                                  /* 0x3c000020 */
    . = . + (_rodata_reserved_end - _flash_rodata_dummy_start);
    . = ALIGN (0x10000);
} > extern_ram_seg
```

`memory.ld` 同时写明 `extern_ram_seg` 与 `drom0_0_seg` 共用 0x3c000020 起的同一段地址。也就是说，**无论 rodata 是否复制到 PSRAM，flash 的 text+rodata 都在这段地址上，PSRAM heap 都必须让开**。

实测：

```
_flash_rodata_dummy_start = 0x3c000020
_rodata_reserved_end      = 0x3c37bb78
dummy 段                   = 3,652,440 B = 3.48 MiB
8 MiB − 0x380000           = 4,718,592 B（实测 total 4,736,136，差值为其他保留）
```

**结论：关配置只能降低性能，拿不到一个字节的地址空间。** 要释放 PSRAM，只能减小 text+rodata 的物理体积。

## 3. 账：还差多少

| 项目 | 大小 | 说明 |
|---|---|---|
| 空载 free | 1,466,676 | 未导航，实测 |
| 栅格双缓冲 | 1,440,768 | 720,000 × 2，512 对齐 |
| 双缓冲后余量 | **25,908** | 实测 front 已失败 |
| `buildHexGrid` 临时 | 217,156 | 466×466，首次进导航 |
| `rasterBackTiles` | 6,724 | 平滑贴图，常驻 |

导航要稳，至少需要再让出 **300 KB**，留安全余量则 **0.5~1 MB**。

## 4. 方案

**把 1.38 MB 狗帧从 `.rodata` 搬到独立的 data 分区，运行时按帧读。**

`dog_frames.cpp` 目前是 `const uint8_t dog_rle[]`，在 `.rodata` 里，直接计入 dummy 段。移出后 dummy 从 3.48 MiB 降到约 2.10 MiB，PSRAM 可用量等量增加。

### 4.1 为什么不用 mmap

`esp_partition_mmap` 把分区映射进 DROM 窗口（0x3C000000 起），**与 PSRAM heap 抢同一段地址**，等于把省下的空间又交回去。所以采用 `esp_partition_read`：内部走 spi_flash 临时映射，不占 PSRAM 地址。

### 4.2 分区表（`partitions_motonav.csv`）

32 MB 原本已排满（app0 直抵 coredump 再抵末尾），需把 app0 从 31.875 MiB 缩到 30.375 MiB（镜像仅 3.75 MB，余量巨大），末尾腾出 1.5 MiB：

```
# Name,   Type, SubType, Offset,    Size,      Flags
nvs,      data, nvs,      0x9000,   0x5000,
app0,     app,  factory,  0x10000,  0x1E60000,
coredump, data, coredump, 0x1E70000, 0x10000,
dogres,   data, 0x40,     0x1E80000, 0x180000,
```

- `nvs` 偏移与大小不变 → Preferences / BLE 绑定 / dialstyle 全部保留
- `dogres` 类型 `data`、子类型 `0x40`（自定义），1.5 MiB ≥ 实际 1,447,668 B
- 偏移 0x1E80000 按 64 KB 对齐，满足分区约束
- **改分区表后必须 `idf.py fullclean`**

### 4.3 数据格式（`tools/dog_frames.py --bin`）

裸二进制，头部 16 B：

```
offset 0   "DOG1"         4 B  magic
offset 4   W (uint16 LE)  2 B
offset 6   H (uint16 LE)  2 B
offset 8   frames (u8)    1 B
offset 9   fps (u8)       1 B
offset 10  reserved       2 B
offset 12  maxFrameLen    4 B  最大单帧 RLE 字节数（解码缓冲尺寸）
offset 16  palette        512 B  RGB565 × 256
offset 528 offs           (frames+1)×4 B  帧偏移，末项=总长
offset …   rle            N B
```

总 `16 + 512 + 100 + 1,447,044 = 1,447,672 B`。

脚本加 `--bin <path>`，与现有 `--out-dir` 互斥（走 bin 时不再生成 .h/.cpp）。

### 4.4 构建（根 `CMakeLists.txt`）

```cmake
# PLAN-024：狗帧数据放独立 data 分区，避免 1.38 MB rodata 挤压 PSRAM 可用量
esptool_py_flash_to_partition(flash "dogres"
    "${CMAKE_CURRENT_SOURCE_DIR}/main/app/resources/dog_frames.bin")
```

`idf.py flash` 会把它自动排进烧录列表，用户命令不变。

同时从 `main/CMakeLists.txt` 移除 `app/resources/dog_frames.cpp`，删除 `resources/dog_frames.{h,cpp}`。

### 4.5 运行时（`src/core/DogAnim.h`）

```cpp
static const esp_partition_t *dogPart = nullptr;   // 惰性查找
static uint8_t *dogFrameBuf = nullptr;             // maxFrameLen 的 RLE 缓冲（PSRAM）
static uint16_t *dogOut = nullptr;                 // 373×324 RGB565 解码目标（PSRAM）

bool mount();     // find_first(data, 0x40, "dogres") + 读头部校验 magic
bool decodeFrame(int i, uint16_t *dst);            // esp_partition_read 读第 i 帧 → RLE 解到 dst
void release();   // 释放 dogFrameBuf + dogOut
```

- 头部读一次并缓存，之后每帧 `esp_partition_read(part, offs[i], frameBuf, len)`
- `esp_partition_read` 单次 60 KB，spi_flash 40 MB/s → 约 1.5 ms，12fps（83 ms/帧）无压力
- 分区缺失或 magic 错误 → 页面显示 `NO DATA`，不崩

### 4.6 DogPage 适配

`DogPage::draw()` 里 `doganim::decodeFrame(idx, buf)` 替代原来解析 `dog_rle` 的路径；其余（12fps 相位、tap 暂停、滑动预渲染占位、离开释放）保持不变。

## 5. 收益

| 指标 | 现在 | 改后 |
|---|---|---|
| `.ext_ram.dummy` | 3.48 MiB | **约 2.10 MiB** |
| PSRAM total | 4,736,136 | **约 6,130,000** |
| 空载 free | 1,466,676 | **约 2.85 MB** |
| 栅格双缓冲后余量 | 25,908（失败） | **约 1.44 MB** |
| 导航期额外开销 | — | RLE 帧缓冲约 80 KB |

净释放 **约 1.30 MB**（1.38 MB rodata − 80 KB 帧缓冲），画质、字库、狗页全部不变。

## 6. 风险

| 风险 | 说明 | 对策 |
|---|---|---|
| 分区表改动 | 必须 fullclean，否则残留旧 partition-table.bin | 方案已注明；改后先 fullclean 再 build |
| 烧录多一个 bin | `esptool_py_flash_to_partition` 已并入 flash 目标 | 用户命令不变 |
| 分区读失败 | 分区不存在 / magic 不符 | 页面降级 `NO DATA`，不崩 |
| 每帧多一次 flash 读 | 60 KB × 12fps ≈ 720 KB/s | 远低于 flash 带宽；实测帧率确认 |
| 狗页与地图同时运行 | 帧缓冲 80 KB + 解码 236 KB | 改后余量 1.4 MB，不再冲突 |

## 7. 改动清单

| 文件 | 改动 |
|---|---|
| `partitions_motonav.csv` | app0 缩到 0x1E60000，新增 dogres 0x180000 |
| `CMakeLists.txt`（根） | 新增 `esptool_py_flash_to_partition` |
| `main/CMakeLists.txt` | 移除 `dog_frames.cpp` |
| `tools/dog_frames.py` | 新增 `--bin` 输出 |
| `resources/dog_frames.bin` | 新增（1,447,672 B） |
| `resources/dog_frames.{h,cpp}` | 删除 |
| `src/core/DogAnim.h` | 改为分区读取 + RLE 解码 |
| `src/ui/pages/DogPage.h` | 适配 decodeFrame 接口 |

## 8. 验收点

1. `idf.py fullclean` 后编译通过，`build/flasher_args.json` 含 4 个 bin（bootloader / partition-table / app / dogres）。
2. 开机 `$MEM`：`total` 应从 4,736,136 升到 **约 6.1 MB**，`free` 约 **2.85 MB**。
3. 接 App 发起导航：`RASTER alloc need=720000 free=… largest=…` 成功，画面进入地图，不再出现 `front fail`。
4. 导航中 `$MEM`：`free` 仍 ≥ 1.0 MB。
5. 第 8 页：动画 12fps 流畅、tap 暂停、离开后 `$MEM` 回升约 300 KB。
6. 滑动换页、切表盘、音乐页无回归。
7. 未烧 dogres 时（故意只烧 app）第 8 页显示 `NO DATA`，不崩。

## 9. 备选（若不接受改分区）

按「代价从低到高」：

| 方案 | 释放 | 损失 |
|---|---|---|
| `iconBuf` 惰性分配 | 259 KB | 无（首次画图标多几十毫秒） |
| `imgs[13]` 惰性分配 | 208 KB | 无 |
| 狗帧 256→128 色 | 380 KB | 轻微色带（PSNR 39→约 33） |
| cn24 字表 3732→1500 字 | 680 KB | 生僻字不显示 |

前两项合计 467 KB，可让双缓冲稳定通过，但余量仅约 250 KB，后续再加功能仍会撞墙。
