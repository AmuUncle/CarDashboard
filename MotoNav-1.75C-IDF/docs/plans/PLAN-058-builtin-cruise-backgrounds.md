# PLAN-058 — App 内置巡航背景（36 张）点击直传

日期：2026-12-09
状态：已确认（用户 17:07 决策：四张拼图全部 36 张 / 点击直接上传 / 不暗化保留原图）

## 1. 目标与边界

在 iOS App 里内置 36 张固定背景图（来自 `ios/res/bg/bg (1)~(4).png` 四张 3×3 九宫格拼图），
用户不可修改、不可删除；在「自定义背景」区以缩略图网格展示，点击任意一张**直接**上传到圆屏，
复用现有 `bulk type=5` 链路与进度/结果 UI。

**明确不做**：
- 不走 PHPicker、不进裁剪页、不显示暗化开关（内置图是成品，直接原样上传）。
- 不改固件：用户背景槽（`userbg` 分区，434312 字节）、ACK `BG,2,3`、切「我的背景」全是现成的。
- 不做多套并存：板子只有一个用户槽，点哪张都覆盖同一槽（覆盖式，非随时切换多套）。
- 不扩展固件内置套系（`CruiseBgSets::COUNT=3` 不动）——那属于固件改动，另立任务。

## 2. 现状分析（代码证据）

- `ContentView.swift:296-335`「自定义背景」区已有上传按钮 + `navi.bgUploadState` 进度/成功/失败展示。
- `NaviBridge.swift:1093-1152`：`uploadCruiseBackground(_ rgb565: Data)` 接受 434312 字节 RGB565 小端流，
  发 `bulk type=5`，回包由 `bgUploadReply` 处理（成功 `cruiseReply("BG",2,3)` 切到「我的背景」）。
- `CruiseBackgroundUploader.swift:105-111,225-231`：`render(_:scale:offset:side:darken:)` 与 `rgb565(_:)` 已支持
  `darken:false` 保留原图亮度（T-079），可直接复用。
- `Assets.xcassets` 整目录已在 `project.pbxproj:25/175/450` 注册为 Resources，**新增 imageset 不需改 pbxproj**。
- 素材：`ios/res/bg/bg (1)~(4).png`，每张 1254×1254，3×3 共 36 格，每格 418×418。
  其中 `bg(1)` 为方形满铺构图，`bg(2)/(3)/(4)` 为圆形内切构图（四角黑）。两者都可用：圆屏按圆形裁切，
  方形图四角被裁掉、主体（车/路）居中不受影响；圆形图正好贴合。

## 3. 设计方案

### 3.1 拆图与资源

用 PC 脚本（`tools/split_builtin_bg.py`，一次性工具，产物入库）把四张拼图各切 3×3：
- 每格 `crop(x + col*418, y + row*418, 418, 418)` → 缩放到 **466×466**（与圆屏同尺寸，运行期 cover 不再缩放）→ JPEG quality 82。
- 输出到 `ios/MotoNav/Assets.xcassets/BuiltinBg01.imageset/` … `BuiltinBg36.imageset/`，
  每张含 `builtinNN.jpg` + 标准 `Contents.json`（`{"images":[{"filename":...,"idiom":"universal","scale":1}],"info":{"author":"xcode","version":1}}`）。
- 顺序：`bg (1)` → 01~09，`bg (2)` → 10~18，`bg (3)` → 19~27，`bg (4)` → 28~36；每行从左到右，再下一行。
- 约 40~70 KB/张，36 张合计约 2 MB 包体增量（远小于 36 张 PNG 的 ~9 MB）。

### 3.2 转码入口

`CruiseBackgroundUploader` 增加：
```swift
/// 内置成品背景：466×466 原样转 RGB565 小端，不裁切、不暗化。
static func encodePreset(_ image: UIImage) -> Data? {
    guard let rendered = render(image, scale: 1, offset: .zero, darken: false) else { return nil }
    return rgb565(rendered)
}
```
`render(darken:false)` 下 466 正方形 → `st=1` → `cropping` 全图 → 原样绘制，零几何变换。

### 3.3 UI（ContentView「自定义背景」区）

在现有上传按钮下方加：
```swift
Text("内置背景").font(.caption).foregroundColor(AppTheme.sub)
LazyVGrid(columns: [GridItem(.adaptive(minimum: 90))], spacing: 8) {
    ForEach(1...36, id: \.self) { n in
        if let img = UIImage(named: String(format: "BuiltinBg%02d", n)) {
            Button {
                guard let rgb = CruiseBackgroundUploader.encodePreset(img) else {
                    AppErrorCenter.shared.show("内置背景转码失败，请重试")
                    return
                }
                navi.bgUploadState = .idle
                navi.uploadCruiseBackground(rgb)
            } label: {
                Image(uiImage: img).resizable().scaledToFill()
                    .frame(width: 88, height: 88).clipShape(RoundedRectangle(cornerRadius: 10))
            }
            .buttonStyle(.plain)
        }
    }
}
.disabled(!linked)
```
复用 `bgUploadState` 既有的 uploading/success/failed 展示（放在网格下方，与上传按钮共用一处状态文案即可，
避免重复——把状态文案移到网格之后统一显示）。

### 3.4 交互语义

- 点击即传，无二次确认；未连接/未认证时整个区 `.disabled(!linked)`。
- 上传中再点其它图：`uploadCruiseBackground` 递增 `bgUploadId`、重建进度闭包，固件按 id 变化从头收（已验证机制）。
- 不暗化：内置图本身是设计好的成品背景，白字可读，与 T-079 默认关闭一致。
- 每次点击都是同一用户槽的覆盖，属预期行为。

## 4. 改动清单

| 文件 | 改动 |
|---|---|
| `ios/res/bg/bg (1)~(4).png` | 只读源，不改 |
| `tools/split_builtin_bg.py` | 新增一次性拆图脚本（可复跑覆盖） |
| `ios/MotoNav/Assets.xcassets/BuiltinBg01..36.imageset/` | 新增 36 组 jpg + Contents.json |
| `ios/MotoNav/CruiseBackgroundUploader.swift` | 新增 `encodePreset` |
| `ios/MotoNav/ContentView.swift` | 「自定义背景」区新增内置网格 + 状态文案位置调整 |
| `TASKS.md` | 新增 T-080 |

**不改**：pbxproj（xcassets 已整目录注册）、固件任何文件、BleLink/NaviBridge 上传链路。

## 5. 风险与边界

- **包体**：+约 2 MB（36 张 JPEG）。可接受；若嫌大可降到 quality 70 或只留 18 张。
- **覆盖式**：用户槽唯一，点新图覆盖旧图——已在 UI 文案说明「点选即覆盖『我的背景』」。
- **构图差异**：`bg(2)/(3)/(4)` 圆形内切（黑角在屏幕外，显示区无黑边）；`bg(1)` 方形满铺（圆屏裁掉四角，
   主体居中不受影响）。缩略图直接显示整张、圆角裁剪，视觉可接受。
- **转码失败**：`encodePreset` 返回 nil 时弹窗；不上传黑图（复用 `rgb565` 的全黑防御）。
- **资源名**：`BuiltinBg01...36` 与显示序号一致，靠 `String(format:)` 对齐，避免手写 36 处字符串。

## 6. 验证

- 静态：36 个 imageset 齐全、每个 Contents.json 指向存在的 jpg、两文件括号平衡、diff 干净。
- 用户验收（Xcode build）：内置网格显示 36 张缩略图；点任一张 → 进度 → 圆屏切到「我的背景」并显示该图；
  断开连接时按钮禁用；上传失败有弹窗；返回再进设置页无异常。

## 7. 回滚

删除 36 个 imageset、`encodePreset` 与网格 UI 即可；固件零改动，无 NVS 键变更，无协议变更。
