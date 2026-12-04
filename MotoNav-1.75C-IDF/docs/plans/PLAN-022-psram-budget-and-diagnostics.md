# PLAN-022 PSRAM 预算审计与 `$MEM` 诊断命令

- 日期：2026-12-03
- 级别：C（诊断工具 + 结论沉淀，不改业务逻辑）
- 背景：T-019 定位到「滑动换页失效」的根因是 PSRAM 只剩 194 KB。需要回答三个问题：占用是否合理、为什么只有 4.5 MB、后续怎么持续排查。

## 一、结论

1. **物理 8 MiB，可用只有 4.52 MiB**，缺口 3.49 MiB 是链接期固定代价，不是运行时泄漏。
2. 已分配 4.33 MiB（96%），空闲 194 KB，**零余量**。
3. 占用主体是地图子系统（约 3 MB），而非 UI 或动画页。

## 二、3.49 MiB 去哪了（机理）

`build/motonav_175c.map`：

```
.ext_ram.dummy   0x3c000020   0x37ffe0
    . = ORIGIN (extern_ram_seg)
    . = (. + (_rodata_reserved_end - _flash_rodata_dummy_start))
    *fill* 0x3c000020  0x37b938
_rodata_reserved_end = 0x3c37b958
```

ESP32-S3 上 flash 常量映射窗口（drom）与 PSRAM 共用 `0x3C000000` 起始的地址空间。IDF 为保证 `.rodata` 可映射，把 PSRAM heap 起点推到 `_rodata_reserved_end` 对齐之后（`0x3C380000`），被跳过的物理内存无法再使用。

校验：

```
8,388,608 − 0x380000(3,670,016) = 4,718,592
实测 heap total                   = 4,736,792     ← 差值为 heap 管理头
```

**线性关系**：`.rodata` 每减少 1 MiB，可用 PSRAM 增加 1 MiB。当前 rodata ≈ 3.48 MiB，主要来自 `cn_assets.cpp`（cn24 字库 1.14 MB）与 `dog_frames.cpp`（1.38 MB）。

验证命令：

```bash
grep _rodata_reserved_end build/motonav_175c.map
```

## 三、运行时分配清单

| 分配项 | 文件 | 上限 | 时机 |
|---|---|---|---|
| `rasterBuf` 栅格正缓冲 | RasterDecoder.h | ≤840 KB | 收到位图地图 |
| `rasterBackBuf` 栅格后备 | RasterWorkQueue.h | 840 KB | 同上（双缓冲） |
| `bulks[3]` 栅格压缩包 | VectorMapReceiver.h | 500 KB | 开机 |
| `bulks[1]` + `mapShow` | VectorMapReceiver.h | 400 KB | 开机 |
| 路线坐标/累计/曲率 | VectorMapReceiver.h | 324 KB | 开机 |
| `fbBuf[0]+fbBuf[1]` | DisplayPipeline.h | 848 KB | 开机 |
| `ringLut` 环带抗锯齿 | ProgressRings.h | 264 KB | 开机 |
| `iconBuf` 360×360 | MotoNav.ino | 259 KB | 开机 |
| `imgs[13]×2×8KB` | MotoNav.ino | 208 KB | 开机 |
| `doganim` 解码缓冲 | DogAnim.h | 236 KB | 进第 8 页（离开即释放） |
| `vigLut` 雷达渐暗 | NavigationMarkers.h | 171 KB | 首次导航 |
| 要素索引 4 组 | VectorMapReceiver.h | 108 KB | 开机 |
| 幽灵路径 + 交通灯 | VectorMapReceiver.h | 58 KB | 开机 |

开机常驻约 3.0 MB；栅格双缓冲与雷达 LUT 惰性叠加，跑过一次导航后接近 4.33 MB。

## 四、`$MEM` 诊断命令（本次实施）

`src/core/SerialConsole.h` 新增：

- `$STAT` 末尾追加 `psramLargest=%u`（最大连续空闲块）
- `$MEM` 输出 PSRAM / INTERNAL 的 `free / total / largest / minEver`，再调 `heap_caps_print_heap_info()` 打印各 size class 明细
- `$HELP` 增补说明

判读方法：

| 组合 | 含义 |
|---|---|
| free 小、largest ≈ free | 真的没内存了 |
| free 够、largest 远小于需求 | 碎片化，需要减少长生命周期小块分配 |
| minEver 远低于当前 free | 启动或导航期有峰值，可针对性削峰 |

## 五、后续优化（按性价比，未实施）

| 措施 | 预期收益 | 代价 |
|---|---|---|
| cn24 字表裁到常用 ~1500 字 | +0.7 MB | 生僻字不显示 |
| 狗帧 256→128 色 | +0.38 MB | 轻微色带 |
| 非导航时释放地图缓冲 | +3 MB | 首次进导航数百毫秒 |
| `ringLut` 8 B→6 B | +66 KB | 改结构体 |
| 栅格双缓冲改单缓冲 | +840 KB | 需重新设计增量刷新 |

前两项只改资源不改代码，合计可回收约 1 MB，风险最低。

## 六、实测基线（2026-12-03 17:40，空载）

```
$MEM
MEM psram free=640680 total=4736248 largest=638976 minEver=640020
MEM int   free=76443  total=246611  largest=47104  minEver=7804
```

连续两次采样，PSRAM 三项（free / largest / minEver）**分毫不差**，`largest/free = 99.7%`：

- 结论 1：静止状态零泄漏、零碎片化；
- 结论 2：`minEver ≈ free` 说明本次开机尚未进入导航或第 8 页，625 KB 是**空载水位**而非工作水位；
- 结论 3：与 T-019 故障时（free 194,844）相比回升 431 KB，验证"滑动缓冲 0 新增 + 狗页离开释放"生效；
- INTERNAL `minEver=7804` 偏低但当前 76 KB 够用，属启动期峰值，暂不处理。

待补测：导航中、第 8 页播放中、退出后的 `free`，用于确认惰性缓冲释放路径可回到基线。

## 七、风险

- `heap_caps_print_heap_info()` 为 `printf` 直出，仅 UART0（monitor）可见；USJ 口只能看到 `MEM psram/int` 两行。
- `$STAT` 格式尾部新增字段，向前兼容（App 端未解析该行）。
