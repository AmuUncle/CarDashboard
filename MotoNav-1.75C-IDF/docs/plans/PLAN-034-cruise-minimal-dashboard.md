# PLAN-034 巡航精简仪表界面

| | |
|---|---|
| **日期** | 2026-12-07 |
| **状态** | 实施中（用户确认全量恢复字库 + 巡航中文固件直画） |
| **级别** | A（固件绘制分支 + 中文字库恢复 + iOS App 数据下发 + 新 BLE 命令） |
| **台账** | T-033 |

## 1. 目标与验收标准

巡航模式下不再显示地图底图，改为一块深蓝科技风的关键信息仪表：中央大车速、右上限速牌、超速红环、左右蓝色弧光带、当前道路名牌、前方设施预警行、底部巡航里程/时长。所有显示项必须是**锁屏后仍稳定可得**的数据，彻底不进 `drawMapFrame()` 的地图渲染路径。

验收：
- `#z,1` 进入巡航后，无论地图数据是否有效，都显示精简仪表而非地图页；`#z,0` 退出巡航恢复原逻辑。
- 车速、限速牌、超速红边沿用现有组件，显示正确；锁屏后仍随定位/高德回调持续更新。
- 道路名牌（若做）走 B 包位图，随位置变化按节流刷新；前方设施预警、巡航里程/时长（若做）显示正确。
- 巡航时不再触发 `mapInit()` 的 1.46 MiB 分配，不再出现 `MAP MEMORY LOW`；其余表盘、导航、地图、BLE 校时无回归。

## 2. 数据来源核实结论（前置调研，已逐行核对源码）

### 2.1 巡航可得 vs 不可得

| 信息项 | 高德/手机数据源 | 巡航可得 | 项目已接 | 通道 | 锁屏后 |
|---|---|---|---|---|---|
| 当前车速 | `CLLocation.speed` | ✅ | ✅ `#v` | 文本 | ✅ 持续 |
| 经纬度/位置 | `CLLocation.coordinate` | ✅ | ✅ `#GPS`/`#p` | 文本 | ✅ 持续 |
| 行驶航向 | `CLLocation.course` | ✅ | ✅ `#p` 帧 | 文本 | ✅ 持续 |
| 限速信息 | 巡航电子眼 `limitSpeed` | ✅ | ✅ `#k` | 文本 | ✅ 持续 |
| 前方设施预警 | `updateCruiseElecCameraInfos` + `updateTrafficFacilities` | ✅ 巡航专有 | ✅ `#c` + `cruiseRaw` | 文本/位图 | ✅ 持续 |
| 巡航里程/时长 | `AMapNaviCruiseInfo.cruisingDriveDistance/Time` | ✅ | ⚠️ 仅写 App 文案 `info`，未发板子 | 需新增文本 | ✅ 持续 |
| 精确道路名称 | `AMapReGeocode.roads[].name` | ⚠️ 需逆地理编码 | ❌ 未接 | 位图（B 包） | ✅ 网络可用 |
| 车道数/车道图 | `showLaneBackInfo:laneSelectInfo:` | ❌ 导航近路口才有 | ✅ `#j`（仅导航） | — | — |
| 转向箭头/剩余里程/红绿灯/路况光柱 | `updateNaviInfo` 等导航态回调 | ❌ 巡航 `stopNavi()` 后不触发 | — | — | — |

关键结论：**车道、转向、剩余里程等是导航态专属数据，巡航 `stopNavi()` 后高德根本不回调**，不是板子不支持。可参考用户样图，但这几项必须用真实可得信息替代。

### 2.2 中文显示路线变更（用户 12-07 拍板）

原设计中文走位图通道（固件无字库）。用户确认改为**全量恢复中文字库 + 固件直画**：

- T-027 从 CMake 和 include 链摘除了 `cn_assets.cpp` / `FontGallery.h`，但 `cn_assets.{h,cpp}`、`CnText.h`、`CnFontDefs.h` 源文件全部保留。恢复只需：CMake 加回 `cn_assets.cpp` 编译；include 链恢复 `cn24`/`cnText`（只挂字库头，不恢复字体展示页）。
- 代价：全量 3732 字 `cn24` 约 +1.1MB rodata，PSRAM heap 可见量从约 4.5MB 降到约 3.4MB，导航 `mapInit` 内存风险回升（用户已知悉并接受）。
- 收益：道路名、前方预警、里程标签都由 App 发 UTF-8 文本命令，固件 `cnText(cn24,…)` 直接画，**App 端不再需要逆地理编码位图 / 预警位图**，`TextImage`/`B` 包通道本任务完全不碰。

### 2.3 两条 BLE 通道（本任务只用通道①）

- **通道①文本裸数据**：`BleLink.send()` = `Data(msg.utf8)`。固件 `CommandReceiver.h` 按前缀解析成全局变量，UI 形状/颜色/布局全在固件写死。车速、限速、电子眼、巡航里程、道路名、预警文本都走这里。
- **通道②位图**：`TextImage.swift` + `B` 包 + `drawTextImg`。本任务不使用，保持原状（导航路名/底部信息、天气、音乐、来电等继续用位图）。

### 2.4 重绘机制

命令只改全局变量 + 置 `navDirty`；主循环 `MotoNav.ino:409` 在 `inNav && navDirty && !fxOn && !callOn && !pairOn && page==0 && !sliding` 时调一次 `drawNavFrame()`，每帧 `fillScreen` 全清重绘（禁局部擦除铁律）。

## 3. 界面设计（A 方案：接受替代）

参考用户样图（深蓝科技风），把三处"无数据"元素替换为巡航真实可得信息，视觉语言保持一致。

### 3.1 布局坐标（466×466 圆屏，沿用 `DeviceContext.h` 常量）

```text
                  ┌─────────────────────┐
                  │  drawStatus() 状态栏 │  y≈20~40
                  │   [限速牌 80]  ←右上 │  bx=298, by=76（#k，现成）
                  │     大车速 68        │  SPEED_Y=50, size5
                  │      km/h            │  SPEED_Y+46
                  │  弧光带╱   ╲弧光带   │  arcBand 左右两段
                  │   (静态透视车道装饰) │  ICON_CY≈188（几何绘制，无动态数据）
                  │   [前方:急弯 300m]   │  预警行 y≈285（新增 printCentered）
                  │  ┌───────────────┐   │
                  │  │  京沪高速      │   │  路名牌 ROAD_Y=334（B 包 slot0 + fillRoundRect）
                  │  └───────────────┘   │
                  │  巡航 12.3km · 8min  │  BOTTOM_Y=372（新增文本，巡航里程/时长）
                  └─────────────────────┘
        外圈：超速红环 fillRingBand(228,233,C_RED)（现成）
```

### 3.2 逐项落地与替代决策

| 区域 | 显示内容 | 数据来源 | 通道 | 固件现状 | 改动 |
|---|---|---|---|---|---|
| 顶部状态栏 | 时间/电量/BLE/GPS | 系统+遥测 | 文本 | ✅ `drawStatus()` | 无 |
| 右上 | 限速牌+距离 | 巡航电子眼 `limitSpeed` → `#k` | 文本 | ✅ `drawSpeedBlock` 已含红圈白底+距离 | 无 |
| 中央 | 大车速 km/h（超速变红） | `#v` | 文本 | ✅ `drawSpeedBlock` | 无 |
| 超速 | 外圈红环+红字 | 本地比较 | — | ✅ `fillRingBand` | 无 |
| 左右 | 蓝色弧光带 | 本地绘制 | — | ⚠️ `arcBand(a0,a1,rIn,rOut,c,alpha)` 现成 | 新增调用 |
| 中部 | 静态透视车道装饰 | 无数据源，纯装饰 | — | ❌ 无车模素材 | 几何绘制（可选，见 6.1） |
| 中下 | 前方设施预警+距离 | `FacTypes.name` 拼中文 → `#CW` | 文本(cnText) | ❌ 需新增 | 两端补 |
| 下方 | 当前道路名牌 | 逆地理编码路名 → `#CN` | 文本(cnText) | ❌ 需新增 | 两端补 |
| 底部 | 巡航里程·时长 | `AMapNaviCruiseInfo` → `#JL` | 文本 | ❌ 需新增 | 两端补 |

### 3.3 明确放弃（巡航无数据源，勿浪费空间）

- 底部三箭头车道图：`showLaneBackInfo` 导航近路口回调，巡航不触发 → **替换为前方设施预警行**。
- 3D 车道随车道变化 + 车模：无车道数据、无车模素材 → **降级为静态透视装饰**，车用几何图形示意，不随数据变化。
- 原图 `2.5km / 8min`（剩余里程/时间）：巡航只有已走里程/时长，语义不同 → **改用"巡航"前缀**避免误解。

## 4. 命令与协议变更

| 命令 | 方向 | 格式 | 固件解析 | 用途 |
|---|---|---|---|---|
| `#v,kmh` | App→固件 | 已有 | `speedKmh` | 车速（无变化） |
| `#k,limit,dist` | App→固件 | 已有 | `camLimit/camDist/hasCam` | 限速牌（无变化） |
| `#c,frame,x,y,spd,type…` | App→固件 | 已有 | `mapCamX/Y/Typ…` | 前方设施点（无变化） |
| `#p,frame,x,y,hdg,kmh` | App→固件 | 已有 | `posX/posY/posHdg` | 车标位置（精简页不用，可继续发） |
| **`#CN,<utf8道路名>`** | App→固件 | **新增** | `cruiseRoadTxt` | 巡航当前道路名，App 逆地理编码后节流发，固件 `cnText` 画 |
| **`#CW,<utf8预警文本>`** | App→固件 | **新增** | `cruiseWarnTxt` | 前方设施预警（如"急弯 300米"），App 用 `FacTypes.name` 拼，固件 `cnText` 画 |
| **`#JL,distM,durS`** | App→固件 | **新增** | `cruiseDistM/cruiseDurS` | 本次巡航里程(米)/时长(秒)，App 在 `mnCruiseInfo` 中发 |

- 三条新命令前缀 `#CN/#CW/#JL` 全局 grep 确认无冲突；必须解析在 `CommandReceiver.h:411` 的兜底 `if (m.startsWith("#")) return;` **之前**，否则被吞。
- 三条命令仅巡航态 meaningful，任意时刻都解析并存值，非巡航不显示即可（避免状态不同步）。
- 文本用 UTF-8（`Data(msg.utf8)`）；固件 `cnText` 遇表外字静默跳过，不崩。

## 5. 改动清单

### 5.1 固件（`MotoNav-1.75C-IDF/main/app`）

| 文件 | 变更 |
|---|---|
| `main/CMakeLists.txt` | 恢复 `app/resources/cn_assets.cpp` 编译进镜像 |
| `MotoNav.ino` | include 链恢复 `cn_assets.h` + `CnText.h`（只挂字库，不恢复 FontGallery 展示页/ui 三件套） |
| `src/core/DeviceContext.h` | 新增 `cruiseDistM/cruiseDurS`（已加）、`cruiseRoadTxt[64]`、`cruiseWarnTxt[64]` 全局状态 |
| `src/pages/NavigationPage.h` | `drawNavFrame()` 中把 `if (cruiseOn)` 分支**提到 `mapModeActive()` 判断之前**；扩展该分支为 3.1 布局：弧光带、静态车道装饰、预警行（`cnText`）、路名牌（`fillRoundRect`+`cnText`）、底部里程/时长 |
| `src/protocol/CommandReceiver.h` | 兜底 `startsWith("#")` 之前新增 `#CN/#CW/#JL` 解析；`#z,1` 进入巡航时清零里程/时长 |
| `src/core/FunctionDeclarations.h` | 新增巡航绘制函数声明 |
| `TASKS.md` / LOG / 当日流水 | 记录实施和验收。 |

### 5.2 App（`ios/MotoNav`）

| 文件 | 变更 |
|---|---|
| `NaviBridge.swift` | `onCruiseLocation` 按节流（>200m 或 >30s）逆地理编码取道路名 → `send("#CN,\(名)")`；`onCruiseItems` 取最近设施用 `FacTypes.name` 拼 → `send("#CW,\(文本)")`；`mnCruiseInfo` 补 `send("#JL,\(米),\(秒)")`。 |
| 复用组件 | `AMapSearch 9.7.5`（已集成，`AMapReGeocodeSearchRequest`）、`BleLink.send`。不再用 `TextImage` 位图。 |

## 6. 风险与边界

### 6.1 用户已拍板（12-07）

1. 道路名、巡航里程/时长：**两项都做**。
2. 中文路线：**全量恢复字库 + 固件直画**（非位图）。用户知悉并接受 PSRAM heap -1.1MB、导航内存风险回升的代价。

### 6.2 技术边界

- 静态透视车道装饰是纯装饰，不随数据变化；如需真车道图必须退回导航态，巡航无解。
- 道路名/预警由固件 `cnText` 画，用 `cn24` 全量字库；表外字（生僻道路名）静默跳过，不崩但显示会缺字。
- 逆地理编码需网络，离线时道路名不刷新（其他项不受影响）。
- 恢复字库后固件镜像 +约 1.1MB，PSRAM heap 可见量降到约 3.4MB；导航 `mapInit` 分配（1.46MB）风险回升，T-032 的节流重试是兜底。
- 未编译、未烧录（遵用户约束）；实施后仅静态自检 + 提供真机验证步骤，由用户本地构建/烧录验收。

## 7. 验证方法（用户本地）

1. 构建烧录后，`#z,1` 进入巡航：确认显示精简仪表而非地图，屏幕无 `MAP MEMORY LOW`。
2. 车速/限速：改变车速、经过测速点，确认大数字与限速牌更新、超速变红。
3. 锁屏验证：锁屏后观察车速/限速/预警是否持续更新（走定位/高德回调，应持续）。
4. 道路名（若做）：行驶换路段，确认名牌按节流刷新；网络断开确认名牌保留旧值不崩溃。
5. 里程/时长（若做）：确认 `#JL` 到达后底部数值更新。
6. 回归：`#z,0` 退出巡航、进入导航、切换表盘、BLE 校时、滑动切页均无异常；串口 `$MEM` 看巡航时不再触发 `mapInit` 分配。
