# PLAN-003 · P2 BLE 链路（Arduino BLE 垫片 + NimBLE 原生重建）

- **状态**：**P2-A / P2-B / P2-C / P2-D 编译侧全部完成**（2026-11-30 `idf.py build` EXIT=0）；真机验收待老大
- **日期**：2026-11-30
- **上游**：`PLAN-002-p1-display.md`（P1 编译侧完成，真机验收待老大）
- **目标**：让 `main/app/` 里 20,175 行业务代码**零改动**接入 IDF，BLE 链路字节级等价——现有 iOS 0.16.0 / Android 8.3.26 一行不改直连，配对码正常，`'B'`/`'M'` 帧、K/N ACK、HID 媒体键全通。
- **源工程**：`main/app/`（P0 已原样复制 750 文件），**一个字节不改**。

---

## 1. 取证结论（两路并行，全部带文件行号）

### 1.1 决定打法的三条事实

| # | 事实 | 证据 | 对 P2 的影响 |
|---|---|---|---|
| 1 | **AMS 客户端已是纯 NimBLE 原生实现**（`ble_gattc_*`），不是 Arduino `BLEClient` | `app/AppleMediaClient.h:4-8,22,91,126,156-163,217-230`；源工程**无** `BLEClient`/`BLERemoteCharacteristic` 调用 | AMS 状态机原样可用，只需把 `BLEDevice::setCustomGapHandler` 的注册改成统一 `gap_event` 分发；**不造 BLEClient 垫片** |
| 2 | Arduino BLE 封装只在**外设侧**（NUS + HID + 安全） | `MotoNav.ino:117-154`、`Bluetooth.h:12-179`、`Notifications.h`、`DeviceContext.h:22-30,96-100,177-178,193-204` | 垫片面收窄到 6 个头：`BLEDevice/BLEServer/BLEUtils/BLE2902/BLEHIDDevice/BLESecurity` |
| 3 | BLE 库不在源工程 `libraries/`（仅 GFX/Sensor/Ipc 三库），是 Arduino core 内置 | `firmware/libraries/` 清单；`build.py:11,35,46` FQBN `esp32:esp32:esp32s3` | 无现成库可抄，**垫片内部须用 IDF 原生 `ble_gatts_*`/`ble_gap_*` 重建**，骨架照抄 CircleBase `ble_server.c` |

### 1.2 必须原样提供的垫片接口签名（业务代码零改动的前提）

- `BLESecurityCallbacks`：`onPassKeyRequest()` / `onPassKeyNotify(uint32_t)` / `onSecurityRequest()` / `onConfirmPIN(uint32_t)` / `onAuthorizationRequest(uint16_t,uint16_t,bool)` / **`onAuthenticationComplete(ble_gap_conn_desc*)`**（`Bluetooth.h:12-27`，NimBLE 专属重载）
- `BLECharacteristicCallbacks`：`onWrite(BLECharacteristic*)` / **`onSubscribe(BLECharacteristic*, ble_gap_conn_desc*, uint16_t)`** / **`onStatus(BLECharacteristic*, Status, uint32_t)`**（`Bluetooth.h:29-52`，NimBLE 专属）
- `Status::SUCCESS_NOTIFY`、`BLECharacteristic::PROPERTY_WRITE/WRITE_NR/WRITE_ENC/WRITE_AUTHEN/NOTIFY`、`ESP_IO_CAP_OUT`、`GENERIC_HID`
- `BLEHIDDevice`：`manufacturer()/deviceInfo()/hidInfo()/reportMap()/inputReport()/hidControl()/protocolMode()/setBatteryLevel()/startServices()`（`Bluetooth.h:105-120`）
- `BLEServerCallbacks`：两个 `onConnect`（含 `ble_gap_conn_desc*` 重载）+ `onDisconnect`（`Bluetooth.h:122-140`）
- `BLEDevice` 静态方法：`init/setMTU/createServer/setSecurityCallbacks/setCustomGapHandler/getAdvertising/startAdvertising`（`MotoNav.ino:117-154`、`AppleMediaClient.h:22`、`Bluetooth.h:138`）
- 原生 BLE 头 `host/ble_gap.h` / `host/ble_store.h` / `host/ble_att.h` / `host/ble_gatt.h` / `host/ble_uuid.h` 由 IDF `bt` 组件提供（P0 已验证可 include）

### 1.3 字节级契约（改一个字节现有 App 就断）

| 契约 | 值 | 证据 |
|---|---|---|
| NUS UUID | `6e400001/2/3-b5a3-f393-e0a9-e50e24dcca9e` | `DeviceContext.h:97-99` ⇄ `ios/MotoNav/BleLink.swift:15-17` |
| 广播 | service UUID `6e400001` + `0x1812`、appearance `GENERIC_HID`、scan response | `MotoNav.ino:149-154` |
| 设备名 | `MotoNav-` + BT MAC 末两字节大写 | `DeviceName.h:4-10` |
| 认证通知 | `U,1` / `CAP,HID,1` / `CAP,LYR,1` / `CAP,BLD,1` / `CAP,CTL,1` / `CAP,AUD,1` / `CAP,IMU,1` / `CAP,GLOG,1` / `CAP,GMOT,1` | `Notifications.h:9-27` ⇄ `BleHandshakeClock.swift:5-8` |
| `'B'` 帧 | 10 字节头：`B,slot,id,part,parts,w LE16,h,off LE16` | `TextBitmapReceiver.h:3-8` ⇄ `BleLink.swift:474-476,19` |
| `'M'` 帧 | 15 字节头：`M,type,id,parts LE16,seq LE16,total LE32,off LE32` | `BulkReceiver.h:3-8` ⇄ `BleLink.swift:443-446,20` |
| ACK | `K,type,id` / `N,4,id`；重复尾片仍回 K；type3 未完成不 ACK | `BulkReceiver.h:17,38-47`、`Notifications.h:50-54` ⇄ `BleLink.swift:797-807` |
| `0xa6` AMS 元数据 | 11 字节头：`A6,gen LE32,rev LE16,field,part,count,partial` + UTF-8 ≤128 | `AppleMediaClient.h:97-102` ⇄ `AMSMetadata.swift:3-4,32-59` |
| HID 负载 | 2 字节小端 usage（PREV `0x00B6`/PLAY `0x00CD`/NEXT `0x00B5`），`REPORT_ID=1` 不进负载，22 字节 report map 原样 | `HidMediaKeys.h:5-28`、`Bluetooth.h:59-65` |
| AMS 命令字节 | Toggle=2 / Next=3 / Previous=4；订阅字节序列 `{1,0}` 等 | `AppleMediaCommands.h:6`、`AppleMediaClient.h:214-215` |
| 状态回报 | `HID,mode,ready` / `AMC,mask` / `ML,0|1` / `V,bat,charging` | `Bluetooth.h:100`、`Notifications.h:23-29,41-46` ⇄ `BleLink.swift:781-795` |
| 安全门槛 | TX 仅对 `bleConnected && bleAuthed` 发；RX 在 NimBLE 下 `WRITE_ENC|WRITE_AUTHEN` | `Notifications.h:4`、`MotoNav.ino:140` |

### 1.4 启动序列与状态机（照抄 CircleBase `ble_server.c`）

`nimble_port_init()` → `ble_hs_cfg.sm_*` → `ble_svc_gap/gatt_init()` → `ble_gatts_count_cfg/add_svcs` → `ble_store_config_init()` → **callout/event init（必须在 host 任务启动前，否则真机 LoadProhibited 血案）** → `nimble_port_freertos_init(host_task)`（`CircleBase/firmware/main/comm/ble_server.c:637-689,669-679`）。

安全模型：`DisplayOnly + LE SC + Bond + MITM`、密钥分发 `ENC|ID`（`ble_server.c:652-658`）；PASSKEY 随机 6 位 + `ble_sm_inject_io()`（`:536-556`）；`ENC_CHANGE` 用 `d.sec_state.authenticated` 门控（`:519-534`）；`REPEAT_PAIRING` 删 peer 重试（`:558-561`）。

---

## 2. 范围与边界（重要：P2/P3 在代码层面不能拆）

源工程 `setup()`（`.ino:48-163`）一次性初始化 BLE + 触控 + PMU + 显示 + 音频 + AMS；`loop()`（`.ino:169+`）全业务合跑。在 P0 定的**单编译单元**约束下（86 个 `.h` 靠 `#include` 顺序共享全局变量，拆组件必炸），**打开业务树必须全量接入**，无法只接 BLE 那部分。

因此：
- **代码层**：P2 一次性接入全部业务头（`app_includes.h`）+ 全部 compat 垫片，编译修错到零错误。
- **验收层**分层：P2 验 BLE 链路（App 直连 / 配对 / `'B'`/`'M'` / K-N / HID）；P3 验服务与外设（触控 / PMU / IMU / ES8311 / 串口调试链）。
- P1 的 `MOTONAV_INCLUDE_APP=0` 自检分支在 P2 置 1 后**让位**给业务 `setup()/loop()`（`app_main.cpp:21-23,106-111` 已预留）。

---

## 3. 技术方案：BLE 垫片层 + 原生 NimBLE 重建

### 3.1 垫片文件（放 `main/compat/`，CMake include 顺序已在 GFX 之前）

| 文件 | 提供 |
|---|---|
| `BLEDevice.h/.cpp` | 单例外观：`init/setMTU/createServer/setSecurityCallbacks/setCustomGapHandler/getAdvertising/startAdvertising`；内部 `nimble_port_init` + GATT 服务注册 + host 任务 |
| `BLEServer.h` | `BLEServer` / `BLEService` / `BLECharacteristic`（含 `PROPERTY_*`、`Status`）/ 三个回调基类 |
| `BLEUtils.h` | `BLEUUID(uint16_t)` / `BLEUUID(const char*)` |
| `BLE2902.h` | `BLE2902` descriptor（NOTIFY 特征自动挂 CCCD，垫片对象只作占位） |
| `BLESecurity.h` | `BLESecurity` + `BLESecurityCallbacks`（含 NimBLE 专属重载） |
| `BLEHIDDevice.h/.cpp` | HID 服务构建：DIS(0x180A) / HID(0x1812) / BAS(0x180F)，report map、input report `0x2A4D`、hid control `0x2A4C`、protocol mode `0x2A4E`、PnP `0x2A50`、battery `0x2A19` |

### 3.2 原生内核（放 `main/compat/ble_nimble_core.cpp`）

- **静态 GATT 表**：NUS 三特征 + HID 全套特征，一次性 `ble_gatts_add_svcs`（照 `ble_server.c:362-384`、`bleprph/main/gatt_svr.c:55-95`）。动态 `createService/createCharacteristic` 返回指向预定义特征 wrapper 的指针，不改 GATT 表。
- **统一事件分发 `gap_event()`**：CONNECT（取 conn handle → `ServerCB::onConnect` 双重载 → 起安全）、DISCONNECT（`onDisconnect` → 重广播）、PASSKEY_ACTION（随机码 → `SecCB::onPassKeyNotify` → `ble_sm_inject_io`）、ENC_CHANGE（`SecCB::onAuthenticationComplete(desc)`）、SUBSCRIBE（按 attr_handle 找特征 → `HidInputCB::onSubscribe`）、NOTIFY_RX（转发给 `AppleMediaClient` 的 custom GAP handler）、REPEAT_PAIRING（删 peer 重试）。
- **GATT 写分发 `chr_access()`**：WRITE_CHR → 按 attr_handle 找特征 → 写值入 wrapper buffer → `RxCB/HidControlCB/HidProtocolCB::onWrite`（业务回调在 host 任务执行，照 `Bluetooth.h:152-179` 的临界区入队语义）。
- **notify 路径**：`ble_gatts_notify_custom(conn, handle, mbuf)` + 失败自回收（照 `ble_server.c:123-133`）；`notify()` 后同步触发 `onStatus(SUCCESS_NOTIFY)` 以满足 `hidMediaNotify()` 的返回值语义（`Bluetooth.h:59-65`）。
- **线程纪律**：所有 NimBLE 回调只在 host 任务；跨任务 `ble_gap_*` 走 `ble_npl_eventq_put` 回投（照 `ble_server.c:135-171,692-698`）；`AppleMediaClient` 的 `xQueue` 事件从 host 回调 `push`（`AppleMediaClient.h:156-163`）。

### 3.3 保持现状的配置（不臆改）

- `CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1`（`sdkconfig:762`）——**原设计就够**：AMS 复用同一条已加密的外设链路（源码注释 `AppleMediaClient.h:9-10` 明写 "No scan, extra connection"），不是双连接。
- `CONFIG_BT_NIMBLE_ROLE_CENTRAL=y`（`sdkconfig:723`）——保留：AMS 的 `ble_gattc_*` 发现/订阅需要 GATT Client 角色（由 CENTRAL 派生 `GATT_CLIENT=y`，`sdkconfig:727`）。
- `MTU=517` / `MEM_ALLOC_MODE_EXTERNAL` / `NVS_PERSIST` / `SM_SC` / `GAP_SERVICE`（`sdkconfig.defaults:51-64`）——全部已生效（P0 实测）。
- `CONFIG_BT_NIMBLE_HID_SERVICE` 当前未启用（`sdkconfig:828`）——**不改**：本项目用垫片自建 HID 服务（`ble_gatts_*` 手工注册），与 IDF `ble_svc_hid` 组件的键盘模型不同；不引组件，避免两个 HID 服务打架。

---

## 4. P2 任务分解

| 步骤 | 内容 | 完成判据 |
|---|---|---|
| P2-A | 6 个 BLE 垫片头 + `ble_nimble_core.cpp` 骨架，静态 GATT 表 + 统一 gap 分发 + 安全参数 | 独立编译过 |
| P2-B | `app_main.cpp` 置 `MOTONAV_INCLUDE_APP=1`，接 `setup()/loop()`；补业务树暴露的剩余缺失垫片 | 编译错误清单收敛 |
| P2-C | 逐条修编译错误（预计：Arduino 残留宏、`Serial.printf` 格式、NVS/PMU/触控头依赖） | `idf.py build` EXIT=0 |
| P2-D | 产物与配置复核 + 写回本文档 | bin 生成、`grep CONFIG_BT_NIMBLE_*` 逐项生效 |

---

## 5. P2 验收（编译侧 AI 自验；真机侧老大）

| # | 项 | 判据 |
|---|---|---|
| 1 | `idf.py build` 零错误 | EXIT=0 |
| 2 | 编译产物 | `motonav_175c.bin` 生成，app 分区有余量 |
| 3 | 真机：App 扫描 | 看到 `MotoNav-XXXX`；广播含 NUS + HID UUID |
| 4 | 真机：配对 | 弹 6 位随机码，屏显配对码；`U,1`+`CAP,*` 通知到位 |
| 5 | 真机：帧收发 | 导航/天气/来电/音乐指令全通，`'B'`/`'M'` 大块收齐回 K，失败回 N |
| 6 | 真机：HID | iOS 媒体键（上一曲/播放/下一曲）生效，`HID,1,1` 就绪 |
| 7 | 真机：AMS | `#AMS?` 后元数据/歌词随 `0xa6` 帧刷新，控制键生效 |
| 8 | 字节级 | 现有 iOS 0.16.0 / Android 8.3.26 一行不改直连 |

---

## 6. 风险表

| # | 风险 | 级别 | 对策 |
|---|---|---|---|
| 1 | 垫片签名差一个重载 → 业务代码编译失败 | 高 | §1.2 逐条对照 `Bluetooth.h` 真实签名 |
| 2 | HID report map / usage 字节错 → iOS 认不出媒体键 | 高 | 照抄 `HidMediaKeys.h:9-28` 22 字节，不重写 |
| 3 | 回调线程错 → 真机崩溃（CircleBase 血案） | 高 | callout/event 在 host 任务启动前 init；`ble_gap_*` 只 host 任务 |
| 4 | `notify()` 异步 → `hidNotifyAccepted` 时序错 | 中 | 同步触发 `onStatus(SUCCESS_NOTIFY)` |
| 5 | 全业务树一次接入 → 编译错误爆炸 | 中 | 分阶段：垫片先独立编译，再接业务树逐条修 |
| 6 | AMS custom GAP handler 与统一分发冲突 | 中 | `setCustomGapHandler` 存函数指针，统一 `gap_event` 里转发 `NOTIFY_RX` |

---

## 7. 修改记录

| 日期 | 改动 | 结论 |
|---|---|---|
| 2026-11-30 | 创建本计划 | 两路取证完成（§1 全部带行号）；确定垫片层方案（§3）、P2/P3 边界（§2）、字节级契约（§1.3）、配置不动项（§3.3） |
| 2026-11-30 | P2-A：6 垫片头 + `ble_nimble_core.cpp` | `idf.py build` EXIT=0（垫片独立编译过） |
| 2026-11-30 | P2-B/C：打开 `MOTONAV_INCLUDE_APP=1`，全业务树接入 + 逐条修错 | 编译错误从 83 → 117 → 28 → 21 → 6 → 3 → 链接期 15 条，最终 **0 error** |
| 2026-11-30 | P2-D：产物与配置复核 | bin 生成、分区余量 86%、`--wrap` 确认进 ELF LINK_FLAGS、BLE 配置逐项生效 |

---

## 8. 编译实施记录（2026-11-30，AI 自行编译）

### 8.1 关键决策与教训

1. **业务 `.ino` 必须在同一编译单元内 include**：`setup()/loop()` 实现在 `app/MotoNav.ino`，不在 `app_includes.h`；曾试图新建 `motomain.cpp` 单独 include，会破坏「86 个 .h 靠 include 顺序共享全局变量」的单编译单元约束并触发全局重复定义，随即删除。最终为 `main/app_main.cpp` 直接 `#include "app/MotoNav.ino"`。
2. **`--wrap` 必须在 `project()` 之前设置**：IDF 在 `project.cmake` 内的 `idf_build_executable()` 就读取 `LINK_OPTIONS` 并固化到 ELF 链接参数；写在 `project()` 之后编译能过但运行时栈守卫静默失效，链接期才以 `__real_xTaskCreatePinnedToCore` 未定义暴露。现已移到 `include(project.cmake)` 与 `project()` 之间，`build.ninja:137 LINK_FLAGS` 可见 `-Wl,--wrap=xTaskCreatePinnedToCore`。
3. **ES8311 不造桩**：源工程 `app/src/audio/es8311.c` 原样加入 `main/CMakeLists.txt`；其 Arduino 依赖 `esp32-hal-i2c.h` 用 compat 同名头提供（函数签名逐字取自 Arduino-ESP32 3.3.12 官方头），底层 `i2cWrite` / `i2cWriteReadNonStop` 复用 `WireCompat` 的 I2C0 总线，不另建总线。
4. **SensorLib 必须走 `ARDUINO` 分支**：源工程 `build.py` 用 arduino-cli，SensorLib 的 `begin(TwoWire&,...)` 等由 `#if defined(ARDUINO)` 门控；顶层 CMake 加 `-DARDUINO=10812` 后全量编译 SensorLib `.cpp`，并补 `SPI.h` / `Stream.h` / `Print::printf` / `TwoWire::readBytes` 等垫片。
5. **源工程未开 `-Werror`**：IDF 默认把 `misleading-indentation` / `format-truncation` 升为错误，顶层 CMake 加 `-Wno-error=...` 两条，业务源码零改动。

### 8.2 新增/修改文件（编译侧）

- `CMakeLists.txt`：`LINK_OPTIONS --wrap` 前移；`-Wno-error=misleading-indentation` / `-Wno-error=format-truncation` / `-DARDUINO=10812`。
- `main/CMakeLists.txt`：加入 SensorLib 全部 `.cpp`、IPC 栈守卫、ES8311 驱动、Arduino HAL I2C 垫片、GFX 8 文件；include 增 `app/src/audio`。
- `main/app_main.cpp`：`MOTONAV_INCLUDE_APP 1`，`setup()` + `for(;;) loop()`。
- 新增 compat：`BLEDevice.h`、`BLEServer.h`、`BLEUtils.h`、`BLE2902.h`、`BLESecurity.h`、`BLEHIDDevice.h`、`ble_nimble_core.cpp`、`SPI.h`、`Stream.h`、`esp32-hal-i2c.h`、`ArduinoHalI2c.cpp`。
- 扩充 compat：`ArduinoCompat.h/.cpp`（PI/进制宏、`ESPClass ESP`、`attachInterrupt`）、`StringCompat.h`（`concat(const char*,size_t)` / `toCharArray`）、`PrefsCompat.h/.cpp`（`getBytesLength`）、`Print.h`（`Stream` / `printf` / `<math.h>`）、`SerialCompat.h`（继承 `Stream`、`using Print::write`）、`WireCompat.h/.cpp`（`busHandle()` / `clockHz()` / `readBytes`）。

### 8.3 最终产物

| 项 | 值 |
|---|---|
| 构建命令 | `idf.py -C <project> -B D:\esp556_build\motonav_175c build` |
| 结果 | `EXIT=0`，日志无任何 `error:` |
| 固件 | `D:\esp556_build\motonav_175c\motonav_175c.bin` = **1,286,944 B**（0x13A320，最终版见 PLAN-004） |
| app 分区 | 换成源工程真实映射后为 0x480000，剩 0x346400（**73% free**） |
| DIRAM | 231,319 B / 341,760 B（67.68%，剩 110,441 B） |
| 关键配置 | NIMBLE enabled / central+peripheral / MAX_CONNECTIONS=1 / MTU=517 / NVS_PERSIST / EXTERNAL / SPIRAM / FREERTOS_HZ=1000 全部生效 |
| 构建目录 | `D:\esp556_build\motonav_175c`（Y: 是 UNC，CMake/Ninja 的 `cmd.exe /C "cd ."` 不支持） |

### 8.4 真机验收清单（待老大）

烧录：`idf.py -B D:\esp556_build\motonav_175c -p PORT flash`。重点看：① 屏与触控初始化；② App 扫描到 `MotoNav-XXXX`；③ 配对码屏显 + 加密完成；④ `U,1`/`CAP,*`；⑤ `'B'`/`'M'` 大帧 ACK；⑥ HID 媒体键；⑦ AMS。任何异常贴串口日志回来。

---

> **下一步**：已编译到零错误并生成可烧录固件；等老大真机验收结果。BLE 字节级问题按 `§1.3` 契约逐项核对，外设问题进入 P3。web 烧录站已搁置。
