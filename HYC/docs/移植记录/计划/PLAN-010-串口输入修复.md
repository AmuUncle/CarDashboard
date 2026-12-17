# PLAN-010 串口输入修复（USB Serial/JTAG）

状态：待验收  
验收：待验收  
最后更新：2026-12-17

## 目标

修复 HYC/figOS 在原生 USB Serial/JTAG 口上命令输不进去的问题，使串口命令（含 `$MEM`、`heap`、`version`）可正常输入、回显并执行。

## 根因

- figOS 的 console 任务用 LL 直接轮询 USJ 的 RX FIFO（`usb_serial_jtag_ll_read_rxfifo`），没有安装 USJ driver，也没有 ring buffer。
- MotoNav 在同一颗芯片、同样的 IDF 5.5.6 上，用 `usb_serial_jtag_driver_install` 让 ISR 把 RX 字节搬进 ring buffer，再非阻塞读取；输入因此可用。
- `sdkconfig` 中 `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`，USJ 是系统 console；figOS 原注释刻意"no USB driver"以规避双核 logging 死锁，但代价是 RX 无人接管。

## 范围

- `components/figos/core/console.c`：
  - `console_start()` 安装 USJ driver（仅 RX；TX 仍走 VFS no-driver，**不**调用 `usb_serial_jtag_vfs_use_driver`，保持双核 logging 不死锁）。
  - 输入改走 `usb_serial_jtag_read_bytes()` 非阻塞读；driver 安装失败时回退到原 LL 轮询。
  - 补键盘回显、退格处理、`> ` 提示符；`\r` 与 `\n` 都当回车，CRLF 只算一次。
  - 保留 `improv_feed`、`handle` 与全部命令注册逻辑不变。
- `sdkconfig`：不改。USJ 已是主 console，line-ending 保持现状。
- `hyc_diag` / `$MEM`：不改。
- 主机模拟器：不编译 `console.c`（用 `tools/host/src/board_host.c` 的 `console_start`），不受影响。

## 不做

- 不新增 UART0 输入（monitor 接的是原生 USJ，不是 UART0）。
- 不调用 `usb_serial_jtag_vfs_use_driver`（避免 logging 死锁）。
- 不改 UI/页面、不改命令注册机制、不碰 BLE/语音。
- 不编译、不烧录、不 git 提交（除非用户当轮明确授权）。

## 阶段

| 阶段 | 内容 | 状态 | 验收 |
|---|---|---|---|
| 1 | 对比 MotoNav 与 figOS 输入机制 | 已完成 | 是 |
| 2 | 改造 `console.c`（USJ driver RX + 回显 + CRLF） | 已完成 | 是 |
| 3 | 静态检查 + 主机兼容核对 | 已完成 | 是 |
| 4 | 用户本地 build/flash 后串口实测 | 未开始 | 否 |

## 验收标准

- monitor 接原生 USB Serial/JTAG，开机后能看到 `> ` 提示符。
- 输入字符有回显；退格可删除。
- 输入 `version`、`heap`、`$MEM` 均有 `@OK` 响应。
- `\r` 与 `\n` 两种回车都能提交命令。
- 双核同时 logging 不冻结任务（未把 TX 切到 driver）。
- 现有命令无回归。

## 记录

- 2026-12-17：确认根因（LL 裸读 RX FIFO 无驱动接管），参考 MotoNav 制定计划并获用户授权修改 `console.c/.h` 与 `sdkconfig`。
- 2026-12-17：完成 `console.c` 改造；未编译、未烧录、未提交。等待用户本地实测。
