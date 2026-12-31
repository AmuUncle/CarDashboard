# PLAN-043 表盘小部件：天气（weather.now）与农历（sys.lunar）

## 1. 目标与范围

前三款可编辑表盘（模块 `md`、醒目 `bd`、卡片 `cd`）的 7 个槽位原本只有 13 个可选 provider，其中没有天气与农历。用户要求「增加天气 和 农历」，并确认三项细节：

| 决策 | 结论 |
|---|---|
| 农历显示 | 月名 + 日名两行（主行「腊月」/「闰六月」，副行「廿三」）；干支年只写入 `desc` |
| 天气范围 | 只做当前温度 + 天气图标一个 provider，不做降水概率 / AQI |
| 无天气数据 | 暗图标 + `--`（NO_DATA 占位），不是空槽 |

**范围**：只新增 provider，不改 `FACES[]` 槽位数量/形状/坐标，不改 BLE 协议帧，不加网络请求，不加字库，不动 iOS。

## 2. 数据基础（都已现成，无需新链路）

- **天气**：iOS 经 `#W` 帧（PLAN-014 / MotoNav PLAN-074）推送到 `fig__weather_set_now()`，落在 `fig_weather_now_t`（`temp`、`icon`、`time`、`hours[6]`）；`fig_weather_icon()` 已把 12 种 MotoNav wxIcon 映射为 HYC Material 图标；`fig_weather_version()` 已有。快照 RAM-only，重启清空，靠手机下一次推送恢复。
- **农历**：`components/figos/sys/lunar.c` + `include/fig_lunar.h`，1901~2099 年查表（移植自 CircleBase / LunarCalendarInfo），提供 `fig__lunar_from_ymd()`、`fig__lunar_month_name()`、`fig__lunar_day_name()`、`fig__lunar_ganzhi()`；`face_classic.c:625` 已在表盘上用它画「十月十二」。
- **中文字形**：PLAN-037 已把 cn24 扩到 CJK 基本区全量，农历用字（闰/腊/廿/初/正…）无缺字风险。`°` 不在 CJK 码点集，故天气温度沿用天气 app 已验证的拉丁角色 `FIG_TYPE_BODY_SMALL`。

## 3. 设计要点

- 槽位 `FACES[]` 编译期写死，但 7 个槽的 type order 都是 `RV / ST / SI` 的排列，**都含 `FIG_COMP_SHORT_TEXT`**。两个新 provider 只给 ST，即可在全部槽位选用，编辑器列表自动出现；无需新增槽位。（后续按用户要求去掉农历图标时，`render_circle()` 补了一个纯文字两行分支，见下。）
- 注册表 `reg_build()`：`sys.battery` 后插入 `sys.lunar`（系统 provider，`app = NULL`，列表副标题「系统」），app 遍历时天气 app 带出 `weather.now`（副标题「天气」）。provider 总数 13 → 15，`MAXPROV 32` 无压力；app 快捷方式 `NSHORT 8` 取前 8 个有 `icon_image` 的 app，不受影响。超限警告用的 `want` 计数同步从 `1 + nshort` 改为 `2 + nshort`（两个系统 provider）。
- **刷新**：`fig__weather_set_now()` 末尾调 `fig_comp_changed("weather.now")`，手机每推一次 `#W`（含 console `weather` 夹具）下一帧就重问；另外 `fig__face_step()` 对当前表盘每 5 s 与每次分钟变化都会 `query()`，所以农历跨日、天气从无到有都能自动跟上，无需 provider 自己报时。
- **农历两行的顺序与无图标显示**：`text` = 月名、`title` = 日名。用户后续要求「农历不要显示图标」，故 `lunar_get()` 不再设 `d->icon`（保持入参的 `-1`）；`render_circle()` 的 SHORT_TEXT 分支新增 `else if (D->title[0])`（无图标、无图、有副行）：主行 `SZ_TWO_LINE`（24→16 px）居中于 `cy - 8`、副行 `SZ_TITLE` 以 `FC[FC_DIM]` 居中于 `cy + 22`，得到纯文字「腊月 / 廿三」。早期用 `SZ_SHORT_TITLED`（30→24 px）在 d=72 的小圆槽（经典盘 mn0，PLAN-044）上把月名 ellipsize 成「…」：CJK 全角两字 @24 px 需约 49 px，而 `inner = d - 30 = 42`，`fit_layer()` 缩到最小仍超宽；故主行改用下限 16 px 的 `SZ_TWO_LINE` 且 `max_w = inner + 10`，闰月「闰六月」三字 @16 px 也放得下。该条件目前只有 `sys.lunar` 命中（其余 provider 均设了 icon 且不设 `title`），不影响既有渲染。醒目 `bd.m` 行内槽由 `render_inline()` 拼成 `text + " " + title` = 「腊月 廿三」且无图标（`ic` 为 false），卡片 `cd.c` 的 chip 同理。
- **字节约束**：`fig_comp_data_t.text/title` 各 12 字节；月名最长「闰六月」9 B、日名最长「三十」6 B，均在限内。`desc[40]` 写「农历丙午腊月廿三」供语音/日志用。
- **无数据语义**：`now_get()` 先设占位图标 `FIG_ICON_PARTLY_CLOUDY_DAY` 再 `return false`，`query()` 转为 `FIG_COMP_NO_DATA`，圆槽画暗图标 + `--`；收到 `#W` 后变图标 + `26°`。
- **点击**：`weather.now` 不设 `on_tap`，`open_slot()` 回退到 `reg[i].app->on_open`（天气 app 的 `on_open`，从槽位放大打开）；`sys.lunar` 无 app、无 `on_tap`，点击无动作。

## 4. 改动文件

| 文件 | 改动 |
|---|---|
| `components/figos/sys/face.c` | include `fig_lunar.h`；新增 `lunar_get()` + `SYS_LUNAR`；`reg_build()` 注册为第 2 项；`render_circle()` 增无图标带 `title` 的两行分支，`lunar_get()` 去掉 `FIG_ICON_SCHEDULE` |
| `apps/weather/weather.c` | 新增 `now_get()` + `WEATHER_NOW` + `WEATHER_COMPS[]`；`WEATHER_APP.complications = WEATHER_COMPS` |
| `components/figos/sys/fig_weather.c` | include `fig_face.h`；`fig__weather_set_now()` 末尾 `fig_comp_changed("weather.now")` |
| `design/os/face-model.md` | §4「Providers that ship」改为实际实现（原 `weather.now` 条目是上游设计稿的 SHORT_TEXT+LONG_TEXT+`valid_until`，与 HYC 实现不符），补 `sys.lunar` |
| `apps/weather/scenarios/tour.scn` | 头部注释不再声称「no complication」 |
| `docs/移植记录/计划/PLAN-043…`、`计划总表.md`、`TASKS.md` | 计划、总表第 48 条、T-173 |

## 5. 静态核验

- `bin/figos lint weather`：1 error / 3 warnings，全部是既有行（HEAD 的 74/77/57/142 行，因新增 20 行偏移到 94/97/77/162），本改动未引入新 lint 项。
- 全量 `bin/figos lint` 仍为 **3 errors / 28 warnings**，与既有 baseline 一致。
- `git diff --check` 干净；三个被编辑的 C 文件保持 LF 换行（编辑工具曾整体转 CRLF，已还原）。
- provider id 唯一性、`MAXPROV`、`text/title/desc` 字节上限、静态 buffer 复用（`fig__lunar_ganzhi` 与 `fig__lunar_month_name` 用不同 buffer）均已逐项核对。

## 6. 验收（按铁律由用户本地执行）

1. 长按表盘 → Edit → 点任一槽位：列表应出现 `Temperature`（副标题「天气」）与 `Lunar date`（副标题「系统」），连同原有 13 项共 15 项 + 「无」。
2. 选 `sys.lunar`：圆槽**无图标**，纯文字两行「腊月」/「廿三」，醒目表盘行内槽与卡片 chip 显示「腊月 廿三」；与当日农历核对，闰月显示「闰六月」。
3. 选 `weather.now`：未推 `#W` 时显示暗图标 + `--`；App 推送天气（或 console `weather` 夹具）后变成对应天气图标 + `26°`；点槽位打开天气 app。
4. `bin/figos sim p3-face-edit` 需复核：provider 列表多 2 项，`shot providers-*` 截图基线与 `tap 233 300` 的选中目标可能偏移，必要时更新 golden。

未编译、未烧录、未提交。
