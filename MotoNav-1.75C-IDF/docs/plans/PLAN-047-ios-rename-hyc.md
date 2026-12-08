# PLAN-047：iOS App 改名 HYC

> 状态：**已实施（2026-12-08 17:55），待用户验收**（用户 17:50 三项决策 + 17:52 Bundle ID 追加均已确认）
> 范围：iOS App + 固件两处设备名（`DEVICE_NAME` / HID manufacturer）
> 原则：改「用户看到的名字」+ 与名字直接绑定的链路（URL Scheme、蓝牙广播名、HID 厂商名、Bundle ID）。Target 名 / 目录名 / 类名 / 内部 DispatchQueue label 不动。
> 决策：①蓝牙提示改 HYC + 固件 `DEVICE_NAME` 同步改 ②`bootBrands[0]` 改 `HYC 默认` ③URL Scheme 改 `hyc://` ④Bundle ID 改 `com.u238zyc.hyc`（`.share` 同步）。
> **风险（用户已知并确认）**：Bundle ID 变更使手机识别为新 App，旧设置 / 高德 Key / 轨迹不迁移；高德 Key 需按新 ID 重新绑定。

## 一、现状梳理：「MotoNav」出现在哪些地方

按指代对象分类，处理方式不同：

### A 类 · 指 App 本身（用户可见，改为 HYC）

| 位置 | 当前值 | 用户在哪看到 |
|---|---|---|
| `MotoNav/Info.plist:8` `CFBundleDisplayName` | `MotoNav` | **iPhone 桌面图标下方名字**（最关键） |
| `MotoNavShare/Info.plist:8` `CFBundleDisplayName` | `MotoNav` | 高德分享菜单里的目标 App 名 |
| `ShareViewController.swift:19` | `正在打开 MotoNav…` | 分享扩展转场提示 |
| `ShareViewController.swift:65` | `…再分享给 MotoNav。` | 分享内容无高德链接时提示 |
| `ShareViewController.swift:102` | `没能直接打开 MotoNav…打开 MotoNav，点…` | 分享降级提示 |
| `RideTools.swift:140-141` | `creator="MotoNav"`、`<name>MotoNav</name>`、`MotoNav-<id>.gpx` | 导出的 GPX 文件元数据与文件名 |

### B 类 · 指圆屏设备或开机品牌（跨端，已确认同步改）

| 位置 | 当前值 | 指代 |
|---|---|---|
| `ScreenSettings.swift:268` | `请在 iPhone 设置 → 蓝牙中配对 MotoNav` | **圆屏蓝牙设备名**，固件 `DeviceContext.h:108` 定义 `DEVICE_NAME "MotoNav"`，实际广播 `MotoNav-XXXX` |
| `Settings.swift:38` `bootBrands[0]` | `MotoNav 默认` | 开机动画品牌选项（选中后发 `#BOOT,0` 给圆屏显示） |

### C 类 · 技术链路（已确认随名改）

| 位置 | 当前值 | 改为 |
|---|---|---|
| `project.pbxproj:609,797` `PRODUCT_BUNDLE_IDENTIFIER` | `com.u238zyc.motonav` | `com.u238zyc.hyc` |
| `project.pbxproj:744,769` `PRODUCT_BUNDLE_IDENTIFIER` | `com.u238zyc.motonav.share` | `com.u238zyc.hyc.share` |
| `MotoNav/Info.plist:39` `CFBundleURLName` | `com.example.motonav` | `com.example.hyc` |
| `MotoNav/Info.plist:41` `CFBundleURLSchemes` | `motonav` | `hyc` |
| `ContentView.swift:97` `guard url.scheme ==` | `motonav` | `hyc` |
| `ShareViewController.swift:69` `c.scheme =` | `motonav` | `hyc` |
| 固件 `DeviceContext.h:108` `DEVICE_NAME` | `"MotoNav"` | `"HYC"` |
| 固件 `Bluetooth.h:107` HID manufacturer | `"MotoNav"` | `"HYC"` |

### D 类 · 不动（用户看不到 / 改了易断链）

- Target 名 `MotoNav` / `MotoNavShare`、工程与目录名、`MotoNavApp` 类名、`MotoNavIpcStack` 命名空间
- 内部 `DispatchQueue(label:"motonav.*")`、`AmapShare.threadKey`、BLE restore identifier `"motonav.central"` —— 纯内部键，不影响显示
- `UI-SOURCE-NOTICE.md` / `PARITY-0.14.0.md` —— 引用上游开源项目与历史版本说明，不是本 App 名
- `Config.swift` 版本记录注释 —— 历史变更日志，保持原样

## 二、实施方案

1. **A 类全改**：逐处精确替换 `MotoNav` → `HYC`，句式、标点、编码方式不变；GPX 文件名 `HYC-<id>.gpx`。
2. **B 类同步改**：iOS 提示与固件 `DEVICE_NAME` / HID manufacturer 一起改成 `HYC`，保证广播名 `HYC-XXXX` 与文案一致；`bootBrands[0]` → `HYC 默认`（`bootBrand=0` 命令值不变）。
3. **C 类链路改**：Bundle ID（含分享扩展）、URL Scheme（plist + 两处 Swift 代码）、`CFBundleURLName` 同步改。`CFBundleName` 保持 `$(PRODUCT_NAME)` 不动。
4. **注释一致性**：仅同步描述 scheme / 设备名的注释（如 `DeviceName.h`、`ContentView.swift:96`、`ShareViewController.swift:6`），历史版本记录不改。

## 三、改动清单

| 文件 | 改动 |
|---|---|
| `ios/MotoNav/Info.plist` | `CFBundleDisplayName` → `HYC`；`CFBundleURLName` → `com.example.hyc`；`CFBundleURLSchemes` → `hyc` |
| `ios/MotoNavShare/Info.plist` | `CFBundleDisplayName` → `HYC` |
| `ios/MotoNav.xcodeproj/project.pbxproj` | 4 处 `PRODUCT_BUNDLE_IDENTIFIER` → `com.u238zyc.hyc` / `.share` |
| `ios/MotoNavShare/ShareViewController.swift` | 3 处用户文案 + `c.scheme` + scheme 注释 |
| `ios/MotoNav/ContentView.swift` | `onOpenURL` 的 scheme 判断 + 注释 |
| `ios/MotoNav/RideTools.swift` | GPX creator / name / 文件名 |
| `ios/MotoNav/ScreenSettings.swift` | 蓝牙配对提示 → `HYC` |
| `ios/MotoNav/Settings.swift` | `bootBrands[0]` → `HYC 默认` |
| 固件 `src/core/DeviceContext.h` | `DEVICE_NAME "HYC"` + 注释同步 |
| 固件 `src/connectivity/Bluetooth.h` | HID manufacturer → `HYC` |
| 固件 `src/connectivity/DeviceName.h` | 设备名注释同步 |

## 四、自检清单

- [x] 用户可见 `MotoNav` 无残留（剩余 11 处全为 D 类白名单：AppDelegate 类名 / 外部 GitHub 链接 / 两个 User-Agent / 内部诊断目录 / 历史版本注释 / 文件路径引用）
- [x] 两个 `Info.plist` 的 `CFBundleName` 仍是 `$(PRODUCT_NAME)`
- [x] `PRODUCT_BUNDLE_IDENTIFIER` 为 `com.u238zyc.hyc` / `.share`（4 处一致）
- [x] `CFBundleURLSchemes` = `hyc`，且 plist / `ContentView.onOpenURL` / `ShareViewController.c.scheme` 三处一致
- [x] 固件 `DEVICE_NAME` 与 HID manufacturer 均为 `HYC`
- [x] `git diff --check` 干净
- [x] **不编译、不烧录**（用户约束；Xcode build 与固件 flash 由用户验收）

## 六、实施记录（2026-12-08 17:55）

- iOS 共 10 文件：主/分享 `Info.plist`、`project.pbxproj`、`ContentView.swift`、`ShareViewController.swift`、`RideTools.swift`、`ScreenSettings.swift`、`Settings.swift`、`BleLink.swift`、`ConnectAnimationCoordinator.swift`、`DeviceHomeViews.swift`
- 固件 3 文件：`DeviceContext.h`、`Bluetooth.h`、`DeviceName.h`（设备名 + HID 厂商名 + 注释）
- 方案文档：`docs/plans/PLAN-047-ios-rename-hyc.md`（新增）
- 第一轮自检发现调研遗漏 9 处用户可见文案（首页大标题 `Text("MotoNav")`、蓝牙权限提示、圆屏默认名 ×3、分享提示 ×2、注释 ×2），已全部补改
- 保留白名单 11 处：外部 GitHub 链接（改了链接失效）、`MotoNav/0.15.0` 与 `MotoNav/0.12.1` User-Agent（外部服务标识，改了可能影响封面/歌词服务）、`MotoNav-Diagnostics` 内部目录、`MotoNavApp` 类名、历史版本注释、路径引用
- 工作区中 `ios/MotoNav/Assets.xcassets/AppIcon.appiconset/icon.png` 显示为已修改，但非本次操作产生（本次仅编辑文本文件），未触碰、未回滚

## 五、验收点

1. iPhone 桌面图标名显示 `HYC`；高德分享菜单目标 App 名显示 `HYC`
2. 高德分享路线能跳回 App（`hyc://share?t=...` 链路通）
3. 圆屏蓝牙列表显示 `HYC-XXXX`；App 内蓝牙配对提示与实际一致
4. 导出 GPX 文件名 `HYC-<id>.gpx`
5. 开机品牌有 `HYC 默认` 选项
6. **注意**：因 Bundle ID 变更，手机上是新 App，旧设置 / 高德 Key / 轨迹不迁移；需重新填高德 Key（按新 ID 申请/绑定）
