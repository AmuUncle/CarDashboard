# PLAN-056 修「上传巡航背景」选完没反应 / 裁剪框全黑

状态：已实施（待用户 Xcode build 验收）
级别：A（跨 4 个 App 文件 + 版本号 + 渲染原语替换）
关联：PLAN-048（上传链路）、PLAN-049（裁剪页）、PLAN-050（T-072 非正方形黑屏）、PLAN-055（T-077 错误弹窗）
日期：2026-12-09

## 1. 背景

T-070 / T-072 / T-077 三轮修改后，用户仍反馈：**选完图片有时完全没反应，有时弹出裁剪框但框里全黑**。
用户在上一轮明确要求「不要假想，根据实际代码好好审查」。本轮把固件侧与 App 侧整条链路逐行读完，结论是
固件无问题、图片算法无问题，**缺陷全在 SwiftUI 呈现层 + 渲染原语**。

## 2. 固件侧核查结论（本轮新做，全部只读）

| 项 | 结论 | 证据 |
|---|---|---|
| 分区表 | 无重叠、收尾 32MB，userbg 0x1E70000/0x100000 真实存在 | `partitions_motonav.csv:15-19` |
| 434312 字节 | 466×466×2 = 434312，与分区 1MiB、ERASE_BYTES 438272 匹配 | `UserBackground.h:13-18` |
| commit 顺序 | 先擦 → 写数据 → 最后写 header valid，掉电只丢本次上传 | `UserBackground.h:133-169` |
| bulk type=5 | 15 字节头 `M type id parts(2) seq(2) total(4) off(4)` 与 iOS `BleLink.sendBulk` 逐字节一致 | `BulkReceiver.h:4-14` / `BleLink.swift:464-468` |
| ACK | 成功 `BG,2,3`、失败 `BGERR,<reason>`，经 `pendingBgAck` 由 Notifications.h 发出 | `Notifications.h:48-50` |
| 绘制 | `frame(2)` 在 `userPixels` 为空时回退内置图，**不会黑屏** | `cruise_bg_sets.cpp:29` |

→ 固件零改动。

## 3. 根因（三个确定缺陷）

### R1 选完没反应：两个 sheet 靠一个 runloop 交接
`ContentView.swift` 旧实现：
```swift
picker.dismiss(animated: true)          // 在 PHPicker delegate 里
...
self.showBgPicker = false
DispatchQueue.main.async { self.showBgCrop = true }   // 只隔一个 runloop
```
关 sheet A 的动画和开 sheet B 撞在同一帧，SwiftUI 会**静默丢弃**第二次 present。
且这两个 `.sheet` 挂在 `cruiseTabContent`（`page==1` 的条件子树）上，presentation 生命周期绑在滚动子视图上，更不稳。

### R2 裁剪框全黑（其一）：空 sheet
```swift
.sheet(isPresented: $showBgCrop) {
    if let img = pendingBgImage { CruiseBackgroundCropView(...) }   // 否则内容为空
}
```
`showBgCrop` 为 true 而 `pendingBgImage` 为 nil 时，会 present 一个**完全空的 sheet**，深色模式下就是一片黑。

### R3 裁剪框全黑（其二）：方块塌成 0
裁剪页用 `GeometryReader` + `.aspectRatio(1, .fit)` + `Spacer(minLength: 0)`。
sheet 内可用高度被说明文字和缩放滑杆挤压时 `box` 可能趋近 0，`Image.frame(0,0)` 不可见，只剩 `AppTheme.card` 深色底。

### R4 裁剪框全黑（其三）：渲染原语
`renderDetailed` 用 `UIGraphicsImageRenderer` **两遍合成**（先 `opaque=true` 黑底画底图，再叠黑蒙版）。
`opaque=true` 意味着底图若因色彩空间/解码问题没画上，露出的就是**纯黑**，而且这种失败没有任何返回值可判断。

## 4. 方案

### 4.1 单一 sheet + 内部换内容（修 R1/R2）
新增 `CruiseBgFlowView`（放在 `CruiseBackgroundCropView.swift` 内，不新增文件、不动 pbxproj）：
```
@State source: UIImage?
if source == nil → CruiseBackgroundPicker
else             → CruiseBackgroundCropView
```
`ContentView` 只保留一个 `.sheet(isPresented: $showBgFlow)`，挂在 **body 顶层**（不是 tab 子树）。
从选图到裁剪全程**只 present 一次**，切换只是 `@State` 改值，不涉及任何 present/dismiss。
`CruiseBackgroundPicker` 里删掉 `picker.dismiss(animated:)`——否则它会把整个流程 sheet 一起关掉。
crop 的 payload 由 `@State` 携带，**不存在「空内容 sheet」**。

### 4.2 固定方块（修 R3）
`boxSide = max(220, min(340, UIScreen.width - 48))`，直接给 ZStack `.frame(width:height:)`，
删掉 `GeometryReader` / `.aspectRatio` / `.position`。尺寸恒大于 0。

### 4.3 一次画进显式 sRGB 位图上下文（修 R4）
`renderDetailed` 改为：
1. `cg.cropping(to:)` 裁正方形源区域（T-072 的修复保留不动）
2. `CGContext(data: 显式 sRGB, premultipliedLast)` 一次 `ctx.draw(cropped, in: 0,0,466,466)`
3. 从**同一块缓冲**算平均亮度 → 动态 alpha
4. 同一个上下文 `setFillColor(黑, alpha)` + `fill` 完成暗化
5. `CGDataProvider` + `CGImage(...)` → `UIImage`

与已被 T-070 验证过的 `rgb565Detailed` 用完全同一套原语和内存布局，去掉 `UIGraphicsImageRenderer` 两遍合成带来的黑底风险。

### 4.4 加兜底检测（让"黑"变成可读原因）
`CruiseBackgroundCropView.rebuild()` 里对渲染结果再算一次亮度：
`luma < 8` 时**不显示黑图**，改显示橙色警告 + 「预览几乎全黑（源图 4032×3024，亮度 0）」。
阈值取得很低，正常夜景（暗化到 targetLuma≈45）不会被误判。

### 4.5 版本号
`APP_VERSION` → `iOS v0.16.1`，`CURRENT_PROJECT_VERSION` 25→26、`MARKETING_VERSION` 0.16.0→0.16.1。
设置页本来就显示「版本 · Build n」，用户可据此确认跑的是不是新包（前几轮反复出现「是不是旧包」的扯皮）。

## 5. 改动清单

| 文件 | 改动 |
|---|---|
| `ios/MotoNav/CruiseBackgroundCropView.swift` | 新增 `CruiseBgFlowView`；裁剪页去掉 GeometryReader 改固定 boxSide；rebuild 加 luma<8 兜底；rebuild(box:) → rebuild() |
| `ios/MotoNav/CruiseBackgroundUploader.swift` | `renderDetailed` 改单次位图上下文渲染；`averageLuma` 去掉 `private` 且去掉 `cgImage!` 强解包；picker 删掉 `picker.dismiss` |
| `ios/MotoNav/ContentView.swift` | 三个 state（showBgPicker/showBgCrop/pendingBgImage）合并为 `showBgFlow`；两个 sheet 删掉，root 加一个 sheet 呈现 `CruiseBgFlowView`；上传/重试按钮改为 `showBgFlow = true` |
| `ios/MotoNav/Config.swift` | 版本记录 + `APP_VERSION` = iOS v0.16.1 |
| `ios/MotoNav.xcodeproj/project.pbxproj` | CURRENT_PROJECT_VERSION 26（4 处）、MARKETING_VERSION 0.16.1（4 处） |

未新增源文件 → **pbxproj 不需要加文件引用**。

## 6. 影响面

- 图片算法（裁剪数学、offset 换算、暗化参数 targetLuma=45 / maxDarkAlpha=0.8）**未变**，只换了绘制原语。
- `render` / `rgb565` / `encode` 对外签名未变，其它调用点零影响。
- 固件、BLE 协议、NaviBridge、BleLink **零改动**。
- 其它 sheet（showScreens / showDestManage / showKeys / showShareVerification）不受影响。

## 7. 静态自检

- `git diff --check` 干净（仅 LF/CRLF 提示）；pbxproj diff 仅 8 行版本号。
- 4 个 Swift 文件括号平衡。
- `showBgPicker/showBgCrop/pendingBgImage` 零残留（仅注释里说明历史）；`picker.dismiss` 零调用。
- `averageLuma` 仅 2 处引用（定义 + 裁剪页判定），无悬空调用。
- `UIGraphicsImageRenderer` 只剩 `normalized()`（EXIF 方向归一，T-072 已验证）与无关文件 `RideMapViews.swift`。

## 8. 待验证（用户本地 Xcode build）

1. 选一张**非正方形**照片 → 应直接进裁剪页，预览可见，不再"没反应"。
2. 故意选一张几乎全黑的图 → 显示橙色「预览几乎全黑（源图 W×H，亮度 X）」，不是黑框。
3. 正常照片确认上传 → 进度走到 100%，圆屏切到「我的背景」并显示该图。
4. 设置页版本应为 `iOS v0.16.1 · Build 26`（确认不是旧包）。
5. 回归：音乐 AMS / 其它 sheet 正常。

## 9. 与短信不提示的关系

两条链路完全独立：短信走 ANCS（T-076，固件侧 GATT Client），**不经过 App**。
本轮已复核 ANCS 接线（GAP 槽 0=AMS / 槽 1=ANCS、分发器逐个转发、`appleAncs.begin/tick/consume/drawAncsBanner` 均在位），代码层面无缺陷。
若短信仍不提示，只可能是：① iPhone 蓝牙设置里该设备未开「显示通知」（iOS 硬限制，无提示）；
② ANCS 服务未被 iPhone 发布。用串口 `$ANCS` 看 `available` 可判定；`$ANCS,0/1` 可即时关开做 A/B。
