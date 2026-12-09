# PLAN-050 修复自定义巡航背景：非正方形图在裁剪页预览全黑

> 状态：**已实施，待用户验收**（2026-12-09 10:05 用户确认「按方案改，改完编译一起验 T-070 和 T-071」；未编译）
> 关联：T-068 / T-070 / T-071（上传背景链路）；PLAN-048 / PLAN-049
> 范围：仅 iOS App（`ios/MotoNav/`）；固件零改动（仍收 466×466 RGB565 裸流，bulk type=5）
> 性质：B 级（改选图入口 + render 核心数学）

## 一、现象与排查结论

### 1.1 现象
- 用户上传自定义巡航背景，在**裁剪页预览**阶段就看到全黑（不是在圆屏上，与 T-070 已修的「上传后圆屏全黑」不是同一处）。
- 关键新线索：**只有正方形图片正常；非正方形（相机拍摄、截图、网络竖图）全黑**。
- T-070 已修的 `withUnsafeMutableBytes` / 暗化自适应 / 非黑像素防御都在，本次黑屏发生在更早的 `render()` 底图绘制阶段。

### 1.2 前两轮误判（记录以免重蹈）
1. 先猜 HEIC 格式 / 超大尺寸 / EXIF 方向 → 被「截图（PNG、小、方向 up）也黑」证伪。
2. 再猜 `loadObject` 的 provider 生命周期导致懒加载图失效 → 无法解释「正方形图用同一入口却正常」。

### 1.3 真正根因
预览显示的是 `CruiseBackgroundUploader.render()` 的返回值。黑 = `render()` 第一步生成的 `base` 为空，`format.opaque = true` 的黑底露出（暗化逻辑对空 base 算出 alpha=0，不再叠蒙版，于是纯黑）。

对照当前 `render()` 与用户指定的参考实现 `CircleBase/ios/CircleBase/UI/BackgroundImage.swift`，差异有两处，且都只在非正方形图上暴露：

| 环节 | 当前 MotoNav（会黑） | CircleBase（已验证可用） |
|---|---|---|
| 选图归一化 | `loadObject(ofClass: UIImage.self)`，未抹 EXIF 方向，`image.size` 与底层 `cgImage` 像素可能不一致 | `loadTransferable(Data)` → `UIImage(data:)` → `normalized()` 重绘到 `image.size`，抹掉方向、像素与 size 对齐 |
| 裁切绘制 | 把放大后的**整张图**用一个原点为负、尺寸远超画布的 rect 画进 466×466（`image.draw(in:)` 靠隐式裁剪）；**只有正方形时 rect 恰好=(0,0,466,466)，非正方形必然原点为负** | 先 `cg.cropping(to: srcRect)` 从源图裁出正方形 CGImage，再以**恒为正矩形 (0,0,466,466)** 绘制 |

正方形图刚好命中最简单情形（cover=1、draw rect=画布、无方向问题），所以正常；任意非正方形图的裁切 rect 越界 + 未归一的方向叠加，就是黑名单一现象的来源。

> 说明：不武断锁定「越界=画空」这唯一机制（CoreGraphics 对负原点一般能裁剪，参考项目的 `CoverEncoder` 也用负原点 rect 且正常）。真正的稳妥做法是全盘照搬参考项目已验证的路径——**先 cropping 成正方形源区域 + 正矩形绘制 + 选图归一化**，同时规避越界、方向、UIKit/CoreGraphics 隐式行为三类风险。

## 二、设计

### 2.1 选图入口归一化（`CruiseBackgroundPicker.Coordinator`）
```
let provider = results.first?.itemProvider
guard provider?.hasItemConformingToTypeIdentifier("public.image") == true else { completion(nil); return }
provider!.loadDataRepresentation(forTypeIdentifier: "public.image") { data, _ in
    guard let data = data, let img = UIImage(data: data) else { self.completion(nil); return }
    let fixed = normalized(img)          // 抹 EXIF 方向，size 与 cgImage 像素对齐
    guard fixed.cgImage != nil else { self.completion(nil); return }
    DispatchQueue.main.async { self.completion(fixed) }
}
```
- **实施调整**：guard 从 `canLoadObject(ofClass: UIImage.self)` 改为 `hasItemConformingToTypeIdentifier("public.image")`，与实际走的 Data 通道对齐（避免个别来源能转 Data 但不能转 UIImage 对象被误挡）。
`normalized(image)`：用 `UIGraphicsImageRendererFormat(scale=1)` 把 `image.draw(in: (0,0,image.size))` 重绘一遍——`draw(in:)` 会应用方向，得到的 cgImage 即 up 向像素，尺寸==size。（照抄参考项目同名函数）
- 仍用 UIKit `PHPickerViewController` 包装（保留现有两个 sheet 错峰呈现，不动 ContentView）。

### 2.2 render() 改用 cropping + 正矩形（`CruiseBackgroundUploader.swift`）
```
render(image, scale, offset, side=466):
    cg = image.cgImage                       // 已归一化，像素方向 up
    iw, ih = cg.width, cg.height
    st = max(s/iw, s/ih) * max(1, scale)     // 输出坐标 ← 源像素 的总缩放
    cropSidePx = s / st                      // 视口对应的源像素边长
    cx = iw/2 - offset.width/st              // offset 是 466 输出坐标系位移，换算回源像素
    cy = ih/2 - offset.height/st
    cx = clamp(cx, cropSidePx/2, iw - cropSidePx/2)
    cy = clamp(cy, cropSidePx/2, ih - cropSidePx/2)
    srcRect = (cx-cropSidePx/2, cy-cropSidePx/2, cropSidePx, cropSidePx)
    guard srcRect 四边在 [0,iw]×[0,ih]（±0.5 容差）, let cropped = cg.cropping(to: srcRect)
    base = 466×466 opaque renderer:
        UIImage(cgImage: cropped).draw(in: (0,0,466,466))   // 正矩形，绝不越界
    avg = averageLuma(base)
    alpha = clamp(1 - 45/avg, 0, 0.8)
    return 466×466 opaque renderer:
        base.draw(in: (0,0,466,466)); 叠黑蒙版 alpha
```
- `offset` 单位契约不变：裁剪页 `rebuild()` 仍把视图 pt 位移 ×(466/box) 后传入；新 render 内部用 `/st` 换算回源像素，符号与旧实现一致（向右拖 → 取图偏左）。
- 暗化策略、`targetLuma=45`、`maxDarkAlpha=0.8`、48×48 采样**全部不变**。
- `rgb565()` / `encode()` 兼容入口**不变**（`withUnsafeMutableBytes` 与全黑防御保留）。

### 2.3 不变的部分
- `CruiseBackgroundCropView.swift`：无需改动，仍只调 `render()`；拖拽/缩放/圆形轮廓/重置照旧。
- `ContentView.swift`：两个 sheet 错峰流程照旧。
- `NaviBridge.swift` / `BleLink.swift` / `MotoNavApp.swift`：上传协议零改动。
- 固件：零改动。

## 三、改动清单

| 文件 | 改动 |
|---|---|
| `CruiseBackgroundUploader.swift` | ① `CruiseBackgroundPicker.Coordinator` 改 `loadDataRepresentation` + `normalized`；② `render()` 改为 cropping + 正矩形绘制；③ 新增 `normalized(_:)` 私有函数 |
| 方案文档 | 本文件 `PLAN-050` |

## 四、自检项（实施后逐条核对）
- [x] `render()` 里 `draw(in:)` 的 rect 恒为 (0,0,466,466)，不再有负原点/越界
- [x] `cg.cropping(to:)` 的 srcRect 四边有 clamp + guard，任意宽高比都不会取越界失败（Python 模拟 8 种宽高比/缩放/平移场景全部落在源图内）
- [x] offset 换算符号与旧实现一致（拖右→图左移，验证 cx 随 ox 单调递减），clamp 行为保持（不露黑边）
- [x] 选图已 `normalized`，cgImage 方向 up 且尺寸==size；另有 cgImage 非空 guard
- [x] 暗化参数 / rgb565 / 全黑防御 / encode 兼容入口未被改动（grep 逐项确认）
- [x] Swift 6：闭包内引用实例属性显式 `self.`（3 处 completion）
- [x] iOS 15 兼容：未引入 16+ API
- [x] `git diff --check` 干净（仅 LF/CRLF 提示）
- [x] **不编译、不烧录**（用户约束；Xcode build 由用户验收）

## 五、验收点（需用户真机确认）
1. 上传一张**非正方形**图（截图或竖拍），裁剪页预览**不再全黑**，能看到画面与暗化效果。
2. 正方形图仍正常（回归）。
3. 拖动/缩放时画面正常跟随、不露黑边；所见即所得（裁剪页 == 圆屏最终显示）。
4. 确认上传后圆屏正常显示（回归 T-070）。
5. 相机拍摄图、网络下载图、截图三类来源都能正常预览。

## 六、备注
- T-070（上传前裁剪 + 全黑修复）仍是「待验收」，用户此前要求后续主动提醒。本方案解决的是 T-070 之后**新暴露**的预览黑屏，两者验收点不同。
