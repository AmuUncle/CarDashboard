# PLAN-039：MagicFish 小鱼移植到 figOS 圆屏（独立 app）

日期：2026-12-30　状态：代码完成，待用户本地编译 / 真机验收

## 1. 背景与目标
用户提供了 `F:\develop\workbench\esp32\S3\MagicFish`（2025-02-02 的 Qt5/QML 桌面玩具：640×480 矩形窗口，橙红小鱼自动漫游，点击出现青色水波纹并沿三次贝塞尔游向触点），希望在 HYC 圆屏上新增一个独立 app，并特别强调：**圆屏的圆形边界与原项目的矩形边界不同**。

目标：只移植视觉与运动逻辑，不引入 Qt；鱼、路径、鱼鳍与尾巴始终留在圆形玻璃内，不被裁切。

## 2. 圆形玻璃边界（关键约束）
`components/figos/core/shapes.c` 的 `shape_round_inset()` 以 `R = FIG_W / 2` 定义圆形玻璃，即 **466 参考空间中的内切圆：圆心 (233, 233)，半径 233**；OS 只发送每行落在圆内的弦（`gfx.c`），所有图元在参考空间通过 `FIG_X/FIG_Y` 与 `f->k` 自动缩放到 466 / 240 两块板。

原 MagicFish 的游动范围是 640×480 矩形，四角也能到达；直接照搬会让鱼头、尾鳍在圆屏四角被切掉。本实现改为：
- 以**鱼的几何中心 `st.pos`** 作为游动主体（原版以鱼头/窗口中心推算）。
- 鱼头半径 `FR=11`，头中心距鱼中心 `HEAD_OFF=33.5`，头前端最远伸展 44.5 px（整体缩小一倍，见 §6）；鱼鳍与尾巴按实际局部坐标验算均 ≤ 37 / 31 px。取保守预算 `MF_HALF_SPAN = 56`，活动半径：
  `MF_SWIM_R = GLASS_R - PAD - HALF_SPAN = 233 - 10 - 56 = 167 px`。
- 每次开始游动时，`goal`、`p1`、`p2` 以及每帧贝塞尔采样点都经 `mf_clamp(..., MF_SWIM_R)` 钳制到该圆内。由于圆盘是凸集、三次贝塞尔位于控制点凸包内，整条轨迹都在活动圆内；鱼身任意部位距圆心最远 `167 + 44.5 = 211.5`，距离玻璃边缘仍有 21.5 px 余量。
- 水波纹圆心允许靠近边缘（`GLASS_R - 4`）：圆外弧段由 OS 的圆形弦发送天然裁掉，视觉上自然淡出，无需额外裁剪。
- 不画额外圆形边框（用户 2026-12-30 反馈去掉），也不铺满背景，与参考项目一致；圆形边界由 OS 的圆形弦发送天然裁切，以节省 AMOLED 功耗。

## 3. 运动与绘制映射
| MagicFish (Qt) | magicfish.c (figOS) |
|---|---|
| `QVariantAnimation` 180s 循环 | `st.t` 由 `mf_step(dt)` 累加，驱动摆尾/体节/鱼鳍相位 |
| `MagicPool::updateMove()` 20ms 步进 | `mf_step(dt)` 推进 `st.u`，缓动 `1-(1-u)²` |
| `QPainterPath::quadTo` / `cubicTo` | `mf_quad_pts()` + `mf_outline()` / `mf_fin()` 采样 8 段后 `mf_poly()` |
| `drawEllipse` / `drawPath` | `fig_gfx_fill_circle` / `fill_ellipse` / `fill_poly` |
| 同心圆水波纹（青色 #14CBE8，alpha 150→0） | `fig_gfx_arc` 最多 3 组、每组 4 圈，1 s 淡出 |
| `MouseArea::onClicked` | `fig_screen_t.tap(x, y)` → `mf_swim_to(..., true)` |
| 空闲巡游 / 偶发冲刺（见 §7） | `mf_cruise()` 连续慢巡 + `mf_dash()` 每 7~13 s 突发冲刺，确定性 LCG |
| 半透明鱼鳍（alpha 120） | `fig_gfx_*` 的 `a` 参数，`0.47f` |

附加细节：角度约定见 §6——`MagicFish::calcPoint()` 用 `delta_y = -sin(angle)*L`（+angle 视觉逆时针），而 figOS 屏幕系 +angle 顺时针，故所有相对角经 `mf_rot(v, deg)` 取负映射，身体轮廓控制点（±130° 后方外扩）、胸鳍（根部 ±110°、鳍尖 ∓(180+fin)、控制点 ∓(115+fin)）、尾鳍两瓣与绘制顺序均与 Qt 版一致；按原版不额外画鱼眼。

## 4. 文件清单
- 新建 `HYC/apps/magicfish/`：`magicfish.h`、`magicfish.c`（约 340 行）、`CMakeLists.txt`、`figos.json`（id `magicfish`、name「小鱼」、symbol `MAGICFISH_APP`、seed `0xF45C47`）、`allow.txt`（`neutral-tint` 例外，精选橙红/青色自定义配色）、`scenarios/tour.scn`。
- 修改 `HYC/main/main.c`：注册 `MAGICFISH_APP`；并在 `HYC/main/CMakeLists.txt` 的 `REQUIRES` 末尾补 `magicfish`（否则 `main.c` 包含 `magicfish.h` 会报 No such file or directory）。
- 图标：采用 `res/icons/magicfish.png`（2026-12-30 加入的全出血圆盘图标），由 `tools/gen-res-icons.py --only magicfish` 生成 `apps/magicfish/magicfish_icon.c`（`MAGICFISH_ICON`，256 色板、5 档尺寸、29.6 KB rodata），`MAGICFISH_APP.icon_image` 指向它。
- 交互：`.time = false` 隐藏顶部时间；不接管 `.drag`，保留左滑返回与顶键回表盘；无底部 EdgeButton。

## 5. 静态验证与本地验收
- `bin/figos lint magicfish`：0 errors / 0 warnings；全量 lint 维持 3E/28W 基线；`git diff --check` 干净。
- 几何验算：最远鱼体伸展 44.5 px，活动半径 167 px，距玻璃边缘最小余量 21.5 px；鱼总长 72.8 px（初版 145.7 px）。
- 本地验收：`bin\figos sim`（或 `bin\figos sim magicfish` / `figos check magicfish`）打开「小鱼」，观察自动漫游与点击波纹；重点检查鱼贴近圆屏上下左右及斜角时头、鳍、尾都不被裁切；`guidance` 等其它 app 不受影响。按铁律未编译固件、未烧录、未提交。

## 6. 2026-12-30 真机形态修正与整体缩小一倍（用户反馈，T-166）

用户真机反馈：鱼的形态与原 Qt 项目不一致，「感觉有的部件反了」，并要求鱼整体缩小一倍。逐段对照 `MagicFish/magicfish.cpp` 后定位并修正了 5 处几何问题：

1. **角度正向相反**：Qt `calcPoint()` 为 `dx=cos(a)·L, dy=-sin(a)·L`，+angle 视觉逆时针；figOS 屏幕 y 向下，+angle 顺时针。新增 `mf_rot(v, deg)`，把原版每个相对角 `alpha` 统一映射成 `-alpha`。
2. **身体轮廓顶点顺序自交**：旧 `mf_quad_fill()` 末尾两点写成 `p3,p4`（即 pos4→pos3 倒序），与 Qt 的 `pos2→pos3→pos4` 相反，多边形交叉后在鱼身上露出两个黑色三角缺口；改为 `mf_outline()` 双边各采样 8 段的完整闭合路径 `pos1→quad(cl)→pos2→pos3→quad(cr)→pos4`。
3. **身体控制点方向错**：旧版取头部纯法向 ±90° 外扩 39.4 px（大于头半径 22），Qt 版是沿 ±130° 位于头后方外扩；改为 `mf_rot(d, ±130°)`。
4. **胸鳍朝鱼身内穿**：旧版鳍尖/控制点角度符号反了；按 Qt 版上侧根部 `-110°`、鳍尖 `-(180+fin)`、控制点 `-(115+fin)`，下侧镜像，两片鳍均向外后方展开。
5. **尾鳍基点错位**：旧版 `mf_tail()` 误把第一体节起点 `p` 当基点，长度也按第二体节长；改为从第二体节起点 `end` 出发，按原版 `w` 与 `w - FR/1.5`、`len` 与 `len - FR/3` 画两个交叠三角形形成燕尾。
6. **绘制顺序与鱼眼**：还原 Qt 的「头圆 0.784 → 身体 0.882 → 体节/尾 0.784 → 胸鳍 0.47」顺序；去掉上一版额外加的鱼眼，与原版形态一致。

尺寸整体 ×0.5：新增 `MF_SCALE = 0.5`，`MF_FR` 22→11、`MF_HEAD_OFF` 67→33.5、`MF_HALF_SPAN` 112→56，所有派生尺寸（体高、体节、鳍长、尾长）同步减半；鱼总长 145.7→72.8 px，活动半径 `MF_SWIM_R` 111→167 px，最远伸展 44.5 px、距玻璃边缘最小余量 21.5 px（见 §2）。水波纹仍沿用原版尺寸。

静态：`bin/figos lint magicfish` 0 errors / 0 warnings；全量 lint 维持 3E/28W baseline；`git diff --check` 干净；按原版 Qt 公式与 C 移植几何对照绘图确认两版轮廓完全重合。未编译、未烧录、未提交。

### 6.1 2026-12-30 补充：游动时尾鳍/体节快速摆动对齐原版相位

用户真机反馈：点击后鱼快速游动时，原版尾鳍会快速摆动，移植版看不到。根因是相位频率单位：原版 `QVariantAnimation` 在 180 s 内把 `m_curValue` 从 0 线性推到 54000（**300 单位/秒**），`paintMyTail`/`paintMyBody`/`paintMyFishFins` 用 `sin(curValue * k * wave)` 且按**度数**计算；移植版误把 `st.t` 直接当弧度传入 `sinf/cosf`，频率低了约 300×π/180≈5.24 倍（游动时尾鳍 0.68 Hz 而非 3.54 Hz）。

- 新增 `MF_CUR_RATE = 300.0f`，`cur = st.t * MF_CUR_RATE` 与 `m_curValue` 等价；所有摆动公式改为 `sinf/cosf(cur * k * wave * MF_DEG)`，幅度也按原版度数换算（头部 ±2°、第一体节 ±15°、第二体节 ±35°、胸鳍 ±12°）。
- `wave` / 胸鳍开关按 `MagicPool` 精确驱动：`moveFish()` 设 `wave=2.5` 且 `setFinAnimation(true)`，`updateMove()` 在 `moveStep >= 0.85` 时改 `wave=1.0` 且 `setFinAnimation(false)`；移植版对应 `start_fin = dur > 0 && u < 0.85f`、`wave = start_fin ? 2.5f : 1.0f`。
- 结果：游动时尾鳍约 3.54 Hz、体节约 3.13 Hz、胸鳍颤动约 33.5 Hz；停游后尾鳍约 1.42 Hz 轻摆、胸鳍固定 2°。
- 静态：`bin/figos lint magicfish` 0/0、全量 3E/28W baseline、`git diff --check` 干净；未编译、未烧录、未提交。

## 7. 2026-12-30 空闲游动改为鱼缸式连续慢巡 + 偶发冲刺（用户反馈）

用户希望空闲时不再是「游到一点 → 停住 1.2~2.4 s → 再换点」的走走停停，而是**在整个圆屏内自由、优雅、平缓地连续巡游，偶尔突然冲向某个点，之后无缝回到慢巡**。改动只在 `magicfish.c` 的运动状态机，绘制形态、圆形边界（`MF_SWIM_R = 167`、最小余量 21.5 px）与点击水波纹均不变。

- **连续慢巡 `mf_cruise()`**：恒速 `MF_CRUISE_SPEED = 26 px/s`（约 0.36 身长/s），航向以 `MF_CRUISE_TURN = 22°/s` 有上限地缓缓转向（转弯半径约 68 px ≈ 1 个身长）；航点在前方 90~170 px、±45° 内选取并钳制在 `0.88 × MF_SWIM_R`，进入 `MF_CRUISE_REACH = 24 px` 即无缝交接下一航点，**不停车、无驻留**。靠近玻璃且朝外时转向上限提到 `MF_RIM_TURN = 55°/s`，沿边缘柔和拐回，不贴边卡死。
- **偶发冲刺 `mf_dash()`**：进界面 4.5~7 s 后首次触发，此后每 7~13 s 一次；在圆内选距当前 ≥ `MF_DASH_DIST = 130 px` 的目标，沿原三次贝塞尔快速冲去（`dur = 0.60 + dist/300` ≈ 1.0~1.7 s，峰值约 440 px/s，为慢巡的 17 倍），`wave=2.5` + 胸鳍颤动，落点切线即为新巡游朝向，直接续接 `mf_cruise()`，无停顿。
- **点击**：`mf_tap()` 仍发青色水波纹并沿贝塞尔快速游向触点，结束后回到慢巡，同时把下一次自主冲刺推迟 7~13 s。
- **摆尾状态**：慢巡时 `dur=0` → `wave=1.0`（尾鳍 1.42 Hz、体节 1.25 Hz 轻摆，胸鳍固定 2°）；冲刺/点击段 `wave=2.5`（尾鳍 3.54 Hz、体节 3.13 Hz、胸鳍 33.5 Hz）。
- 静态：`bin/figos lint magicfish` 0 errors / 0 warnings；60 s 状态机模拟验证 6 次冲刺、慢巡速度 11~26 px/s、最大活动半径 167 px 不越界。未编译、未烧录、未提交。
