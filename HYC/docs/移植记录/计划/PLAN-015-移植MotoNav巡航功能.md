# PLAN-015 移植 MotoNav 巡航功能

状态：实施中（阶段 1-8 完成；阶段 9 代码与场景已落地，HOST golden/figos check 待用户环境；阶段 10 待固件实测）  
验收：否  
最后更新：2026-12-18  
前置依赖：PLAN-012（移除 WiFi/网络依赖）、PLAN-013（NimBLE/NUS 链路 + `#TIME` 已验收）、PLAN-014（天气 `#W/#WX` 已验收，天气正常显示）  
前置参考：
- `HYC/docs/移植记录/巡航功能移植调研-参考.md`（2026-12-17 调研，本文的起点）
- `MotoNav-1.75C-IDF/main/app/src/pages/NavigationPage.h`、`StatusWidgets.h`、`core/CruiseGlow.h`、`CommandReceiver.h`
- `HYC/components/figos/include/fig_nav.h`、`fig_gfx.h`、`fig_widgets.h`、`fig_console.h`、`fig_bt.h`、`fig_weather.h`
- `HYC/apps/weather/weather.c`（独立 app + BLE 数据驱动的最近范式）

> 用户已于 2026-12-18 逐项确认 §0 的 8 项决策，方案据此冻结。用户建议：在 HYC 中新增独立 app、功能全量移植、含两种布局 / 背景图方式 / 蓝牙协议 / 天气。§0 表格记录最终决策（含与初稿建议的差异：用户背景上传纳入本次）。未经实施指令不编译、不烧录、不提交。

---

## 0. 决策（用户已确认 2026-12-18）

| # | 决策点 | 最终决策 | 初稿建议是否一致 |
|---|---|---|---|
| 1 | 独立 app 进入方式 | **`#z,1` 自动进入巡航 app**，保留启动器图标手动打开 | 一致 |
| 2 | 用户背景上传（第 3 套，bulk type=5） | **纳入本次** | 不一致（初稿建议 v1 不做，用户改为纳入） |
| 3 | DSEG7 车速字 | **新增字体角色**（DSEG7Classic-Bold.ttf 入 `build-fonts.py`）+ 多次 `fig_text` 描边投影 | 一致 |
| 4 | 背景图绘制方式 | **新增 OS 级 `fig_image_draw()`**（RGB565→RGB888 blit，app 走公开 API） | 一致 |
| 5 | 超速红环 | **图片 alpha 叠加**，app `.step` 按巡航秒奇偶闪烁 | 一致 |
| 6 | 浮层范围 | **退出确认框 + NO DATA**；来电/ANCS 横幅/语音岛不做 | 一致 |
| 7 | 验收手段 | **真实 MotoNav APP 推送 + 只读 `cruise` 命令**；不加串口模拟命令 | 一致 |
| 8 | 14 款主页表盘 | **不在范围**，仅巡航态 | 一致 |
| 9 | 背景资源存储 | **内置两套 + 红环用 `EMBED_FILES` 编入固件；用户图放 `assets_0` 分区** | 新增（随决策 2 派生） |
| 10 | 源素材 | **沿用源工程素材转 raw 打包**（背景 `res/background3.jpeg`、`bg4-2.png`，红环 `res/red_edge_glow_466_20pct_w30.png`） | 一致 |

**说明**：
- 决策 1 需在 loop task 消费 `#z,1` 并新增系统级“按 id 打开 app”接口（复用 `devApp/devReq`，os.c:488-492），不在 BLE 回调内直接改导航栈。
- 决策 2 是本次相对初稿的**唯一范围扩张**：新增阶段 5（bulk 分片接收 + `assets_0` 分区 + 32B 头 CRC32 + PSRAM 缓冲 + `BG,2,3`/`BGERR` ACK），阶段总数由 10 增至 11。
- 决策 9 决定内置资源不占 `assets_0`，用户图独占该分区（4 MiB 空闲，单图 434 KB）。
- 决策 7 不加 `$SPEED` 类串口模拟，验收依赖未修改的 MotoNav APP 进入巡航推送。

决策已冻结，阶段 1 据此固定数据模型、UI 范围与资源方案。

---

## 1. 目标与验收标准

**目标**：HYC 在不改 iOS APP、不恢复 WiFi/lwIP/HTTP/JSON 网络栈的前提下，以独立 app 形式完整移植 MotoNav 巡航：接收现有 BLE 命令（`#z/#v/#k/#CN/#CW/#JL/#LAYOUT/#BG`），用背景图方式绘制两种布局，复用 PLAN-014 天气卡，实现超速红环、路名/预警跑马灯、退出确认与数据中断提示。

**验收**：
- `idf.py build` 通过（ESP-IDF v5.5.6-dirty）；PLAN-013 配对/校时、PLAN-014 天气显示无回归。
- 未修改的 MotoNav APP 进入巡航推送后，HYC 巡航 app 显示：背景图 + DSEG7 车速大字（含右下投影 + 8 邻域描边 + 亮色本体三层边缘阴影，白字/超速红在实拍背景上均可读）+ 限速牌 + 路名/预警胶囊 + 里程时长 + 天气卡；两种布局可通过 `#LAYOUT` 切换并正确 ACK。
- `#BG,0/1` 可切换两套背景图；`#z,1` 进入巡航、`#z,0`/板端退出按确认语义生效。
- 超速（`#v` 速度 > `#k` 限速）时数字变红 + 红环隔秒闪烁；路名/预警按 20px/s 跑马灯。
- 数据中断（超过 6s 无 RX）显示 `NO DATA`；天气卡随 `#W` 推送刷新，无数据时不显示。
- 非法帧/越界字段整帧丢弃；未实现命令静默丢弃；BLE 断连/重连用现有 epoch 机制丢弃 stale 帧，不误动作。
- 布局/背景选择持久化到 NVS，重启后恢复；新增只读 `cruise` 命令可查看状态。
- 不引入 `esp_wifi`/`esp_netif`/`lwip`/`httpc`/固件侧 JSON；巡航数据只来自 BLE。
- HOST 构建、`bin/figos check` 与场景测试在有 `make` 的环境通过；新增巡航场景 golden 按预期生成。
- `$MEM` 对比 PLAN-013/014 基线：背景图常驻 RAM/PSRAM 增量符合 §7 预估，无内存告警。

---

## 2. 关键事实（已核实）

### 2.1 与参考文档的差异（重要更新）

参考文档写于 2026-12-17，以下前提已变化，方案据此调整：

| 参考文档表述 | 当前事实 | 影响 |
|---|---|---|
| “HYC 当前 BLE 未启用，数据通道是硬前提” | PLAN-013 已引入 NimBLE/NUS 并实测配对/校时；PLAN-014 已实测 `#W` 天气正常显示 | 数据通道与天气卡**已就绪**，巡航无需再解决连接栈 |
| “HYC 天气 app 走 HTTPS/WiFi” | PLAN-014 已改为 BLE `#W/#WX` 推送，RAM only | 巡航天气卡可直接复用 `fig_weather_now()/icon()`，无网络依赖 |
| 表格列 `#spd80` 为命令 | `#spd80` 是 `cn_assets.h:6` 的 DSEG7 字库名，**不是协议命令** | 协议表删除该项；车速字作为字体资源处理（决策 3） |
| “天气约 10 分钟一更” | iOS 为认证后推送 + 30 分钟定时 + 失败 30s 重试 | 天气卡刷新按此节律，UI 不主动索要 |
| “样式”含 14 款表盘 | 巡航态样式固定，14 款是主页表盘选择器 | 不在范围（决策 8） |

### 2.2 巡航不是独立页面，但 HYC 可做独立 app

- MotoNav：`cruiseOn` 是 `page==0` 上的模式标志，`drawNavFrame()` 用 `if (cruiseOn) { drawCruiseDashboard(); return; }` 切入（`NavigationPage.h:369-370`）；`drawStatus()` 为空（`StatusWidgets.h:28-31`）。
- HYC：每个 app 常驻，用 `fig_app_t` + `fig_screen_t` push 屏幕（`figos.h:54-101`），已有 9 个 app 范式（`main/main.c:19-27`）。独立 app 可行；进入方式见决策 1。
- 系统级打开 app 的现有先例：`cmd_open()` 用 `devApp/devReq` 延迟打开（os.c:488-492），BLE 帧在主循环 pump（os.c:1044）消费，两者同在 loop task，可安全衔接。

### 2.3 协议全表（源工程实测，HYC 需实现的部分）

| 命令 | 格式 / 范围 | 写入状态 | ACK / 事件 |
|---|---|---|---|
| `#z,1` / `#z,0` | `substring(3).toInt()!=0`；1 调 `cruiseStart()`，0 仅清 `cruiseOn` | `cruiseOn`、`inNav`、清里程/路名 | 无 |
| `#v,<kmh>` | `constrain(-1,999)`；−1=无有效速度 | `speedKmh` / `speedAt` | 无 |
| `#k[,<limit>,<dist>]` | 有逗号且 `c1>0 && c2>c1` 才解析，否则隐藏 | `hasCam/camLimit/camDist` | 无 |
| `#CN,<utf8>` | 整串，`cruiseRoadTxt[196]`，超长截断 | 路名 + 复位滚动 | 无 |
| `#CW,<utf8>` | 整串，`cruiseWarnTxt[64]` | 预警 + 复位滚动 | 无 |
| `#JL,<m>,<s>` | `m≤1e8`、`s≤1e6` | 里程 / 时长 | 无 |
| `#LAYOUT,<0\|1>` / `#LAYOUT?` | 越界不改 | `cruiseLayout`，NVS `cruiselayout` | `LAYOUT,<n>` |
| `#BG,<0\|1\|2>` / `#BG?` | 越界不改；2 需用户图缓冲 | `cruiseBgStyle`，NVS `cruisebg` | `BG,<n>` / `BG,<n>,3` |
| `T,CS` / `T,CE` | 板→App 事件，非入站命令 | — | 板端退出时发 `T,CE`（若做板端退出） |

证据：`CommandReceiver.h:38-75,253-303,373-408,621-662`；`Notifications.h:48-67,102-106`。HYC 侧 ACK 走已公开的 `fig_bt_notify()`（`fig_bt.h:26`）。

### 2.4 两种布局的 UI 构成（照此绘制）

**layout 0（经典）**：车速 `(233,150)` 80px 描边大字（超速变红）；限速牌圆心 `(233,60)` r28 红圈白底黑字；底部胶囊 `x=148,y=390,170×34`（预警黄底优先，否则路名蓝底，超宽跑马灯）；里程卡左侧中心 `(80,233)` 100×60 蓝底白框两行 `x.xkm`/`xmin`；天气卡右侧 `(380,293)` 100×56 半透明。

**layout 1（默认，新布局）**：车速同位置；限速牌右上 `(413,153)`；里程底部胶囊中心 `(233,427)` 180×36；路名顶部胶囊 `x=138,y=46,190×38` 蓝底；预警“灵动岛”`x=113,y=42,240×46` 近黑底 + 红三角盖住路名；天气卡同。

证据：`NavigationPage.h:51-128,156-234`；`StatusWidgets.h:54-78`。

### 2.5 动态效果与资源

- **跑马灯**：新文本停留 1s，20px/s（2px/100ms），双份循环 `loopW=tw+16`，滚完停 600ms；`CRUISE_ROAD_MAX=196`（`NavigationPage.h:33-89`，`DeviceContext.h:207`）。
- **超速红环**：RGBA 纯红仅 alpha 变化（0~51），RLE 34105 段 ≈ 66.6 KB，逐像素混合约 1.4 ms；触发条件 `hasCam && camLimit>0 && speedKmh>camLimit` 且 `cruiseDurS%2==1`（`CruiseGlow.h:13-45`，`NavigationPage.h:338,352`）。
- **背景**：3 套 466×466 RGB565 各 434,312 B，静态；0/1 内置、2 用户图，失败回退 0（`cruise_bg_sets.cpp:24-31`）。
- **数据中断**：`STALE_MS=6000`，`millis()-lastRxMs>6000` → `NO DATA` 红字（`FirmwareConfig.h:15`，`MotoNav.ino:604-609`）；HYC 用 `fig_bt_last_rx()`（`fig_bt.h:30`）等效判定。
- **巡航态不显示**：导航箭头/地图/车道/红绿灯/电子眼距离/状态栏/kmh 单位（早返回 + 空 `drawStatus()`，见 §2.2 与参考文档 §7）。

### 2.6 HYC 承载能力（决策 4/3/5 的依据）

- 绘图原语齐全（`fig_gfx.h:46-68`）：fill_rect/circle/ellipse/rrect/arc/line/polyline/fill_poly + `fig_color_mix/dim`；`fig_rrect` 带 alpha（`fig_widgets.h:23`）。
- 帧缓冲 PSRAM RGB888 双缓冲，每帧约 651 KB（`core/gfx.c:45-49`）；app 只能通过 toolkit + `fig_xf_t` 绘制，模板禁 `gfx_rgb`（`template/__name__.c:34`）。
- **无图片能力**：全仓无 PNG/JPEG 解码、无通用 `fig_image_draw`；唯一位图是 app 图标（构建期 SVG→索引位图，`fig_app_icon.h`）。`gfx_snap_begin/end/blit` 是 OS 层“绘制内容当图层快照”机制（`core/gfx.h:99-104`），非静态位图绘制。
- **分区**：`assets_0`/`assets_1` 各 4 MiB 空置（`partitions.csv:18-21`，注释 “Nothing uses them yet”）；`part_open/label` 可读（`core/part.h:16-33`）。6 MiB OTA 槽各剩约 2 MiB。
- **字体**：`FIG_TYPE_NUMERAL_*` 与 `FIG_TYPE_CN_*` 齐全（`fig_text.h:41-66`）；无七段字体，`build-fonts.py` 为 PLAN-003 字体生成入口。
- **浮层**：`fig_notify`、`fig_alert_open`、`fig_confirm_show`、`fig_talkbar_t`、`fig_sheet` 齐备（§5 调研）。
- **持久化**：仅 `fig_settings_get/set`，值为字符串，整型用 `atoi/snprintf`（`fig_settings.h:15-17`，`clock.c:358-359`）。
- **状态模块范式**：`fig_weather.{h,c}` RAM-only + `version()` + `fig__xxx_init()` 在 os.c:958 启动；`fig_clock` 用 `version()` 让 UI 缓存重建（`datetime_ui.c:159,182`）。

---

## 3. 架构设计

### 3.1 模块划分

| 模块 | 文件 | 职责 |
|---|---|---|
| 巡航状态 | `components/figos/include/fig_cruise.h`、`sys/fig_cruise.c` | RAM-only 快照 + `version()` + 只读 `cruise` 命令 + 写接口；与 `fig_weather` 同构 |
| 图片能力 | `components/figos/include/fig_image.h`、`core/image.c` | `fig_image_draw(rgb565, x,y,w,h, alpha)`（内部 RGB565→RGB888 blit + alpha 混合），仅供 figos 内部/授权 app 调用 |
| 资源 | `components/figos/assets/images/cruise_bg0.bin`、`cruise_bg1.bin`、`cruise_glow.bin` + 生成脚本 | 构建期由源素材转 raw，`EMBED_FILES` 编入固件（决策 9） |
| 用户背景 | `components/figos/bt/fig_bt_gatt.c`（bulk type=5 接收）、`core/part.h` 用 `assets_0`、用户图缓冲 | 分片接收 + 32B 头 CRC32 + PSRAM 缓冲 + `BG,2,3`/`BGERR`（决策 2） |
| 字体 | `tools/fonts/build-fonts.py` + 生成的 `spd80` 角色 | DSEG7 车速字（决策 3） |
| BLE 解析 | `components/figos/bt/fig_bt_gatt.c` | 在 `fig_bt_handle_message()` 增加巡航命令分支，整帧校验，写状态，发 ACK/T,CE |
| 巡航 app | `apps/cruise/cruise.c/.h`、`cruise_icon.c`、`CMakeLists.txt`、`figos.json` | 独立 app + 双布局主屏 + 天气卡 + 跑马灯 + 红环 + 退出确认 + 数据中断 |
| 接线 | `main/main.c`、`main/CMakeLists.txt`、根 `CMakeLists.txt`、HOST `Makefile` | 注册 app、纳入构建 |

### 3.2 巡航状态模块（RAM only，重启清空）

```c
#define FIG_CRUISE_ROAD_MAX 196
#define FIG_CRUISE_WARN_MAX 64

typedef struct {
    int16_t speed;                 // -1: 无有效速度
    bool has_cam;
    int16_t cam_limit, cam_dist;
    char road[FIG_CRUISE_ROAD_MAX];
    char warn[FIG_CRUISE_WARN_MAX];
    uint32_t dist_m, dur_s;
    uint8_t layout;                // 0/1, 默认 1
    uint8_t bg;                    // 0/1/2, 默认 0（2 = 用户上传图，决策 2）
    bool on;                       // cruiseOn
    double rx_at;                  // fig_now() 最近一次巡航数据时刻，用于 NO DATA
} fig_cruise_now_t;

bool fig_cruise_ready(void);
const fig_cruise_now_t *fig_cruise_now(void);
uint32_t fig_cruise_version(void);
// OS-internal writers
void fig__cruise_init(void);
void fig__cruise_apply(const ...);   // 由 BLE 解析调用，version++
```

- 与 `fig_weather` 同构：只存最近一次有效快照，重启清空；`#W` 天气仍由 `fig_weather` 独立持有，巡航卡只读它。
- 所有字段范围校验在 BLE 解析层完成，状态模块只做赋值与 `version++`。
- 时间用 `fig_now()`（figos.h:157，自启动秒数）；数据中断用 `fig_bt_last_rx()` 或 `rx_at` 判定 6s。

### 3.3 BLE 命令解析与数据链

- 入口 `fig_bt_handle_message()`（fig_bt_gatt.c:305）守卫 `connected && authenticated`；在 `#TIME` 兜底前增加巡航分支，风格沿用 `#W`：精确前缀 `strncmp` + 独立 `parse_xxx()` 整帧校验 + 成功才写状态 + `return`。
- `#z,1` 成功后除置 `on=true` 外，设置“请求打开巡航 app”标志，由 loop task 消费（决策 1），不在 BLE 回调内直接操作导航栈。
- `#LAYOUT/#BG` 写 NVS（`fig_settings_set`）并构造 ACK，经 `fig_bt_notify()` 发送；`#BG?/#LAYOUT?` 回查询响应。
- 板端退出确认后发 `T,CE`（决策 6）。
- 非法帧整帧丢弃、静默返回；`P` 心跳、`#UNPAIR`、天气、`#TIME` 分支保持不变（PLAN-013/014 无回归）。
- HOST 构建不消费 BLE（os.c:1043-1046），状态模块可照天气模式在 HOST 下可构建。

### 3.4 背景图方式（决策 4 的核心）

1. **新增 `fig_image_draw()`**：在 figos 组件内实现，把 RGB565 像素数组 blit 到 RGB888 帧缓冲（`r=(p>>11)&31` 等展开为 8bit，按 `a` 混合），带裁剪。app 通过公开头调用，不接触 `gfx_rgb`（保持模板禁令）；实现与 `gfx_snap_blit` 同层，复用 gfx 私有 API。
2. **资源打包**：构建期用 Python 脚本把 `background3.jpeg`/`bg4-2.png` 转 466×466 RGB565 raw（各 434,312 B）、红环 PNG 转 alpha raw（≈66.6 KB）；通过 `figos/CMakeLists.txt` 的 `EMBED_FILES` 编入固件（复用字体嵌入机制）。
3. **绘制顺序**：每帧 `fig_image_draw(bg)` → 超速且奇数秒 `fig_image_draw(glow, alpha)` → 两布局元素 → 天气卡 → 退出确认框。注意 figOS 每帧全清重绘与“只发变化区”的平衡：背景静态时帧 hash 不变可整帧跳过，动态层用 `.step`/`.draw_moving`。
4. **用户背景上传**（决策 2，纳入本次）：`assets_0` 分区 + bulk type=5 分片接收（15B 头：type/id/parts/seq/total/off）+ 32B 头（magic `HYCB`/valid/尺寸/IMG_BYTES/CRC32）+ PSRAM 缓冲；收齐 `commit()` 成功后置 `cruiseBgStyle=2` 并回 `BG,2,3`，失败回 `BGERR,<reason>` 且回退内置背景。详见阶段 5。

### 3.5 DSEG7 车速字（决策 3）

- 按 PLAN-003/011 机制在 `build-fonts.py` 新增字体角色，源 `DSEG7Classic-Bold.ttf`（23 KB、10 字形、等宽 adv=65），生成 `FIG_TYPE_SPD80`。等宽保证数字跳动不左右晃（`CnText.h:264-270`）。
- **边缘阴影处理是必需项，不是可选项**（用户 2026-12-18 特别指出）：源工程 T-047 用 `cnNumberOutlined()`（`CnText.h:272-289`）解决“杂乱实拍背景吞掉纯色数字”，绘制三层从底到顶：
  1. **右下投影**：在 `(cx+2, y+2)` 用近黑微蓝 `RGB565(6,12,16)` 画一遍，与描边连成右下方厚边；
  2. **8 邻域描边**：`dx,dy ∈ {-1,0,1}` 除去 `(0,0)` 共 8 次，同色描边，仅在本体外露 1px；
  3. **亮色本体最后画**（正常白 / 超速红），盖住描边内部，本体色不变。
  - 共 10 次 `fig_text`（1 投影 + 8 描边 + 1 本体）；描边宽固定 1px、投影偏移固定 2px，**不随 scale 缩放**——HYC 用 `fig_text` 时以参考坐标偏移实现，不能靠 `fig_text_scaled` 放大字号带出描边。
  - 触发点：巡航 `drawCruiseSpeedNumber()` 恒用 `cnNumberOutlined`，非巡航 `drawSpeedBlock()` 用普通 `cnNumber`（`StatusWidgets.h:40` vs `:60`）；本移植只做巡航态，故该描边必须实现。
- 备选若不加字体：用 `FIG_TYPE_NUMERAL_LARGE` 等宽数字，或 `fig_gfx_fill_poly` 画七段；边缘阴影三层仍照做。

### 3.6 巡航 app 与屏幕

- `apps/cruise/cruise.c`：一个 `MAIN` screen（`.step` 推进跑马灯/闪烁/NO DATA，`.draw` 分流 layout0/1），一个 `EXIT` 确认弹层（`fig_alert_open` 自绘内容，仿 `FIG_SCREEN_LINK_PAIR`）。
- `on_open` 沿用 weather 范式（`fig_nav_has → fig_nav_jump → fig_nav_push`）；决策 1 选自动进入时，由系统级 open 接口触发同一 `on_open`。
- app 有 `.tile` 显示车速/状态（可选）；`.on_frame` 处理数据中断轮询。
- 导航语义：不碰配对/绑定/`#TIME`/心跳；`#z,0` 与板端退出的差异按 §2.3 实现。

### 3.7 天气卡复用

- 直接读 `fig_weather_ready()/now()/icon()`（`fig_weather.h:36-44`），布局 0/1 各画一次 `(380,293)` 100×56 半透明卡（`fig_rrect` alpha 140/255≈0.55）+ `fig_icon` + 温度（拉丁 NUMERAL 字体含 `°`）。
- 无 `#W` 数据时不画卡；`#WX` 扩展不进巡航卡（与 PLAN-014 一致）。

---

## 4. 分阶段实施

| 阶段 | 内容 | 主要文件 | 阶段验收 |
|---|---|---|---|
| 0 | 用户审核本计划并确认 §0 决策 | 本文 | 完成（8 项决策已确认） |
| 1 | 冻结范围/协议/数据模型/资源方案：`fig_cruise.h` 结构体、命令表、两布局元素、资源清单 | 本文、`fig_cruise.h` 草案 | 与源工程逐项对齐；决策已冻结 |
| 2 | 巡航状态模块 + `cruise` 命令：RAM-only 快照、`version()`、写接口、只读命令；接线 os.c/CMakeLists/Makefile | `fig_cruise.{h,c}`、`os.c`、`figos.h`、构建文件 | HOST/固件可构建；`cruise` 命令可查状态 |
| 3 | BLE 协议解析：`#z/#v/#k/#CN/#CW/#JL/#LAYOUT/#BG` + 查询 + ACK + `T,CS/T,CE`；整帧校验；系统级进巡航接口 | `fig_bt_gatt.c`、`fig_bt.h`、`os.c` | 手机发帧能更新状态；非法帧无副作用；配对/校时/天气无回归 |
| 4 | 图片能力 + 内置资源：`fig_image_draw()`、背景/红环转 raw 脚本、`EMBED_FILES` | `fig_image.h`、`core/image.c`、`assets/images/`、`build-fonts.py` 旁脚本、`figos/CMakeLists.txt` | 静态页能显示一张背景图；红环 alpha 正确 |
| 5 | **用户背景上传**（决策 2）：bulk type=5 分片接收、`assets_0` 分区、32B 头 CRC32、PSRAM 缓冲、`BG,2,3`/`BGERR`、失败回退内置背景 | `fig_bt_gatt.c`、新增用户背景模块、`core/part.h` | 手机上传 466×466 RGB565 图生效；CRC 错误回退不崩；重连 stale 不误收 |
| 6 | DSEG7 字体与描边大字：`spd80` 角色生成、`cnNumberOutlined` 三层边缘阴影（右下投影 + 8 邻域描边 + 亮色本体）等效实现 | `tools/fonts/build-fonts.py`、生成的字体、`cruise.c` | 车速大字视觉等效、白字/红字在实拍背景上可读、超速变红 |
| 7 | 巡航 app 双布局主屏：`layout0/1` 全部元素、限速牌、里程、路名胶囊、天气卡、用户背景选择 | `apps/cruise/cruise.c` | 两布局元素齐全、切换正确；三套背景可选；无数据占位正常 |
| 8 | 动态效果：跑马灯（1s 停留/20px/s）、超速红环隔秒闪烁、`NO DATA` 6s 中断 | `cruise.c`（`.step`/`.draw_moving`） | 动画流畅、触发/复位正确 |
| 9 | 退出确认框 + 持久化 + 文档：BOOT 短按确认、10s 超时、遮罩取消、`T,CE`；NVS `cruiselayout/cruisebg`；`cruise` 场景/golden | `cruise.c`、`fig_cruise.c`、场景测试、文档 | 退出闭环、重启恢复；`figos check` 通过 |
| 10 | 整体验收：用户本地 build + flash + 手机推送实测 + `$MEM` + 逐屏回归 | — | 满足第 1 节全部验收项 |

---

## 5. 保留清单 / 明确不做

- 不改 MotoNav iOS APP；不改 NUS UUID、配对、Passkey、绑定、心跳 `P`、`#TIME`/`#W`/`#WX` 语义（PLAN-013/014 回归红线）。
- 不恢复 WiFi、lwIP、HTTP、mbedTLS JSON、SNTP、Link；巡航数据只来自 BLE。
- 不做固件主动联网取天气；天气卡只读 PLAN-014 的 `fig_weather`。
- 不做 14 款主页表盘（决策 8）；不做地图/导航态（电子眼距离/车道/红绿灯/大箭头/ETA/GPS）——巡航早返回不读这些。
- 不做 ANCS 通知/来电整屏（源工程已不可用）、语音灵动岛（语音链路未移植）、系统菜单（figOS 已有）。
- 不改 `@OK/@ERR` 格式与现有 console 命令名；新增 `cruise` 是增量；不加串口模拟命令（决策 7）。
- 用户背景上传**纳入本次**（决策 2）：支持 bulk type=5 第 3 套背景，写入 `assets_0` 分区。

---

## 6. 风险与开放项

1. **图片能力是 OS 级新增**：触及 figos core，需保证 HOST 构建与模板禁令不被破坏；建议先在阶段 4 做最小验证再铺开 UI。
2. **资源体积与 OTA 槽**：两套背景 868 KB + 红环 66 KB + DSEG7 字体 23 KB ≈ 957 KB，`EMBED_FILES` 占用固件/OTA 槽（6 MB 槽剩约 2 MB），需实测链接后大小。按决策 9 内置资源编入固件，用户图独占 `assets_0`；若 OTA 槽紧张，再与用户确认是否把内置资源也移到分区。
3. **每帧全清 vs 只发变化区**：背景大图每帧重绘可能抵消 figOS 的帧跳过优化；需按 `gfx_probe`/`retained` 机制设计，静态背景不重复发。
4. **DSEG7 字体生成链**：`build-fonts.py` 当前以 Google Sans Flex 为主，新增字体源需保证离线可生成、产物字节稳定；失败则退到 `fill_poly` 方案。
5. **自动进巡航的导航安全**：在 loop task 消费 `#z,1`，避免 BLE 回调内直接改导航栈；复用 `devApp/devReq` 先例，防止与转场/弹层冲突。
6. **与 iOS 自动巡航的耦合**：MotoNav 有“连接自动巡航”（PLAN-051，纯 iOS 侧），HYC 不需改；但 `#z,1` 的到达时机由 APP 控制，验收需 APP 配合。
7. **HOST golden**：新增巡航场景与背景图，golden 必然变化，需用户环境 `make update-goldens` 后 `make test`。
8. **内存**：背景 raw 常驻 + 帧缓冲已是 PSRAM 大头；`$MEM` 需对比 PLAN-014 基线，避免新开大 RAM 常驻区。

---

## 7. 资源 / 分区影响预估

- **Flash**：两套背景 868 KB + 红环 66 KB + DSEG7 字体约 23 KB + 巡航代码，约 1 MB 增量；`EMBED_FILES` 计入固件，需核对 OTA 槽余量（约 2 MB）。
- **RAM/PSRAM**：状态模块 < 2 KB；背景/红环 raw 走 `EMBED_FILES` flash 映射不占 RAM；用户图（决策 2）需 434 KB PSRAM 缓冲 + `assets_0` 分区 4 MiB 中的一份；帧缓冲不变（已有双缓冲）。
- **NVS**：新增 `cruiselayout`、`cruisebg`（字符串键，值 "0"/"1"/"2"），量极小。
- **依赖**：复用 PLAN-013 NimBLE/NUS、PLAN-014 `fig_weather`；不新增第三方组件；图片绘制为 figos 组件内自研。

---

## 8. 记录

- 2026-12-18：用户完成 PLAN-014 验收（天气正常显示）后提出下一任务：移植巡航功能，参考 `巡航功能移植调研-参考.md`；建议 HYC 增加独立 app、功能全量移植、含两种布局 / 背景图方式 / 蓝牙协议 / 天气，要求先出详细方案待审查。
- 2026-12-18：四路只读调研（MotoNav 协议/状态机、MotoNav UI/资源、HYC figOS 承载/图片缺口、HYC BLE/天气可复用点）完成，结论并入本文 §2。
- 2026-12-18：识别参考文档三处过时前提（BLE 已引入、天气已改 BLE、#spd80 非命令），据当前事实修正。
- 2026-12-18：草案提交用户审核，§0 十项决策待确认。
- 2026-12-18：用户逐项确认 8 项决策（两批各 4 项）。7 项按建议，唯一变更：用户背景上传（bulk type=5）由“v1 不做”改为**纳入本次**，阶段总数由 10 增至 11；派生决策 9（内置资源 `EMBED_FILES`、用户图 `assets_0`）。
- 2026-12-18：用户指出 DSEG7 车速大字还有边缘阴影处理；读源码核实为 T-047 `cnNumberOutlined()`（`CnText.h:272-289`）三层结构（右下投影 + 8 邻域描边 + 亮色本体，描边 1px/投影 2px 不随 scale 缩放），已补入 §3.5 与验收项。方案据此冻结，等待用户下达实施指令。未编译、未烧录、未提交。
- 2026-12-18：用户下达“开始实施”。阶段 1-5 完成：`fig_cruise` RAM 快照/只读 `cruise` 命令、`fig_image` RGB565 绘制、三套 raw 资源、bulk type=5 用户背景上传（`assets_0` + 32B 头 + CRC32 + PSRAM）与 BLE 命令解析/`#z,1` 延迟打开 app 接线均落地。
- 2026-12-18：阶段 6-8 完成：DSEG7Classic-Bold 作为静态字体角色 `TF_SPD80`/`FIG_TYPE_SPD80` 接入 `build-fonts.py` 并同步生成产物；车速字按 `cnNumberOutlined()` 用 10 次 `fig_text_draw_n` 画右下投影 + 8 邻域描边 + 亮色本体，偏移是固定面板像素；新增 `apps/cruise`（双布局、限速牌、路名/预警胶囊、里程卡、天气卡、三套背景、20px/s 跑马灯、红环隔秒闪烁、6s `NO DATA`、顶键退出确认与 `T,CE`、磁贴）；图片接口改为接收 `fig_xf_t`，240 面板与转场坐标正确。
- 2026-12-18：阶段 9 代码完成：NVS `cruiselayout/cruisebg` 已由状态模块读写；退出确认含 10s 超时与取消；新增 `apps/cruise/scenarios/tour.scn` 覆盖 HOST 可达的 NO DATA/对话框/磁贴。需用户在有 `make` 的环境重生成 golden 并跑 `figos check`。
- 2026-12-18：静态校验通过：`git diff --check`、`python -m py_compile`（字体/资源脚本）、字体清单一致性检查、JSON 解析。`fig_userbg` 已改为每 `seq` 位图去重（512B PSRAM），`#k` 两次 `strtol` 均重置并检查 `errno`；HOST 的 `fig_bt_notify` 空实现放在 `fig_cruise.c`。未编译、未烧录、未提交；等待用户本地 `idf.py build/flash` 与真实 MotoNav APP 验收。
- 2026-12-18：用户本地首次 `idf.py -p COM3 flash monitor` 在 `fig_userbg.c` 报 `esp_rom_crc32_le` 隐式声明；已补 `#include "esp_rom_crc.h"`（固件与 HOST 同名的 stub 头已存在），需重新 build 确认。未替用户编译、烧录或提交。
- 2026-12-18：用户本地再次 build 在 `fig_bt_gatt.c` 报 `fig__app_request_open` 隐式声明；该声明在 `figos.h:177`，BLE 文件原先只包含了状态模块头，已补 `#include "figos.h"`，需重新 build 确认。
- 2026-12-18：build 通过后用户实测：`cruise` 命令显示 `on=1`（`#z,1` 已解析）但界面未跳转。已在 `#z` 解析、`fig__app_request_open()`、`dev_requests()`、`CRUISE_APP.on_open()`、`MAIN.enter()` 五处加 `@DBG` 日志，待用户重新 build/flash 后对照 `open cruise` 手动打开的结果定位断点。
- 2026-12-18：为方便调试新增 `FIG_FEATURE_NEVER_SLEEP`（`fig_features.h` 默认 1，Kconfig `FIG_NEVER_SLEEP` 默认 y），`fig_screen_off_after()` 在该宏开启时直接返回 0，自动息屏与调暗都关闭；手动 `lock` 仍可用。
- 2026-12-18：用户实测 `cruise` 显示 `rx` 持续增长、`ver` 不变、`stale=1`，说明手机只推送过初始一批帧。新增 `FIG_FEATURE_DEBUG_BT_RX`（默认 1）打印 BLE 原始 RX、`cruise frame` 全文与 stale-epoch 丢弃；`cruise` 命令新增 `blerx`（距最后一次 BLE 任意收包的秒数），用于区分“手机没发”和“帧被解析丢弃”。
- 2026-12-18：按用户要求，`#z,0` 结束巡航时除清 `cruiseOn` 外，还通过新增的 `fig__app_request_close()` 延迟请求主循环退出巡航界面；仅在巡航 app 位于前台时 `fig_nav_back()`，手机侧结束不回 `T,CE`。
