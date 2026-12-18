# 固件 ↔ iOS App 蓝牙通信协议（完整说明）

> 适用固件：`FW_VERSION = v7.12.10-pages.175c.9`（`main/app/src/core/FirmwareConfig.h`）
> 本文是固件侧 BLE 通信的**权威说明**，覆盖配置、连接配对、全部交互协议（下行命令 + 上行通知 + 二进制分包）。
> 所有协议实现集中在 `main/app/src/connectivity/`、`main/app/src/protocol/`、`main/app/src/power/`、`main/app/DeviceInstruments.h`。
> 维护约定：新增或修改任何 BLE 命令/通知，必须同步更新本文的协议表与变更记录。

---

## 1. 通信架构总览

固件作为 **BLE 外设（Peripheral / GATT Server）**，iOS App 作为 **中央设备（Central）**。采用 Nordic UART Service（NUS）风格的两个特征做双向通信，另有一组 HID 服务特征维持 iOS 系统级媒体/来电通道。

```
iOS App (Central)
   │  Write  ──────────────▶  RX 特征 (6e400002)   文字命令 / B 位图 / M 大块
   │  Notify ◀──────────────  TX 特征 (6e400003)   ACK / 状态 / 触摸事件 / 流数据
   │  Subscribe ───────────▶  HID 输入报告 (0x1812)  媒体按键（固件→iOS）
   └── 配对绑定 + 加密（Passkey 显示配对）
```

**数据流关键设计**：BLE 回调线程只把收到的字节原样压入 `rxq` 环形队列（48 槽 × 512 字节），主循环 `pumpRx()` 再取出交给 `handleMessage()` 解析。这样避免在 BLE 线程做重活/重入渲染。两个例外在回调里直接处理：`#f,` / `#q,`（保存并重启），因为要与主循环解耦。

- 接收队列：`DeviceContext.h` 的 `rxq` / `RxCB`（`Bluetooth.h:156`）
- 队列消费：`pumpRx()` → `handleMessage()`（`CommandReceiver.h:689`）

---

## 2. BLE 配置参数（手机端必须一致）

| 项 | 值 | 说明 / 源码 |
|---|---|---|
| 设备名 | `HYC-XXXX` | XXXX = 蓝牙 MAC 地址最后两字节（`DeviceName.h:4`，`makeBleName()`） |
| Service UUID | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` | NUS 服务（`DeviceContext.h:133`） |
| RX UUID（手机→固件） | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` | 属性：WRITE / WRITE_NR / **WRITE_ENC / WRITE_AUTHEN**（配对后才可写） |
| TX UUID（固件→手机） | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` | 属性：NOTIFY + BLE2902 CCCD 描述符 |
| HID 服务 UUID | `0x1812`（Human Interface Device） | 广播里附带，维持 iOS 媒体/HID 通道（`MotoNav.ino:301`） |
| Appearance | `GENERIC_HID` | 广播包（`MotoNav.ino:302`） |
| MTU | 517（请求值，最大 512 字节有效载荷） | `BLEDevice::setMTU(517)`（`MotoNav.ino:265`） |
| PHY | 1M + 2M（手机请求 2M 时同意） | `ble_gap_set_prefered_default_le_phy`（`MotoNav.ino:268`） |
| 数据长度 | 251 字节空中包 / 2120 μs | `ble_gap_write_sugg_def_data_len`（`MotoNav.ino:270`） |
| 广播 | Service UUID + 0x1812 + Scan Response | `MotoNav.ino:299-305` |
| 绑定/加密 | 绑定 + MITM 保护 + Secure Connection | `sec->setAuthenticationMode(true,true,true)`（`MotoNav.ino:276`） |
| 配对方式 | Passkey 显示（IO_CAP_OUT），6 位随机码，每次配对重新生成 | `setCapability(ESP_IO_CAP_OUT)` / `setPassKey(false)` / `regenPassKeyOnConnect(true)`（`MotoNav.ino:275-278`） |
| 配对窗口 | 开机 2 分钟内，或当前**没有任何绑定设备**时 | `PAIR_WINDOW_MS = 120000`（`DeviceContext.h:299`），`pairingAllowed()`（`Bluetooth.h:10`） |
| 已绑定手机配对 | 窗口外拒绝新配对（ Shows passkey 但 `pairLocked=true`） | `SecCB::onPassKeyNotify`（`Bluetooth.h:15`） |
| 接收上限 | 单包 ≤ 512 字节，队列 48 条 | `RXQ_MAX` / `RXQ_SLOTS`（`DeviceContext.h:141-142`） |

**初始化顺序（重要）**：`BLEDevice::init()` 被前置到 `setup()` 最开头（`MotoNav.ino:129`），早于语音/显示等内存大客户。原因是 BLE controller 的 ACL/RX/HCI 缓冲必须一次性从 internal DMA 分配；若等内存见底再初始化，广播包会写不进 UUID/设备名，导致 App 扫不到设备（T-121 抓日志坐实）。业务层 GATT 服务注册仍在后面（`MotoNav.ino:265-305`）。

---

## 3. 连接与配对流程

### 3.1 扫描与连接
1. 固件上电即开始广播（广播名 `HYC-XXXX`）。开机动画期间 BLE 已就绪，手机可连接并发校时等命令——开机循环里 `pumpRx()` 会消化队列。
2. App 按设备名前缀 `HYC-` 或 Service UUID 过滤扫描结果。
3. App 连接 → 发现服务 → 订阅 TX 特征通知（写 CCCD = 0x0001）。

### 3.2 配对（Passkey）
- 首次连接且未绑定：`SecCB::onPassKeyNotify(k)` 生成一个随机 6 位码，置 `pairReq=true`，圆屏显示该码；App 弹输入键盘，用户输入。
- `onAuthenticationComplete()` 检查 `encrypted && authenticated`，成功则置 `bleAuthed=true`、`bleAuthAt=millis()`、`authNotifies=0`。
- **所有 TX 通知和 RX 写都要求 `bleConnected && bleAuthed`**：未通过验证的手机，固件什么都不发，写特征也会被 GATT 拒绝（WRITE_ENC/WRITE_AUTHEN）。

### 3.3 认证完成后的能力通告
认证通过后，固件在 **0.3 / 1.5 / 4 秒** 三个时刻各发一组（应对手机订阅通知晚于加密的情况），随后进入正常状态推送（`Notifications.h:9-29`）：

| 上行通知 | 含义 |
|---|---|
| `CAP,CTL,1` | 支持控制协议 |
| `CAP,AUD,1` | 支持音频/开机音 |
| `CAP,IMU,1` | 支持 G 仪表 / IMU 流 |
| `CAP,GLOG,1` | 支持 G 日志 |
| `CAP,GMOT,1` | 支持 G 运动事件 |
| `CAP,HID,1` | 支持媒体 HID（`MUSIC_CONTROL_ENABLED` 时） |
| `CAP,LYR,1` | 支持歌词（`MUSIC_CONTROL_ENABLED` 时） |
| `U,1` | 认证通过标志（App 收到即可开始交互） |
| `CTL,<...>` | 当前控制状态（见 §5.2） |
| `AMC,<mask>` / `HID,<mode>,<ready>` / `ML,<0\|1>` | 媒体相关初始状态（编译开关内） |

App 可用 `#GB?` 请求重发一组能力通告（含 `CAP,BLD,1` 建筑能力，`Notifications.h:72-81`）。

### 3.4 断线重连
- `ServerCB::onDisconnect()`：清 `bleConnected`、重置 HID 订阅态，然后**异步**重启广播 `BLEDevice::startAdvertisingAsync()`（T-121：同步调用会因持 HCI 锁时重入触发 spinlock 断言崩溃）。
- 每个连接维护 `mediaConnectionEpoch`（连接代数）。重连后 epoch 变化，HID 脉冲、G 流、歌词等会话态据此自动复位，避免上一个连接的残留状态串到新会话。
- `#UNPAIR`：解除配对。**只删"其他"手机，保留当前正在连接的这台**（`CommandReceiver.h:509`）。

---

## 4. 下行命令：手机 → 固件（文字类）

所有文字命令为 **ASCII 字符串**（UTF-8 文本命令除外），写入 RX 特征。固件 `handleText()` 逐条匹配（`CommandReceiver.h:123`）。约定：`#` 开头的为控制命令；无 `#` 且含逗号的为导航主指令；不认识的 `#...` 一律忽略（不会被误当导航方向）。

### 4.1 特殊命令（BLE 回调线程直接处理）
| 命令 | 含义 | 生效 |
|---|---|---|
| `#f,<0\|1>` | 快速刷屏开关 | 写 NVS `fastf` 后立即 `ESP.restart()` |
| `#q,<40\|60\|80>` | RGB 屏数据线时钟 MHz | 写 NVS `qspi` 后立即 `ESP.restart()` |

> 这两条在 `RxCB::onWrite()` 里拦截（`Bluetooth.h:162-171`），不入队列；`CommandReceiver.h:450/464` 的同名分支是给串口等其他入口的兼容路径。

### 4.2 控制 / 系统设置（带 ACK）
| 命令 | 含义 | 参数范围 | ACK |
|---|---|---|---|
| `#CTL` / `#CTL?` | 请求当前控制状态 | — | `CTL,...` |
| `#TM,<...>` | 主题设置 | 见 `DeviceControls::receiveTheme` | `CTL,...`（若状态变） |
| `#PS` / `#PS?` | 请求省电设置 | — | `PS,<usb>,<battery>` |
| `#PS,<usb>,<battery>` | 设置 USB/电池省电秒数 | 合法值见 `parsePower` | `PS,<usb>,<battery>` |
| `#DIAL,<n>` | 表盘样式 | 0~13（见下表） | `DIAL,n` |
| `#LAYOUT,<n>` / `#LAYOUT?` | 巡航仪表布局 | 0~1 | `LAYOUT,n` |
| `#TRANS,<n>` / `#TRANS?` | 页面切换效果（0 叠层 / 1 iOS 平移） | 0~1 | `TRANS,n` |
| `#BG,<n>` / `#BG?` | 巡航背景套系 | 0~COUNT-1 | `BG,n` / `BG,n,count` |
| `#AUTOFF,<sec>` / `#AUTOFF?` | 自动关机档位 | 0 / 300 / 900 / 1800 / 3600 / 10800 | `AUTOFF,sec` |
| `#SS,<0\|1>,<sec>` / `#SS?` | 屏保开关 + 空闲秒数 | sec 合法值见 `ssIdleValid` | `SS,en,sec` |
| `#BOOT,<id>` | 开机动画样式 | 见 `BootAnimation::parse` | `BOOT,id`（失败 -1） |
| `#VP,wake,<f>` | 语音唤醒阈值 | 0.40~0.9999 | `VP,wake,x,cmd,y,gain,z` |
| `#VP,cmd,<n>` | 语音命令阈值 | 1~99 | 同上 |
| `#VP,gain,<f>` | 麦克风增益 dB | 0~48 | 同上 |
| `#VP?` | 查询语音三项 | — | 同上 |
| `#VP,RST` | 恢复语音默认（**会重启**） | — | 回默认 ACK 后重启 |
| `#GB?` | 请求能力通告（含 `CAP,BLD,1`） | — | 一组 `CAP,...` |

`#DIAL` 表盘编号：0 经典 / 1 数字 / 2 运动 / 3 速度 / 4 罗马 / 5 阿拉伯 / 6 黑盘 / 7 极简 / 8 渐变纯速度 / 9 小财犬 / 10 robot-face / 11 Halo / 12 Summer / 13 驾驶员（`DIAL_COUNT=14`，见 `DeviceContext.h`）。

`#VP` 设置走运行时 API（`sr_engine_set_*` / `audio_hw_set_gain`）立即生效 + NVS 持久化；无论设置成功与否都回当前权威值供 App 刷新滑块。`#VP,RST` 因 MultiNet 阈值有下限、运行时降不到位，采用"清 NVS + 重启由初始化重建默认"的可靠路径（`CommandReceiver.h:307-329`）。

### 4.3 开机音 / G 仪表（带 ACK）
| 命令 | 含义 | ACK |
|---|---|---|
| `#BS` | 查询开机音设置 | `BS,<en>,<volume>` |
| `#BS,<en>,<volume>` | 设置开机音开关/音量（en 0/1，volume 0~100） | `BS,<en>,<volume>`（非法回 `BS,ERR`） |
| `#GD` | G 传感器诊断 | `GD,<state>,<samples>,<errors>` |
| `#GQ` | G 仪表状态 | `GC,<state>,<ref>,<angle>` |
| `#GC,<ref>,<angle>` | 手动标定安装方向（ref 0~2，angle 0~359；运动中拒绝） | `GC,<state>,<ref>,<angle>` |
| `#GS,<token>,<rate>` | IMU 数据流（rate=20 连续流，0 停止；token 8 位十六进制） | `GS,<token>,<0\|1>` |

IMU 流开启后，固件通过 TX 连续 notify 打包的 `gStream.bytes`；停止时回 `GS,<token>,0`（`DeviceInstruments.h:159-184`）。

### 4.4 导航数据（App 导航中高频推送，无 ACK）
| 命令 | 含义 / 格式 |
|---|---|
| `<dir>,<dist>[,<angle>]` | **导航主指令**。`dir` 方向字符（箭头方向；`A`=到达），`dist` 距离（米），可选 `angle` 转向角度 |
| `#v,<speed>` | 实时车速（整数 -1~999，-1 表示无有效速度） |
| `#p,<fr>,<xd>,<yd>,<hd>,<kmh>` | 定位：帧号、相对坐标 ×10（米）、朝向、车速。带转弯速率与 0.4s 平滑修正 |
| `#e,<rm>,<eta>,<lt>` | 行程信息：剩余米、到达时间 HHMM、红绿灯数 |
| `#c[,frame,x,y,spd,type,...]` | 小地图电子眼列表；单独 `#c` 清空 |
| `#k[,limit,dist]` | 当前电子眼限速/距离；单独 `#k` 隐藏 |
| `#g,<d>` | 前方红绿灯距离；单独 `#g` 隐藏 |
| `#j,<hex...>` | 车道信息（每 2 个十六进制字符一条：背景色 + 前景色） |
| `#u[,a,b,st,...]` | 路况分段：起、止、状态循环；单独 `#u` 清空 |
| `#y,<0\|1>` | 重新规划中开关 |
| `#h,<min>` / `#h` | 更快路线省几分钟 / 收起 |
| `#x,<0\|1>` | GPS 信号弱 |
| `#O,<m>/<min>/<max>` | 行程统计：里程米/分钟/最高车速 |
| `#r,<1\|2>` | 走过路线：1 变灰、2 擦除 |
| `#m,<0\|1>` | 地图显示开关 |
| `#Q,<0\|1>` | 弯道上色开关 |
| `#t,<theme>[,<...>]` | 地图配色主题（0~11）；带第三字段时各主题独立地图数据 |
| `#L<ms>` | 转向预判提前量（0~800 ms） |
| `#R,<nearestQuarter>,<exactDeg>` / `#D<deg>` | 屏幕旋转（iOS 用 `#R`，Android 兼容 `#D`） |
| `#n,<0\|1>` | 夜间配色（主题会话期内忽略） |
| `#b,<5..255>` | 亮度（主题会话期内忽略） |
| `#w,<0\|1>` | 清爽模式 |
| `#o` | 不显示原路线 |
| `#z,<0\|1>` | 巡航模式开关：`1` → `cruiseStart()` 完整进入（含自动回主页）；`0` 仅清标志 |
| `#M1` / `#M0` | 路程进度开关 |
| `#J` | 到达途经点特效 |
| `#CN,<text>` | 巡航当前道路名（UTF-8） |
| `#CW,<text>` | 前方设施预警文本（UTF-8） |
| `#JL,<meter>,<sec>` | 巡航里程/时长 |
| `#WXRESET` | 清天气 |
| `#W,...` / `#WX,...` | 天气数据（`parseWeather` / `parseWeatherExtra`） |
| `P` | 心跳（仅刷新 `lastRxMs`，不改状态） |
| `C` | 清除导航状态、回待机首页 |

### 4.5 校时 / 红绿灯
| 命令 | 格式 | 校验 |
|---|---|---|
| `#TIME,<epochSeconds>,<tzOffsetSeconds>` | Unix 秒（2020-01-01~2100）+ 时区秒（可负，≤14h） | 越界整条丢弃（`HomeClock.h:21`） |
| `#TLA,<id>,<lifeMs>` | 红绿灯数据帧有效锚点；id>0 时 life 1~1500，id=0 时 life=0 表示清 | `TrafficLightFrame::receive` |
| `#TLS,<src>,<n>,<d,st,ms,w,sh,life>...` | 多灯相位快照：src 必须=1，n 1~4，每灯 6 字段，方向不重复 | `TrafficLightLab::receive`（`TrafficLightLab.h:68`） |
| `#TL,<src>,<st>,<ms>,<d>,<w>,<sh>,<life>` | 单灯快照（兼容旧版），src 1 或 2 | 同上 |
| `#TL,0` | 清空路口数据 | 同上 |
| `#TLP,1` | 布局预览（占位 5 秒） | — |

单灯 6 字段含义：`d` 方向（1 左 / 4 直 / 2 右 / 0 未识别）、`st` 状态（-1~255）、`ms` 剩余毫秒（0~999000）、`w` 等待（0~999）、`sh` 显示（0~255）、`life` 有效时长（1~3000）。

### 4.6 来电 / 音乐
| 命令 | 含义 |
|---|---|
| `#i,1,<number>` / `#i,0` | 来电显示 / 挂断（号码截 16 字符；此来源允许触屏接听） |
| `#LY,<gen>,<titleRev>,<artistRev>` | 歌词位图版本号确认（与 Apple Media revision 对齐才接收） |
| `#ML,<0\|1>` | 歌词显示开关；关闭时请求 `T,M,Q` 刷新标题/歌手 |
| `#HM,<0\|1>` | 媒体 HID 模式开关（开：固件用 HID 发按键；关：经 App 控制） |
| `#Z,<have>,<play>,<actions>` | 音乐状态（是否有歌/播放中/可用动作位） |
| `#ZACK,<0..5>` | 音乐操作确认，用于板端 ACK 显示（非 HID 模式） |
| `#AMS?` | 请求 Apple Media 状态重发 |

---

## 5. 上行通知：固件 → 手机（TX Notify）

全部经 TX 特征 notify，**需 `bleConnected && bleAuthed`**。`sendPendingAck()` 在主循环统一发送（`Notifications.h:3`）。约定：`ACK` 类为命令回复（变量 `pendingXxxAck`），`T,` 为固件主动事件，其余为状态推送。

### 5.1 命令 ACK 汇总
| 通知 | 对应命令 | 备注 |
|---|---|---|
| `DIAL,n` | `#DIAL` | 失败回当前值 |
| `LAYOUT,n` | `#LAYOUT` / `#LAYOUT?` | |
| `TRANS,n` | `#TRANS` / `#TRANS?` | |
| `BG,n[,count]` | `#BG` / `#BG?` | 查询时带套数 |
| `BGERR,<reason>` | `#BG,5` 用户背景上传失败 | reason: `alloc`/`write`/... |
| `AUTOFF,sec` | `#AUTOFF` / `?` | |
| `SS,en,sec` | `#SS` / `?` | |
| `BOOT,id` | `#BOOT` | |
| `VP,wake,x,cmd,y,gain,z` | `#VP*` | x=0 表示模型默认 |
| `BS,en,vol` | `#BS` / `#BS,...` | |
| `GC,state,ref,angle` | `#GQ` / `#GC` / 标定事件 | |
| `GD,state,samples,errors` | `#GD` | |
| `GS,<token>,<0\|1>` | `#GS` / 流结束 | |
| `K,<type>,<id>` | M 大块接收成功确认 | |
| `N,<type>,<id>` | M 大块接收失败/资源不足 | |

### 5.2 状态推送
| 通知 | 格式 | 频率/触发 |
|---|---|---|
| `U,1` | 认证完成 | 认证后 3 次 |
| `CTL,<rev>,<tunnel>,<locked>,<asleep>,<pending>` | 控制状态：版本号、隧道模式、锁定、休眠、待处理位（rev 为 4 位十六进制） | 状态变化时（`controlSendStatus`） |
| `PS,<usbSec>,<batSec>` | 省电设置 | 查询/变更 |
| `V,<pct>,<chg>,<usb>,<mv>` | 电量百分比、充电中、USB 插入、毫伏 | 周期（`BatteryPolling.h:35`） |
| `AMC,<mask>` | Apple Media 控制掩码 | 媒体事件 |
| `HID,<mode>,<ready>` | 媒体 HID 模式与就绪态 | 会话/模式变化 |
| `ML,<0\|1>` | 歌词开关状态 | 变更 |
| 分步用时 | `pendingProf`（格式见 `MapFrame.h`） | 地图渲染分步 |

### 5.3 主动事件（`T,`）
| 通知 | 触发 / 含义 |
|---|---|
| `T,CS` | 请求 App 启动高德巡航引擎（语音"开启巡航"触发；App 成功后回 `#z,1`） |
| `T,CE` | 通知 App 结束巡航会话（板端主动退出时） |
| `T,M,Q` | 请求 App 重发标题/歌手位图（歌词开启或换连接时） |
| `T,W` | 请求天气数据（超过 15 分钟无天气时，`PageNavigation.h:444`） |
| `T,P,<x>,<y>` | 触摸按下坐标（画布坐标） |
| `T,A` | 来电时长按接听（HOLD_MS=200ms） |
| `T,M,P,<x>,<y>,<button>` | 音乐：上一首（button=0） |
| `T,M,T,<x>,<y>,<button>` | 音乐：播放/暂停（button=1） |
| `T,M,N,<x>,<y>,<button>` | 音乐：下一首（button=2） |
| `T,M,H,<x>,<y>,<button>` | 无音乐数据时把触摸透传给 App 处理 |

音乐控制优先级：Media HID 就绪 → 固件直接通过 HID 报告发按键（不发 `T,M,*`）；HID 不可用且 `appleMedia.controlReady` → 走 AMS；否则发 `T,M,*` 让 App 控制。

### 5.4 G 仪表二进制流
`#GS,token,20` 开启后，TX 连续 notify `gStream.bytes`（二进制包，非文本），携带姿态/运动数据；`gStreamSessionTick()` 按 epoch 与认证状态管理生命周期（`DeviceInstruments.h:147`）。

---

## 6. 二进制分包协议

除文字命令外，还有两类二进制包，靠第 1 字节 `'B'` / `'M'` 区分（`handleMessage()`，`CommandReceiver.h:692-693`）。

### 6.1 `B` — 文字/图片位图分片（`TextBitmapReceiver.h`）
用于导航路名、天气、音乐封面/歌词等**预渲染位图**，4bit 灰度。

```
字节: 0    1      2     3     4      5    6      7    8    9     10...
      'B'  slot  id   part  parts  wLo  wHi   h   offLo offHi  data...
```
- `slot`：图片槽位（0~`IMG_SLOTS-1`）；`id`：图片版本；`part`/`parts`：当前片/总片（≤32）
- `w`（16 位 little-endian）、`h`：位图宽高；`off`（16 位）：本片在缓冲区中的字节偏移
- 数据长度 = `n-10`；单图总字节 = `ceil(w/2)*h`，超过 `IMG_MAX` 拒绝
- 收齐所有片（bitmask 判定）→ recv/show 双缓冲交换，`navDirty=true` 触发重绘
- `w=0 || h=0 || parts=0`：清空该槽
- slot 12（歌词）额外校验 generation/revision，防止显示旧图

### 6.2 `M` — 地图/路线大块分片（`BulkReceiver.h`）
用于地图栅格、路线、原路线（ghost）、栅格瓦片、用户背景等大数据。

```
字节: 0    1     2    3    4      5    6      7..10     11..14    15...
      'M'  type  id  partsLo partsHi seqLo seqHi  total(4)  off(4)   data...
```
- `type`：1 地图 / 2 路线 / 3 栅格瓦片 / 4 ghost 原路线 / 5 用户巡航背景（type 0 保留给 iOS 时钟队列，不用）
- `parts`/`seq`：总片数/当前片序号（16 位）；`total`/`off`：总字节/偏移（32 位 little-endian）
- 每片用 `mask` 去重；`got >= parts` 收齐 → 按 type 校验 payload（`validateMapPayload` 等）→ 解析
- type=5 收齐后提交到 `userbg` 分区，成功自动切到背景套系 2 并回 `BG,2,count`；失败回 `BGERR,<reason>`
- 收齐回 `K,<type>,<id>`；校验失败/资源不足回 `N,<type>,<id>` 并清空允许重发

---

## 7. 配对 / 安全注意事项

1. **写权限受保护**：RX 特征带 `WRITE_ENC | WRITE_AUTHEN`，未配对手机连写都写不进来。
2. **通知单向门控**：`sendPendingAck()`、`controlSendStatus()`、`gInstrumentNotify()` 都检查 `bleConnected && bleAuthed`。
3. **配对窗口**：仅开机 2 分钟内或无绑定设备时可配新机；窗口外即便显示 passkey 也 `pairLocked=true`（`SecCB`）。
4. **忘掉配对**：`#UNPAIR` 只删其他设备、保留当前连接，避免把自己踢下线。
5. **会话隔离**：`mediaConnectionEpoch` 在每次连接/断开时递增，HID/歌词/G 流/电源设置会话据此复位，防止跨连接状态污染。
6. **断连重广播异步化**：`onDisconnect` 必须走 `startAdvertisingAsync()`，同步调用会崩溃（T-121）。

---

## 8. iOS App 对接检查清单

- [ ] 扫描 `HYC-` 前缀或 Service UUID `6e400001-...-e50e24dcca9e`
- [ ] 连接后做 Passkey 配对（屏幕显示 6 位码）
- [ ] 订阅 TX 通知（CCCD=0x0001），等待 `U,1` 后再开始业务交互
- [ ] 解析认证后的 `CAP,*` 能力通告，按能力开放 UI 功能
- [ ] 文字命令写 RX（≤512 字节/包）；大图/地图走 `B` / `M` 分包
- [ ] 处理 ACK 回包（尤其 `DIAL/BG/VP/AUTOFF/SS` 等回的是"当前生效值"，UI 应以回包为准）
- [ ] 心跳 `P` 维持在线；`C` 清屏；`T,*` 事件按需响应（如 `T,CS` 启动巡航、`T,W` 推天气、`T,M,*` 控音乐）
- [ ] 断线后重连走新 epoch，不复用旧会话状态

---

## 9. 变更记录

| 日期 | 变更 |
|---|---|
| 2026-12-18 | 初版：完整梳理 BLE 配置、连接配对、下行文字/二进制命令全表、上行通知与事件、安全与对接检查清单。固件基线 `v7.12.10-pages.175c.9`。 |
