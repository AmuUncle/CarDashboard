# PLAN-053 用户背景上传：照搬 CircleBase 可靠传输状态机（固件零改动）

> 状态：**已取消（用户暂缓）**（2026-12-09 13:39 用户指出当前上传不稳定，指定参考 `CircleBase/ios`；13:45 用户在三方案中选「照搬状态机骨架」；13:46 用户决定先不动、优先验证现有功能，方案完整保留供后续重启，代码零改动）
> 关联：T-075（待建）；上传转码链源自 PLAN-048/049/050，当前上传状态机源自 PLAN-048
> 范围：**仅 iOS App**；固件零改动；性质 B 级

## 一、问题与结论

用户反馈：自定义巡航背景上传「还是不稳定」——有时成功，有时卡到超时失败。

逐行对比 `CircleBase/ios/.../ImageTransfer.swift` + `BackgroundImage.swift` 与当前 `NaviBridge.uploadCruiseBackground()` + `BleLink.sendBulk()`，结论：**不是同一套逻辑，根因在传输状态机缺失，不在图片转码**。

| 维度 | CircleBase（稳定） | 当前 HYC（不稳定） |
|---|---|---|
| 数据体积 | JPEG ≤88KB，约 180 片 | RGB565 裸数据 434312B，约 900 片 |
| 分片响应 | 首片/尾片带响应，中间无响应 | 通用队列，首尾片不强制带响应 |
| 完成确认 | 等 `K,1,id`（进栈）+ 业务回执 | 只有 90s 单一超时，无中间确认 |
| 超时处理 | 先只重发尾片探测 → 再整份重发 ≤2 次换 id | 直接 failed，用户手动重传 |
| 断连 | `linkDied()` 立即作废 | 无处理，状态卡死 |
| 状态机 | announcing→sending→waitingAck→done/failed 五态 + 有进展续命 watchdog | 仅 uploading→success/failed |

数据量 5 倍且 900 片缺尾片确认，丢任意一片就永久收不齐，只能干等 90 秒。

## 二、现状调研：底层原语其实已经具备

关键发现——当前工程已内置 CircleBase 那套机制的全部零件，只是 type=5 没接入：

- `BleBulkWriteQueue.acknowledge(type:id:)`（`BleBulkWriteQueue.swift:42`）：固件 K 到达时清队列
- `BleBulkBarrier.needsResponse(seq:parts:retry:)`（`:72`）：**首片/尾片/重试强制带响应**——`BleLink.swift:563` 已在用，对所有 bulk 类型生效
- `BleMapReceipt`（`:103`）+ `pollMapReceipt()`（`BleLink.swift:609`）：尾片探测重发 + 2s 内有界探测，type=3 专用
- `BleLink.swift:818-829`：`K,t,id` 统一分发点，t==3 有 mapReceipt 处理，t==5 只 `bulkQ.acknowledge` + 进度
- 固件 `BulkReceiver.h:33` 收到重复尾片会重发 `K,5,id`；`:28` 见到新 id 自动清空半截接收状态；`:82` 成功回 `BG,2,3`，`:73` 失败回 `BGERR,xxx`

**因此固件零改动**：探测/重发能力固件侧早已实现，缺的是 App 侧把 type=5 接进状态机。

## 三、设计

### 3.1 新增 `CruiseBackgroundTransfer.swift`（照搬 ImageTransfer 骨架，适配 type=5）

独立 `ObservableObject`，不复用 `NaviBridge.bgUploadState`（保留字段但不再驱动上传主流程，避免两套状态打架；ContentView 改读新对象）：

- 状态枚举照搬：`idle / announcing / sending(Double) / waitingAck / done(String) / failed(String)`，`busy` 计算属性
- 常量：`bulkTypeBG = 5`（当前协议）、`bulkHdrSize = 15`、`boardMaxBytes = 434312`、`maxParts = 4096`
- `start(rgb565:)`：
  1. 校验 `BleLink.isReady && verified`、data.count == 434312
  2. 不发明新宣告命令（固件 type=5 无 `#IMG`）；直接进 `sending(0)`，用 `bulkID &+= 1` 区分代次
  3. `BleLink.sendBulk(type:5, id:bulkID, data:rgb565)`（底层 `BleBulkBarrier` 自动让首尾片带响应）
  4. 挂 `BleLink.onBulkProgress` 驱动进度；`arm(8s)` 兜底
- `handleBoardMessage(_:)`（由 `MotoNavApp` 分发进来）：
  - `K,5,<id>`：代次匹配 → `cancelWatchdog()` → `phase = .waitingAck` → `arm(6s)` 等 `BG,2,3`。注意：`K,5` 只代表 900 片进协议栈，**不代表写盘完成**
  - `BG,2,<count>`：且 `phase == .waitingAck` → `finish()`（成功，切到"我的背景"）
  - `BGERR,<reason>`：失败 → `retryWhole()`（整份重发，≤2 次换 id）；2 次耗尽才 `failed`
- `stalled()` 超时：
  - `.waitingAck` 且已拿到 tail 帧 → **只重发尾片**（`BleLink.sendBulk` 不支持单帧重发，需在 BleLink 加一个 `resendBulkTail(type:id:)` 小方法，复用 `bulkQ.replace(type:id:packets:[tail], prioritize:true)` + `pump()`，与 type=3 的 `pollMapReceipt` 同款）→ `arm(4s)`
  - `.sending` 或尾片探测仍无回执 → `retryWhole()`
- `arm/cancelWatchdog`：单一 `DispatchWorkItem`，每次有进展就续命（照搬 CircleBase）
- `linkDied()`：断连时 `cancelWatchdog()` + `phase = .failed("连接已断开")`；由 `BleLink.resetLink` 调用（与 `ImageTransfer.linkDied()` 同挂点）
- 进度：`onBulkProgress` 只报"已发字节"；`K,5` 到达直接置 100%，避免进度条卡在 99%

### 3.2 `BleLink.swift` 两处小改

1. `resendBulkTail(type:id:)`：从已缓存的尾片 `Data` 重发（新增 `bulkTailCache: [Int: Data]` 按 type 存最近一次尾片；`sendBulk` 里填充）。复用现有 `bulkQ.replace(prioritize:true)` + `pump()`，不动 ATT 发送循环。
2. 分发点 `BleLink.swift:818`：`K,t,id` 分支末尾加 `CruiseBackgroundTransfer.shared.handleBoardMessage("K,\(t),\(id)")`（t==5 时）；`BG,2,x` / `BGERR` 现有已在 `MotoNavApp.swift` 解析，改为同时喂给新状态机。

> 不复用 `BleMapReceipt`：它是 type=3 专用且绑 `mapMeter`，直接复用会与地图接收打架；新状态机自己管探测计数，固件行为一致（重复尾片必回 K）。

### 3.3 `ContentView.swift` / `MotoNavApp.swift` 接线

- `ContentView` 的上传按钮/状态文案改读 `CruiseBackgroundTransfer.shared.phase`（`@ObservedObject`），保留原有裁剪页与 `CruiseBackgroundUploader.render/rgb565` 不变
- `MotoNavApp` 的 `BG/BGERR` 解析处：删掉旧的 `bgUploadReply()` 调用，改调新状态机 `handleBoardMessage()`
- `NaviBridge` 旧的 `bgUploadState / bgUploadTimer / uploadCruiseBackground / bgUploadReply` **整块删除**（不留回退、不留双状态）

### 3.4 时序图（成功路径）

```
App: sendBulk(type=5, 900片, 首尾带响应) ────────────────> 固件: 逐片收、mask 判重
App: onBulkProgress → sending(pct)                         固件: 收齐 → commit 写 userbg 分区
App: 收到 K,5,id → waitingAck (进度100%, arm 6s) <──────── 固件: pendingAck K,5,id（收齐即回）
App: 收到 BG,2,3 → done ────────────────────────────────── 固件: pendingBgAck BG,2,3（写盘完成回）
```

失败/丢片路径：超时 → 只重发尾片 → 固件 b.done 时重发 K → 进 waitingAck；仍无 → 整份重发换 id（固件自动清半截状态）；2 次耗尽 → failed。

## 四、不动的部分

- **固件零改动**（探测/重发/commit 能力已具备）
- `CruiseBackgroundUploader.swift` 的选图/裁切/暗化/rgb565/全黑防御 —— 全部零改动
- `CruiseBackgroundCropView.swift` 裁剪页 —— 零改动
- `BleLink.sendBulk()` 主分片逻辑、`BleBulkWriteQueue`、`BleBulkBarrier` —— 只加尾片缓存与一个重发方法，不改既有发送流程
- 地图/路线的 type=1/3 传输 —— 零改动（新状态机只碰 type=5）

## 五、自检项（实施后逐条核对）

- [ ] 新文件 `CruiseBackgroundTransfer.swift` 已注册 pbxproj 四处
- [ ] 状态机五态齐全；`K,5` 与 `BG,2,3` 两段确认分离（K 只到 waitingAck，BG 才 done）
- [ ] 首尾片带响应由现有 `BleBulkBarrier` 保证，未另起一套 ATT 逻辑
- [ ] 超时先探尾片、再整份重发 ≤2 次换 id；watchdog 有进展续命
- [ ] `linkDied()` 挂到 `BleLink.resetLink`，断连不卡死
- [ ] 旧 `NaviBridge.bgUpload*` 全删，无双状态；`MotoNavApp`/`ContentView` 接线一致
- [ ] Swift 6 逃逸闭包显式 `self.`；iOS 15 兼容（未用 16+ API）
- [ ] `git diff --check` 干净；固件零改动
- [ ] **不编译、不烧录**（用户约束；Xcode build + 固件 flash 由用户验收）

## 六、验收要点（用户侧）

1. 上传一张图（含 434312B 以内的任意图）→ 进度条走满、提示成功、圆屏切到"我的背景"
2. 上传中途把手机拿远/短暂断连再回来 → 要么自动重发成功，要么明确报失败，不卡在"上传中"
3. 故意在收尾阶段丢 ACK（弱网）→ 状态机走尾片探测/整份重发，不干等 90s
4. 图片转码所见即所得保持不变（裁剪页与圆屏一致）
5. 地图/路线传输不受影响
