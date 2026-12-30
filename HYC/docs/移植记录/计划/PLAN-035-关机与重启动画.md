# PLAN-035 关机与重启动画界面

日期：2026-12-30
等级：B（系统 UI 过渡，新增 PLAN 并记入 TASKS.md）
状态：代码完成，待用户本地编译 / 模拟器与真机验收

## 1. 背景与需求

此前电源菜单点「重启 / 关机」后，仅调用通用确认弹窗 `fig_confirm_show(true, "正在重启"/"正在关机", NULL)`（45° 斜胶囊 + 对勾 + 弧字）停 1.2 s，随后直接 `esp_restart()` 或 `board_power_off()`；控制台 `reboot` 更是 `vTaskDelay(100ms)` 后立刻重启。画面一瞬间黑掉或跳回开机图，体感生硬。

用户要求增加关机 / 重启动画界面。经方案确认：

- 视觉：**黑幕 + 中央图标 + 外圈进度环 + cn24 文案**，末尾亮度渐暗
- 时长：**1.8 s**
- 覆盖入口：**电源菜单的「重启」「关机」** + **控制台 `reboot`**

## 2. 时序设计（`components/figos/sys/power.c`）

| 时间 | 画面 / 行为 |
|---|---|
| `t = 0.00` | `fig_power_begin(off)` 发布状态（`at = fig_now()` 先写，`pending` 后写，供 console 任务与 loop 任务共享）；菜单立即 `fig_dialogs_close_now()` 收起 |
| `0.00 → 0.35 s` | 全屏黑幕 `fig_gfx_fill_circle(r=233, rgb(0,0,0))` 由 0 淡入到 1，盖住 dialog / TimeText / 通知 / 胶囊 / 童锁徽标等一切图层 |
| `0.12 → 0.44 s` | 中央 `FIG_ICON_POWER`（关机）/ `FIG_ICON_RESTART`（重启）、外圈进度环底轨与 cn24「正在关机 / 正在重启」淡入 |
| `0.00 → 1.80 s` | 进度弧自 12 点方向（`-π/2`）顺时针走满一圈（`prog = t / 1.8`） |
| `1.00 → 1.80 s` | `board_brightness()` 由 100% 平滑降到 1%，与黑幕一起形成熄灭感（重启后板级 `board_init` 恢复 100%） |
| `1.38 → 1.80 s` | 图标 / 进度环 / 文案淡出，黑幕保持全黑 |
| `t ≥ 1.80 s` | `fig_power_step()` 执行 `board_power_off()` 或 `esp_restart()` |

淡入淡出均用 `pw_smooth(x) = x²(3−2x)`（clamp 到 0..1）。动画不可取消（用户已确认选择）。

## 3. 几何与规范

- 圆屏参考坐标 466×466、中心 `(233,233)`、半径 233；黑幕整圆覆盖（`fig_gfx_fill_circle`）。
- 进度环中心 `(233,206)`，半径 `68`，线宽 `FIG_STROKE_MARK`（4px），外缘 y[134,278]、x[161,305]，距圆屏边缘 ≥ 100px。
- 图标中心 `(233,206)`，尺寸 `FIG_ICON_SIZE_L`（48px），位于环内。
- 文案 `FIG_TYPE_CN_BODY_MEDIUM` 居中于 `(233,318)`，4 字宽约 96px，该处圆屏弦半宽 216.9px，留边充足；「正在关机 / 正在重启」全部汉字均在 cn24 字符集 `tools/fonts/3500+symbols.txt` 内。

## 4. 分层与输入屏蔽

- `os.c draw_all()` 最末调用 `fig_power_draw()`（在 `fig_call_draw` / `voiceDraw` / `fig__mic_draw` / 童锁徽标之后），保证动画压在最顶层；每帧进度弧与淡入淡出都改变帧哈希，unchanged-frame probe 不会跳过。
- `os.c frame()` 在动画期间：触摸取 `on=false`、`taken=true`；跳过 `buttons()`、旋钮 `board_knob_take()`、LED 输入、`screen_timer()`、`dev_requests()` 与机器人屏保；底层画面保持静止。
- `os.c buttons()` 入口也直接检查 `fig_power_anim_up()` 返回，双保险。
- `fig_power_step()` 仍在帧循环 services 阶段每帧执行；即便屏幕已熄（`gfx_skip`），1.8 s 后仍照常断电 / 重启。

## 5. 涉及文件

- `components/figos/sys/power.c`：新增 `PW_ANIM_*` 常量、`pw_smooth()`、`fig_power_begin()`、`fig_power_anim_up()`、`fig_power_draw()`；`content_tap()` 不再调 `fig_confirm_show()`，改走过渡（T-159 起再加标准确认弹窗，见 §7）；`fig_power_step()` 改为推进亮度并在 1.8 s 到点执行。
- `components/figos/include/figos.h`：声明 `fig_power_begin(bool off)`、`fig_power_anim_up(void)`、`fig_power_draw(void)`（后者被 `os.c draw_all()` 调用，HOST 与固件共用同一头文件）。
- `components/figos/sys/os.c`：`draw_all()` 末尾叠 `fig_power_draw()`；`frame()` 与 `buttons()` 屏蔽动画期间输入与定时器。
- `components/figos/core/console.c`：`reboot` 改为 `fig_power_begin(false)`，不再阻塞 100 ms 后直接 `esp_restart()`。
- `docs/串口命令清单.md`：补充 `reboot` 走 1.8 s 动画的说明。

## 6. 验证

静态：`bin/figos lint` 维持既有 baseline（3 errors / 28 warnings，均在其他 app，无新增）；括号配平通过；`git diff --check` 干净。按铁律**未编译、未烧录、未提交**。

模拟器验收：

```powershell
bin\figos sim                     # 或在交互窗口底部长按 650ms 打开电源菜单
# 另开终端：
bin\figos dev console reboot      # 看黑幕 + 图标进度环 1.8 s 过渡，随后 host 打 esp_restart()
```

真机验收：底部长按 →「关机」看黑幕渐暗 + 进度环走满后断电；「重启」看过渡后自动开机、亮度恢复；期间触摸 / 按键 / 旋钮均不应打断。

## 7. 二次确认弹窗（T-159）

T-154 后电源菜单点「重启 / 关机」直接进动画，用户指出原先存在确认环节（`confirmaction`），确认选择 **方案 B**：点「重启 / 关机」先弹标准 AlertDialog 二次确认，点 ✓ 才播 1.8 s 过渡，取消回到电源菜单。

### 7.1 交互

| 操作 | 结果 |
|---|---|
| 菜单点「重启」 | `ask_show(false)`：标准 AlertDialog（`FIG_ICON_RESTART` + 标题「确认重启？」+ 正文「设备将重新启动，导航与连接会短暂中断。」），底部 ✕ 取消（120×120）/ 斜置 ✓ 确认（`dialog.c draw_alert` 的 pair） |
| 菜单点「关机」 | `ask_show(true)`：`FIG_ICON_POWER` + 「确认关机？」+「设备将完全断电，按顶部按键重新开机。」（无 `FIG_HW_POWER_OFF` 的板子仍走锁定，不进确认） |
| 确认框点 ✓ | `confirm_yes()`：`fig_sfx(CLICK)` → `going = true` → `ask_ = false` → `fig_dialogs_close_now()` 立刻收起 → `fig_power_begin(off)` 播 1.8 s 过渡 → `board_power_off()` / `esp_restart()` |
| 确认框点 ✕ / 右滑 / 顶部键 / 底部键（返回） | `confirm_cancel()`：不执行任何动作，`menu_show()` 回到三按钮电源菜单（可改选「锁定」或取消） |
| 确认框弹出时再长按底部键 | `fig_power_menu()` 因 `ask_ && fig_alert_up()` 直接返回，确认框保持不动 |
| 控制台 `reboot` | 不弹确认，直接 `fig_power_begin(false)` 播放过渡（与 T-154 一致） |

### 7.2 实现要点（`components/figos/sys/power.c`）

- 新增状态：`ask_`（确认框在位，此时 `open_ == false`）、`ask_off`（确认的是关机还是重启）、`going`（✓ 已把确认框收起进入过渡）。
- `menu_show()`：抽出原 `fig_power_menu()` 里的菜单 AlertDialog 构造（`dismiss_only = true` + `draw_content` + `on_content_tap = content_tap` + `on_dismiss/on_swiped = close_menu`），供 `fig_power_menu()` 和 `confirm_cancel()` 共用；`content_tap()` 前置声明。
- `ask_show(bool off)`：标准 AlertDialog，`.app = NULL`（系统色），`.icon = FIG_ICON_POWER/FIG_ICON_RESTART`，`.title_style = &FIG_TYPE_CN_TITLE_MEDIUM`、`.text_style = &FIG_TYPE_CN_BODY_MEDIUM`，`on_confirm = confirm_yes`、`on_dismiss = on_swiped = confirm_cancel`。
- `confirm_yes()` 中先置 `going = true` 再 `fig_dialogs_close_now()`：后者会对当前 alert 触发一次 `on_swiped`（即 `confirm_cancel`），由 `going` 短路，避免误回菜单；外层 `fig_dialog_touch` 的自动关闭因 `al_.on == false` 不会二次触发。
- `confirm_cancel()` 在取消点击、右滑提交、系统 `fig_alert_put_away()`、`fig_dialog_back()`、`os.c` 安全模式短按等所有“未确认即收起”路径触发，均回到菜单；回调内直接 `fig_alert_open`（`alertGen++` 阻止外层再关闭，弹窗原位无缝切回菜单）。
- 文案校验：「确认关机？」「设备将完全断电，按顶部按键重新开机。」「确认重启？」「设备将重新启动，导航与连接会短暂中断。」全部汉字在 cn24 21,113 码点字库内（T-158 CJK 基本区全量）。

### 7.3 验证

静态：`bin/figos lint` 维持既有 baseline（3 errors / 28 warnings，无 `power.c` 条目）；`git diff --check` 干净。按铁律未编译、未烧录、未提交。

模拟器验收：

```powershell
bin\figos sim        # 底部长按 650ms 打开电源菜单 → 点「关机」→ 应弹「确认关机？」（✕/✓）
                     # 点 ✕ 或右滑：回到三按钮菜单，设备不关机
                     # 再点「关机」→ 点 ✓：立刻收起弹窗，播 1.8 s 过渡后断电
                     # 「重启」同流程，✓ 后 1.8 s 过渡并 esp_restart()
```
