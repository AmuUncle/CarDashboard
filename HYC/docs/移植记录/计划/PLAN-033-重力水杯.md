# PLAN-033 · HYC 新增「水杯」app（FluidBox IMU 力模型 + 混合液体渲染）

> 状态：**实施完成，待验收（混合版；用户总体满意，已授权提交）** · 2026-12-29 · 对应任务 T-139
> 效果图：`HYC/docs/mockups/cup_ui.html`（可交互：车身倾角滑块、水量滑块、颠一下、校准水平）
> 参考源：`temp/esp32-fluidbox-main/fluidbox/main/{imu.c,sim.c,config.h}`（仅移植力模型与物理思想，不搬独占屏幕的显示/任务代码）

## 1. 需求与定稿决策

用户希望利用硬件重力传感器做「像一杯水」的新 app：开车时车身倾斜、过弯、加减速，杯中水平面保持世界水平并晃动、起波纹。用户随后要求两版风格一起出，并在评估 FluidBox 后选定**混合版（3）**：连续液面打底 + 急晃溅出少量水滴，同时完整复用 FluidBox 的 IMU 力模型。

| 决策项 | 定稿 |
|---|---|
| app 名 / id | 「水杯」，`CUP_APP`，`apps/cup/`，`id "cup"` |
| 视觉风格 | A 透明玻璃清水 / B 黑金一杯茶**两版都做，短按杯体切换**（共用同一套物理） |
| 读数 | 显示车身倾角 ° 与液面晃动 °，开车兼作小侧倾仪 |
| 渲染路线 | 混合版：32 点连续液面多边形 + 最多 12 颗飞溅水滴 |
| IMU 路线 | FluidBox 双 handle 力模型（重力低通 + shake + 陀螺 ω/α + 三种旋转伪力） |

## 2. 两版视觉风格（严格对齐 `docs/mockups/cup_ui.html`）

| 项 | A · 透明玻璃清水 | B · 黑金一杯茶 |
|---|---|---|
| 定位 | 冷色通透、强调「物理仪器感」 | 与 24 点（PLAN-032）同家族的琥珀金质感 |
| 底色 | 深蓝黑径向 `#111b26 → #030508` | 暖黑径向 `#14110c → #000` |
| 液体 | 浅蓝 `#6cc4f5` / 深水 `#1a7fb8` / 高光 `#b8e8ff` | 琥珀 `#f5b942` / 深茶 `#b87214` / 高光 `#ffd98a` |
| RGB565 | 主 `0x6E1D`、深 `0x1BF6`、壁 `0x4B70`、光 `0xB73F` | 主 `0xEDA8`、深 `0xB382`、壁 `0x7AC3`、光 `0xFEB0` |
| 细节 | 上升气泡 + 冷色杯壁弧光 | 漂浮茶叶 + 金色内壁反光 + 金色细环 |
| 标题 | 「水 杯」/ `GRAVITY · LIQUID` | 「一 杯 茶」/ `GRAVITY · TEA` |

466×466 参考空间、中心 (233,233)、杯内半径 150、外半径 158；自定义色按 `figos-lint: allow` + `allow.txt` 豁免，中文一律 `FIG_TYPE_CN_*`。

## 3. 硬件接口与轴系

`components/figos/core/imu.c` 的每个订阅者有**各自独立的一阶低通**（`k = 1 − e^(−2πfc·dt)`，公式与 FluidBox `imu.c:142` 相同），开两个 handle 即可数学等价复刻 FluidBox 的力分离，且不改任何底层驱动：

| handle | 调用 | 用途 |
|---|---|---|
| `s_hG` | `fig_imu_start(&CUP_APP, 60, 1.2f)` | 稳态重力 `s_lp`（`GRAVITY_LP_HZ = 1.2`） |
| `s_hR` | `fig_imu_start(&CUP_APP, 60, 0.0f)` | 原始加速度 `a` + 原始陀螺 `g`（`cutoff=0` 直通） |

- `fig_imu_t`：`ax/ay/az`（g，含重力）、`gx/gy/gz`（°/s）、`t`（`fig_now()`）。板级 `board.c` 配置 QMI8658 ±4g / ±2048°/s @250Hz，`CTRL5=0x77` 芯片内低通；`fig__imu_frame` 每显示帧采一次（板 ~60Hz、sim ~30Hz）。
- **轴映射**：HYC 屏幕轴 x 朝 3 点、y 朝 12 点、z 出屏；FluidBox 模拟轴 x 右、y 下、z 入壳。故 `sim = (fig_x, −fig_y, −fig_z)`，陀螺同式（两轴取反保持右手系）。
- 已知差异：HYC 加速度量程 ±4g（FluidBox ±8g），第一版不改动全局 `board.c`，app 内对超限做软限幅；sim 的 `board_host.c:130` 陀螺恒为 0，故旋转伪力只能真机验收，`accel / tilt / shake` 可验重力与 shake 两支。

## 4. FluidBox IMU 力模型（app 内 `readForces()`）

逐条对应 `temp/esp32-fluidbox-main/fluidbox/main/imu.c:105-191` 与 `sim.c:666-708`：

1. 稳态重力：`lp = 低通handle 的 (ax, ay, az)`，方向 `g_dir = −lp / |lp|`（加速度计读的是重力反作用）；`|lp| < 0.5` 的自由落体退化到 `sim (0, 1, 0)`。
2. shake 伪力：`shake = a_raw − lp`，乘 `SHAKE_GAIN = 1.6`；重力乘 `GRAVITY_GAIN = 2.2` 与常数 `PX_PER_METER`，得到 `forces.gravity[3]`。
3. 旋转伪力：`omega = 陀螺 rad/s`，`alpha = (omega − omega_prev) / dt`；对任一相对杯心的位置 `r` 与速度 `v` 施加与 `sim.c` 同式的离心 `r|ω|² − ω(ω·r)`、欧拉 `−α×r`、科里奥利 `−2ω×v`（`ROTATION_GAIN = 1.0`）。

## 5. 混合渲染：连续液面 + 飞溅水滴（每帧全清重绘）

- **液面目标倾角（与 shake 解耦）**：仅由归一化低通重力平面分量 `(dx, dy)` 算 `θ_g = atan2f(−dx, max(|dx|,|dy|))`（连续 ±45° 限幅，竖直/倒挂时不灌满、不消失），再走 1.2 Hz 角度低通；平面分量 `<0.010`（~0.57°）归零保持静止。`s_F.g`（含 `−shake×SHAKE_GAIN`）仍驱动水滴，但**不再污染液面水平基准**，避免猛晃时 shake 与重力互相抵消把响应压平。
- **弹簧阻尼惯性 + shake 直驱力矩**：`θ'' = ω²(θ_g − θ) − 2ζωθ' + τ`（`ω = 12 rad/s`、`ζ = 0.18`，约 1.9 Hz 欠阻尼过冲并回摆 3~4 次）。`τ` = FluidBox 旋转伪力切向项 + **`(shake_x·tx + shake_y·ty) × 90`** 的惯性冲激，限幅 ±120 rad/s²；轻微晃动（shake <0.22g 且 |τ|<8 rad/s²）作噪声忽略，急甩立刻把液面甩起（3 Hz 1.2g 峰值约 38°）。固定步长 `1/120 s` 积分，与帧率解耦。
- **波纹与水量守恒**：液面 16 点采样 `y(u) = y₀ + (u·half)tanθ + A₁sin(π(u+1)+φ) + A₂sin(2π(u+1)−1.4φ)`，端点振幅为 0 保证落在杯圆上；`A₁` 上限 32px、`A₂` 上限 14px，由 shake 与力矩激励、`exp(−dt/τ)` 衰减（τ₁=0.70s、τ₂=0.45s，φ 速率 16 rad/s）。中心 `P = C + n·d`、`d = (1−2·level)·R_IN`、弦半长 `half = √(R_IN²−d²)`，上沿采样 + 下沿圆弧（20 点）闭合成**单个 36 顶点多边形**（走 `shapes.c` 栈路径，不 malloc），天然裁在杯内；±75° + 最大波纹下 0 点出杯圈。
- **飞溅水滴（混合版核心增量）**：`MAX_DROPS 12` 静态小数组；shake 幅值 > 0.30g（冷却 0.10s）时甩出 1~3 颗，初速度取液面切向 + `560·shake` 惯性冲量（上限 1400 px/s）。每颗水滴按**同一套 `forces`（重力 + shake + 旋转伪力）**做 2D 积分，寿命 ~0.7s，触壁衰减反弹、落回液面消失并回灌波纹 `A₂`。绘制为实心小圆 + 高光点，开销可忽略。
- **绘制层次（板级性能定稿）**：细环背景 → 不透明杯底盘（原多层半透明 glow 圆已移除）→ **单层不透明预混液色多边形**（玻璃 `0x23719D` / 茶 `0xA96E19`，等效原「深底@0.74/0.84 + 主色@0.16」）+ 上沿高光 polyline + 水面亮点 → 气泡/茶叶 → 水滴 → 杯壁外圈与刻度（随车身角转）→ 玻璃弧光 → 顶部标题 → 倾角读数 → 底部胶囊。等效不透明预混省掉杯内 ~70k px 与液面 ~40k px 的 alpha 读改写，也不再触发全屏半透明预算。

## 6. 交互与生命周期

- 短按杯内：切换 A 玻璃清水 / B 黑金一杯茶；
- 底部琥珀胶囊「校准水平」：记当前姿态为零点（装车不可能绝对水平，这步很关键）；
- 杯内纵向拖动：调水量 30%~75%；
- 车身倾角 ° / 液面晃动 ° 实时读数；右滑返回表盘（figOS 默认 `FIG_SWIPE_BACK`）。
- `on_open` / 屏 `enter`：`fig_imu_start` 双 handle；离开与 `on_lock`：`fig_imu_stop` 双 handle（息屏 OS 也会自动断电）。`on_frame` 调 `fig_screen_keep_on(&CUP_APP, fig_nav_has(&MAIN))`。
- `figos.json` 声明 `"needs": ["imu"]`，无 IMU 的板（CrowPanel）自动隐藏。

## 7. 文件清单

| 文件 | 内容 |
|---|---|
| **新增** `apps/cup/cup.c` / `cup.h` | 双 handle 力模型 + 固定步长物理 + 混合渲染 + 生命周期；`icon_image = &CUP_ICON` |
| **新增** `apps/cup/cup_icon.c` | 由 `res/icons/water.png`（黑底蓝浪白帆）生成的 5 档调色板图标，255 色 / 29.7 KB |
| **新增** `apps/cup/CMakeLists.txt` / `figos.json` / `allow.txt` | 组件注册（`SRCS cup.c cup_icon.c`、`REQUIRES figos`）、`id "cup"` / `name "水杯"` / `needs ["imu"]`、设计豁免 |
| **新增** `apps/cup/scenarios/tour.scn` | 平放 → 倾斜 → 急转 → `shake` → 校准 → 切风格，含逐态截图 |
| **已有** `docs/mockups/cup_ui.html` | 两版可交互效果图 |
| **改** `main/main.c` / `main/CMakeLists.txt` | `fig_app_register(&CUP_APP)` + `REQUIRES` 追加 `cup` |
| **文档** `计划总表.md` / `../../../TASKS.md` | 第 25 项、T-139 |

不动 `sdkconfig`、分区表、`components/figos`、广播/配对/NUS/ANCS、其它 13 个 app。

## 8. 验证计划

- 助手侧静态检查：`bin/figos lint cup` 0/0、UTF-8/括号/符号引用、`git diff --check`；几何镜像校验 60fps 逐帧液面多边形无自交、端点在杯圆上、0 出圆屏、水量面积守恒、水滴寿命与数量上界。
- 用户侧 sim：`accel 0 0 1`（平放）、`accel 0.35 0 0.94`（侧倾）、`accel 0.2 -0.3 0.93`（斜坡+侧倾）、`shake`（急晃溅水滴）、校准与切换风格；`idf.py build flash monitor` 实车倾斜/过弯调 `ω、ζ、SHAKE_GAIN` 与旋转伪力强度。
- 回退：删除 `apps/cup/`、还原 `main.c` 与 `main/CMakeLists.txt`、删除本文档与效果图、同步总表/TASKS。

## 9. 首轮验收修复（sim + 实机）

- **启动器图标**：初版自绘 `draw_icon()` 中杯身圆/金边/内圆三处误写 `FIG_Y(f, cx)`，液面三角用 `FIG_Y(f, cy)`；启动器曲面网格 `g.x ≠ g.y`，导致杯身与液面分离（三角「飘」到另一行）。随后用户指定最终图标为 `res/icons/water.png`：工具 `gen-res-icons.py` 增加 `--as <app>` 源 PNG→目标 app 映射，`_disc.txt` 设 `cup 0x052753`（黑底 PNG 需显式盘色，留一圈深蓝盘边；与 24 点同源），`uv run --with Pillow python tools/gen-res-icons.py --only water --as cup` 生成 `apps/cup/cup_icon.c`（`CUP_ICON`，255 色 / 29.7 KB）；`cup.c` 删除 `draw_icon()` 改用 `.icon_image = &CUP_ICON`，`CMakeLists.txt` 编入 `cup_icon.c`。
- **绘制超时第一轮（实机 154~165 ms/帧、sim Mac draw p50 2234 µs × 210 ≈ 469 ms，且连续 114 帧全屏半透明）**：根因是背景 3 层半径 266/230/194 的超全屏半透明 glow 圆（~506k px alpha 读改写）+ 杯内 alpha 圆（~70k px）+ 液面两层半透明多边形（~80k px）。移除 3 层 glow 与最外 211px 细弧，杯底盘改用不透明 `CUP_BG`/`TEA_BG`，液面合并为单层不透明预混色 `CUP_FILL`/`TEA_FILL`；总填充量从 ~681k px 降到 ~130k px，其中不透明 ~125k px，既消除全屏 alpha 又把实机绘制降到 55~60 ms/帧。背景径向光晕为性能取舍在固件中省略，效果图仍保留作视觉参考。
- **第二轮优化与静止静默（实机 55~60 ms → 目标 ≤2 次刷新；静止不再刷 slow-frame 日志）**：
  - `poly()` 是 4× 超采样扫描线，每行对全部边求交：液面从 56 顶点降到 **36 顶点**（16 表面点 + 20 下沿弧，最大弦高 0.82 px，走栈路径、0 出杯圈、水量误差 <1%），边求交减少 36%；删掉两条几乎不可见的整圆 hairline 弧（每条都要扫 466 行 `circ_row`），按钮高光层改不透明。
  - 静止刷日志的三个根因一并消除：① 平放时重力平面分量近零，`atan2` 把 ±0.02g 噪声放大成 ±45° 随机倾角 → 加 `GRAV_PLANAR_FLOOR = 2500`（~0.52°）平面阈值；② 先 `atan2` 再硬限幅 ±45° 在大倾角边界会在 +45°/−45° 间跳变 → 改**连续限幅** `atan2(-gx, max(|gx|,|gy|))`；③ shake / 陀螺噪声持续激励波纹使其永不归零 → 加 `SHAKE_FLOOR / SPIN_FLOOR / ALPHA_FLOOR` 门限、`TARGET_DEADZONE = 0.6°` 与读数 0.08° 死区，残余振荡与波纹全部归零后 figOS 的 unchanged-frame probe 跳过绘制与发送。物理镜像：平放 100% 静止、45° 满偏倾斜约 2.2 s 后持续静止、急转波纹与过冲不变。

- **灵敏度增强 + 静止锁定（实机「不够灵敏 / 剧烈晃动不汹涌」反馈）**：① 重力角只取低通方向，`shake` 从水平基准剥离，改以 `(shake_x·tx + shake_y·ty)×90`（限幅 ±120）直驱液面角加速度，弹簧 `ω 10→12`、`ζ 0.25→0.18`，波纹 `A₁ 14→32px`、`A₂ 6→14px`、衰减 `0.55/0.32→0.70/0.45s`、相位 `11→16 rad/s`，水滴触发 `0.35→0.30g` / 冲量 `420→560`；② 为避免加强激励后静止噪声重新唤醒，加入全静止锁存 `s_locked`：残余振幅/角速度/目标误差与激励均低于门限时归零并锁死液面，直到倾角变化 >2°（`UNLOCK_ANGLE=0.035`）或 shake/力矩超门限才解锁（陀螺零偏由 `ALPHA_FLOOR`/`TORQUE_FLOOR` 滤除，不单设 spin 门限）。镜像验收：平放/竖直 100% 静止，20°/40° 保持倾角约 1.6~2.1s 后 100% 静止；3~5 Hz、1.2~1.6g 猛晃液面峰值 26~38°、主浪 31.6px、3s 生成 44~62 颗水滴，停止晃动约 3.2s 后重新完全静默；几何校验最大波纹下 0 出杯圈。

- **编译修复**：`cup.c:229` 误将 `fmaxf` 写成 3 参数（C 标准仅 2 参），改为嵌套 `fmaxf(fmaxf(fabsf(dx), fabsf(dy)), 1e-6f)`；全文件无其它 3 参 max/min，`bin/figos lint cup` 0 errors/0 warnings。

> 按项目约定，助手**不编译、不烧录**；本轮经用户明确授权提交至 git（仅 commit，未推送），由用户本地 `bin\figos sim` / `idf.py` 继续验收。
