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
