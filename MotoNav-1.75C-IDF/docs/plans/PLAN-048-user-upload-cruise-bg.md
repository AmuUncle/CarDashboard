# PLAN-048：iOS App 上传自定义巡航背景图

> 状态：**已实施，待用户验收**（2026-12-08 用户确认「暗化固定 0.55、失败只重试、按方案实施」；未编译未烧录）
> 关联：T-067（改名 HYC）后的新功能；复用 PLAN-045 背景套系 + 现有 M-bulk 传输通道
> 用户已确认 4 项决策：①存 1 张 ②新增第 3 套（不覆盖内置）③上传时叠暗化蒙版 alpha 0.55 ④校验通过自动切换；失败只重试不做断点续传
>
> **实施期修正**：bulk type 由方案的 0 改为 **5**。原因：iOS `BleLink` 的 `bulkQ` 中 type=0 已被 `#TIME` 校时命令专用（`replace(type:0)` 会清空同 type 排队包，且有 response 特殊判断），用 0 会在上传中触发校时把背景包清掉。固件侧 `bulks[5]` 新增、1~4 不动，校时链路零改动。

## 一、目标

用户在 iOS App 里选一张照片 → App 居中裁成正方形、压暗、转 RGB565 → 经 BLE 传到圆屏 → 板端写入 Flash 分区 → 巡航页作为第 3 套背景自动生效。上传后可用现有 `#BG,0/1/2` 在内置两套与自定义套之间切换。

## 二、关键结论：复用现有 bulk 通道，不另造协议

调研发现本项目已有成熟的**大块二进制传输链路**，直接复用：

- iOS `BleLink.sendBulk(type:id:data:)`（`BleLink.swift:440`）：每片 = `'M'` + type(1) + id(1) + 总片数(2) + 片序号(2) + 总字节(4) + 偏移(4) + 数据，最多 4000 片；带重传队列 `bulkQ`、`mapReceipt` 尾包确认。
- 固件 `handleBulk()`（`BulkReceiver.h`）→ `bulks[type]`（`MapState.h:90`，`Bulk{mask[512]}` 位图判重，最多 4096 片），收尾靠 `b.done`。
- `Bulk bulks[5]` 现有下标 1=地图块、2=路线、3=图片地图、4=原路线；**下标 0 空闲**，本方案用 `type=0` 传背景图（不碰 1~4）。
- MTU 517（`sdkconfig:774`），单包有效载荷约 490 字节，424 KB ÷ 490 ≈ **866 片**（< 4000，安全）。

因此传输层 iOS 侧几乎零改动（多一个 `type` 常量 + 进度回调），固件侧在 `handleBulk` 的收尾分支加一段"写到 userbg 分区"即可。

## 三、改动分端清单

### 3.1 固件侧

**① 分区表 `partitions_motonav.csv`（新增 data 分区）**

当前 32MB 已满分配：`nvs 0x9000/0x5000` → `app0 0x10000/0x1F60000` → `coredump 0x1F70000/0x10000` → `dogres 0x1F80000/0x80000` → `0x2000000` 边界。

从 `app0` 尾部切 0x100000（1MB）给 `userbg`，其余整体后移：

```
nvs,      data, nvs,      0x9000,   0x5000,     ← 永不移动
app0,     app,  factory,  0x10000,  0x1E60000,  ← 缩小 1MB（当前固件仅 ~3MB，充裕）
userbg,   data, 0x41,     0x1E70000, 0x100000,  ← 新增：1MB = 2 张 424KB 图（只用 1 张，余量给元数据/未来）
coredump, data, coredump, 0x1F70000, 0x10000,
dogres,   data, 0x40,     0x1F80000, 0x80000,
```

- subtype 用自定义 `0x41`（dogres 用 0x40），`esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x41, "userbg")`。
- **改分区表后必须 `idf.py fullclean`**（CMake 缓存分区信息）。
- app0 从 31.1MB 缩到 30.1MB，当前固件远小于此，XIP 边界（16MB）不受影响。

**② 新模块 `src/core/UserBackground.h`（参照 `DogAnim.h` 范式）**

- 分区 magic `HYCB` + 版本 + 宽高 + 字节数 + CRC32（简单实现，或复用现有 crc）。
- `mount()`：找分区、读 header、校验 magic/尺寸/CRC；失败回退内置背景。
- `ensureBuffer()`：`heap_caps_malloc(466*466*2, MALLOC_CAP_SPIRAM)` 常驻 PSRAM（424KB，与招财犬缓冲同级）。
- `pixels()`：返回 `const uint16_t*`，供绘制层直接画。
- `commit()`：从 `bulks[0].buf` 读完整 RGB565 → 校验 CRC → `esp_partition_erase_range` + `esp_partition_write` → 写 header；失败不影响旧图（先写数据区，最后写 header 里的 valid 标志）。
- `available()`：header valid 且 CRC 通过。

**③ `CommandReceiver.h`：ACK 与错误提示**

- `handleBulk` 收尾 `type==0 && b.done` → 调 `UserBackground::commit(b.buf, b.total)`：
  - 成功：`cruiseBgStyle = 2`（第 3 套），写 NVS `cruisebg=2`，`navDirty=true`，`pendingBgAck = "BG,2,3"`（含新套数，App 收到自动切）。
  - 失败：`pendingBgAck = "BGERR,crc"` 或 `"BGERR,size"`，不切换、不改 NVS。
- `#BG?` 回包 count 从 2 改 3：`"BG,<n>,3"`。

**④ `CruiseBgSets`（索引层）扩到 3 套**

- 注意：该文件由 `tools/gen_cruise_bg_sets.py` 生成，手改无效。本方案需同时改脚本（COUNT=3、frame() case 2 返回 `UserBackground::pixels()`、脚本 include 新头），重跑脚本覆盖 `cruise_bg_sets.{h,cpp}`。
- `frame(2, 0)` 返回用户图指针（PSRAM）；`frameCount(2)=1`、`fps(2)=0`。
- 未上传时 `available()==false` → `frame(2)` 回退到内置第 0 套（安全降级）。

**⑤ `NavigationPage.h` 绘制段**

- 当前 `bgSet = constrain(cruiseBgStyle, 0, COUNT-1)`，COUNT=3 后自动覆盖 2，无需改逻辑。
- `draw16bitRGBBitmap(..., frame(bgSet, bgSub), ...)`：PSRAM 指针与 Flash 指针一样能直接画，零改动。
- 超速红环 `CruiseGlow::overlay()` 对用户图同样生效（叠加在背景之上、文字之下）。

### 3.2 iOS 侧

**① 图片选择 + 转码新模块 `CruiseBackgroundUploader.swift`（新建）**

- `PHPickerViewController`（iOS 14+，项目最低 iOS 15，兼容）选 1 张图。
- 处理链：`UIImage` → 居中 cover 裁成 466×466（`UIGraphicsImageRenderer`）→ **叠半透明黑蒙版**（默认 alpha 0.55，把车速区亮度压到 ~35，与内置背景一致；可先用预览图让用户确认效果）→ 转 RGB565 小端字节流（466×466×2 = 434,312 B，注意不是 424KB，按 434,312 算 ≈ 886 片）。
- 调用 `BleLink.shared.sendBulk(type: 0, id: 序号, data: rgb565Data)`。
- 进度：`BleLink` 的 bulk 队列有 `bulkPending` 与 `bulkKB`，但需要暴露"当前 type=0 发送完成"回调——在 `sendBulk` 的 `bulkQ` 完成处加一个 `onBulkDone(type:)` 闭包（或在现有的 `mapReceipt` 之外给 type=0 单独一个轻量确认）。

**② 上传 UI（放在 PLAN-046 的巡航 tab `cruiseControlCard` 里）**

- 新增一行 `Button("上传巡航背景")` → 触发 PHPicker。
- 状态文案："未上传 / 上传中 45% / 上传成功 / 上传失败(原因)"，失败可重试。
- 上传成功后 `cruiseReply("BG", 2, 3)` 更新分段控件到"我的背景"，与固件自动切换一致。
- 未连接圆屏时按钮禁用（与背景/布局控件一致）。

**③ `NaviBridge.swift`**

- `cruiseBgCount` 初始默认改 3（固件没连上时先显示 3 档；收到 `BG,n,count` 后校正）。
- `MotoNavApp.onNotify` 的 `BG` 分支已有第三字段解析，兼容 `BG,2,3` 与 `BGERR,...`（后者走失败提示，不调 cruiseReply）。

## 四、风险与对策

| 风险 | 对策 |
|---|---|
| 上传中途断开/App 退后台 | bulk 队列在内存，断连即丢；上传前检查 `ble.verified`，UI 明确提示"上传中勿断开/勿退后台"；失败后 Allow 重试 |
| 写 Flash 中途掉电 | 先写数据区、最后写 header valid 标志；掉电后 header 无效 → 回退内置套系 |
| PSRAM 分配失败 | 与 DogAnim 同款降级：`pixels()` 返回 nullptr → 回退内置背景并打日志 |
| 图太亮白字看不清 | App 端强制叠暗化蒙版 alpha 0.55（约压到亮度 35），预览可确认 |
| 分区表改动丢 nvs | nvs 偏移 0x9000 固定不动；`fullclean` 后重烧；用户设置/BLE 绑定/表盘不丢 |
| 手改生成文件被覆盖 | 同步改 `gen_cruise_bg_sets.py` 并重跑，不手改 `cruise_bg_sets.{h,cpp}` |
| 上传大图超时 | 886 片 × 往复确认可能 30~60s；UI 显示进度与预计时间，不要静默卡住 |

## 五、自检清单

- [ ] 分区表 5 项连续无重叠、`nvs 0x9000` 不变、尾部 `0x2000000` 对齐、`fullclean` 提示写入文档
- [ ] `bulks[0]` 不与 1~4 冲突，`handleBulk` 收尾分支在 `done` 后
- [ ] `UserBackground` header magic/尺寸/CRC 校验齐全，失败回退内置
- [ ] `CruiseBgSets` 脚本改后重跑，COUNT=3、`frame(2)` 返回用户图、`available()` 回退
- [ ] iOS 转码尺寸 466×466×2、RGB565 小端、蒙版 alpha 生效
- [ ] ACK `BG,2,3` / `BGERR,*` 两端解析一致，`cruiseBgCount` 默认 3
- [ ] `git diff --check` 干净
- [ ] **不编译、不烧录**（用户约束；Xcode build + 固件 flash 由用户验收）

## 六、验收点

1. 巡航 tab 点"上传巡航背景"选一张照片 → 进度走完 → 提示成功
2. 圆屏巡航页自动显示用户图，车速白字清晰（暗化生效）
3. `#BG,0/1/2` 或 App 分段控件能在内置两套与自定义套之间切换
4. 上传中途断开 → 提示失败 → 不切套系、旧图保留；重连后重试成功
5. 重启圆屏后自定义背景仍在（Flash 持久化）
6. 内置背景、招财犬动画、导航/音乐等其他功能无回归
