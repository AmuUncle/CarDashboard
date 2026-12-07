# 任务台账（TASKS）

> 所有任务的状态跟踪与验收结论的唯一事实源。
> 状态流转：`讨论中 → 方案确认 → 实施中 → 待验收 → 已完成`（另有 `已取消`）。
> 规则见根目录 `DEV-WORKFLOW.md`。

| ID | 日期 | 任务 | 级别 | 方案/记录文档 | 状态 | 验收结论 |
|---|---|---|---|---|---|---|
| T-001 | 12-01 | 汽车化改造：开机图 + 拟物表盘 + 抗锯齿 + 状态栏精简 | A | LOG-2026-12-02-car-conversion.md | 已完成 | 烧录通过，效果符合预期 |
| T-002 | 12-02 | 四款可切表盘 + 设置页 + NVS + BLE #DIAL | A | LOG-2026-12-02-car-conversion.md | 已完成 | 烧录通过，四款切换/持久化正常 |
| T-003 | 12-02 | 表盘顶部黑块排查与修复（drawStatus/TouchLockBadge/arcSpan 三处） | B | LOG-2026-12-02-car-conversion.md §二 | 已完成 | 烧录通过，黑块消失 |
| T-004 | 12-02 | 开机效果优化：等待弧 + 5s 最短 + BLE 并行 + 等校时退出（5~30s）+ 配对码显示 | A | LOG-2026-12-02-car-conversion.md §二 | 已完成 | 烧录通过，校时链路闭环 |
| T-005 | 12-02 | 开机等待弧上移 50px（y 424→374） | C | 流水日志 2026-12-02 | 待验收 | 待烧录确认与图片重叠效果 |
| T-006 | 12-02 | 建立开发流程规范与文档体系 | B | DEV-WORKFLOW.md | 已完成 | 用户确认 |
| T-007 | 12-02 | 全局串口日志模块（四级日志+NVS 持久化）与串口命令（$LOG/$REBOOT/$OFF/$BT/$STAT/$HELP） | A | docs/plans/PLAN-009-serial-log-console.md | 待验收 | 实施完成；串口输入口待用户环境确认后关闭 |
| T-008 | 12-02 | 参考 electric-pocket-watch 扩充 3 款指针表盘（罗马/阿拉伯/黑盘，4→7 款） | A | docs/plans/PLAN-010-pocket-watch-dials.md | 已完成 | 12-02 15:46 用户验收通过（7 款均可） |
| T-009 | 12-02 | App 定时推送 GPS 速度 + 位置，板子接收（防抖 + 心跳 + 锁屏可用），款3/4/5/6 显示速度 | A | docs/plans/PLAN-011-gps-telemetry.md | 已完成 | 12-02 16:25 用户验收通过（含锁屏后台、匀速心跳、回归项） |
| T-010 | 12-02 | 新增三款独立源码表盘（极简黑盘/橙扇大数字/绿大数字，7→10 款，图4 彩虹数字钟暂不做） | A | docs/plans/PLAN-012-three-independent-dials.md | 待验收 | 实施完成（12-02 16:35），待烧录验收 |
| T-011 | 12-02 | 移植中文点阵字体工具链（PC 生成脚本 + 板端消费层，3500+symbols 全量，只文字不做图片） | A | docs/plans/PLAN-013-cn-font-toolchain.md | 已完成 | 12-03 14:06 用户确认工具链通过（经 T-012 字体展示页中文五档验证，原设置页验收点已随 T-012 移除） |
| T-012 | 12-03 | 移除表盘设置页 + 新增字体展示页（中英文各字号，复用 page4 槽位） | B | docs/plans/PLAN-014-font-gallery-page.md | 已完成 | 12-03 14:05 用户验收通过（文字展示正常） |
| T-013 | 12-03 | UI 框架骨架：ui::Painter 绘制门面 + ui::Page 基类 + ui::PageRegistry 注册表（渐进迁移，先骨架零行为变更） | A | docs/plans/PLAN-015-ui-framework-skeleton.md | 已完成 | 12-03 用户反馈「编译通过」，画面零变化（骨架零行为变更）；验收通过 |
| T-014 | 12-03 | 迁移批 1：字体展示页（page4）改为 ui::Page 子类样板，renderPage 走 uiPages.draw，确立后续迁移范式 | A | docs/plans/PLAN-016-migration-batch1-font-gallery.md | 已完成 | 12-03 14:57 用户验收通过（编译通过 + 字体页画面正常 + 滑屏正常 + 无回归） |
| T-015 | 12-03 | 新增两个绘制 API 测试页（page5 文字+线条 / page6 图形+图片），覆盖 Painter 全部 24 接口，扩展纵向导航 0→3→4→5→6→0 | B | docs/plans/PLAN-017-drawing-api-test-pages.md | 待验收 | 12-03 实施完成，静态自检全过（24 API 覆盖/命名空间/导航闭合/圆形安全区/ringBand 半径修正）；待烧录确认编译 + 5 页滑屏 + 各 API 效果 + 无回归 |
| T-016 | 12-03 | 新增 page7 拟真指针时钟页（ui::Page 机制：刻度+阿拉伯数字+锥形时分针+红扫秒针+星期日期窗），扩展 Painter 抗锯齿指针 API，纵向导航扩到 6 页 | A | docs/plans/PLAN-018-classic-watch-page.md | 待验收 | 12-03 实施完成，静态自检全过（扫秒 tick/framebuffer 修复/星期算法验证/导航闭合）；待烧录确认编译 + 6 页滑屏 + 时钟效果与日期 + 无回归 |
| T-017 | 12-03 | 分区表单 app 化：删 otadata/app1/ffat，app0 扩为 31.875 MiB `factory` 单槽（nvs 与 coredump 不变） | A | docs/plans/PLAN-019-single-app-partition.md | 待验收 | 12-03 代码改动 + 静态验证已完成（gen_esp32part.py 实跑：app0 factory 32640K、nvs/coredump 不变、sdkconfig 无需改、业务代码零 OTA/FAT 依赖）；16:57 用户明确「不需要你编译」，fullclean/build/flash 由用户本地执行；待烧录结论 |
| T-018 | 12-03 | 新增 page8 招财犬动画页：24 帧小财犬素材转 256 色 RLE（1.38 MiB）编进 app0，PSRAM 解码 12fps 循环 + tap 暂停；导航扩到 7 页 | A | docs/plans/PLAN-020-dog-anim-page.md | 待验收 | 已取消 | 12-03 18:40 用户决定「不搞了，移除 DogPage 整个」，功能整体回退删除（DogPage.h / DogAnim.h / dog_frames.bin / dogres 分区 / 全部 page8 引用）。rodata 因此少 1.38 MB，PSRAM 可用量反而回升，导航缺口应一并解决 
| T-019 | 12-03 | 回归修复：滑动换页失效（能点不能滑）。根因 PSRAM 只剩 194KB，slidePrepare 申请 2×434KB 必失败；改为借用 fbBuf[1] 存旧页 + 原地合成，0 新增内存；招财犬缓冲离开页面即释放 | B | PLAN-021-slide-single-buffer.md | 已完成 | 12-03 实施完成，静态自检通过（原地合成 memmove 防重叠、slideFbFixed 生命周期闭环、信号量配平、preview 不抢内存）；待烧录确认滑动/点击/狗页/切表盘无回归；12-03 17:54 用户反馈滑动恢复、无拖影，验收通过 |
| T-020 | 12-03 | PSRAM 占用审计 + 新增 `$MEM` 诊断命令（`$STAT` 追加 psramLargest，`$MEM` 输出 free/total/largest/minEver + heap_caps_print_heap_info 分档明细）。审计结论：物理 8 MiB 中 3.49 MiB 被 `.ext_ram.dummy`（flash rodata 映射区）永久占用，可用 4.52 MiB、已用 4.33 MiB | C | PLAN-022-psram-budget-and-diagnostics.md | 待验收 | 12-03 实施完成，静态自检通过（类型匹配、头文件显式引入、$STAT 尾字段向前兼容）|
| T-021 | 12-03 | 回归修复：T-019 原地合成导致滑动满屏拖影。根因 `fb` 与 `slideNew` 同块，合成写入抹掉新页并逐帧累积；改为每帧合成前 `renderPage` 重建新页，0 新增内存 | B | PLAN-021（第 6 节） | 已完成 | 12-03 实施完成，静态自检通过（变量作用域、renderPage 前置于 slideCompose、preview 无副作用、p=full 边界闭合）；待烧录确认拖影消失 + 帧率；12-03 17:54 用户反馈拖影消失，验收通过（已被 T-022 三缓冲方案取代） |
| T-022 | 12-03 | 拖影二次修复：① 纵向逐行 memmove 跨行重叠污染（dragSign<0 且 p>H/2 时读到已覆盖行）② fb 与 slideNew 始终同块。改三缓冲：新增 434KB `slideOut` + `flushSrcOverride`，纵向两遍扫描，旧页区边界修正；分配失败自动降级原地合成 | B | PLAN-021（第 7 节） | 已完成 | 12-03 实施完成，静态自检通过（三块职责分离、令牌 take/give 配平、teardown 三路径覆盖、降级不失败、p=0/p=H 边界）；待烧录确认上下左右滑动无残影；12-03 17:54 用户烧录反馈「不存在拖影了」，验收通过 |
| T-023 | 12-03 | **导航/巡航无法启动（用户实测）**。根因链：栅格双缓冲分配失败 → `queueRasterWork` 返回 false → `handleBulk` 回 `N,3,id` → App 收不到地图确认、不发 `#NAV` → `inNav` 未置位。实测 `need=720000`（地图 1200×1200）、`largest=1441792` 仅比双缓冲需求 1440768 多 1 KB | A | PLAN-023-raster-dynamic-alloc.md | 待验收 | 12-03 18:15 栅格改按实际尺寸惰性分配（只省 281 KB，实测不足以解决）；18:30 补丁：`rasterEnsure` 改为两块都拿到才提交、失败整体回滚（原实现 back 成功 front 失败时白占 720 KB，free 掉到 745 KB 且不回升），失败日志补 free/largest。**容量缺口由 T-024 解决** | ｜ 12-03 18:40 狗页整体移除（T-018 取消），rodata 少 1.38 MB，PSRAM 可用量预期从 4.74 MB 回到约 6.13 MB，本缺口预计随之消除；待烧录后用 `$MEM` 看 total/free 与 `RASTER alloc need=` 确认 
| T-024 | 12-03 | PSRAM 容量根治：把 1.38 MB 狗帧从 `.rodata` 搬到独立 data 分区 `dogres`（0x180000），运行时用 `esp_partition_read` 按帧读（不用 mmap，避免抢 DROM 窗口）。链接脚本证实 `.ext_ram.dummy` = flash text+rodata 体积，关 `CONFIG_SPIRAM_RODATA` 拿不到任何地址空间 | A | PLAN-024-dog-frames-out-of-rodata.md | 方案确认 | 已取消 | 12-03 18:40 改为直接整体移除狗页（见 T-018），比搬分区更彻底；分区表已回退为 nvs+app0(31.875 MiB)+coredump，根 CMakeLists 的 dog bin 烧录逻辑与 spi_flash 依赖已删 
| T-025 | 12-04 | 固件资源治理与显示/地图生命周期架构：关键资源检查与阶段诊断、显示刷新资源所有权、地图缓冲生命周期；热路径优化按测量结果决定 | A | docs/plans/PLAN-025-firmware-resource-architecture.md | 待验收 | P0/P1 实施和静态自检完成；未编译/烧录，待用户本地验收并提供阶段内存/帧耗时数据后决定 P2 |
| T-026 | 12-04 | UI 滑动切页帧率优化与耗时诊断：拖动帧合并、固定节奏、松手补间非阻塞 | B | LOG-2026-12-04-ui-slide-performance.md | 待验收 | P0/P1 实施与静态检查完成；未编译/烧录，待用户确认滑动流畅度、回弹/提交和 BLE 无回归，并提供 SLIDE PERF 数据 |
| T-027 | 12-04 | 移除字体展示/绘制测试/拟真时钟四页的固件入口和资源：源码保留，固件不注册/不包含/不链接；上下导航改为主页与 G 仪表两页 | B | LOG-2026-12-04-remove-demo-pages-from-firmware.md | 待验收 | 源文件与 cn_assets 生成字库保留；从导航、绘制调度、include 链和 CMake 字库资源中移除；静态检查完成，待用户本地构建/烧录确认 |
| T-028 | 12-04 | 新增纯速度表盘（当前编号 8）：宽扇环，速度 ≤80/≤120/>120 km/h 分别蓝/橙/红，中心速度、静态值重绘门控，保留原车速表 | A | docs/plans/PLAN-028-gradient-speed-dial.md | 待验收 | 初始编号 10，后由 T-030 调整为 8；卡顿/接缝反馈后改为最多 3 块大弧扇（≤90°/块），移除两端圆点；待确认视觉效果/耗时、速度超时、主页循环、#DIAL,8 与旧表盘回归 |
| T-029 | 12-04 | 增加串口速度模拟命令 `$SPEEP/$SPEED,<秒>,<目标>` 与 STOP：线性加速并保持，停止后恢复 BLE 实速 | B | LOG-2026-12-04-speed-simulation-command.md | 待验收 | 实施和静态检查完成；未编译/烧录，待验证 ramp/hold/stop 恢复、真实 BLE 更新暂存与输入边界 |
| T-030 | 12-04 | 移除 8 号橙色大字、9 号绿色大字表盘；渐变速度表盘迁为 8 号 | B | LOG-2026-12-04-remove-big-number-dials.md | 待验收 | 两个表盘源码与固件入口移除，旧 NVS 10 迁移至新 8，旧 `#DIAL,10` 保留别名；静态检查通过，待本地构建/烧录验收 |
| T-031 | 12-04 | 新增小财犬动画表盘（编号 9）：24 帧缩放 256 色 RLE 放独立 Flash 分区，按需约 59 KiB PSRAM + 4 KiB internal 播放；导航前释放 | A | docs/plans/PLAN-031-dog-dial.md | 待验收 | 按用户反馈将素材放大至 186×162；DOG1 资源 408,846 B，512 KiB 分区余 115,442 B。分区表通过 IDF 分区生成器校验，逐帧 RLE 解码长度校验通过；未编译/烧录，待本地 fullclean/build/flash 后验收动画帧率、地图内存和旧表盘回归 |
| T-032 | 12-07 | 偶发「MAP MEMORY LOW」导航地图不显示（用户实测）。根因：`mapInit()` 一次性申请 1.49 MiB（21 块），任一块失败即全释放并把 `mapInitFailed=true` 永久锁死，直到断开/BLE `#C` 才经 `resetNavState` 复位 | C | 用户确认方案 A：失败可重试 | 待验收 | 12-07 已实施：去掉永久锁，改 2 秒节流重试（MapState.h 加 `lastMapInitAttempt`；VectorMapReceiver.h mapInit 去 `if(mapInitFailed) return false`、加节流判断、成功清标记）。静态自检通过（include 顺序/millis 回绕/状态闭环/ACK 语义）。待用户烧录实测复现：失败后应能自愈恢复地图，不再永久卡住 |
| T-033 | 12-07 | 巡航精简仪表界面：巡航不显示地图，改为深蓝科技风关键信息仪表（车速/限速/超速红环/弧光带/道路名/前方预警/巡航里程），只显示锁屏后稳定可得的数据，彻底不进 `drawMapFrame`。用户确认走 A 方案（接受替代：车道→预警、车道图/车模降级静态装饰、剩余里程时长改巡航语义）；中文路线改为**全量恢复字库 + 固件 cnText 直画**（非位图） | A | docs/plans/PLAN-034-cruise-minimal-dashboard.md | 待验收 | 12-07 已实施：固件恢复 cn_assets.cpp 编译+include 链（~1.1MB rodata，PSRAM heap 降至约 3.4MB，用户知悉接受）；DeviceContext 加 cruiseDistM/DurS/roadTxt/warnTxt；CommandReceiver 兜底前加 `#CN/#CW/#JL` 解析、#z,1 清零；NavigationPage 新增 drawCruiseDashboard() 并把 cruiseOn 分支提到 mapModeActive() 之前（根治巡航 mapInit）。App：NaviBridge 加 CLGeocoder 节流道路名 `#CN`、FacTypes 预警 `#CW`、mnCruiseInfo 里程 `#JL`。静态自检通过（命令前缀无冲突/strncpy 改 snprintf/坐标在圆内/cnText align 语义）。未编译未烧录，待用户本地验证 |
