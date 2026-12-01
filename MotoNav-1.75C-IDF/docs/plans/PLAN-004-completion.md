# PLAN-004 · 完整移植收官（P3 外设 + P4 等价 + 最终编译）

- **状态**：**编译侧全部完成，交付可烧录固件**；真机验收由老大执行
- **日期**：2026-11-30
- **上游**：`PLAN-003-p2-ble.md`（P2 BLE 编译侧收官）
- **目标**：`New-MotoNav-1.75C` Arduino-ESP32 3.3.12 固件 → ESP-IDF v5.5.6，**业务代码与三方库源码逐字节不变**，功能与 BLE 协议等价，现有 iOS / Android App 不改。

---

## 1. 完成判据与结论

| # | 判据 | 结论 |
|---|---|---|
| 1 | `main/app/` 业务源码零改动 | `diff -qr` 对比 `New-MotoNav-1.75C/firmware/boards/175/MotoNav`：除 IDF 侧多出的 `libraries/` 目录外**无差异** |
| 2 | 三方库源码零改动 | `GFX_Library_for_Arduino` / `SensorLib` / `MotoNavIpcStackGuard` 三库 `diff -qr` **无差异** |
| 3 | 板级引脚与官方一致 | `main/app/pin_config.h` 与板级资料 `pin_config.h` 逐项一致：QSPI 4/5/6/7/38/12/1、I2C 15/14、TP INT/RST 11/2、I2S 16/9/45/8/10、PA 46 |
| 4 | 分区表与源工程真实映射一致 | arduino-esp32 3.3.12 `boards.txt`：PartitionScheme `app5M_fat24M_32MB` → `build.partitions=large_fat_32MB`；已把官方 `tools/partitions/large_fat_32MB.csv` 原样落到 `partitions_motonav.csv` |
| 5 | 全量编译零错误 | `idf.py build` **EXIT=0**，日志无 `error:` |
| 6 | 固件生成且分区装得下 | `motonav_175c.bin` 1,286,944 B，最小 app 分区 0x480000，余 0x346400（73%） |
| 7 | `--wrap` 栈守卫生效 | `build.ninja` ELF `LINK_FLAGS` 含 `-Wl,--wrap=xTaskCreatePinnedToCore` |
| 8 | BLE 关键配置生效 | NIMBLE enabled + central/peripheral、MAX_CONNECTIONS=1、MTU 517、NVS_PERSIST、MEM_ALLOC_MODE_EXTERNAL、SPIRAM、FREERTOS_HZ=1000 |

---

## 2. 本轮修正的「能编译但行为不对」问题

| # | 问题 | 证据 | 修正 |
|---|---|---|---|
| 1 | `Print::println()` 输出 `\r\n` | Arduino `Print::println()` 只发 `\n`；GFX 继承 Print，会把 `\r` 画成可见字符 | `main/compat/Print.h` 改为 `write((uint8_t)'\n')` |
| 2 | `BLEDevice::setMTU(517)` 只存变量 | 源工程 `MotoNav.ino:118` 明确要求 517 用于大帧；原垫片没有落到 NimBLE | `ble_nimble_core.cpp` 调 `ble_att_set_preferred_mtu(mtu)`（IDF 5.5.6 公开 API，include `host/ble_att.h`） |
| 3 | 广播 HID UUID 会被误清 | 源 `MotoNav.ino:150-153` 先加 128-bit NUS 再加 16-bit HID；原垫片把 128-bit 调用当成“关 HID” | 128-bit 调用改为 no-op（NUS 本就在广播 fields 里固定给出），只认 `0x1812` |
| 4 | 分区表只是 HaloWatch 近似值 | 官方 `boards.txt` 已给出精确映射 | 换为官方 `large_fat_32MB.csv` 原文：nvs / otadata / app0 4.8M / app1 4.8M / ffat / coredump；烧录需追加 `ota_data_initial.bin @0xe000` |

---

## 3. P3 外设审计要点

- **I2C**：`WireCompat` 用 IDF `i2c_master`，I2C0、SDA15/SCL14、共享总线、地址句柄缓存（照 HaloWatch-IDF `halo_touch.cpp:191-203` 与 CircleBase `port_battery.c:63-74`）。
- **ES8311**：源驱动 `app/src/audio/es8311.c` 原样编译；Arduino `esp32-hal-i2c.h` 由 compat 同名头提供，`i2cWrite` / `i2cWriteReadNonStop` 签名取自 Arduino-ESP32 3.3.12 官方头，底层复用 `Wire` 的 I2C0，不另建总线。
- **触控中断**：`attachInterrupt(TP_INT, onTouchIrq, FALLING)` 用 IDF `gpio_isr_handler_add`；源 `onTouchIrq` 带 `IRAM_ATTR`，与 `ESP_INTR_FLAG_IRAM` 一致。
- **SPI**：SensorLib 走 `ARDUINO=10812` 分支（与源 `build.py` 的 arduino-cli 环境一致）；`SPIClass` 仅满足模板编译，业务 IMU/触控/PMU 全走 I2C，显示走 GFX 自建 QSPI。
- **串口**：USJ 裸驱动，不经 VFS，二进制调试流保持逐字节一致。
- **NVS**：`nvs_flash_init()` 在 `setup()` 之前；namespace 全为 `motonav`，key 原样。

---

## 4. P4 字节级等价静态核查

按 `PLAN-003 §1.3` 契约逐项核对，**业务源码零改动即契约零改动**；垫片只重建承载层：

| 契约 | 承载位置 | 核对结果 |
|---|---|---|
| NUS 128-bit UUID | `ble_nimble_core.cpp:46-50` `BLE_UUID128_INIT` | 小端字节 `9e ca … 01 00 40 6e` 对应 `6e400001/2/3-b5a3-f393-e0a9-e50e24dcca9e` |
| RX 权限 | 静态 GATT 表 `s_nus_chrs[0]` | WRITE + WRITE_NO_RSP + WRITE_ENC + WRITE_AUTHEN，与 `MotoNav.ino:138-142` 一致 |
| TX 通知 | `s_nus_chrs[1]` + `BLECharacteristic::notify()` | `ble_gatts_notify_custom` + 同步 `onStatus(SUCCESS_NOTIFY)`，满足 `Bluetooth.h:59-65` 返回值语义 |
| HID report map / usage | 源 `HidMediaKeys.h` 原样 | 22 字节 map、PREV `0x00B6` / PLAY `0x00CD` / NEXT `0x00B5`，未复制未重写 |
| HID 特征 | 静态 GATT 表 `s_hid_chrs` | `2A4A/2A4B/2A4C/2A4D/2A4E` 与 Arduino HID 服务对齐 |
| 配对 | `ble_hs_cfg.sm_*` + `gap_event` | DisplayOnly + bond + MITM + LE SC + ENC/ID；PASSKEY `esp_random()%1000000` → `onPassKeyNotify` → `ble_sm_inject_io` |
| AMS | 源 `AppleMediaClient.h` 原样 | 纯 `ble_gattc_*` 复用同一链路；`BLE_GAP_EVENT_NOTIFY_RX` 统一转发给 custom GAP handler |
| `'B'`/`'M'`/K/N/`0xa6` 帧 | 源 `TextBitmapReceiver.h` / `BulkReceiver.h` / `Notifications.h` / `AppleMediaClient.h` 原样 | 头部与 ACK 逻辑未动；MTU 517 已真正落到 host |

---

## 5. 最终产物与烧录

| 项 | 值 |
|---|---|
| 构建目录 | `D:\esp556_build\motonav_175c`（Y: 为 UNC，不能做 CMake 构建目录） |
| 应用固件 | `D:\esp556_build\motonav_175c\motonav_175c.bin` — 1,286,944 B |
| 其他镜像 | `bootloader.bin` 21,904 B @0x0；`partition-table.bin` 3,072 B @0x8000；`ota_data_initial.bin` 8,192 B @0xe000 |
| DIRAM | 231,319 / 341,760 B（67.68%，剩 110,441 B） |
| Flash | Code 645,420 B；Data 505,808 B；image 1,284,995 B |
| 命令行烧录 | `idf.py -B D:\esp556_build\motonav_175c -p PORT flash` |
| 本地网页烧录 | `webflash/` 已同步四个镜像与 4 段 manifest（version `FINAL-20261130`）；**未发布**（按老大此前决定 web 搁置） |

---

## 6. 真机验收（唯一剩余环节）

### 6.0 准备

- 串口工具连 **USB JTAG / serial debug unit** 端口（应用日志走 USJ 裸驱动；`ESP_LOGI` 走 UART0 console，两者不同口）。波特率填 115200，USJ 实际忽略。
- 用原版 App：iOS 0.16.0 / Android 8.3.26，**不要改一行**。首次烧录做过整片擦除，App 里要忘记旧绑定重新配。
- 手机蓝牙打开、通知权限打开；iOS 若要测 AMS，先打开 Apple Music/播客并播放一首歌。

### 6.1 开机 30 秒（必过）

| 观察 | 通过标准 |
|---|---|
| 屏幕 | 黑屏起手 → 亮度 200 → 开机动画（若开）→ 等待连接页，页上显示 `MotoNav-XXXX` |
| 串口（USJ） | `Reset reason=..., sleep wake=...` → `touch ok` → `PWR short-press ready` → `IPC stacks bytes=.../... free-min=.../...` → **`MotoNav ready, firmware v7.12.10-pages.175c.9`** |
| 失败信号 | `gfx->begin() failed!` / `touch not found` / `PWR ... unavailable` / 反复重启 —— 任一出现就停，贴日志 |

注：`DEBUG_SERIAL=0`，**不会**逐条打印 `recv: #v,...`，不要拿这个当失败判据。

### 6.2 屏幕与触控

- 点按屏幕各页面入口，确认页面切换；圆屏边缘滑动/点击有响应。
- 串口发 `#GD` + 回车（3 字节命令），应触发 15 秒 IMU 诊断，打印 `G state=...` / `G pose ...`。这是 QMI8658 与 I2C 总线的直接证据。
- 短按 BOOT/PWR 键：串口应出 `PWR short-press: screen off/on`，屏幕对应熄灭/唤醒。

### 6.3 BLE 配对（分水岭）

1. App 扫描列表应出现 `MotoNav-XXXX`，`XXXX` = 蓝牙 MAC 末两字节大写（`DeviceName.h:8`）。
2. 点连接 → 圆屏弹出/显示 6 位配对码 → 手机输入。
3. 配对完成后串口应出现 `MEDIA HID ready=1 auth=1 sub=1 suspended=0 report=1 release=0`（若音乐 HID 未开，则 `ready=0`，但 `auth=1 sub=1` 仍应成立）。
4. App 设置页应能读到能力：`CAP,CTL,1` → 实体按键/隧道状态；`CAP,AUD,1` → 开机音设置；`CAP,IMU,1` → IMU 校准状态。
5. 若 App 停在“等待认证”：先确认配对码是否在屏上出现；再确认手机系统里这个设备是否已绑定过旧密钥（忘记设备重来）。

### 6.4 数据链路（`B`/`M`/K/N）

- **文字/小图（`B` 帧）**：导航路牌、天气图标、音乐封面任一项能正常显示，说明 `B` 分帧与 K ACK 通。
- **地图块/路线（`M` 帧）**：开始一段导航，路线与底图能刷出来、前进时更新，说明 `M` 帧与 K ACK 通。
- **失败表现**：画面停在旧内容并出现“数据中断”提示，或地图缺块 —— 贴串口日志与 App 版本。
- **设置往返**：App 里改开机音开关/音量、IMU 校准，圆屏应回 `BS,...` / `GC,...` 且 App 显示“已确认保存”。

### 6.5 HID 媒体键

- App 设置里打开音乐 HID（musicHID）。
- 手机播放音乐，按 App 的上一曲/播放/下一曲：音频应响应；串口 `MEDIA HID ready` 中 `auth=1 sub=1 report=1`。
- 只 `sub=0` → App 没订阅 HID 特征；`auth=0` → 配对未完成。

### 6.6 AMS 与歌词

- iOS 播放 Apple Music/播客，App 打开 AMS/歌词：圆屏音乐页应刷新曲名/歌手/封面，控制键可用。
- 串口应出现 `MEDIA AMS controls=<mask>`。
- 元数据走 `0xa6` 帧；歌词走 `ML,1` 状态。若只有控制键通、元数据不刷，重点查 AMS 订阅与 `BLE_GAP_EVENT_NOTIFY_RX` 转发。

### 6.7 收尾

- 观察 2 分钟：无重启、无花屏、无 BLE 断连重连风暴。
- 把以下三项贴回来即可定位绝大多数问题：
  1. 开机 30 秒完整 USJ 串口日志；
  2. 出问题时的串口新增日志；
  3. 手机型号 / 系统版本 / App 版本 / 现象截图。

### 6.8 广播字段超限修复（2026-12-01）

真机验收前发现并修复了一个会让**手机完全搜不到设备**的问题：

- 原 `start_advertising()` 把完整设备名、appearance、128-bit NUS UUID 全塞进广播包：
  flags(3) + appearance(3) + UUID128(18) + 名称 AD 结构(2+12=14) = **38 字节 > 31 字节上限**。
- NimBLE `ble_hs_adv_set_hdr()` 返回 `BLE_HS_EMSGSIZE` → `ble_gap_adv_set_fields()` 失败 → 直接 `return`，**广播根本没启动**。UART0 console 会有 `adv set fields rc=-8`。
- 按源工程 `MotoNav.ino:117` 注释（名字放不进广播包时库自动放扫描应答）修正：广播包只放 flags + appearance + NUS UUID128（24 字节），扫描应答放完整设备名 + HID UUID16（18 字节）。
- 该次修复后重新编译 EXIT=0；`dist/` 四段合并镜像与 `webflash/firmware/` 全部重建并更新 SHA-256（后续 §6.9 又修了 GATT 句柄，当前大小以 §5/§7 为准）。
- **必须重烧这次的固件**；此前版本手机搜不到不是手机问题。

### 6.9 配对/认证卡住的排查修复（2026-12-01）

现象：App 扫到并连接，提示“请按圆屏提示完成配对”，但圆屏停在 `ready`，不弹配对码，App 的 `verified` 一直是 false。

关键判读：

- 圆屏的绿色 `ready` 只在 `bleConnected && bleAuthed` 为真时绘制（`MotoNav.ino:214-219`），所以**固件侧已经认为认证通过**，不是“配对没发生”。
- App 的 `verified` 只在收到 `U,1` / `CAP,*` 后置位（`BleLink.swift:758-760`）。因此真正断的是 **TX 通知没送到 App**。
- 旧垫片把 `onPassKeyNotify()` 依赖的 GATT 句柄只靠 `gatts_register_cb` 回填；该回调在某些 NimBLE 配置下不会送到应用，句柄为 0 时 `notify()` 静默丢包。

修复：

- `BLECharacteristic` 增加 `cccd_handle_`；`gatts_register_cb` 同时记录 CCCD 句柄。
- 新增 `cache_gatt_handles()`，在 `on_sync()` 用 `ble_gatts_find_chr()` / `ble_gatts_find_dsc()` 按 UUID 再查一遍所有特征值句柄与 CCCD 句柄，并通过 `Serial.printf` 打到 USJ：`BLE handles rx=... tx=... tx_cccd=... hid_in=... hid_cccd=...`。**这些数必须非 0**。
- `BLE_GAP_EVENT_SUBSCRIBE` 改为按 CCCD 句柄找特征（`attr_handle` 本来就是 CCCD），修好 `hidSubscribed` 永远为 0 的问题。
- 增加诊断串口输出：`BLE passkey generated=XXXXXX` / `BLE passkey action=N (not DISP)` / `BLE notify dropped: handle=0` / `notify failed rc=...`。
- 重新编译 EXIT=0、零 error；当前 `motonav_175c.bin` = **1,286,944 B**（0x13A320），app 分区余 73%。

重烧后现场判读：

| 串口输出 | 含义 |
|---|---|
| `BLE handles ... tx=0` 或 `tx_cccd=0` | GATT 句柄仍没拿到，通知不可能到 App |
| `BLE passkey generated=XXXXXX` 且屏幕没弹 `PAIRING` | 回调已到，问题在 UI 触发（`pairReq`） |
| `BLE passkey action=N (not DISP)` | 手机要的不是显示配对码（可能是重连旧绑定或 Just Works），需要先在系统蓝牙里“忽略此设备” |
| `BLE notify dropped / notify failed` | TX 通知链路失败，App 永远卡在配对提示 |

**操作要求**：先在系统蓝牙里忽略 `MotoNav-XXXX`，再重烧这次固件，然后重新配对。

---

## 7. 制作全量烧录固件（单文件 0x0）

源工程 `build.py` 的 `full_0x0` 就是把 bootloader + partition-table + app 合并成一个从 `0x0` 开始写的镜像。IDF 侧因官方 `large_fat_32MB.csv` 多了 `otadata`，合并时要多带 `ota_data_initial.bin`。

```bash
python -m esptool --chip esp32s3 merge_bin \
  --flash_mode dio --flash_freq 80m --flash_size 32MB \
  -o dist/motonav_175c_full_0x0.bin \
  0x0     build/bootloader/bootloader.bin \
  0x8000  build/partition_table/partition-table.bin \
  0xe000  build/ota_data_initial.bin \
  0x10000 build/motonav_175c.bin
```

本机实测命令（工具链在 `D:\esp556`）：

```powershell
& "D:\esp556\python_env\idf5.5_py3.11_env\Scripts\python.exe" -m esptool --chip esp32s3 merge_bin `
  --flash_mode dio --flash_freq 80m --flash_size 32MB `
  -o "Y:\workbench\esp32\S3\MotoNav-1.75C-IDF\dist\motonav_175c_full_0x0.bin" `
  0x0     "D:\esp556_build\motonav_175c\bootloader\bootloader.bin" `
  0x8000  "D:\esp556_build\motonav_175c\partition_table\partition-table.bin" `
  0xe000  "D:\esp556_build\motonav_175c\ota_data_initial.bin" `
  0x10000 "D:\esp556_build\motonav_175c\motonav_175c.bin"
```

产物：

| 文件 | 大小 | 说明 |
|---|---|---|
| `dist/motonav_175c_full_0x0.bin` | **1,357,456 B（0x14B690）** | 单文件全量镜像，从 `0x0` 烧；esptool 会更新镜像 SHA digest |
| `dist/motonav_175c_app_0x10000.bin` | **1,291,920 B（0x13B690）** | 仅 app，原偏移升级用 |
| `dist/manifest.json` | — | 两个文件的字节数 + SHA-256 + flash 参数 |

**验证**：合并后按 0x0 / 0x8000 / 0xe000 / 0x10000 逐段回读，与四个原始 bin **逐字节一致**。

**烧录单文件**：

```bash
python -m esptool --chip esp32s3 write_flash 0x0 motonav_175c_full_0x0.bin
```

注意事项：

- 合并镜像**不含 ffat / coredump 分区内容**（源工程 `full_0x0` 也一样）；这些区域保持未写入，首次启动由固件自己处理。
- 不要为了“看起来全”用 `--fill-flash-size 32MB`：会生成 32MB 文件，烧录时间极长且没有意义。
- `esptool merge_bin` 会按 `--flash_mode/--flash_freq/--flash_size` 改写首段镜像头；必须与 `sdkconfig` 的 `dio / 80m / 32MB` 一致，否则启动参数不匹配。
- OTA 分区表里必须有 `ota_data_initial.bin`；漏掉它会导致 bootloader 无法判断从 app0 还是 app1 启动。

---

## 6.10 配对失败根因修复（App 一直「请按圆屏提示完成配对」/ 圆屏 `no link`）

### 现象（四条同时出现）

1. iOS App 搜到 `MotoNav-XXXX`、能点连接；
2. App 停在最开始的「请按圆屏提示完成配对」，`verified == false`；
3. 圆屏显示灰色 `no link`（上一轮固件曾显示 `ready`）；
4. 手机「设置 → 蓝牙」里能看到名字，但**没有「忽略此设备 / 忘记」按钮**。

### 先排除的四个错误假设（本轮逐条取证，避免盲改）

| 假设 | 取证结论 |
|---|---|
| 缺 `ble_gatts_start()`（照搬 arduino-esp32 `BLEServer::start()`） | **不成立**。IDF 5.5.6 `components/bt/host/nimble/nimble/nimble/host/src/ble_hs.c:855` 在 `ble_hs_start()` 里已自动调用，之后才 `ble_hs_sync()` → `on_sync`；已跑通的 `CircleBase/firmware/main/comm/ble_server.c:663-664` 也只做 `count_cfg + add_svcs`。重复调用只会返回 `BLE_HS_EBUSY`。 |
| 业务 `#if CONFIG_NIMBLE_ENABLED` 分支没编译 | 不成立。`main/compat/ArduinoCompat.h:29-30` 已定义；`SecCB::onAuthenticationComplete` 确实进镜像。 |
| 垫片虚函数签名与业务 `SecCB` 不匹配、回调落到基类空实现 | 不成立。逐条比对 `BLESecurity.h`：`onPassKeyNotify(uint32_t)`、`onAuthenticationComplete(ble_gap_conn_desc*)` 完全对齐 arduino-esp32 3.3.12 官方头。 |
| 广播字段超限 / GATT 句柄为 0 | 已在 §6.8 / §6.9 修复；`cache_gatt_handles()` 已按 UUID 回填并打印句柄。 |

### 真因：连接后没有主动发起配对

取证用 arduino-esp32 **3.3.12** 官方 tag 源码（下载到 `D:\esp556_build\ref\{BLEServer,BLESecurity,BLEDevice}.cpp` 逐行核对）：

- `BLEServer.cpp:813-814`：`BLE_GAP_EVENT_CONNECT` 成功分支里
  ```cpp
  if (BLESecurity::m_securityEnabled && BLESecurity::m_forceSecurity) {
      BLESecurity::startSecurity(event->connect.conn_handle);
  }
  ```
- `BLESecurity.cpp:67`：`bool BLESecurity::m_forceSecurity = true;`（注释：authentication starts immediately upon connection）。
- `BLESecurity.cpp:437-450`：NimBLE 版 `startSecurity()` → `ble_gap_security_initiate(connHandle)`。
- 业务 `MotoNav.ino:129` 调 `setAuthenticationMode(true,true,true)` → `m_securityEnabled = true`（`m_authReq != 0`）。

**旧垫片完全没有这一步。** iOS 连上后不会自发发 Security Request（除非 App 主动写一个带 `WRITE_ENC` 的特征，而 App 在认证前只做发现/订阅），于是 SMP 状态机根本不启动：

```
无 security_initiate
  → 无 BLE_GAP_EVENT_PASSKEY_ACTION   → 圆屏不显示 6 位配对码
  → 无 BLE_GAP_EVENT_ENC_CHANGE       → SecCB::onAuthenticationComplete 不被调用
                                      → bleAuthed 永远 false → 圆屏 no link
  → sendPendingAck() 首行 return      → U,1 / CAP,* 永远不发 → App verified=false
  → iOS 侧从未完成 bond              → 蓝牙列表无「忘记」按钮
```

四条现象由这一处全部解释。

### 附带发现的两个隐患（一并修）

- `BLEDevice.h` 的 `ESP_IO_CAP_OUT` 误写成 `0x03`。官方 3.3.12 `BLESecurity.h` 里是
  `#define ESP_IO_CAP_OUT BLE_HS_IO_DISPLAY_ONLY`，而 `BLE_HS_IO_DISPLAY_ONLY = 0x00`；
  `0x03` 是 `BLE_HS_IO_NO_INPUT_OUTPUT`（Just Works，不产生配对码、`authenticated=false`）。
  过去 `setCapability()` 是空实现才没暴露，现改为 `0x00`。
- `on_sync()` 抢跑启动广播。原版 `BLEDevice::init()` **不广播**，广播只在业务末尾
  `BLEDevice::startAdvertising()` 启动；旧垫片在 `on_sync`（host 任务、异步）里就开广播，
  而业务的 `setSecurityCallbacks` / `server->setCallbacks` / `rx->setCallbacks` 都在 `init()`
  返回之后才注册，存在连接/认证事件落空的竞态。

### 修复清单（`main/compat/ble_nimble_core.cpp` 为主）

1. **`BLE_GAP_EVENT_CONNECT` 成功后调 `ble_gap_security_initiate(conn_handle)`**（根因修复），打印 rc；`BLE_HS_EALREADY` 视为已启动。
2. `on_sync()` 不再直接广播，只做地址 / GAP 设备名 / 句柄缓存；新增 `s_adv_requested`，由 `BLEDevice::startAdvertising()` 置位并成为唯一广播启动点；`on_sync` 若发现业务已先请求则补启动（兼容 host sync 晚于业务调用）。
3. `BLEService::start()` 不再空实现：调 `ble_service_start_finalize()` → 重设 GAP 设备名 + 再缓存句柄 + 打印 `stored bonds`（对齐原版 `BLEServer::start()` 后半段；**不**重复调 `ble_gatts_start()`）。
4. `BLESecurity` 四个 setter 从空载改为真正写 `ble_hs_cfg`（`sm_io_cap` / `sm_bonding` / `sm_mitm` / `sm_sc`）与随机码状态，全部打日志。
5. `BLESecurity.h` 补两参数 `onAuthenticationComplete(desc, status)` 重载，默认实现仅 `status==0` 时虚调用转发到业务的一参数 override（对齐 `BLESecurity.cpp:472-481`）；`ENC_CHANGE` 改调这个两参数版本。
6. `ENC_CHANGE` 打印 `status / encrypted / authenticated / bonded`，并在加密失败时删旧 bond（对齐 `BLEServer.cpp:1001-1004`）——否则固件侧 `bondCount()>0` 会让 `pairingAllowed()` 为假、圆屏显示 `LOCKED` 而不是配对码。
7. 新增 `BLE_GAP_EVENT_PARING_COMPLETE` 日志（NimBLE 就是这个拼写，`ble_gap.h:156`），打印 SMP 失败原因。
8. `PASSKEY_ACTION` 从「只处理 DISP」扩到全分支（DISP / NUMCMP / INPUT / OOB / NONE / default），**每个分支都 `ble_sm_inject_io()`**，否则 SMP 停在等 IO 配对永远不完成；DISP 用随机 6 位码，`regenPassKeyOnConnect(true)` 时每次连接重生成。
9. `SUBSCRIBE` 时若链路仍未加密，兜底再发起一次 `ble_gap_security_initiate()`（对齐 `BLEServer.cpp:877-879`）；并把 `desc` 未取到时传 `nullptr` 给 `onSubscribe`（业务已判空）。
10. `setScanResponse()` 语义修正：原来是错把「启用扫描应答」当成 HID UUID 标志，拆成 `s_scan_rsp_enabled` 独立变量。
11. `BLEAdvertising::addServiceUUID(128-bit NUS)` 保持不清 HID 标志（§6.8 修复保留）。

### 窗口日志（用户要求「增加详细的窗口日志，检查蓝牙状态」）

新增 `ble_log()`：**同一条同时打 UART0 `ESP_LOG*` 和 USJ 裸串口 `Serial.printf("[BLE?] ...")`**，
业务日志与 BLE 日志不会漏看任何一个口。覆盖：

`init begin / sm cfg / gatt count_cfg / add_svcs / host started`
→ `on_sync / own_addr_type / GAP name / handles rx,tx,tx_cccd,hid_in,hid_cccd,bat`
→ `svc.start(): name re-set + stored bonds`
→ `adv fields ok / scan-rsp set / ADVERTISING STARTED`
→ `connect status,handle / peer addr / onConnect dispatched / sec_cb / security_initiate rc`
→ `PASSKEY DISP code=xxxxxx / onPassKeyNotify dispatched / ble_sm_inject_io rc`
→ `pairing_complete smp_status / enc_change status,enc,auth,bonded / onAuthenticationComplete dispatched`
→ `subscribe attr,notify,chr / mtu / chr WRITE,READ / notify OK|FAILED|DROPPED / disconnect reason`

关键判读表：

| 日志行 | 正常 | 异常含义 |
|---|---|---|
| `security_initiate rc=0` | 配对已发起 | `FAILED rc=...` → 配对根本没启动 |
| `PASSKEY DISP code=xxxxxx` | 圆屏应弹码 | 没有这行 → iOS 没走到 Passkey Entry |
| `enc_change ... auth=1 bonded=1` | 认证成功 | `auth=0` → Just Works / IO cap 不对 |
| `onAuthenticationComplete dispatched status=0` | `bleAuthed=true` | `status!=0` → 配对失败，看 `pairing_complete smp_status` |
| `handles tx=... tx_cccd=...` | 非 0 | 任一为 0 → `U,1` 会 `notify DROPPED` |
| `notify OK ... first=0x55` | `U,1` 送出 | 无此行 → App 仍会卡在等待配对 |

### 编译与产物

`idf.py build` **EXIT=0、零 error**，`motonav_175c.bin binary size 0x13b690`，app 分区剩余 73%。
（`set-target` 触发一次 fullclean，全量重编 1292 步；仅有既有的 `-Wmissing-field-initializers` warning。）

| 文件 | 新值 |
|---|---|
| `dist/motonav_175c_full_0x0.bin` | 1,357,456 B（0x14B690），SHA-256 `3e8d079f...` |
| `dist/motonav_175c_app_0x10000.bin` | 1,291,920 B（0x13B690），SHA-256 `95e25fa3...` |
| `webflash/firmware/` 四段 | 全部同步；`webflash/manifest.json` version → `PAIRFIX-20261201` |

### 真机复验（重烧后）

1. 手机「设置 → 蓝牙」里若曾有 `MotoNav-XXXX`，先「忽略此设备」；重新上电开机。
2. 打开 App 连接，此时**圆屏应弹出 6 位配对码**（`PAIRING` 页），手机弹框输入该码。
3. 成功后圆屏从 `no link` 变绿色 `ready`，App 进入主界面（收到 `U,1` / `CAP,CTL,1` 等）。
4. 若仍卡住，把窗口日志从开机到连接后 10 秒贴回来，按上表定位断在哪一行。

### 真机复验结果（2026-12-01 ✅ 通过）

用户重烧 `motonav_175c_full_0x0.bin`（1,357,456 B）后实测：

- ✅ 配对成功：圆屏弹出配对码，手机输入后完成认证；
- ✅ 圆屏进入 `ready`（`bleConnected && bleAuthed` 成立）；
- ✅ App 侧 `verified` 置位（收到 `U,1` / `CAP,*`），进入主界面；
- ✅ 导航地图数据经 BLE 正常下发并显示。

§6.9/§6.10 修复闭环：根因确认为「连接后未主动 `ble_gap_security_initiate()`」，与 arduino-esp32 3.3.12 `BLEServer.cpp` 行为对齐后真机通过。

