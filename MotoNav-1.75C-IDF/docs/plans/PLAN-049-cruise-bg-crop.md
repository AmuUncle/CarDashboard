# PLAN-049 iOS 上传巡航背景：上传前裁剪缩放

> 状态：**已实施，待用户验收**（2026-12-08 19:31 用户确认「按方案实施」；未编译）
> 关联：PLAN-048 / T-068（上传背景）、T-069（Swift 6 捕获修复）
> 范围：仅 iOS App（`ios/MotoNav/`）；固件零改动（仍是 466×466 RGB565 裸流，bulk type=5）
> 实施期增补：修复 T-068 遗留的「夜景图上传后全黑」——暗化由固定 0.55 改为按亮度自适应（见 §3.4）

## 一、现状与问题

PLAN-048 的链路是：PHPicker 选图 → `CruiseBackgroundUploader.encode(image)` 自动 cover 裁切 + 暗化 0.55 → 立即 BLE 上传。用户没有机会在上传前调整构图，只能"选了什么样就传什么样"。

本次要在**选图之后、上传之前**插入一个裁剪缩放编辑页。

## 二、已确认决策（4 项）

| 决策 | 结论 |
|---|---|
| 裁剪界面 | 自写 SwiftUI 视图（拖拽 + 双指缩放），不用系统 `allowsEditing` |
| 裁剪比例 | 固定 1:1 正方形，叠加圆形轮廓提示圆屏实际显示区 |
| 暗化预览 | 实时预览暗化后的最终效果；实施期发现固定 0.55 会把夜景压成全黑，改为按亮度自适应（见 §3.4） |
| 上传触发 | 编辑页给「取消」和「确认上传」，确认后才转码发送 |

## 三、设计

### 3.1 单一真源（关键，防"所见非所得"）

把 `CruiseBackgroundUploader` 拆成两个纯函数，**预览和最终编码共用同一个 `render`**：

```
static func render(_ image: UIImage, scale: CGFloat, offset: CGSize,
                   side: Int = 466) -> UIImage?
  // cover 基础缩放 max(side/w, side/h) × 用户 scale
  // 平移 offset（以 side 坐标系计，内部 clamp 防露黑边）
  // 按底图平均亮度自适应暗化（见 §3.4）
  // → 返回 side×side 的 RGBA UIImage（已是最终视觉）

static func rgb565(_ rendered: UIImage) -> Data?
  // 只做 RGBA→RGB565 小端转换（原 encode 后半段）

static func encode(_ image: UIImage) -> Data?   // 保留兼容入口
  = render(image, scale:1, offset:.zero).flatMap(rgb565)
```

预览显示 `render` 的结果，确认时把**同一组 scale/offset**再喂给 `render` → `rgb565` → 上传。两处只有分辨率/用途不同，变换参数与暗化完全一致。

### 3.2 裁剪视图（新文件 `CruiseBackgroundCropView.swift`）

```
struct CruiseBackgroundCropView: View {
  let source: UIImage
  let onConfirm: (Data) -> Void   // 已转码 RGB565
  let onCancel: () -> Void
  @State private var scale: CGFloat = 1        // 1...4
  @State private var offset: CGSize = .zero    // 手势位移，render 内 clamp
  @State private var preview: UIImage?
}
```

- 布局：`NavigationView` + 正方形预览区（`GeometryReader` 取短边）+ 圆形轮廓 stroke（提示圆屏裁切）+ 缩放滑杆 + 提示文字。
- 手势：`DragGesture` 改 `offset`、`MagnificationGesture` 改 `scale`；`.onChange(of: scale/offsex)` 调 `rebuild()` 重绘预览。
- 性能：466×466 离屏渲染在手势回调里逐帧执行，现代设备可控；如实测卡顿再降预览分辨率（方案先按 466 统一，保证一致）。
- 工具栏：`取消`（`onCancel`）/ `确认上传`（`rgb565(render(...))` → `onConfirm`）。
- **Swift 6**：逃逸闭包与 `DispatchQueue.main.async` 内引用实例属性一律写 `self.`（吸取 T-069 教训，避免 CI 再挂）。

### 3.3 上传流程改动（ContentView）

实施时一个细节：PHPicker 的 Coordinator 会自己 `dismiss`，若用「一个 sheet + 条件 content」，SwiftUI 检测到 sheet 关闭会把 binding 置 false，content 切换没机会执行。最终采用**两个 sheet + 错峰呈现**（保留 PHPicker 标准 dismiss 行为）：

```
@State showBgPicker, showBgCrop, pendingBgImage

.sheet(isPresented: $showBgPicker) {   // ① 选图
  CruiseBackgroundPicker { img in
    self.pendingBgImage = img
    self.showBgPicker = false
    DispatchQueue.main.async { self.showBgCrop = true }   // 下一 runloop 再弹 crop，避开同帧冲突
  }
}
.sheet(isPresented: $showBgCrop) {     // ② 裁剪
  if let img = pendingBgImage {
    CruiseBackgroundCropView(source: img,
      onConfirm: { rgb in 关闭 crop; 清空 pending; navi.uploadCruiseBackground(rgb) },
      onCancel: { 关闭 crop; 清空 pending })
  }
}
```

上传按钮 / 「重试」都要先清空 `pendingBgImage`、`showBgCrop=false` 再打开 picker。失败/进度/成功状态文案沿用现状。

### 3.4 修复上传后背景全黑（实施期增补）

**问题**：T-068 验收反馈「上传后圆屏背景全黑，但字正常、App 显示成功」。用户进一步测试**纯白图也全黑**——这排除了"夜景被暗化压黑"的猜测（纯白叠任何蒙版都不可能全黑），也排除了传输/字节序/CRC（否则 App 不会显示成功）。

**根因（确定性）**：`rgb565()` 用 `CGContext(data: &rgba, ...)`——把 Swift Array `rgba` 的临时 inout 地址交给 CGContext 长期持有。该指针的生命周期仅在 `&rgba` 这次调用期间受保证，之后 `ctx.draw(cg, ...)` 写入的地址与 `rgba` 已脱钩；Release 优化下 `rgba` 读出来全是 0 → 上传全黑数据。`averageLuma()` 里的同样写法一并修正。

**修法（3 处）**：
1. `CGContext(data:)` 全部改为 `withUnsafeMutableBytes` 包裹，保证 buffer 在整个绘制期间有效——**这是全黑的直接修复**。
2. `rgb565` 加全黑防御：统计非黑像素，`nonBlack <= count/2` 返回 nil，让 UI 报"图片转换失败"而非上传黑图覆盖圆屏（避免再次烧坏显示）。
3. 暗化从固定 0.55 改为按亮度自适应（附加改进，非全黑根因）：先量裁切后底图平均亮度（缩到 48×48 采样），`alpha = clamp(1 - 45/avgLuma, 0, 0.8)`。暗图几乎不压保留夜景细节，亮图压到目标亮度 45，兼顾白字可读与画面细节。

## 四、改动清单

| 文件 | 改动 |
|---|---|
| `CruiseBackgroundUploader.swift` | 拆 `render(_:scale:offset:side:)` / `rgb565(_:)`；`encode` 保留为兼容入口；抽出 `darkAlpha` 复用 |
| `CruiseBackgroundCropView.swift`（新） | 1:1 裁剪视图 + 拖拽/缩放手势 + 实时暗化预览 + 取消/确认按钮 |
| `ContentView.swift` | 上传 sheet 改条件 content（picker → crop），新增 `showBgSheet/pendingBgImage/showBgCrop` 状态，确认回调调 `uploadCruiseBackground` |
| `project.pbxproj` | 新 Swift 文件 4 处注册（PBXBuildFile / PBXFileReference / group / Sources），用未占用 24 位 ID |

固件、`NaviBridge.swift`、`MotoNavApp.swift`、`BleLink.swift` 零改动。

## 五、自检项

- [x] `render` 是预览与最终编码的唯一变换来源；确认时传入的 scale/offset 与预览一致
- [x] 暗化改为按亮度自适应（targetLuma=45/maxDarkAlpha=0.8），不再固定 0.55；`encode` 兼容入口走同一 `render`
- [x] 全黑 bug 修复：`CGContext(data:)` 全部改 `withUnsafeMutableBytes`；`rgb565` 加非黑像素过半防御；`averageLuma` 同样修正
- [x] 4 项决策落实：自写视图 / 1:1 / 实时暗化预览 / 确认上传
- [x] Swift 6：新增代码里闭包引用实例属性均显式 `self.`（22 处核对）
- [x] pbxproj 新文件 4 处注册齐全，ID 无冲突
- [x] 两个 sheet 错峰呈现；取消/重试路径正确关闭状态
- [x] `git diff --check` 干净
- [ ] **不编译、不烧录**（用户约束；Xcode build 由用户验收）

## 六、验收点

1. 上传按钮 → 选图 → 进入裁剪页，看到的是**暗化后**的效果
2. 拖动/双指缩放（或滑杆）能调整构图，画面实时更新且不露黑边
3. 取消不上传；确认后进度走完、圆屏自动切到「我的背景」
4. **所见即所得**：裁剪页看到的画面与圆屏最终显示一致
5. **纯白图 / 夜景图上传后圆屏都正常显示**（不再是全黑）——T-070 全黑修复的核心验收点
6. 亮图被压暗到白字清晰，暗图保留细节不被压黑
7. 上传失败可重试；未连接时上传按钮仍禁用
