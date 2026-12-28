# PLAN-030：天气动画时长上限（1 分钟）与冻结

> 状态：**代码落地，待用户本地编译/烧录验收**（未编译、未烧录、未提交）。
> 分支：`hyc-weather-fx`。前置：PLAN-028（天气页/表盘动效）、PLAN-029（巡航/导航背景爆发）。

## 1. 需求

为了性能，每个天气动画最多播放 1 分钟，1 分钟后冻结画面。

范围核对（现有各入口的时长）：

| 入口 | 原时长 | 本次处理 |
|---|---|---|
| 天气页沉浸场景（`page_back/page_front`） | 在页面停留期间一直播放（30 fps 量化） | **加 60 s 上限**，到点冻结最后一步画面 |
| 表盘外圈轻背景（`dial_step/dial_draw`） | 每次 6 s 爆发后自动停止 | 已 < 60 s，不变 |
| 巡航/导航背景爆发（`burst_step/burst_draw`） | 每次 30 s 后恢复原背景 | 已 < 60 s，不变 |

## 2. 规则

- **每次播放** 从「进入天气页」（页面在栈顶且当前天气有场景）或「停留期间场景变化」（`fig_weather_fx_scene()` 从一种变为另一种）开始，最长 `FIG_WFX_PAGE_SEC = 60 s`。
- 计时按 `page_step()` 收到的帧时间 `dt` 累加（与场景步进同一时钟，clamp ≤ 0.25 s），**息屏时 `nav_step` 仍会推进**，所以总播放时长不会因锁屏而被拉长。
- 到达 60 s：`s_page_frozen = true`，`s_page_t` 不再步进，停在最后一步（1/30 s 网格）的画面；此后每帧画面哈希不变，OS 的未变帧探测直接跳过，`drawing`/`fps` 回落到静止。
- **雷雨冻结安全**：冻结瞬间若正好落在闪电泛白帧，`page_front` 在冻结时把闪电/全屏泛白置 0（只保留雨丝等静态画面），不会长时间停在白屏。
- **重新播放**：离开天气页后再进入 → 从 0 重新播 60 s（`visible=false` 或两次 `.step` 调用间隔 > 0.25 s 都算重新进入，因为非栈顶页面的 `.step` 根本不会被调用）；`weather set` 切换到另一场景也立即重新播放 60 s。同一场景只更新温度/降水（`#W` 重新推送）不重播。
- 无天气数据或 icon 无场景（阴/雾/雨夹雪/沙尘）：照旧不播放、不冻结任何画面。
- 顺带修复 PLAN-029 的同类问题：巡航/导航页离开后再次进入时，`burst_step` 之前仅靠 `visible` 标志无法感知「离开」（非栈顶不调用 `.step`），会漏掉「进入页面立即播一次」；现同样用调用间隔 > 0.25 s 判定重新进入，立即重新播 30 s。

## 3. 实现

| 文件 | 改动 |
|---|---|
| `HYC/components/figos/include/fig_weather_fx.h` | 新增 `FIG_WFX_PAGE_SEC 60.0f`；`fig_weather_fx_page_step(dt, visible)`；`fig_weather_fx_page_frozen()`；调试接口 `fig_weather_fx_page_status()` / `fig_weather_fx_page_set_sec()` |
| `HYC/components/figos/sys/fig_weather_fx.c` | 页面时钟新增 `s_page_elapsed/s_page_max/s_page_frozen/s_page_scene/s_page_seen_at`；进入/场景变化/调用间隔重置并播 60 s，到点冻结；`page_front` 冻结时抑制闪电；`burst_step` 增加调用间隔重新进入判定 |
| `HYC/apps/weather/weather.c` | 前向声明 `MAIN`，`main_step` 传 `fig_nav_top() == &MAIN` 作为 `visible` |
| `HYC/components/figos/sys/fig_weather.c` | 调试命令 `weather page` 查看（`t/frozen/rest/max/scene`）、`weather page <sec>` 临时改上限（1..3600 s，仅调试，不持久化） |
| `HYC/docs/移植记录/计划/PLAN-028-天气全屏动效.md` | §1 时长栏注明 60 s 上限与冻结（见本文档） |

**不动**：场景绘制逻辑与粒子参数、表盘爆发、巡航/导航爆发 30 s 逻辑、BLE 协议、资源/字库。

## 4. 验收

1. 打开天气 App（任一场景）：动画播放；约 **60 s** 后画面冻结，串口 5 s 帧日志的 `drawing`/`fps` 回落、不再持续整屏重绘。
2. 冻结后离开天气页再进入：重新播放 60 s。
3. 冻结后用 `weather set <另一 icon>` 切换场景：立即播放新场景 60 s。
4. 快速验证（免等 60 s）：`weather page 5` 把上限改成 5 s；约 5 s 后冻结；`weather page` 输出 `frozen=1 rest=0.0 max=5`；`weather page 60` 恢复默认。`weather page` 在播放中输出 `t` 与 `rest`。
5. 雷雨（`weather set 5 17 85`）冻结时不应停在白屏/闪电高亮帧（画面为静态雨景）。
6. 回归：表盘 6 s 爆发、巡航/导航 30 s 爆发时长不变；巡航/导航离开再进入仍会立即播一次 30 s。

## 5. 记录

- 2026-12-28：按用户要求为天气页动画增加 60 s 上限与冻结；`weather page [<sec>]` 调试命令；顺带修复巡航/导航爆发重进页面不重播的进入判定。clang HOST/非 HOST `-fsyntax-only`、`git diff --check` 通过；未编译、未烧录、未提交。
