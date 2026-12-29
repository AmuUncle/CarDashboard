# PLAN-031：到转向前经过的红绿灯数（#G）

- 日期：2026-12-29
- 状态：代码完成，待 iOS / 固件编译烧录验收

## 需求

导航提示「前方左转」时，用户想知道**还要经过几个红绿灯才到转弯路口**。当前BLE 协议里只有两个红绿灯数字：

- `#NA` 第 3 段 `lights`：高德 `routeRemainTrafficLightCount`，全程剩余红绿灯总数
- `#g,<dist>`：到下一个红绿灯的距离（米），且仅 300 m 以内才发

两者都不是「到本次转向前的灯数」，且固件快照没有该字段。

## 语义（用户确认）

- **转向路口本身那个红绿灯不计入**，只统计到转弯前会经过的灯
- 已通过的灯不计入；当前所在 link 终点若正好有灯（车还没过）则计入
- 0 表示「前方路口直接转弯，中间不经过红绿灯」

## 实现

### iOS（`ios/MotoNav/NaviBridge.swift`）

高德路线为 `segment → link`，`AMapNaviLink.isHadTrafficLights` 标在 link **终点**。转向动作发生在 `segs[step]` 末尾，因此：

```swift
let last = max(curLink, ls.count - 1)
for k in curLink..<last where ls[k].isHadTrafficLights { n += 1 }
```

即统计当前 link 到倒数第二个 link 终点有灯的条数；最后一个 link 的终点即转向路口灯，排除。若 `curLink == ls.count - 1`（已在转向路口前最后一段）结果为 0。

在 `mnNaviInfo` 每次导航信息回调重算，新增 `pushLightsToTurn()` 发送：
- `#G,<count>`：数量变化时才发（去重 `lastLightsToTurn`）
- 裸 `#G`：未知 / 路线不可用时清除
- **不受 `#g` 的 300 m 显示门槛限制**，远距转向也能看到

### 固件

- `bt/fig_bt_gatt.c`：新增 `parse_guidance_G()` 解析 `#G,<count>`（0…99）与裸 `#G`，写入 `fig__guidance_set_lights_to_turn()`（`-1` = 未知）
- `include/fig_guidance.h`：`fig_guidance_t` 增 `int lights_to_turn`；新增写入接口 `fig__guidance_set_lights_to_turn()`
- `sys/fig_guidance.c`：init / reset / arrows_tick / demo_tick 置 `-1`；demo 给每步 2…4 的演示值；控制台 `guidance turnlights <count>`（负数清除）与 `guidance` dump 增 `turnlights=%d`
- `apps/navigate/navigate.c`（样式 0）：底部行程行下方 y408 显示「还差 N 个红绿灯转弯」（0 时「前方路口直接转弯」），橙色小字，脏矩形同步
- `apps/navigate/navigate_minimal.c`（样式 1）：路名与进度条之间 y352 显示同样文案，琥珀色小字，脏矩形同步

## 测试

- 实机：iOS 重编安装 + 固件重编烧录，导航中观察转向距离下方的「还差 N 个红绿灯转弯」，经过灯时递减，到转向路口前归零
- 固件单独模拟（无需手机）：串口 `guidance demo on`、`guidance turnlights 3`、`guidance turnlights -1`、`guidance` 查快照

## 约束

仅静态检查（`git diff --check`、行尾一致性、引用点核对），当前环境无 clang / gcc / swiftc，未编译、未烧录、未提交。
