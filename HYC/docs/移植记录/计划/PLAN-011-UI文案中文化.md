# PLAN-011 UI 文案中文化

状态：已完成  
验收：是（2026-12-17 用户本地 build/flash 实测，逐屏中文显示无问题）  
最后更新：2026-12-17

## 用户决策（2026-12-17 已确认）

- 决策 1 接入方式：**方案 A — 逐处换 `style.font`，不改 `text.c`**。
- 决策 2 字号策略：**A1 — 沿用原角色字号**（每个原角色建对应中文 style，仅换 font，布局不变）。
- 决策 3 范围：**全选** — 核心系统 UI + 各功能 app + 动态拼接文案 + 应用名/时区城市名。
- 明确排除（不在四项范围内）：`playground` 演示 app、串口 `@OK/@ERR`、ESP_LOG、诊断文本、console 命令名、屏幕/场景 `.name` id。

## 目标

把 HYC 项目中用户可见的英文 UI 提示语替换为中文，用 PLAN-003 已移植的中文字体渲染。串口协议回包（`@OK`/`@ERR`）、ESP_LOG 日志、代码标识符不改。

## 前置条件（已满足）

- PLAN-003 已就绪：`HarmonyOSSansSC-24.ttf`（818 KB，3728 码点），字体角色 `TF_CN_24` / `FIG_TYPE_CN_24`。
- 字集覆盖验证：122 个典型 UI 汉字探测全部命中，3500 常用字足以覆盖日常 UI 文案。
- 渲染管线 Unicode 通用：UTF-8 源码字符串直接传给 `fig_text_*` 即可，无需转码。

## 方案说明（决策已定，见文首）

### 接入方式（方案 A）
逐处把绘制 style 的 `font` 指向 `TF_CN_24`，不改 `text.c`、`run()` 或任何渲染核心。符合 PLAN-003 "中文是新角色、不是缺字回退" 的既定决策。

### 字号策略（A1：沿用原角色字号）
中文数据是矢量 TTF，可用任意字号。为每个被 UI 文案用到的 `FIG_TYPE_*` 角色生成对应中文 style（复制 size/line/tracking，仅 `font=TF_CN_24`），字号/布局与原英文完全一致。

实际被文案用到的角色约 38 个（统计 `fig_text_*` 调用），高频为 `TITLE_MEDIUM`(40)、`BODY_SMALL`(40)、`BODY_MEDIUM`(38)、`TITLE_SMALL`(34)、`LABEL_MEDIUM`(22)。策略：在 `build-fonts.py` 生成阶段，为全部 `FIG_TYPE_*` 角色各生成一个 `FIG_TYPE_CN_<ROLE>`（约 40 个），统一纳入单一生成源；调用处把 `&FIG_TYPE_XXX` 换成 `&FIG_TYPE_CN_XXX`。这样无需手工构造临时 style（避免值返回 + 指针生命周期问题），也保持生成一致性。

### 替换范围
- **核心 UI**：`components/figos/sys/` 与 `ui/` 的按钮、菜单、设置项、弹窗、状态提示（约 400 条）。
- **各 app**：10 个功能 app（timer/notes/controller/weather/lamp/pomodoro/level/tiltmaze/orbit/tiles）的标题、模式名、提示（约 400 条）。
- **动态拼接文案**：约 30 处 `snprintf` 格式串，按中文语序重写（`%d min` → `%d 分钟`、`Refused by %s` → `被 %s 拒绝`、`%s wants to connect` → `%s 想要连接` 等）。
- **应用名**：`apps/*/figos.json` 的 `name` 与各 `.c` 的 `.name`（两处需同步）。
- **时区城市名**：`sys/clock.c` 约 70 个城市名改中文地名（New York → 纽约、Shanghai → 上海）。
- **明确排除**：`playground` 演示 app；串口 `@OK/@ERR`（figos-board 工具依赖解析）；`ESP_LOG` 日志；`figos check` 诊断文本；console 命令名；屏幕/场景 `.name` id。

## 规模现状（调研结果）

- 源码中当前中文字符串 = 0；无 i18n/多语言框架。
- 用户可见英文 UI 文案：严格口径约 500~700 条（去重），宽口径（含演示 app、时区名）约 900~1000 条。
- 无统一文案定义处，全部是散落在各 `.c` 的字符串字面量：局部数组、`fig_button_t/.label`、`.title`、`.name`、`snprintf` 格式串、直接传给 `fig_text_layer`。
- 分布最多的文件：`apps/playground/playground.c`（248，演示 app）、`sys/clock.c`（165，多为时区名）、`apps/notes/notes.c`（90）、`apps/controller/controller.c`（67）、`sys/wifi_ui.c`（51）、`apps/timer/timer.c`（50）、`sys/settings_app.c`（47）。

## 初步技术方案（决策 2 选 A1 的前提下）

1. 在 `text_fonts.h/.c`（由 `build-fonts.py` 生成）新增若干中文角色常量，例如 `FIG_TYPE_CN_TITLE`、`FIG_TYPE_CN_BODY`、`FIG_TYPE_CN_LABEL` 等：复制对应原角色的 size/line/tracking，仅 `font=TF_CN_24`。需在 `build-fonts.py` 里生成以保持单一生成源。
2. 逐文件把英文文案换成中文 UTF-8 字面量，绘制处改用对应中文角色。`fig_text_*` 的 `const char*` 对 UTF-8 透明，`fig_text_layer` 缓存键含 font，中文/拉丁天然隔离。
3. 动态拼接文案逐条按中文语序重写。
4. 每改完一个模块做一次字集校验：提取新引入的汉字，确认全部落在 3500+symbols 字集内（可用 `tools/fonts/3500+symbols.txt` 比对）；字集外的字要么换同义常用字，要么追加字集并重新生成字体。
5. 主机模拟器：文案字面量是纯字符串，不影响 host 构建；golden 截图会变化，需 `make update-goldens`（若用户跑 host 测试）。

## 分阶段（建议按模块推进，便于逐步验收）

| 阶段 | 内容 | 估算条数 | 状态 |
|---|---|---:|---|
| 0 | 用户确定三项决策 | — | 已完成 |
| 1 | 新增中文角色常量（改 build-fonts.py + 重生成，38 个 `FIG_TYPE_CN_*`） | — | 已完成 |
| 2 | 系统核心 UI：settings/wifi/link/recovery/datetime/home/tour/power/qs/notify/perm/launcher + 组件机制 | ~400 | 已完成，待用户编译验证 |
| 3 | 各 app：timer/notes/controller/pomodoro/lamp/weather/level/tiltmaze/orbit/tiles | ~400 | 已完成（10/10），待用户编译验证 |
| 4 | 动态拼接文案按中文语序重写 | ~30 | 已完成（含 face 选择器、notify、os/wasm 提示） |
| 5 | 应用名 / 时区名（按决策范围） | ~80 | 已完成（9 app 名 + 70 城市 + 6 地区；tiles 2048 保留） |
| 6 | 字集校验 + 静态检查 + host golden 处理 | — | 已完成静态部分：字集/角色声明/字段连通/协议保留/JSON 合法/golden 待用户 |
| 7 | 用户本地 build/flash 实测逐屏中文显示 | — | 已完成：2026-12-17 用户实测显示无问题（COM3 烧录） |

### 组件样式机制（阶段 2 新增，阶段 3 复用）

因大量文案经通用组件渲染而非直接 `fig_text_*`，按用户 2026-12-17 决策“组件加显式中文样式参数”建立（不改 `text.c`/`run()`）：
- `fig_button_t`：`label_style`/`sub_style`（NULL 走原拉丁角色）。
- `fig_list_t.footer`：`label_style`；新增 `fig_list_footer_styled` / `_stacked_styled`。
- `fig_alert_t`：`title_style`/`text_style`。
- `fig_list_header_styled` / `fig_list_subheader_styled`、`fig_edge_button_styled` / `_stacked_styled` / `fig_edge_layout_styled` 变体。
- 全局渲染点统一切 CN 角色：nav.c 的 edge action、menu.c 的 header/Back/item、dialog 的 confirm 弧形文字、tour 的弧形指令。
- pill 复用已有 `value_role` 字段显示中文登位。
- 阶段 3 新增两处（同法加可选 style 字段）：`fig_slot_t.label_style`（顶栏盲按钮/状态标签，NULL 走拉丁 `FIG_TYPE_ARC_SMALL`，中文设 `FIG_TYPE_CN_ARC_SMALL`；top_bar.c 的 `parts()` 据此取 role）；`fig_comp_data_t.text_style`（表盘 complication 文本，NULL 走原拉丁 role，中文设 `FIG_TYPE_CN_*`；face.c 的 `render_circle`/`render_inline` 据此取 role）。两者均为可选字段，不影响未设置的调用点。
- 提示：app 与后续模块继续复用上述机制；新增容器若要显示中文，按同法加可选 style 字段或 styled 变体。

## 风险

- **字号/布局**：中文 24px 矢量缩放到大字号（如 DISPLAY 80px、FACE 172px）可能笔画偏细/发虚，需实测；建议中文角色沿用它处原尺寸但避免超大字号用中文。
- **字集外汉字**：翻译选字必须落在 3500 字集内，否则方框；阶段 6 统一校验。
- **文本层缓存**：中文 coverage 位图比拉丁大，glyph arena 半区 192KB，长中文文本更快触发 flip 重栅格化；建议中文用于短标签，长段落控制字数。
- **无标点禁则**：中文逐字断行，无标点避头尾，排版不专业但可用。
- **一致性**：应用名在 `figos.json` 和 `.c` 两处重复，需同步；动态文案语序易错，需逐条核对。
- **工作量**：数百条逐处替换，建议分阶段提交，每阶段可验收，避免一次性巨量 diff。

## 不做

- 不改串口协议回包、日志、诊断文本、console 命令名、代码标识符。
- 不改渲染核心 `run()`（方案 A 已定，不碰）。
- 不编译、不烧录、不 git 提交（除非用户当轮明确授权）。

## 记录

- 2026-12-17：调研完成（文案分布、渲染接入、字集覆盖），制定计划。
- 2026-12-17：用户确认三项决策——方案 A（逐处换字体）、A1（沿用原角色字号）、范围全选（核心 UI + 各 app + 动态文案 + 应用名/时区名）；排除 playground 演示 app。计划细化完成，待用户下达“开始实施”。
- 2026-12-17：阶段 1-2 完成（字体角色 + 系统核心 UI + 组件样式机制）。
- 2026-12-17：阶段 3-6 完成。10 个 app 全部文案中文化；补 face 选择器（模块/醒目/伴侣/卡片、左中右、主角等）、notify 标题/正文 CN 样式、os 应用添加失败提示、wasm 应用损坏提示。应用名（9 个 + figos.json，2048 保留）、时区名（70 城市 + 6 地区）中文化，IANA id/POSIX footer 保留。
- 2026-12-17：字集补充 5 个专有名词汉字（斐/珀/矶/耶/迪，用于斐济/珀斯/洛杉矶/耶路撒冷/迪拜），`3500+symbols.txt` 由 3728 增至 3733 码点，`--cn-only` 重生成字体（3734 glyphs，0 缺字），MANIFEST 同步。
- 2026-12-17：静态校验全过——100 个源文件 0 字集外汉字；38 个 CN 角色声明/定义/引用一致；新增 struct 字段（fig_slot_t.label_style、fig_comp_data_t.text_style）连通；协议键/串口回包/日志/命令名未被翻译；10 个 figos.json 均为合法 JSON。
- 2026-12-17：用户本地 `idf.py -p COM3 flash monitor` 烧录实测，逐屏中文显示无问题，PLAN-011 验收通过。附 `$MEM`：PSRAM 空闲 3.42 MB / 6.81 MB（minEver 3.36 MB），内部 RAM 空闲 120 KB，中文字体与字形缓存未挤占关键内存。
