# PLAN-029：巡航 / 导航天气背景爆发（30 s 定时 + 天气变化）

> 状态：**方案已定，代码落地，待用户本地编译/烧录验收**（未编译、未烧录、未提交）。
> 分支：`hyc-weather-fx`（承接 PLAN-028）。数据源同 PLAN-028：`fig_weather_now()`（`#W` icon 0~11）与首个逐时 `pop`。
> 场景沿用 PLAN-028 的 7 种（晴 0 / 夜晴 10 / 多云 1·11 / 雨 3 / 大雨 4 / 雷雨 5 / 雪 6；阴/雾/雨夹雪/沙尘与无数据不出）。

## 1. 目标与范围（用户 2026-12-28 确认）

在**巡航**与**导航**两个界面，把当前天气场景作为背景**短时**展示一次，而不是常驻：

| 规则 | 行为 |
|---|---|
| 进入页面（页面在栈顶；导航还需数据有效未断流） | 立即播一次 **30 s**，并重置周期计时 |
| 停留期间每 **30 分钟**（1800 s） | 再播 30 s |
| 天气场景变化（如 晴→多云、雨→大雨） | 立即播；正在播时从 0 重播 30 s |
| 场景变为无场景（晴→阴、`weather clear`）或天气数据丢失 | 立即结束，恢复页面原背景 |
| 离开页面 | 立即结束并重置（下次进入立刻再播） |
| 息屏 | 正在播的爆发照常走完（绘制被跳过），静止时周期计时继续；亮屏不会重播 |
| 同一场景不同 icon（多云 1 ↔ 夜多云 11） | 不触发 |
| 导航「等待导航」占位 / `NO DATA` 断流 | **不播**（仅正常 HUD 状态播） |

- **只画背景层**：复用 `page_back` 的背景层（8 带不透明渐变 + 太阳/月亮/云 + 后层雨雪 + 涟漪 + 暗闪电），**不画前层粒子与全屏闪电泛白**；页面自己的 UI（巡航车速/胶囊/行程/天气卡，导航圆环/箭头/车道/横幅/动态数值）全部画在场景之上，可读性不受影响。
- **巡航背景直接替换**：爆发期间不画内置图、不画用户上传背景（`#BG`）、不画超速红环；淡入淡出阶段（`env < 0.996`）先在下方画原背景，与场景交叉淡化，缩短 0.6 s / 淡出 1 s 后恢复原背景。
- **导航两套样式都支持**（大箭头 `navigate.c` 与极简 `navigate_minimal.c`）；爆发期把「纯黑挖空/底圈」的 `ink` 换成场景底色（`fig_weather_fx_floor()`），避免渐变背景上露出黑圆块。
- **不做**：设置开关、声音/振动、天气页常驻逻辑改动（仍常驻）、表盘 6 s 轻爆发改动（仍 6 s）、前层闪电视觉。

## 2. 模块改动（`fig_weather_fx`）

`components/figos/sys/fig_weather_fx.c`

- `page_back` 拆为 `static scene_back(f, a, t)` + `fig_weather_fx_page_back()`（传 `s_page_t`），天气页行为不变；`page_front` 不动。
- 新增爆发状态机（静态 ~40 B，零堆）：
  - `s_burst_on / s_burst_vis / s_burst_t / s_burst_acc / s_burst_wait / s_burst_every / s_burst_scene`；
  - `fig_weather_fx_burst_step(dt, visible)`：`!visible || scene < 0` → 立刻结束并清 `vis/scene`；首次可见或 `scene` 变化 → `burst_start()`；静止时累加 `s_burst_wait`，到 `s_burst_every` 再触发；爆发时按 `PAGE_DT`（1/30 s）量化推进 `s_burst_t`，到 `FIG_WFX_BURST_SEC`(30) 停；
  - `burst_env()`：0.6 s 淡入 × 1 s 淡出；`fig_weather_fx_burst_env()` 暴露给巡航做交叉淡化；
  - `fig_weather_fx_burst_draw(f, a)`：`scene_back(f, a * env, s_burst_t)`；
  - `fig_weather_fx_floor()`：7 场景的底部渐变带色（`0x070402 / 0x02040a / 0x070f1b / 0x040912 / 0x030811 / 0x020308 / 0x040a16`），无场景为黑；
  - 调试接口：`fig_weather_fx_burst_trigger()`、`fig_weather_fx_burst_set_every(sec)`（最小 5 s）、`fig_weather_fx_burst_status(on, t, rest, every)`。

`components/figos/include/fig_weather_fx.h`：新增 `FIG_WFX_BURST_SEC`、`FIG_WFX_BURST_EVERY` 及上述函数声明。

## 3. 页面接入

| 文件 | 改动 |
|---|---|
| `apps/cruise/cruise.c` | `draw_background` 拆出 `draw_bg_image`（原逻辑）；`draw_background` 在 `fig_weather_fx_burst_on()` 时交叉淡化并 `burst_draw` 后直接 `return`（不画图片/用户图/红环）；`main_step` 首行 `fig_weather_fx_burst_step(dt, fig_nav_top() == &MAIN)`（原 `(void)dt;` 移除） |
| `apps/navigate/navigate.c` | `main_draw` 在黑圆底之后 `fig_weather_fx_burst_draw(f, a)`（仅数据有效分支；占位与 `NO DATA` 分支不画）；`draw_still` 的 `ink` 在爆发期改为 `fig_weather_fx_floor()`；`main_step` 首行 `burst_step(dt, fig_nav_top() == &MAIN && fig_guidance_ready() && !fig_guidance_stale())`，两套样式与 `nav_minimal_step` 之前都生效 |
| `apps/navigate/navigate_minimal.c` | `nav_minimal_draw` 黑圆底改用 `NM_INK` 并在其后 `fig_weather_fx_burst_draw(f, a)`；`ink` 在爆发期改为 `fig_weather_fx_floor()`（限速牌底、提示图标底圈、GPS 圆点、底部统计图标底随之变色） |
| `components/figos/sys/fig_weather.c` | 控制台 `weather burst`（查状态/倒计时）、`weather burst now`（立即触发）、`weather burst <sec>`（临时改周期，≥5 s，仅调试） |

**场景变化判定**：比较 `fig_weather_fx_scene()`（映射后的 7 类），**不用 `fig_weather_version()`**——`#WX`（空气/预警）与 `weather set/clear` 也会 `++version`，会误触发。

## 4. 性能与功耗

- 仅爆发期 30 s 以 30 fps 量化整屏重绘（约 900 帧），其余时间巡航 0 帧、导航恢复 retained 小框；占空比 30/1800 ≈ 1.7%（再加偶发天气变化一次）。
- 巡航爆发期省掉了背景图每帧整屏 RGB888 memcpy（约 651 KB）；淡入淡出 1.6 s 期间多一次整屏混合。
- 导航爆发期失去 retained 小框优化，每帧整屏 `draw_still + draw_moving`；若日志 `drawing` > 35 ms，可把 `BURST_DT` 降到 1/20 s 或减雨丝数量（同 PLAN-028 §4 风险项）。
- 静态 RAM ≈ 40 B，零堆分配、零新资源。

## 5. 测试命令（串口）

```text
weather burst              # @OK weather burst on=0/1 t=… rest=… every=1800 scene=…
weather burst now          # 当前在巡航/导航页时立即播一次 30 s
weather burst 20           # 把周期临时改成 20 s（验证周期触发；重启恢复 1800）
weather set 3 18 60        # 雨（若正在巡航/导航页：场景变化立即重播）
weather set 0 24 0         # 晴（切到另一个场景，重播）
weather set 2 20 0         # 阴（无场景：爆发立刻结束，恢复原背景）
weather clear              # 清空天气（同上）
```

## 6. 验收标准

1. 进入巡航（任意内置/用户背景）立即播 30 s 天气背景，背景图被完全替换，车速/胶囊/行程/天气卡清晰可读；30 s 后（淡出结束）恢复原背景，日志回到静止。
2. 进入导航（两套样式都看）立即播 30 s，箭头/圆环/数字清晰；挖空处无黑圆块露出；「等待导航」与 `NO DATA` 不播。
3. `weather burst 20` + `weather set` 切场景：每次切换立即重播 30 s；切到阴/`weather clear` 立刻结束。
4. 离开页面（返回表盘/切应用/退出巡航）立刻结束，回到该页面会再播一次。
5. 抓 5 s 帧日志观察 `drawing/fps`，记录巡航与导航爆发期帧耗时；超 35 ms 反馈以便降量化帧率或减粒子。

## 7. 记录

- 2026-12-28：用户确认触发规则（进入立即播 + 每 30 min、背景层不盖 UI、等待导航不播、黑色挖空换场景底色）；代码落地 `fig_weather_fx`、`cruise.c`、`navigate.c`、`navigate_minimal.c`、`fig_weather.c` 调试命令；clang `-fsyntax-only`（HOST 桩 + 非 HOST `-Wall -Wextra`）与 `git diff --check` 通过；未编译、未烧录、未提交。
