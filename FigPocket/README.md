# FigPocket（口袋游戏机）

基于 figOS 的精简固件，面向 Waveshare ESP32-S3-Touch-AMOLED-1.75C（466×466 圆屏）。
开机直接进入 **apps 面板（launcher 即根界面）**，没有表盘、时间显示、设置 app、下拉快捷设置、语音、蓝牙、导航、开机 splash、机器人屏保与手势教程。

## 包含的应用（7 个）

| app | 显示名 | 说明 |
| --- | --- | --- |
| `pomodoro` | 番茄钟 | 专注/休息循环、通知与提示音；息屏时由 ongoing 活动保持倒计时 |
| `tiles` | 2048 | 2048 拼接游戏 |
| `tiltmaze` | 倾斜迷宫 | 依靠 IMU 倾斜控球 |
| `cup` | 水杯 | 水杯液面与惯性效果 |
| `game24` | 24点 | 24 点算数游戏 |
| `magicfish` | 小鱼 | 水族箱小鱼动画，长按选 1/2/3 条鱼 |
| `robot` | 机器人 | 表情机器人 |

保留：通知卡片、底部键长按电源菜单（锁定/重启/关机）、双击息屏、自动息屏与调暗、安全模式/恢复界面、事务型存储。

## 目录结构

- `components/figos/`：figOS 内核与系统 UI（core / ui / sys / include）
- `apps/`：上述 7 个应用
- `main/`：入口 `main.c`，注册 7 个 app 后调用 `fig_run()`
- `res/icons/`：应用图标源图（供 `tools/gen-res-icons.py` 使用）
- `tools/host/`：宿主机模拟器 harness（`make test` 跑场景与金样对比）

## 构建 / 模拟

```sh
# 固件（ESP-IDF 5.5.x）
. ~/esp/esp-idf/export.sh && idf.py build

# 模拟器（无需 ESP-IDF；Windows 需 MSYS2 clang64 + SDL2）
bin/figos doctor
bin/figos sim                # 交互式窗口
bin/figos sim --headless     # 无窗口，用 bin/figos dev 驱动
bin/figos lint               # 规范检查
bin/figos check --quick      # lint + 静态 RAM + 各 app 场景

# 宿主机测试（含 3 个核心场景：boot / controls / screen-off 及金样对比）
cd tools/host && make test
```

## 与 HYC 的主要差异

- 根界面由表盘改为 `FIG_SCREEN_LAUNCHER`（`sys/launcher.c`，`.time = false`）
- 删除语音（esp-sr）、蓝牙（NimBLE + BLE 远程日志）、导航/天气/巡航/呼叫/麦克风权限、表盘与小组件、设置 app、快捷设置、手势教程、开机 splash、机器人闲置屏保、wasm/installable apps
- `partitions.csv` 去掉 `model` 与 `figstore`，`storage` 扩为 8.5 MiB
- `sdkconfig.defaults` 去掉 BLE / esp-sr / USER_BG / MANUAL_TIME / 32-bit flash 映射；`CMakeLists.txt` 排除 `bt` 与网络组件
- `fig_ongoing_*` 独立为 `sys/ongoing.c`，在 launcher 图标上显示运行进度环
- 修复：对话框打开首帧不进入未变化探测（避免半透明对话框图标闪一帧），对话框存在时不走局部 moving-part 重绘
