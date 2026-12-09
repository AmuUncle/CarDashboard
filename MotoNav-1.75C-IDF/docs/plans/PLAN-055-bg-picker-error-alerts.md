# PLAN-055 背景图选图/裁剪失败可视化：全链路错误弹窗

状态：已实施，待用户 Xcode build 验收（用户 12-09 15:07 明确指令「直接在 app 上增加错误信息，有什么错误直接弹出来」，视为方案方向确认）
级别：A（新增全局错误中心 + 改动 6 个 Swift 文件 + 工程注册）

## 1. 问题与根因

用户反馈两个现象：
- A：点「上传巡航背景」选了一张图片后没有任何反应；
- B：有时弹出裁剪框，但裁剪框里完全是黑的。

逐行盘点后的根因排序（全部是「静默失败」，App 此前没有任何弹窗告知）：

1. **选图回调静默吞错**：`CruiseBackgroundUploader.swift:35-55` 的 delegate 有 4 处 `completion(nil)`，其中 `43` 行还把 `loadDataRepresentation` 的 `error` 写成 `_` 丢弃；`ContentView.swift:225` 的 `guard let image = image else { return }` 直接返回——现象 A 的直接来源。该入口在 T-072（`ee510ca`）刚从 `loadObject` 改成 Data 链路，从未经真机验收。
2. **两个 sheet 错峰不可靠**：`ContentView.swift:222-230` 只靠一次 `DispatchQueue.main.async` 在 picker dismiss 后 present crop，dismiss 动画期间 present 可能失败；配合现象 1 呈现「有时弹裁剪页、有时不弹」。
3. **裁剪预览失败显示近黑占位**：`CruiseBackgroundCropView.swift:35-43` 在 `preview == nil` 时用 `AppTheme.card`(深色 `#1C1C1E`) 填充，`render()` 在 `Uploader.swift:89/91/96/110-113` 任一 guard 失败即返回 nil——现象 B 的直接来源。
4. **上传链路静默 return**：`BleLink.sendBulk()` 的 `guard isReady`、`payload<100`、`parts==0||>4000` 全部静默；`NaviBridge` 只有状态栏文案，无弹窗。

## 2. 设计目标

把上述所有静默点改成「有具体原因的弹窗」，用户无需看日志就知道失败在哪一步、该如何处理。不改变图片处理算法（T-070/T-072 的 render/rgb565 修复零改动），只改错误传播与 UI 反馈。

## 3. 方案

### 3.1 全局错误中心（新增 `ios/MotoNav/AppErrorCenter.swift`）

```swift
final class AppErrorCenter: ObservableObject {
    static let shared = AppErrorCenter()
    @Published var message: String?
    func show(_ text: String) { DispatchQueue.main.async { self.message = text } }
    func clear() { self.message = nil }
}
```

- 在 `MotoNavApp.swift` 的 `WindowGroup` 根 View（ContentView）上挂唯一一个 `.alert("操作失败", isPresented: Binding(get:{errors.message != nil}, set:{if !$0 {errors.message=nil}}))`，message 显示具体原因；照抄 `MapSampleReport.swift:114-116` 已验证的模板。
- 任何文件 `AppErrorCenter.shared.show("...")` 即可弹窗；连续错误覆盖为最后一条，不堆积。
- 选择全局单例而非每页各自 alert：错误来源横跨 Picker delegate / 裁剪页 / BLE 回执，子页 alert 在 sheet 切换时会随页面消失。

### 3.2 选图 delegate（`CruiseBackgroundUploader.swift`）

- completion 类型 `(UIImage?) -> Void` 改为 `(Result<UIImage, String>) -> Void`。
- 每个失败出口给具体中文原因：未选择图片 / 格式不支持 / 读取照片失败（带 `error.localizedDescription`）/ 照片数据为空 / 图片解码失败 / 像素数据不可用（尺寸过大或内存不足）。
- `43` 行的 `_` 改为真实 `error` 参数并写入原因。

### 3.3 图片处理函数（`CruiseBackgroundUploader.swift`）

- 保留 `render(_:)` / `rgb565(_:)` 的现有签名与算法（兼容 `encode()` 和所有调用点）。
- 新增 `renderDetailed(...) -> Result<UIImage, String>` 与 `rgb565Detailed(_:) -> Result<Data, String>`：把每个 `guard ... else { return nil }` 换成 `return .failure("具体原因")`；原函数改为 `try? detailed.get()` 的薄包装。
- 原因文案：没有可用像素数据 / 尺寸无效 / 缩放参数无效 / 无法裁出正方形区域 / 生成字节数异常 / 图片几乎全黑（防 T-070 全黑图上传）。

### 3.4 裁剪页（`CruiseBackgroundCropView.swift`）

- `onConfirm: (Data) -> Void` 改为 `(Result<Data, String>) -> Void`，失败不再用空 Data 当哨兵。
- 新增 `@State private var previewError: String?`：`rebuild()` 用 `renderDetailed` 的结果设置预览或错误文案；占位区从近黑 `Rectangle` 改为橙色警示图标 + 具体错误文字，彻底消除「裁剪框全黑却不知为何」。
- `.onAppear` 首次重建若失败，在**本页挂一个本地 `.alert`**（`@State showErrorAlert`）——裁剪页本身是 sheet，挂在根 View 的全局 alert 会被 sheet 遮挡；拖拽过程中的失败只在框内显示错误文字，避免弹窗风暴。
- `confirm()` 失败走 `onConfirm(.failure(原因))`，此时 sheet 已关闭，由 ContentView 的根 alert 弹窗。
- 实施偏离记录：`Result<UIImage, String>` 无法编译（Swift 标准库要求 Failure: Error，String 不符合），改用同文件内的轻量 `enum ValueResult<Success> { case success(Success); case failure(String) }`，所有调用点写法不变。

### 3.5 ContentView 接线

- picker sheet 回调改 `switch result`：成功暂存图片并切裁剪页；失败关闭 picker 并 `AppErrorCenter.shared.show("选图失败：原因")`。这是现象 A 的修复点。
- crop 的 `onConfirm` 改 `switch Result`：成功调 `navi.uploadCruiseBackground(_:)`；失败调 `navi.bgUploadReply(ok:false, reason:)`（该方法新增弹窗）。
- sheet 切换保留 T-072 的错峰机制，不动。

### 3.6 上传链路（`BleLink.swift` / `NaviBridge.swift`）

- `sendBulk` 改 `@discardableResult func sendBulk(...) -> String?`：成功返回 nil，静默 return 处返回具体原因（蓝牙未就绪 / 分包大小不足 / 数据为空 / 数据过大）。其他 5 个调用点忽略返回值（`type==3` 的旧数据作废旧行为保持返回 nil）。
- `NaviBridge.uploadCruiseBackground` 检查返回值：非 nil 则清定时器、置 `.failed`、弹窗。
- `NaviBridge.bgUploadReply(ok:false, reason:)` 统一弹窗（覆盖固件 `BGERR`、`ContentView` 转换失败、90s 超时）。
- `MotoNavApp.swift` 的 `BGERR` 回执零改动（仍走 `bgUploadReply`）。

### 3.7 工程注册

`AppErrorCenter.swift` 为新文件，需在 `ios/MotoNav.xcodeproj/project.pbxproj` 四处注册（PBXBuildFile / PBXFileReference / PBXGroup children / PBXSourcesBuildPhase），照抄 `CruiseBackgroundUploader.swift` 的注册位置。固件零改动。

## 4. 验收标准

1. 取消选图 / 选不支持格式 / 加载或解码失败 → 弹出带原因的「操作失败」弹窗，不再无反应。
2. 裁剪预览失败 → 裁剪框内显示橙色错误文字而非全黑，并弹窗告知原因。
3. 确认上传时转码失败 / 未连接 / 分包参数异常 / 固件 BGERR / 90s 超时 → 均弹出具体原因。
4. 回归：正常图选中→裁剪→确认→上传成功链路零行为变化；AMS/固件零改动。

## 5. 不做的事

- 不改 T-070/T-072 已修的图片算法（render 数学、暗化、RGB565 字节序、全黑防御）。
- 不重启 T-075 已取消的可靠传输状态机。
- 不给全工程所有 `guard` 加弹窗，只覆盖背景图链路；避免弹窗风暴。
