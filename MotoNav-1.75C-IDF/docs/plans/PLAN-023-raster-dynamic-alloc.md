# PLAN-023 栅格缓冲按实际尺寸分配（T-023 / T-024）

日期：2026-12-03 18:10
级别：A（动解码核心，必须真机验证）

## 1. 现象

用户烧录 T-018~T-022 版本后：

- 时间正常同步、正常走时，触摸、滑动都正常；
- **点「开始导航」和「巡航」后，圆屏画面完全没变化**（连大箭头都不出现）；
- `$MEM`：空载 `free=640,680 B`。

## 2. 根因链（算术 + 代码双重闭合）

```
RASTER_BUF_BYTES = ((1300+15)/16)² × 128 = 860,672 B          MapState.h:107
空载 free                                  = 640,680 B          实测
缺口                                       = 219,992 B

RasterWorkQueue.h:34
  if (!rasterBackBuf) rasterBackBuf = ps_malloc(RASTER_BUF_BYTES);
  if (!rasterBackBuf) return false;                             ← 必然失败

BulkReceiver.h:38-42
  if (!queueRasterWork(...)) { pendingAck = "N,3,id"; return; } ← 回「否定」

App 收不到 K,3,id → 地图未确认 → 不发起 #NAV
→ inNav 从未置位 → 屏幕完全不变
```

`inNav = true` 本身不分配内存，所以固件不崩、时间照走，只是永远走不到那一步。

**成因**：T-018 把 1.38 MB 狗帧编进 rodata，按「rodata 线性挤压 PSRAM」的规律
（PLAN-022 已用 map 文件验证），可用量从约 2.09 MB 掉到 626 KB，正好跨过 860 KB 这条线。

## 3. 方案

`RASTER_BUF_BYTES` 是按「最大 1300×1300」推出来的**上限**，但实际地图远小于此：

| 地图尺寸 | blocksWide | bytes |
|---|---|---|
| 1300×1300 | 82 | 860,672（当前固定值） |
| 768×768 | 48 | 294,912 |
| 512×512 | 32 | 131,072 |

改为**按 `next.bytes` 实际分配**，容量只增不减（避免尺寸抖动产生碎片）：

```cpp
bool rasterEnsure(size_t need);   // 两块各自保证 >= need，512 对齐，只增不减
```

`rasterAllocatedBytes` / 新增 `rasterBackBytes` 分别记录两块容量，交换时一起交换。

## 4. 改动清单

| 文件 | 位置 | 改动 |
|---|---|---|
| `MapState.h` | 107 | 注释改为「协议上限，非分配尺寸」，宏值不变 |
| `RasterDecoder.h` | 22 | `rasterAllocatedBytes` 初值 `RASTER_BUF_BYTES` → `0`；新增 `rasterBackBytes = 0` |
| `RasterDecoder.h` | 新增 | `rasterEnsure(need)`：两块各自惰性分配、512 对齐、只增不减、失败返回 false |
| `RasterDecoder.h` | 92-99 | VCE 压缩路径改用 `rasterEnsure(needed)`，去掉 `rasterAllocatedBytes == needed` 硬判定 |
| `RasterDecoder.h` | 177 | legacy 4 位路径改用 `rasterEnsure(legacyBytes)` |
| `RasterDecoder.h` | 222 | `canKeepRaster`：`== RASTER_BUF_BYTES` → `>= old.bytes` |
| `RasterDecoder.h` | 231-235 | 交换像素块时**一并交换两个容量变量**，删除 `rasterAllocatedBytes = RASTER_BUF_BYTES` 的固定重置 |
| `RasterDecoder.h` | 255 | `parseRaster` 分配改用 `rasterEnsure(next.bytes)` |
| `RasterDecoder.h` | 282 | `h.bytes <= RASTER_BUF_BYTES` → `<= rasterAllocatedBytes` |
| `RasterWorkQueue.h` | 34 | `queueRasterWork` 分配改用 `rasterEnsure(next.bytes)` |
| `VectorMapReceiver.h` | 31 | 删除开机预分配 `rasterBuf = ps_malloc(RASTER_BUF_BYTES)`（改惰性，直接省 840 KB） |
| `FpsSelfTest.h` / `RenderSelfTest.h` | 30 / 37 | `memset(rasterBuf, 0, RASTER_BUF_BYTES)` → 按 `rasterAllocatedBytes` 且判空 |

## 5. 内存预期

| 地图尺寸 | 改前（两块固定） | 改后（两块实际） | 释放 |
|---|---|---|---|
| 512×512 | 1,721,344 B | 262,144 B | **1.40 MB** |
| 768×768 | 1,721,344 B | 589,824 B | 1.08 MB |
| 1300×1300 | 1,721,344 B | 1,721,344 B | 0（退回原状） |

最坏情况（App 一直发 1300×1300）不改也不亏；常见尺寸直接释放 1 MB 以上，
导航与第 8 页可以共存，且不牺牲画质、不改分区表、不缺字。

## 6. 风险

| 风险 | 处理 |
|---|---|
| 容量变量与像素块交换不同步 → 越界或误判 | 交换处**成对交换**，静态自检覆盖所有赋值点 |
| 地图尺寸变大时需重建 → 短暂失败 | 重建前先 free 再 malloc，失败时 `return false`（回 `N` 而非崩溃）；容量只增不减，稳态后不再重分配 |
| legacy / VCE 路径尺寸是普通路径的 4 倍 | 统一走 `rasterEnsure`，上限校验仍用 `RASTER_BUF_BYTES` |
| 尺寸记录错导致 `canKeepRaster` 误判 | 改为比较 `old.bytes`（旧图实际占用），不再比较固定宏 |

## 7. 验收点

1. 接 App 发起导航 → **画面进入地图**，`inNav` 生效；
2. 巡航 `#z,1` → 进入巡航地图画面；
3. 串口出现 `RASTER alloc need=…` 日志，记录**实际地图尺寸**（关键：若 need 接近 860,672 说明 App 发的是满尺寸，本方案无效，需回退到资源瘦身）；
4. 导航中敲 `$MEM`，`free` 应比改前多 0.5~1.4 MB；
5. 地图缩放/刷新（尺寸变化）不崩、不黑屏；
6. 第 8 页动画、滑动、切表盘无回归。
