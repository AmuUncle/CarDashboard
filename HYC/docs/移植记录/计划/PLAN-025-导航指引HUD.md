# PLAN-025 导航指引 HUD（原生重设计，非移植地图）

## 0. 决策（与用户确认）

- **不做完整移植**：参考固件 `MotoNav-1.75C-IDF` 把手机发来的矢量/栅格地图在设备上重渲染，代价是 `mapInit()` 一次性 eager ~1.5MB PSRAM（HYC 剩余预算不足，MultiNet 已回退开机常驻 ~2.9MB）+ 128KB C++→C 渲染重写 + 888→565 逐帧转换/撕裂风险。性价比最低。
- **改为原生重设计，分阶段**：
  - **A（本计划）**：纯**极简导航指引 HUD**，无地图，只 4 件——大转向箭头 + 到转弯距离 + 下一路名 + 全程行程条（剩余/ETA/灯数）。全部用现成 figOS 文本/绘图原语，**零新增 PSRAM**。倒计时环、电子眼/限速角标、路名跑马灯等一律**不做**（cruise 已有速度/电子眼；本阶段追求极简）。
  - **B（后续按需）**：若要空间感，再加"车标 + 路线折线"的雷达式极简小图（只收 route type=2 + pose，不收完整地图/栅格，会话内懒分配）。
  - **C（除非要求视觉对齐）**：完整地图移植，暂不做。
- **导航引擎在手机端**：iOS 跑高德导航，把指引/位姿经 BLE 推给设备，设备只展示。
- **承载形态**：**独立 `apps/navigate` app**（不进 cruise）。
- **路名/剩余获取**：给 iOS **补少量文本指令**（而非移植 `B` 位图文字通道），固件直接用 fig_text 画。

## 1. 现有可复用底座

- `fig_cruise`（`components/figos/include/fig_cruise.h`）：BLE 推送的纯 RAM 快照，已含 `speed / has_cam / cam_limit / cam_dist / road / warn / dist_m / dur_s / layout / bg / on / have_speed / rx_at`，并已解析 `#z/#v/#k/#CN/#CW/#JL/#LAYOUT/#BG`。导航时 iOS 同样发 `#v`（车速）、`#k`（电子眼/限速），路名本计划补发 `#CN`——**navigate app 直接复用 fig_cruise 的 speed/camera/road/warn，不重复解析**。
- `fig_bt_gatt.c`：BLE 文本命令解析入口（`handle` 里逐条 `strncmp("#..")`，未知帧末尾走校时解析）。`'M'` 大块已路由到 `fig__userbg_feed`（type 5/7）；type 1/2/3/4 目前无人认领——**A 阶段仍不消费大块**（不进 B 之前维持丢弃）。
- `apps/cruise/cruise.c`：figOS C 屏的范例（`.draw/.draw_moving/.moving_boxes/.step/.enter` 分工、跑马灯、DSEG 数字描边、续航要点）。navigate 屏照此写。
- fig 文本/绘图原语：`fig_text*` + 中文字库（HarmonyOS 24）、`FIG_TYPE_*`、`fig_gfx_arc/line/polyline/fill_poly/fill_circle`、`fig_rrect/fig_circle/fig_icon`。

## 2. 新增固件模块 `fig_guidance`（比照 fig_cruise，纯 RAM）

> 命名说明：`fig_nav` 已被 figOS 自身的**屏幕导航栈**（Wear 页面 push/pop，`components/figos/include/fig_nav.h`、`sys/nav.h`）占用，与地图导航无关，故本模块取名 **`fig_guidance`**。

`components/figos/include/fig_guidance.h` + `components/figos/sys/fig_guidance.c`。只存**导航独有**数据：

```c
typedef struct {
    char   dir[4];        // 转向动作码: S/L/R/SL/SR/U/A（空=未收到）
    int    dist;          // 到下一转弯的剩余距离, m（裸帧 <dir>,<dist>）
    float  angle;         // 实际转角, 度; NAN=无（左负右正）
    int    remain_m;      // 全程剩余距离, m（#NA）
    int    remain_s;      // 全程剩余时间, s（#NA）
    int    lights;        // 剩余红绿灯数（#NA）
    int    light_dist;    // 前方红绿灯距离, m; -1=无（#g）
    bool   in_nav;        // 导航中：收到有效转向帧置真；"A"到达/断开清除
    double rx_at;         // fig_now() 最后一帧导航数据
} fig_guidance_t;
```

读取：`fig_guidance_now()` / `fig_guidance_ready()` / `fig_guidance_active()`（in_nav 且未 stale）/ `fig_guidance_stale()`（>`FIG_GUIDANCE_STALE_S` 秒，取 6.0）/ `fig_guidance_version()`。
写入（OS 内部，仅 BLE 解析调用）：`fig__guidance_init()`、`fig__guidance_set_maneuver(dir,dist,angle)`（置 in_nav、bump version；dir=="A" 视作到达：清 in_nav）、`fig__guidance_set_trip(remain_m,remain_s,lights,total_m)`、`fig__guidance_set_light(dist)`、`fig__guidance_reset()`（断开/UNPAIR）。

## 3. 命令契约（两侧）

固件 `fig_bt_gatt.c` 新增解析（放在既有 `#..` 命令之后、校时 fallthrough 之前）：

| 帧 | 来源 | 动作 |
|---|---|---|
| 裸 `<dir>,<dist>[,<angle>]`（dir∈S/L/R/SL/SR/U/A，无 `#`） | iOS `pushNav`（已发） | 解析首个 token 属于方向集才认领，写 `fig__guidance_set_maneuver`；顺带 `fig__app_request_open/close("navigate")`；否则落回校时 fallthrough |
| `#g,<dist>` 或 `#g`（清除） | iOS `pushLight`（已发） | `fig__guidance_set_light(dist / -1)` |
| `#NA,<remainM>,<remainS>,<lights>[,<totalM>]` | iOS **新增** | `fig__guidance_set_trip`；totalM 为高德 `routeLength`，全程进度由 `(totalM-remainM)/totalM` 直接算，设备端不累加 |
| `#CN,<road>` | iOS **导航时补发**（现为巡航/模拟器发） | 走现有 `fig__cruise_set_road`，navigate 复用 |
| `#VER,<tag>` | iOS `BleLink.onLinkReady()` **新增** | `fig__bt_set_app_ver` 记录并打印 App 编译时间版本号，`ble` 控制台输出 `app_ver=`，用于核对两端协议版本 |
| `C` | iOS 手动/语音结束导航后发 | `fig__guidance_reset()` + `fig__app_request_close("navigate")`；固件只认 App 的通知才真正关导航页 |
| `T,NE`（板端→手机） | 固件语音「关闭导航」**新增** | `MotoNavApp.swift` 转 `NavigationCoordinator.stopNavigationByDevice()` 结束当前导航引擎；固件不自行退页面，等 App 回发 `C` |

iOS（`NaviBridge.swift`）新增（极小、纯追加）：
- `updateTexts(...)`：路名文本变化时除 `TextImage.send` 位图外，**追加** `BleLink.shared.send("#CN," + road)`（road 已有：A→"前方为目的地"，S→"沿 X 直行"，否则"进入 Y"）。
- `updateTexts(...)`：同一处**追加** `send("#NA,\(remainM),\(remainS),\(lights),\(totalM)")`（remainS 为秒，HUD 自算分钟；totalM 取 `manager.naviRoute?.routeLength`）；去重键 `lastNA`。
- 裸转向帧（`pushNav`）、`#v`、`#k`、`#g`、`#z` 均已存在，不改。

## 4. navigate app HUD 布局（466 圆屏，参考 figOS 设计空间）

**极简 4 件**（`apps/navigate/navigate.c` 实际实现）：
- **中央大转向箭头**（cy≈150）：一个标准上指箭头按转角旋转绘制——`fig_gfx_line`（杆，圆头）+ `fig_gfx_fill_poly`（三角头）。转角 = 有 `angle` 用之，否则按 dir 查表（S=0 SR=45 R=90 SL=-45 L=-90 U=180，左负）。到达态 "A" 画目的地靶（`fig_circle` 环+心）。坐标走 `FIG_X/FIG_Y`、粗细×`f->k`（带 `figos-lint: allow` 注释）。
- **到转弯距离**（cy≈250/298）：大数字 `FIG_TYPE_DISPLAY_LARGE` + 单位 `FIG_TYPE_LABEL_LARGE`。<1000 显示 `xxx m`，≥1000 显示 `x.x km`。
- **下一路名**（cy≈344）：读 `fig_cruise_now()->road`，`FIG_TYPE_CN_BODY_MEDIUM`，按圆屏弦宽截断加省略号（无跑马灯）。
- **底部行程条**（cy≈396）：`FIG_TYPE_CN_BODY_SMALL`，“剩x.xkm · y分 · n灯”（`#NA`）。
- **占位**：`!fig_guidance_active()` 时画 `FIG_ICON_LOCATION` 灰图 + “等待导航”。
- **不做**（本阶段）：倒计时环、电子眼/限速角标、速度、路名跑马灯。

### 渲染纪律（引用已知坑，navigate.c 已遵守）
- 背景圆盘 + 箭头/占位（静止）进 `.draw`；每约一秒变动的三个文本值（距离/路名/行程）进 `.draw_moving` + `.moving_boxes`，各自小框，避免整屏重画。箭头 dir 变化触发 `.draw` 哈希变化→一次整屏重绘即可。
- **不要**在 `gfx_probing()` 时提前 `return`；矢量/文本绘制两趟参与同一哈希（无需手写 token，fig_gfx/fig_text 自带内容哈希）。

## 5. 进入/退出

- 手动：`apps/navigate` 注册后从启动器可开；`on_open` 走 `fig_nav_jump(&MAIN)`（无转场）。
- **自动（本阶段已实现）**：`fig_bt_gatt.c` 的 `parse_guidance_maneuver` 首次置 in_nav 时 `fig__app_request_open("navigate")`，到达("A"/in_nav=false) 时不再立即关闭，改为设备端显示「导航结束」提示并默认 10 s 倒计时后自动退出（见 §9）；新导航帧或用户主动退出会取消倒计时。顶键 `top_press` 手动 `fig_nav_back()` 离开（不通知手机）。

## 6. 构建/集成清单

- `fig_guidance.c` 同时登记 `components/figos/CMakeLists.txt` SRCS **与** `tools/host/Makefile` 的 `OS_SRCS`（否则 host 链接缺符号）；`figos.h` 已 `#include "fig_guidance.h"` 供 app 使用。
- 新 app `apps/navigate/`：`navigate.c/.h`、`figos.json`（id `navigate`、symbol `NAVIGATE_APP`、seed `0x2F6BD9`）、`CMakeLists.txt`（只 `navigate.c`，无自绘图标，用 `FIG_ICON_LOCATION`）、`allow.txt`、`scenarios/tour.scn`；`main/main.c` `fig_app_register(&NAVIGATE_APP)`、`main/CMakeLists.txt` REQUIRES 加 `navigate`。
- 更新 `docs/静态内存账本.md`：A 阶段导航零新增 PSRAM（纯 RAM 小快照，<128B .bss）。
- 内存影响：`fig_guidance` 结构 <128B，无堆分配；navigate app 无静态缓冲。

## 7. 交付顺序（每步可单独评审；助手只写码不编译/测试）

1. `fig_guidance.h/.c` + 构建登记（p2/p4）
2. `fig_bt_gatt.c` 命令解析（p3）
3. `apps/navigate` HUD 渲染（p5）+ app 注册/tour.scn（p6）
4. iOS 文本指令补发（p7）
5. 用户编译/联调，回报实测（帧率/内存/显示），据此进入 B 或调整

## 8. 变更记录

- 2026-12-23：方案由"完整移植地图"改为"原生指引 HUD 分阶段（A 起步）"。确认 iOS 为导航引擎。定承载=独立 app、路名/剩余=补 iOS 文本指令。删除移植路线遗留的 `fig_navmap.h`（未写 .c）。
- 2026-12-23：模块改名 `fig_nav`→`fig_guidance`（避免与 figOS 屏幕导航栈冲突）。A 阶段 HUD 收敛为**极简 4 件**（去掉倒计时环/电子眼/速度/跑马灯）；自动进出由 `fig__app_request_open/close("navigate")` 实现（不再列为待办）；iOS `#NA` 改在 `updateTexts` 与 `#CN` 同处补发。p2~p7 代码已全部落地，待用户编译/实机验收。
- 2026-12-24：`#NA` 扩展第 5 段 `totalM`（高德 `AMapNaviRoute.routeLength`），固件删除 `prog_done/prog_last_rm/prog_last_at` 本地累加与 HUD 只进不退钳制，进度直接由 `(total_m - remain_m) / total_m` 算出；旧 4 段 `#NA` 仍兼容但无进度。
- 2026-12-24：iOS `BleLink` 增加编译时间版本号 `appBuildTag`，蓝牙链路就绪后首包发 `#VER,<tag>`；固件解析并记入 `s_app_ver`，`ESP_LOGI` 与 `ble` 控制台可查。另：结束导航裸 `C` 帧、断链/解绑主动退出巡航与导航页；圆环取消逐帧插值以恢复 retained 小框重绘。
- 2026-12-24：语音新增「关闭导航」→ 固件只发 `T,NE` 请求手机结束导航，不自行退页面；iOS `NavigationCoordinator.stopNavigationByDevice()` 结束当前引擎并回发 `C`，固件收到 `C` 才真正清快照并关闭导航页。

## 9. 2026-12-29 到达后的结束提示与 10 秒倒计时退出（T-151）

需求：导航结束后增加提示，默认 10 s 后再退出导航界面；期间若有新导航或用户主动退出，则取消 10 s 倒计时。

- **到达状态**（`fig_guidance.c`）：新增 `s_arrived` / `s_arrived_at` / `s_arrive_wait`（默认 10 s，0.5..120 可调），
  对外暴露 `fig_guidance_arrived()` 与 `fig_guidance_arrive_left()`（剩余秒数向上取整，到点 0，非提示态 -1）。
  - `fig__guidance_set_maneuver("A", …)` 首次置真并记录时刻（重复 A 帧不重置倒计时）；任何非 A 转向帧（新导航）清除并继续导航；
    `fig__guidance_reset()` / `fig__guidance_init()` 一并清除；`guidance demo/arrows/lanetest` 启动时清除。
  - 到达提示期间 `fig_guidance_stale()` 返回 false：到达后手机不再推送转向帧，静默是预期状态，不显示 NO DATA。
- **BLE 侧**（`fig_bt_gatt.c`）：
  - `parse_guidance_maneuver` 收到 "A" 后不再 `fig__app_request_close("navigate")`，到达画面保留在屏幕上；
  - 手机在到达后约 4 s 会按原有逻辑补发清屏 `C`（iOS `NaviBridge.finish`），此时以 `fig_guidance_arrived()` 识别为
    到达收尾而非手动退出：**忽略该帧**，避免把 10 s 提示提前关掉；清屏/复位交由设备端倒计时结束或主动退出时完成。
  - 非到达状态下 `C` 行为不变（手动结束导航 → 复位快照并立即关闭导航页）；断链/UNPAIR 仍复位并退出。
- **界面与倒计时**（`navigate.c`，三套 HUD 样式共用）：
  - `nav_arrive_overlay()`：屏幕正中深色胶囊卡片，第一行 cn24「导航结束」、第二行「N 秒后退出」（每秒刷新），
    仅在 `fig_guidance_arrived()` 时绘制；`main_draw` 与 `main_draw_moving` 末尾各调一次，保证压在三套样式内容之上；
    N 每秒变化使静止层哈希变化，触发整帧重绘。
  - `main_step()`：`fig_guidance_arrived() && fig_guidance_arrive_left() <= 0` 时调用 `fig__app_request_close("navigate")`
    （下一帧由系统从栈顶退出）。
  - `on_frame()`：`fig_guidance_arrived() && !fig_nav_on_stack(&MAIN)` → `fig__guidance_reset()`：
    用户主动退出（顶键/返回手势/回表盘）即取消倒计时并清掉到达快照；倒计时到点自动关闭后也由这里收尾。
    正常导航中离开导航页仍不复位（手机仍是会话所有者，数据后台继续更新）。
  - 新导航：非 A 转向帧清除 `s_arrived`，提示立即消失、倒计时取消、页面继续显示新导航（`parse_guidance_maneuver` 无需重开）。
- **调试**：控制台 `guidance arrive [SECONDS]` 查询/设置提示停留秒数（默认 10 s，RAM 生效）；`guidance inject A 0` 触发到达；
  `guidance` 快照末尾新增 `arrived=… left=…`。模拟器可先 `guidance arrive 3` 缩短验证，再到点自动返回表盘。
- **静态**：提示文案汉字（导航结束/秒/后/退/出）与数字均在 cn24 字符集内；`bin/figos lint navigate` 0 errors / 0 warnings；
  全量 lint 维持既有 baseline（3 errors / 28 warnings）；`git diff --check` 干净。按铁律未编译、未烧录、未提交。
