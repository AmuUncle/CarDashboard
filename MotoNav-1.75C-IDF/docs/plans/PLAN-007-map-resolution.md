# PLAN-007：巡航底图分辨率提升（马赛克根治）—— v3 自包含项目版

> 状态：**已实施（编译通过），待真机验收**（2026-12-01 v3）
> 拍板记录：① 三档 Picker + 常显 slider（默认 B）；② 复制整个 ios/ 到项目根，源只读；
> ③ 建筑轮廓不确定 → 顺手改坐标联动；④ 固件一律单烧 app @0x10000（保配对）。
> v1 → v2：三档参数升级为"App 设置项 + 固件自适应"（默认 B 可微调）。
> v2 → v3：按用户要求——**原 `New-MotoNav-1.75C/ios/` 保持只读不动**，把 App 工程复制到
> 当前固件项目下，项目结构自包含；后续所有 App 改动只在新副本上进行。
> 前置：PLAN-006 C1 栅格底图已显示，遗留马赛克 + NO MAP 残留 + 箭头闪烁待验证。

## 1. 目标

消除巡航底图马赛克/锯齿，达到接近高德 iOS 的观感；顺带修掉 NO MAP 文字残留。
App 设置页新增"地图精细度"档位（默认 B，可微调）；BLE 协议**零改动**（包头自带 mmPerPx，
固件自适应解析）。**项目结构改为固件 + iOS App 自包含**，源 App 工程只读不动。

## 2. 取证结论

### 2.1 项目结构与复制可行性
- 当前项目 `MotoNav-Halo-IDF/`（独立 git 仓库）：固件根目录 CMakeLists.txt / main / components /
  sdkconfig / scripts / dist / tools / partitions_motonav.csv。
- 源 App 工程 `New-MotoNav-1.75C/ios/`（2.9MB）：MotoNav（2.2MB 源码）/ MotoNav.xcodeproj /
  MotoNav.xcworkspace / MotoNavShare / tests / Podfile / Podfile.lock / README 等。
- **pbxproj 零绝对路径引用** → 复制到新路径后工程可直接打开。
- CocoaPods 依赖：`AMapNavi` + `AMapSearch`（高德 SDK）；`Pods/` 未提交，新路径首次
  编译需跑 `pod install`（xcworkspace 已按 group 相对引用 Pods.xcodeproj）。
- `.gitignore` 需补充 iOS 忽略项。

### 2.2 技术硬约束（4 条）
**A 信息量守恒**：每块底图固定 1200×1200 像素，视口半径 × m/px ≈ 1536m 信息量不变——
看得远（2m/px，马赛克）或看得清（~1.2m/px，视野缩窄）二选一。

**B 视口策略深度绑定 half=1200**：`MapCoveragePolicy`（RouteMapPlan.swift）的
`covers()/lookahead()/remainingSeconds()` 默认 half=1200，`radius()` 估算固件视口，
漏改一处 → 重抓循环或黑边。→ v2 对策：参数单一来源推导。

**C RasterPacket 管线假设 1200×1200**（排除"n 翻倍"）：样式保留/屋顶叠加/建筑提取硬编码
`RasterPacket.size` / `w:1200,h:1200`，且 RLE 后可能超 `MAX_BYTES=190_000`。

**D mmPerPx 散布 5 处 + half 重复定义 2 处 + 缓存需失效**：`AmapSdkRaster.swift` 3 处、
`RasterProcessing.swift` 2 处 mmPerPx；half 在 `MapFeeder.HALF`（:18）与
`AmapSdkRaster.swift:44` 重复；旧 2m/px 缓存块混用会画面比例错乱。

## 3. 马赛克根因（定量）

底图 2m/px；屏采样步长 1/cruSc m/px（cruSc 0.38~0.85 → 1.18~2.63m/px）。
低速 cruSc=0.85 时步长 1.18m/px < 2m/px → 放大 1.7 倍 → 马赛克。
消除条件：底图 m/px ≤ 采样步长（全程降采样）；固件 cruSc 下限必须随 half 联动。

## 4. 档位定义（默认 B）

| 档位 | mpp | half | 固件 cruSc 下限 | 高速视口半径 | 马赛克 |
|---|---|---|---|---|---|
| A 清晰优先 | 1.00 | 600m | 0.73 | 389m（−50%） | 根除 |
| **B 均衡（默认）** | **1.17** | **700m** | **0.58** | **503m（−35%）** | **根除** |
| C 视野优先 | 1.33 | 800m | 0.49 | 649m（−16%） | 低速轻微残留 |
| （现状） | 2.00 | 1200m | 0.38 | 768m | 严重 |

联动公式（单一来源）：`half = 600 × mpp`；`cruScMin = clamp(292 ÷ (half − 200), 0.38, 0.85)`；
`REFRESH ≈ half − 537`；`AHEAD = min(450, max(0, half − radiusMax − 180))`；
微调范围 mpp ∈ [1.0, 2.0]，三档为 preset。

## 5. 改动清单

### 5.0 项目结构调整（前置，不动源工程）
1. **复制**（不是移动）：`New-MotoNav-1.75C/ios/` → `MotoNav-Halo-IDF/ios/`，
   保留 MotoNav / xcodeproj / xcworkspace / MotoNavShare / tests / Podfile / Podfile.lock /
   README / PARITY / UI-SOURCE-NOTICE 等全部文件。**源目录只读，零修改**。
2. 当前项目 `.gitignore` 追加：`ios/Pods/`、`*.xcworkspace/xcuserdata/`、
   `*.xcodeproj/xcuserdata/`、`DerivedData/`。
3. 用户在新路径首次编译前跑一次 `pod install`（需联网，高德 SDK）。
4. 文档更新：PLAN-005/006/007 中涉及的 App 路径改指向新位置（原文保留历史记录，
   在 §9 加"路径迁移说明"）。

### 5.1 固件（AI 改 + 编译；路径不变）
1. **NO MAP 修复**（CruiseMap.h:90-93，1 行）：`cruWarn.alpha = cruMapOK ? 0 : v.a`
   ——根因：`halo_item_commit` 用 `alpha>0.004` 覆盖业务写的 `shown`。
2. **cruSc 下限自适应**：`RasterDecoderHalo.h` 解码收尾处从 rasW/rasMpp 算
   `half = rasW × rasMpp ÷ 2`、`crScMin = clamp(292 ÷ (half − 200), 0.38, 0.85)` 存全局；
   `MapRaster.h map_frame_begin` 用 `constrain(..., crScMin, 0.85f)` 替换 0.38 字面量。
   初始 crScMin=0.38；新 App 第一块地图到达后自动生效（1.2s 平滑），对旧 App 兼容。
3. 编译 + merge_bin + dist 归档。**烧录一律单烧 `motonav_halo.bin` @0x10000**
   （全量镜像会擦 NVS 配对密钥，今日实测确认）。

### 5.2 App（新路径 `MotoNav-Halo-IDF/ios/MotoNav/`，AI 改源码，用户 Xcode 编译）
1. 新增 `MapDetailPolicy.swift`（单一来源）：mpp → half / cruScMin / REFRESH / AHEAD / radius 下限。
2. `Settings.swift`：`@Published var mapMpp: Double`（默认 1.17，UserDefaults "map_mpp"），
   持久化范式同 `leadMs`。
3. `ScreenSettings.swift`：小地图卡片内加三档 Picker（默认均衡=B）+ 微调 slider（1.0~2.0）。
4. half 收敛：`MapFeeder.HALF`、`AmapSdkRaster.swift:44` 改读 Policy；REFRESH/AHEAD 同理。
5. mmPerPx 收敛：`AmapSdkRaster.swift` 3 处 + `RasterProcessing.swift` 2 处改读 mpp。
6. `MapCoveragePolicy`（RouteMapPlan.swift）：covers/lookahead/remainingSeconds 的 half 默认
   参数 1200 → 显式传 Policy 值；radius() scale 下限 0.38 → 从 Policy 取（与固件同公式）。
7. 缓存 key 加 mpp 分量（或 bump `FastBuildings.qualityVersion`），旧 2m/px 缓存失效。
8. 卫星图链路（half=700, n=400）不动。

### 5.3 箭头闪烁
第 17 轮已把车头移出地图门控 + 双缓冲，代码路径上不应再闪。先确认屏幕编译时间戳是
第 17 轮版；若仍闪，开 halo 帧统计（cfg.report_ms）实测定位，不盲改。

## 6. 阶段计划

- **D0（结构）**：复制 App 到新路径 → 补 .gitignore → 用户 `pod install` → 确认新工程可打开。
- **D1（固件）**：§5.1 → 编译 → dist → 用户**单烧 app @0x10000**。
- **D2（App）**：§5.2（只改新副本）→ 用户 Xcode 编译新工程 → 真机巡航复测。
- **烧录顺序**：先固件后 App（旧固件 cruSc 下限 0.38 与新 App half 不匹配会黑边；
  自适应固件对旧 App 兼容）。
- **验收点**：① NO MAP 不再残留；② 三档各 2 分钟（低速 15km/h + 高速 50km/h）：无马赛克/
  蠕动/黑边；③ 换块无黑帧；④ 重抓频率正常；⑤ 档位切换 5~10s 内生效；⑥ 高速视野可接受。
- 档位观感不满意 → slider 微调，双方都不用重编译（v2 核心收益）。

## 7. 风险表

| 风险 | 缓解 |
|---|---|
| App 漏改联动参数 → 重抓循环/黑边 | 参数单一来源推导；验收点 ④ 专测 |
| 旧缓存 mpp 混用 → 比例错乱 | 缓存 key 加 mpp；先确认 App 收到新块 |
| 固件裁剪 336px vs App 估算 292px 系数差 | App 292 偏保守（实际可见 262px）；边缘黑边则统一 |
| 视野缩窄主观不适应 | slider 连续微调，无需重编译 |
| 建筑提取 tile 偏移（AmapSdkRaster:122）与动态 half 遗漏 | 带建筑模式若错位，tile 偏移同步 Policy.half |
| 双线性+降采样后路网过细 | 反馈后微调夜骑配色/固件线宽，不动数据 |
| 复制后 Pods 缺失 | D0 用户 pod install；pbxproj 无绝对路径，复制安全 |

## 8. 待确认项（请逐条拍板）

1. **档位 UI**：三档 Picker + 常显 slider（1.0~2.0 m/px）？默认 B（1.17m/px）确认？
2. **项目结构**：`MotoNav-Halo-IDF/ios/` 复制整个 App 工程（含 tests/README/Podfile），
   源目录只读不动——确认？
3. **巡航是否使用带建筑的地图样式**（影响 §7 风险第 5 条是否必测）？
4. **烧录方式**：固件一律单烧 `motonav_halo.bin` @0x10000（保配对）——确认？

## 9. 路径迁移说明（实施后追加）

- **2026-12-01 已迁移**：源基线（只读）`New-MotoNav-1.75C/ios/`（mtime 保持 11-17 未动）→
  新副本 `MotoNav-Halo-IDF/ios/`（170 文件数核对一致）。`.gitignore` 已补 iOS 忽略项。
- 实施时把 `MapDetailPolicy` 写进现有 `MapDefaults.swift`（**未新建 Swift 文件**，
  pbxproj 零改动，规避手工编辑工程文件的风险）。

## 10. 实施记录（2026-12-01，D0+D1 完成，D2 代码完成待 Xcode 编译）

### D0 项目结构 ✅
复制 + .gitignore（见 §9）。用户待办：新路径 `ios/` 下跑 `pod install`。

### D1 固件 ✅（第 18 轮编译，EXIT=0）
- `CruiseMap.h`：NO MAP 改 `cruWarn.alpha = cruMapOK ? 0 : v.a`（commit 按 alpha 覆盖 shown）。
- `MapState.h`：新增 `float crScMin = 0.38f`。
- `RasterDecoderHalo.h`：解码收尾算 `half = w × rasMpp ÷ 2`、
  `crScMin = clamp(292 ÷ (half − 200), 0.38, 0.85)`。
- `MapRaster.h`：`targetS` 下限 0.38 字面量 → `crScMin`。
- 产物：`motonav_halo.bin` **860,832 B**；`dist/merged_flash_motonav_halo.bin` **926,368 B**。
- **烧录：单烧 motonav_halo.bin @0x10000**。

### D2 App（新副本 `ios/MotoNav/`，7 文件，pbxproj 零改动）
- `MapDefaults.swift`：新增 `MapDetailPolicy`（mpp→half/cruScMin/REFRESH/AHEAD/mm 单一来源，
  3 preset + 1.0~2.0 连续范围）。
- `Settings.swift`：`@Published var mapMpp`（默认 1.17，didSet 持久化 + resetChunk）。
- `ScreenSettings.swift`：小地图卡片内三档 Picker（清晰/均衡/视野）+ 常显 Slider + 说明文字。
- `MapFeeder.swift`：HALF/REFRESH/AHEAD 常量 → 计算属性（读 Policy）。
- `AmapSdkRaster.swift`：half 动态化 + 3 处 mmPerPx + 建筑 tile 偏移随 half（tile mpp 与底图
  恒等：half/600 = mpp）。
- `RasterProcessing.swift`：2 处 mmPerPx。
- `RouteMapPlan.swift`：radius 下限/covers/lookahead/remainingSeconds/RouteMapPlan.half/
  RouteMapCache 块坐标校验与缓存路径全部随 Policy（缓存路径含 half 偏移 → 旧 2m/px 缓存
  天然失效，无需 bump 版本）。
- 全局残留检查：`mmPerPx: 2000` 与 `half=1200` 硬编码 **0 处残留**；7 文件括号配平通过。
- App 侧无法本地编译，需用户 Xcode 编译验证。

### 待办
1. 用户：新路径 `pod install` → Xcode 编译 → 固件单烧 @0x10000 → 真机按 §6 验收点复测。
2. 档位不理想 → App 设置页 slider 微调即可（固件自适应自动跟随），无需重编译。
