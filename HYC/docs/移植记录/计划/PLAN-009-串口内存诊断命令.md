# PLAN-009 串口内存诊断命令

状态：待验收  
验收：待验收  
最后更新：2026-12-17

## 目标

在 HYC 中增加串口命令 `$MEM`，输入后输出详细内存使用情况，参考 MotoNav 的 `$MEM` 输出字段，但按 figOS/HYC 的控制台协议实现。

## 范围

- 新增 HYC 专用诊断组件 `components/hyc_diag/`
- 注册字面量命令名 `$MEM`，用户输入 `$MEM`
- 输出 PSRAM、internal 8-bit、internal DMA、internal 32-bit、RTC RAM 的关键指标
- 保留 figOS 现有 `heap` 命令，不修改 figOS 核心

## 不做

- 不做 `$MEMDUMP`
- 不改 figOS `console.c` / `os.c`
- 不迁移 MotoNav 的 `ResourceDiagnostics.h` / stage 状态机
- 不改 UI、页面、交互
- 不编译、不烧录、不 git 提交（除非用户当轮明确授权）

## 阶段

| 阶段 | 内容 | 产出 | 状态 | 验收 |
|---|---|---|---|---|
| 1 | 用户审核计划 | 审核通过 | 已完成 | 是 |
| 2 | 创建 `hyc_diag` 组件骨架 | `CMakeLists.txt` + 源码 + 头文件 | 已完成 | 是 |
| 3 | 实现内存指标采集 | free/total/largest/minEver | 已完成 | 是 |
| 4 | 实现格式化输出与命令注册 | `$MEM` 可调用 | 已完成 | 是 |
| 5 | 接入 HYC 启动流程 | `main.c` 初始化 | 已完成 | 是 |
| 6 | 静态检查与文档同步 | 源码/CMake/总表一致 | 已完成 | 是 |
| 7 | 用户本地 build/flash 后串口验收 | 实测输出 | 未开始 | 否 |

## 验收标准

- 串口输入 `$MEM` 输出：
  - PSRAM：`free / total / largest / minEver`
  - internal 8-bit：`free / total / largest / minEver`
  - internal DMA：`free / total / largest / minEver`
  - internal 32-bit：`free / total / largest`
  - RTC RAM：`free / total`
- 输出使用 `@OK MEM ...`，保持 figOS console 协议。
- 现有 `heap` 命令不受影响。
- 不改变 UI 行为。
- 用户本地编译、烧录后实测通过。

## 记录

- 2026-12-17：计划由用户指定并审核通过，开始实施。
- 2026-12-17：新增 `components/hyc_diag/`；注册字面量命令 `$MEM`，按 PSRAM / int8 / intDMA / int32 / rtc 输出指标；`fig_console.c` 与 `os.c` 未改。
- 2026-12-17：`main.c` 在 `fig_run()` 前调用 `hyc_diag_init()`，主 CMake 的 `REQUIRES` 加入 `hyc_diag`；主机 Makefile 仅对 `$(ROOT)/main/*.c` 注入空宏，避免引入设备专用 heap API。
- 2026-12-17：完成静态核对；未编译、未烧录、未 git 提交。等待用户本地 build/flash 后按验收标准实测。
