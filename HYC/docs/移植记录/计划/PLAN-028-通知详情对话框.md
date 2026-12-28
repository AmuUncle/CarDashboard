# PLAN-028：点击通知弹出完整消息详情对话框

- 状态：**已确认，实施中**（2026-12-25）
- 关联：PLAN-026 / PLAN-027（iOS ANCS 消息通知）
- 用户决策：① 显示**完整 ANCS 字段**（App 显示名、标题、副标题、正文、时间）；② 复用 `fig_alert` **详情对话框**（可滚动 + 底部「取消」+ 右滑关闭），不做独立全屏页。

## 1. 背景与现状

- ANCS 通知以 `fig_notify(NULL, title, body, NULL, NULL)` 入队，`app=NULL`、`tap=NULL`；点击顶部横幅或右滑通知中心卡片都走 `fig_note_open()`，其行为是「移除通知 → `run_tap()` 无动作」，所以点开没有任何反馈。
- 通知系统已有 `fig_alert_t` 对话框能力（中文样式、自定义 `draw_content` + `scroll_max` 垂直滚动、`dismiss_only` 单「取消」按钮、右滑/返回键关闭），适合承载详情，无需新页面导航。
- 数据源限制：ANCS 侧只请求 Title(64B)/Subtitle(64B)/Message(128B)，`emit_note()` 把「标题：正文」压进 `body[120]`，Subtitle、Date、超长正文全部丢弃；即使只加弹窗也无法显示完整消息。

## 2. 方案设计

### 2.1 兼容红线

- **仅对无 `tap` 且无 `app->on_open` 的通知**（即 ANCS 等外部只读通知）弹详情，且**不移除**通知（保留在通知中心，可反复查看）。
- 所有带 `tap` 或 `app->on_open` 的既有 App 通知行为**完全不变**（仍 `dismiss` 后跳转原 App）。
- `fig_bt_adv.c` / `fig_bt_gatt.c` / `fig_bt.c` / `sdkconfig.defaults` 一行不改；MITM 配对与 NUS 零回归。

### 2.2 数据通路

| 层 | 改动 |
|---|---|
| `fig_notify.h` | 新增 `fig_notify_detail(app, title, text, detail, on_tap, data, n)`；原 `fig_notify_with` 保持签名与行为 |
| `sys/notify.c` | `rec_t` 增 `char detail[448]`（PSRAM，20 条 ≈ +8.75 KiB）；`fig_notify_detail` 存完整详情；`fig_note_open()` 对无动作通知弹详情 |
| `bt/fig_bt_ancs.c` | `GetNotificationAttributes` Title/Subtitle 64→128B、Message 128→512B（§5.2 再对齐参考项目）；DS 重组缓冲 1024→2048B PSRAM；`s_note` 扩 title/subtitle/text 并增 `date[32]`；`ds_parse` 解析 `Date` 并改为累积缓冲从头完整解析；`emit_note()` 拼完整详情（App/标题/副标题/内容/时间）并调 `fig_notify_detail()` |

### 2.3 详情对话框

- 使用 `fig_alert_t`：`icon=-1`、`content_h=216`、`dismiss_only=true`、`draw_content=note_detail_draw`、`scroll_max` 按文本实际高度计算、`scroll_view=216`。
- 内容区 `y=48…264`，底部「取消」EdgeButton 在 `y≥290`，互不重叠；垂直拖动滚动、右滑关闭、底部返回键关闭。
- 文本用 `FIG_TYPE_CN_BODY_MEDIUM`（中文角色，28px/32px 行高，340px 宽 ≈ 12 汉字/行），`fig_text_layer(..., 16)` 最多 16 行（硬上限，故 `detail` 保持 448B）；`gfx_cov_clip(48, 282)` 裁剪滚动窗口，绘制后恢复 `gfx_cov_clip(0, FIG_REF_H)`，`fig_layer(..., top + 4 - scroll, ...)` 偏移绘制。
- 详情文本按段用 `\n` 分隔，只填非空字段；UTF-8 边界安全，不切半字。

## 3. 内存预算（PLAN-020）

- Internal DRAM：`s_note` 扩长（title/subtitle 128、text 512、date 32）≈ +0.8 KiB；静态 `s_detail[448]` ≈ +0.44 KiB。
- PSRAM：`recs` 20 × 448B ≈ +8.75 KiB；`s_ds_buf` 1024→2048 ≈ +1.0 KiB；合计 ≈ +9.8 KiB。
- 远低于 PLAN-020 水位余量（PSRAM ≥1536K / 历史最低 ≥1024K）。

## 4. 验收标准（用户本地执行）

1. 原有 iOS App 蓝牙零回归：`ble` 显示 `connected=1 authenticated=1 subscribed=1 bonds=1`，`#TIME` 校时正常；既有 App 通知点击仍正常跳转。
2. 收到 ANCS 通知后：点击顶部横幅 **或** 右滑通知中心点击该卡片，弹出详情对话框，中文正常无方块。
3. 详情包含非空字段：App 显示名、标题、副标题、完整正文、时间；长正文可上下滚动看完，无半字、无越界画到按钮区。
4. 关闭方式：「取消」按钮、右滑、底部返回键均可；关闭后通知仍在列表中，可再次点开；「全部清除」可清空。
5. `$MEM` / `heap` 对比 PLAN-027 基线无异常恶化。

## 5. 真机反馈与修复记录

### 5.1 编译报错：`fig_notify_detail` 隐式声明
`fig_bt_ancs.c` 只 include 公开头 `figos.h`，而 `fig_notify_detail` 最初只声明在内部头 `sys/fig_notify.h`。已在 `include/figos.h` 补公开声明。**教训**：BT 组件只可见 `figos.h` 公开 API，新增 OS 侧 API 必须同步进 `figos.h`。

### 5.2 短信详情缺正文（名称/标题/时间有，内容空）
对照真机验证过的 `ANCS-ESP32-main` 发现两处问题并修复：
1. **DS 跨包解析会吞响应头**：原 `ds_parse()` 解析后即 `memmove` 消费已解析字节；一旦响应跨多个 ATT notification，残留的属性头成为 `s_ds_buf[0]`，下一包因 `p[0] != ANCS_CMD_GET_NOTIF_ATTRS` 被整体丢弃。改为**累积缓冲 + 从头完整解析**（`got < expected && off < s_ds_len` 时保留缓冲等下一包），与参考项目 `TryParseNotificationAttributes()` 一致；删除不再需要的 `s_parse_uid`/`s_attr_got`。
2. **属性上限低于参考项目**：Title/Subtitle 64→128B、Message 256→512B（512 = `0x00, 0x02` LE），`s_note` 对应扩为 `title[128]/subtitle[128]/text[512]`，`ANCS_DS_MAX` 1536→2048B PSRAM。`detail[448]` 保持不变以适配 `fig_text_layer` 的 16 行硬上限。
3. **可观测性**：`emit_note()` 日志改为一行输出 `app / title / subtitle / message / msg_size / date` 的字节长度，便于真机定位 iOS 返回值。

待用户重新编译烧录复验：短信与微信详情均显示完整正文、长消息可滚动。
