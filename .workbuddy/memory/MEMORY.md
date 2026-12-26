# CarDashboard 项目长期记忆

## 铁律（用户明令，不得违反）
- **助手不编译/不烧录/不提交/不激活环境**：只静态检查+工作区改动+文档；用户自行 build/flash/commit，报错贴日志。HYC/iOS 同。
- 颜色一律 RGB565；**每帧全清重绘** 60fps，禁局部擦除。
- 屏幕文字一律 cn24（`cnText*`），禁其它字体；缺字改 `tools/cn.conf` 重跑 `cn_assets.py`。HYC 中文必须 `FIG_TYPE_CN_*`（拉丁字体无中文→方块）。
- 绝对坐标命中必须 `antiBurnTouchCompensate` + `touchVectorToCanvas` 换算；仅位移判定可用原始坐标。
- 诊断日志：MotoNav 打点用 `Serial.printf`/`esp_rom_printf`，别用 ESP_LOGI；HYC 里 ESP_LOGI 可见。
- **App 中心手势定稿**：page0 上滑→4，page4 下滑→0，app 页(5~8)右滑→4；`FixedPageLayout::move` 不得破坏。
- 改 App 功能须同步 `MotoNav-1.75C-IDF/docs/APPS-应用功能清单.md`；流程：讨论→方案→确认→实施→验收；A/B 级写 PLAN，状态记 TASKS.md。

## MotoNav-1.75C-IDF（主固件，ESP32-S3 + IDF5.5.6，单 TU）
- 入口 app_main.cpp include MotoNav.ino，**头文件顺序敏感**；新函数声明进 `src/core/FunctionDeclarations.h`；跨文件 `extern`。
- 校时链路：BLE 连接→配对→发 `U,1`→App verified→`#TIME`→`homeClock.synced()`；阻塞绘制循环须调 `sendPendingAck()`+`pumpRx()`。
- 表盘 0~13 共 14 款（0经典 1数字 2运动 3速度 4罗马 5阿拉伯 6黑盘 7极简 8渐变速度 9招财犬 10 robot-face 11 halo 12 summer 13 驾驶员）；切盘=主页长按 650ms 选择器或 `#DIAL,n`；4/5/6 共用 `DialPocket`；加款=一个表盘头+HomePage 一个 case。
- 分区 32MB，nvs 0x9000/20K 永不移动；**改 CSV 必 fullclean**。**24 位 mmap 铁律**：需 mmap 的分区须 <16MB；`CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` 未开则 mmap 返回 INVALID_ARG。换模型必全量 flash。
- 巡航：`CRUISE_DEMO` 只定开机初始态；巡航页短按 BOOT 切 demo；主动退出见 PLAN-070。
- 屏保 `ScreenSaver.h` 必须 include 在 `PageNavigation.h` 之后；自动关机 `autoPowerOffSec`(NVS `autopoweroff`)、`#AUTOFF,n`；BLE 认证连接期间不关机。
- 离线语音 PLAN-077：vendor 保留 `espressif__` 前缀、`idf_component.yml`→`.vendored`；feed/fetch 钉 core1 prio5；命令不驱动业务，只显示胶囊 3s。
- iOS：`BleLink.send()` 按前缀去重，结束巡航先 `send("C")` 再发 `#z,0`（否则 `#z,0` 被吞）；新 Swift 文件须在 `project.pbxproj` 注册四处。

## HYC（figOS 移植固件，32MB 波浪屏；关键细节查 docs/移植记录/计划/PLAN-NNN）
- 状态总表 `docs/移植记录/计划/计划总表.md`。表盘 18 项（4 原有 + mn0~mn13，mn3/mn8 隐藏占位）；六款盘只改 `face.c`；`F_MN4=8`；`draw_mn_dial` 显式传索引。
- PLAN-018 资源内嵌 `dial_bank.bin`（`EMBED_FILES`，用 `CMAKE_CURRENT_LIST_DIR`）。
- PLAN-019 语音：model 0x1a80000/0x380000；开机音量 0（NVS `vol` 会覆盖）；sdkconfig 需 `IDF_EXPERIMENTAL_FEATURES` + `BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`。
- 长跑崩溃已修（`text.c`）：`#define STBTT_assert(x) ((void)0)`；`SCRATCH_BYTES` 96KB。
- 静态内存账本 `docs/静态内存账本.md` + `tools/map_audit.py`（ld Discarded 段不计；PSRAM 无静态段全运行时 malloc）。PLAN-020 指标已达标（§10.6/§10.8）；MultiNet FST 必须在开机内存充足时建（§10.5）。
- PLAN-024 远程日志：64KB 脱敏 `logring`，`#LOG,1/0` + `#LG`；断线停推；iOS `RemoteLogView`。
- PLAN-027 ANCS：只读通知，不改 adv/gatt/bt/sdkconfig；严格串行 GATT（服务发现 EDONE 分支处理特征发现）；真机协议通，显示修复待复验。
- 调试：`bin\figos sim` 需 `MSYS2_ROOT`（本机 `D:\0_SOFTWARE\MSYS2`）；HOST 无 bt 源，`fig_bt_notify`/`fig_bt_last_rx` 的 HOST stub **只在 `fig_cruise.c` 定义**（重复定义会链接失败）。

## 通用
- iOS 长按车速模拟 PLAN-063；GPS `#GPS` 定点 1e6，TelemetryReporter 1Hz。
- 动画 dog_frames 24 帧 PSRAM RLE（详见 LOG-2026-12-02-car-conversion.md）。
