# PLAN-031 小财犬动画表盘

| | |
|---|---|
| **日期** | 2026-12-04 |
| **状态** | 待验收 |
| **级别** | A（新表盘、Flash 资源分区、运行时资源生命周期） |
| **台账** | T-031 |

## 1. 目标与验收标准

基于 `C:/Users/hudejie/Downloads/解包资源/解包资源/小财犬` 中的小财犬素材，新增一个主页可循环选择的动画表盘。动画只在该表盘可见时播放；离开表盘或开始导航时释放 PSRAM 缓冲，避免影响地图分配。

验收：主页点击循环可选择新表盘；小财犬 24 帧约 12 fps 连续播放；时间、状态栏正常；离开表盘/进入导航时释放动画缓冲；数据分区缺失或校验失败时安全降级；其余表盘、导航、地图及 NVS 设置无回归。

## 2. 现状与已知成本

- 源素材为 24 张 388×331 RGBA PNG。项目已有 `tools/dog_frames.py` 转换器：联合裁切、alpha 预乘黑底、共用 256 色 RGB565 调色板并 RLE。
- 为适配表盘中央角色尺寸并降低资源，转换器增加 `--scale` 参数。首版为 0.42；按用户反馈放大至当前 `--scale 0.50`：输出 186×162，DOG1 bin 408,846 B，最大单帧 RLE 17,266 B，单帧 RGB565 输出缓冲 60,264 B。512 KiB 分区仍余 115,442 B。
- 旧 T-018 将完整尺寸 1.38 MiB RLE 编入 app `.rodata`，会挤占 PSRAM/DROM 共用窗口，并额外需要约 236 KiB 单帧 PSRAM 缓冲。T-018 已因内存余量撤销；本方案缩至目标显示尺寸并独立存放 Flash。
- PLAN-024 已验证避免 `.rodata` 的路线：RLE bin 单独放入 Flash `dogres` 分区，运行时 `esp_partition_read` 按帧读取；该分区方案此前因整页狗功能取消而未实施。
- 当前主页为全屏 framebuffer 绘制；动画目标 12 fps 时仍需整帧刷新，需由用户真机确认实际帧率。
- 当前表盘 0–8，编号 8 为渐变速度表盘；本任务新增编号 9，`DIAL_COUNT=10`，不新增页面或导航槽位。

## 3. 设计

```text
PNG 24 帧
  └─ dog_frames.py --scale 0.50 → 256 色 RLE bin (408,846 B)
                         └─ Flash dogres 数据分区
                              └─ esp_partition_read 当前压缩帧
                                   └─ PSRAM RLE/输出缓冲（按需分配）
                                        └─ 主页动画表盘 12 fps
```

- 分区：保持 NVS 起址和大小不变；app0 从 31.875 MiB 缩至 31.375 MiB；coredump 移至 app0 之后；新增 512 KiB `dogres` 分区（大于当前 399 KiB bin，剩余约 112 KiB）。32 MiB Flash 空间闭合，固件镜像仍远小于 app0 容量。
- 生成格式沿用既有 DOG1 bin（16 B 头、RGB565 调色板、25 项帧偏移和 RLE 数据），不把帧数组编译为 `.rodata`。
- CMake 将 bin 烧录目标绑定到 `dogres` 分区。
- 新增 `DogAnim` 运行时：查找分区、校验 magic/尺寸/帧数/偏移范围；选择表盘时按需申请 4 KiB 内部 RAM 读取块和 186×162 RGB565 PSRAM 输出缓存（约 59 KiB）；RLE 分块解码，避免 flash 读直接申请大块临时 DRAM；退出/导航/睡眠时释放；任一步骤失败则显示资源不可用提示，不崩溃。
- 新增 `DIAL_DOG=9`，主页点击循环及 `#DIAL,9` 可选；旧速度表盘 8 不变。NVS 范围扩为 0–9。
- 增加 NVS `dialrev=1` 消除编号重用歧义：旧 `dialstyle=10` 迁移为速度表盘 8，旧 8/9（已移除的橙/绿大字）迁回经典 0；新 schema 的 9 才表示小财犬。旧 BLE `#DIAL,10` 继续作为速度表盘 8 的兼容别名。
- 使用黑底 AOD 视觉作为参考：中心动画犬，时间数字置于其两侧/上方；状态栏仍由现有 `drawStatus()` 绘制。静态底图若采用 PNG 转换，必须在资源预算中单独计量，避免把固定时间预览图直接当作动态表盘。
- 不改 `cn_assets.cpp` 和纵向页面导航；不改 BLE 协议结构。

## 4. 改动清单

| 文件 | 变更 |
|---|---|
| `partitions_motonav.csv` | 缩小 app0、移动 coredump、增加 dogres 数据分区 |
| 根 `CMakeLists.txt` | 将资源 bin 安排到 dogres 分区烧录 |
| `main/app/resources/dog_frames.bin` | 从现有 PNG 转换生成，约 399 KiB |
| `main/app/src/core/DogAnim.h` | 新增分区读取、DOG1 校验、按需 PSRAM 缓冲及 RLE 解码 |
| `main/app/src/pages/dials/DialDog.h` | 新增动画表盘绘制与帧时序 |
| `DeviceContext.h` / `HomePage.h` | 编号 9、接入绘制和重绘节奏 |
| `MotoNav.ino` / `FunctionDeclarations.h` / 命令路径 | NVS schema 迁移、进入导航/离开表盘/睡眠时资源释放 |
| `TASKS.md` / LOG / 当日流水 | 记录实施和待验收 |

## 5. 风险与边界

- 改分区表必须由用户本地执行 `idf.py fullclean` 后重新配置、构建和烧录；保持 NVS 地址 `0x9000/0x5000` 不变以保留 BLE 绑定和偏好。
- `dogres` 缺失、旧分区表、bin 未烧录或头部校验错误需优雅降级。
- 动画激活期间约占 59 KiB PSRAM + 4 KiB internal RAM；必须在开始地图分配前释放，分配失败不得污染全局 heap。Flash 按 4 KiB 块读取 RLE，避免一次读取到 PSRAM 触发同尺寸内部临时缓冲。
- QSPI 完整 framebuffer 刷新可能比解码更耗时；12 fps 是目标，不承诺未经真机测量的帧率。
- 静态底图/装饰资源只加入确有必要的部分；禁止将 `.fprj` 预览整图（含固定时间）作为动态表盘底图。

## 6. 实施步骤与验证

1. 生成 DOG1 bin，核对 24 帧、186×162、偏移单调性、最大 RLE 帧长和总尺寸小于分区容量。
2. 配置 partition table 与 flash 资源目标；静态核对分区地址连续、对齐及 32 MiB 结束地址。
3. 实现 `DogAnim` 分区校验/按需分配/解码/释放和 `DialDog` 绘制，检查每帧输出像素数与边界保护。
4. 接入表盘编号 9、NVS、点按循环及导航前释放；搜索资源符号和编号零残留。
5. 做资源包逐帧解码/长度边界校验、分区表生成校验、`git diff --check` 与静态检查；不代用户编译/烧录。
6. 用户本地 `idf.py fullclean`、build、flash/monitor；验收帧率、内存、进入导航时地图缓冲分配及无回归。

## 7. 回滚

删除 DIAL_DOG/DogAnim/DialDog 与资源烧录规则；恢复原 app0/coredump 分区表并 fullclean 重建。NVS 偏好中编号 9 若在回滚后读取，将经原有范围校验回到有效旧表盘；NVS 区域本身不移动。
