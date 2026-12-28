# PLAN-029：Apple Watch 风格来电全屏界面

> 状态：**代码完成，待用户本地编译/烧录验收**（未编译、未烧录、未提交）。
> 用户三项决策（已确认）：① 仅 IncomingCall 破例启用 `PerformNotificationAction`；② 全屏独立覆盖层；③ 未接来电不弹全屏。
> 前置：PLAN-026/027 ANCS 协议层、PLAN-028 通知详情对话框。
> 硬红线不变：**不影响原有 iOS App 蓝牙功能**（广播 / NUS GATT Server / MITM 配对 / `sdkconfig` 一字不改）。

## 1. 目标与依据

真机 `ANCS-ESP32-main` 日志已验证 iOS 来电会推送完整 ANCS 事件：

```
Event    : added (uid=82)
Category : IncomingCall (count=1)
Flags    : Important|PositiveAction|NegativeAction
App      : 电话 (com.apple.mobilephone)
Title    : 宋圆圆或其他2位
Subtitle : 安徽 合肥 移动
Message  : 来电
Actions  : [接听] / [拒绝]
```

普通通知用顶部横幅 + 通知中心列表已足够；来电是**强实时、需立刻决策**的事件，应像 Apple Watch 一样独占全屏，而不是淹没在横幅里。

## 2. 视觉设计（466×466 圆形 AMOLED，纯黑底）

布局按 figOS 圆屏安全区（中心 `C=233`，有效内容 x≈46…420）：

| 区域 | y 范围 | 内容 | 字体角色 / 颜色 |
|---|---|---|---|
| 顶部状态胶囊 | 62…96 | 绿色脉冲点 +「来电 · iPhone」；接听后变「正在接通…」 | `FIG_TYPE_CN_LABEL_MEDIUM`；`th->successContainer` 底 + `th->onSuccessContainer` 字，脉冲点 `th->success` |
| 来电人姓名 | 150…205 | `Title`（如「宋圆圆或其他2位」），最多 2 行，超长 UTF-8 安全截断 | `FIG_TYPE_CN_TITLE_LARGE`（36px）；`th->onSurface` |
| 归属地 / 副标题 | 215…245 | `Subtitle`（如「安徽 合肥 移动」），空则隐藏 | `FIG_TYPE_CN_BODY_MEDIUM`；`th->onSurfaceVariant` |
| 来源提示 | 250…275 | 「电话 · 正在呼叫」；`Message` 非空时可用其替换「正在呼叫」 | `FIG_TYPE_CN_BODY_SMALL`；`th->onSurfaceVariant` |
| 拒接按钮 | 圆心 (136, 340)，r=54 | 旋转 135° 听筒 +「拒接」 | `th->errorContainer` / `th->onErrorContainer`（或 `th->error` 系） |
| 接听按钮 | 圆心 (330, 340)，r=54 | 听筒 +「接听」 | `th->successContainer` / `th->onSuccessContainer` |
| 底部提示 | 415…435 | 「右滑静音」 | `FIG_TYPE_CN_BODY_EXTRA_SMALL`；`th->onSurfaceVariant` |

### 图标约束

原 `fig_icons.h` 只有 68 个 Material Symbols 图标，**没有电话/挂断图标**。已在 `include/fig_icons.h` 末尾追加 2 个 24×24 网格（1/64 单位）矢量图标 `FIG_ICON_CALL` / `FIG_ICON_CALL_END`（Material Symbols 电话路径与旋转 135° 归一化挂断轮廓，85 点单轮廓，与现有生成格式一致，不新增字体/点阵），并同步 `FIG_ICON_PATHS[]` 与 `FIG_ICON_COUNT`，约 350 字节 flash。

### 动效（60fps 每帧全清重绘）

- **进入**：全屏黑底淡入 + 内容整体上移弹簧（`fig_spring`，约 250ms）；顶部绿点呼吸脉冲（1.2s 周期）。
- **按钮按下**：径向缩放 0.92 → 1.0（`fig_spring`），与现有 `fig_edge_button` 手感一致。
- **操作反馈**：点击后按钮扩散为居中单一大圆「接听中」/「已拒接」，显示 1.5~2s 后自动退回原界面。
- **自动退出**：iOS 发 `ANCS_EVT_REMOVED` 同 UID（对方挂断 / 已接听）立即收起；接听后 iPhone 端进入通话，界面不显示通话计时（ANCS 不提供通话时长）。
- 不得做局部擦除；全帧重绘遵循项目铁律。

## 3. 交互与手势

| 操作 | 行为 |
|---|---|
| 点「接听」 | 发送 ANCS `PerformNotificationAction(uid, PositiveAction=0)`（需开启，见 §4 决策 1），进入「正在接通…」反馈 |
| 点「拒接」 | 发送 `PerformNotificationAction(uid, NegativeAction=1)`，进入「已拒接」反馈并收起 |
| 右滑 | 静音（仅本地收起界面，iPhone 继续响铃，直到自动挂断） |
| 底部返回键 | 同右滑（静音收起） |
| 顶部状态胶囊 / 姓名区 | 不响应点击（避免误触） |
| 来电期间新普通通知 | 仍入队列但不弹横幅，不打断来电界面；结束后按序补显 |
| `ANCS_EVT_REMOVED` 同 UID | 立即收起界面，清空状态 |
| 锁屏 / 休眠 | 来电为 `Important` 事件，应唤醒屏幕；若设备处于关机或 BLE 断开则自然不显示 |

## 4. 已确认决策

1. **仅来电启用 `PerformNotificationAction`**：破例在 ANCS CP 队列支持 `ANCS_CMD_PERFORM_ACTION=2`，仅对 `IncomingCall`（`cat==1`）且仅 Positive/Negative 两个动作，其他通知仍只读。
2. **全屏独立覆盖层**：新增 `ui/call.c` 并接入 `os.c` 的 step / draw / touch / buttons，与 `dialog` 平级，盖在通知与对话框之上。
3. **未接来电（MissedCall, cat=2）不弹全屏**：走普通通知横幅 + 列表。

## 5. 实际落地清单

| 文件 | 改动 |
|---|---|
| `include/fig_call.h`（新） | 公开 API：`fig_call_incoming` / `fig_call_end` / `fig_call_dismiss` / `fig_call_up` / `fig_call_touch_cancel` / `fig_call_set_action_cb` + OS 帧循环三函数 |
| `ui/call.c`（新） | 174 行：全屏黑底 + 顶部胶囊 + 2 行姓名 + 归属地 + 两枚圆形按钮 + 按下/接通反馈；UTF-8 安全复制、零堆分配；触摸右滑静音与按钮命中 |
| `include/fig_icons.h` | 追加 `FIG_ICON_CALL` / `FIG_ICON_CALL_END` 及路径表两行，`FIG_ICON_COUNT` 68→70 |
| `include/figos.h` | `#include "fig_call.h"` |
| `CMakeLists.txt` | `FIGOS_SRCS` 加入 `"ui/call.c"` |
| `sys/os.c` | `lock()` 取消触摸、`buttons()` 来电独占按键、`draw_all()` 盖在最上、触摸链最前、`step()` 驱动 + 锁屏唤醒 |
| `bt/fig_bt_ancs.c` / `bt/include/fig_bt_internal.h` | `REQ_PERFORM_ACTION` + `ANCS_CMD_PERFORM_ACTION=2` 入队与 `cp_write_cb` 收尾；`emit_note()` 对 `cat==1` 调 `fig_call_incoming()`；NS `REMOVED` 调 `fig_call_end()`；`start()` 注册动作回调、`reset()` 收起界面 |

- 内存：静态 `call_t` ≈ 200B internal、零 PSRAM 常驻；新增 2 个图标 ≈ 350B flash，符合 PLAN-020。
- 兼容红线：`fig_bt_adv.c` / `fig_bt_gatt.c` / `fig_bt.c` / `sdkconfig.defaults` 一行未改；CP 队列仅增命令类型，不改原有属性请求行为。

## 6. 验收标准（实施后由用户本地执行）

1. iPhone 来电时，表盘/任意 App 上立即弹出全屏来电界面，中文姓名与归属地正常、无方块、无裁切。
2. 点「接听」iPhone 端真的接通；点「拒接」iPhone 端真的挂断；反馈动画与自动收起正常。
3. 右滑 / 底部返回键静音收起，不误触发接听或拒接。
4. 对方挂断（iOS `REMOVED`）界面自动消失，不留残影、不卡死。
5. 原有 iOS App 蓝牙功能零回归（`ble` 显示 `connected=1 authenticated=1 subscribed=1 bonds=1`，`#TIME` 校时正常），普通通知与 PLAN-028 详情对话框不受影响，`$MEM` 无异常恶化。
