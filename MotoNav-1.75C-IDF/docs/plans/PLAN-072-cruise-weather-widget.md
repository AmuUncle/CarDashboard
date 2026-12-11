# PLAN-072：巡航两套布局增加实时天气显示

| 项 | 内容 |
|---|---|
| 编号 | PLAN-072 |
| 日期 | 2026-12-11 |
| 任务 | T-095 |
| 级别 | B（绘制层改动 + 圆内坐标验算） |
| 状态 | 已实施，待用户验收 |

## 一、目标

在巡航页两套布局（layout 0 经典 / layout 1 新布局）中增加**实时天气显示**：图标 + 温度的小卡片，共用同一套代码与同一位置。

## 二、已确认的决策（2026-12-11 用户确认）

| 决策点 | 结论 |
|---|---|
| 显示内容 | **图标 + 温度**，不加地名文字、不加风力湿度（避免点阵图槽位解码） |
| 位置策略 | **两套统一放右侧中部**：卡片中心 `(380, 233)`，一套函数两处调用 |
| 刷新频率 | **沿用现有约 10 分钟缓存**，不新增请求命令、不动协议 |

## 三、数据源现状（全部现成，零协议改动）

- iOS `MotoNav/Weather.swift:122-123` 已把天气编码为 `#W,<icon>,<temp>,<time>,H,...` 与 `#WX,...` 下发。
- 固件 `src/pages/WeatherPage.h` 解析为全局变量：`wxHave`（有无数据）、`wxIcon`（0~11）、`wxTemp`（整数摄氏度）、`wxTime`、`wxHourly`、`wxWk/wxFi/wxFh/wxFl`。
- 绘制函数**已存在且已在 `FunctionDeclarations.h` 声明**：
  - `drawWxIcon(int id, float cx, float cy, float s)`（:120）—— 12 种图标：0 晴 / 1 多云 / 2 阴 / 3 雨 / 4 大雨 / 5 雷雨 / 6 雪 / 7 雾霾 / 8 雨夹雪 / 9 沙尘 / 10 夜晴 / 11 夜多云。
  - `drawTemp(int t, int cx, int y, int size, uint16_t c)`（:121）—— 带度数圈的温度。
  - 图标色宏 `WX_SUN/WX_CLOUD/WX_DARK/WX_RAIN/WX_DUST` 在 WeatherPage.h:13-17。
- **实时性说明**：`Weather.swift:101` 缓存 `cacheLifetime=600`（有逐小时）/30（无），仅拉到新数据时 `push()`。故巡航页天气约 **10 分钟一更**，非秒级跳动。

## 四、绘制设计

### 4.1 位置与圆内验算

466×466 圆屏，`CX=CY=233`，半径 233。卡片中心 `(sx,sy)=(380,233)`，尺寸 100×56 → x∈[330,430]、y∈[205,261]。

| 角点 | 距圆心 | 结论 |
|---|---|---|
| (330,205) | √(97²+28²)≈101 | <233 ✓ |
| (430,205) | √(197²+28²)≈199 | <233 ✓ |
| (330,261) | ≈101 | <233 ✓ |
| (430,261) | ≈199 | <233 ✓ |

与现有元素不冲突：

- **layout 0**：车速大字 `CX/150~231`（x∈[163,303]）、底部路名胶囊 `x∈[148,318] y∈[390,424]`、左侧中部里程块 `sx=80`。天气卡片 x∈[330,430] 与三者 x 区间均不重叠 ✓。
- **layout 1**：限速牌中心 `(CX+180,CY-80)=(413,153)` r28 → y∈[125,181]；天气卡片顶边 y=205，间隔 24px ✓。底部里程胶囊 y≈420、顶部路名/预警岛 y∈[46,84]，均不冲突 ✓。

### 4.2 卡片样式

深色圆角胶囊（杂乱树林背景上保证可读），风格与 layout 1 里程胶囊一致：

```
painter.fillRoundRectCenter(380, 233, 100, 56, 6, RGB565(16,17,19));
painter.roundRectCenter(380, 233, 100, 56, 6, RGB565(60,60,60));
drawWxIcon(wxIcon, 380 - 22, 233, 16);          // 图标偏左，s≈16
// 温度偏右：printCentered(String(wxTemp), 380 + 16, 233+? , 2, C_WHITE) + 小度数圈
```

温度用 `printCentered(String(wxTemp), cx, y, 2, C_WHITE)`（size=2 约 12px 高，适合小卡片），度数小圈照抄 WeatherPage.h:191-192 逐小时温度的写法（`aaDisc` 一圈 r≈2.6px）。**不直接用 `drawTemp(size=8)`**——那是天气页大字号语义，会撑破小卡片。

### 4.3 显隐条件

`if (wxHave)` 才画卡片；无数据（未收到 `#W,` 或 `#WXRESET`）时不画，不留空胶囊。每帧全清重绘，无需擦除代码（符合禁局部擦除铁律）。

## 五、改动文件清单

| 文件 | 改动 |
|---|---|
| `src/pages/NavigationPage.h` | 新增 `static void drawCruiseWeather()`；在 `drawCruiseLayout0()` 与 `drawCruiseLayout1()` 末尾各调用一次 |
| `src/core/FunctionDeclarations.h` | 无新增（新函数为本 TU 内部 static，仅 NavigationPage.h 内调用） |
| iOS / 协议 / 资源 / CMake | 零改动 |

include 顺序已核对：`WeatherPage.h`（:38）在 `NavigationPage.h`（:58）之前，`wxHave/wxIcon/wxTemp` 全局变量与 `drawWxIcon/drawTemp/aaDisc` 声明在绘制点均可见。

## 六、静态自检清单（已执行）

- [x] `drawCruiseWeather()` 为 static、定义（:134）在两调用点（:193/:233）之前
- [x] `if (wxHave)` 守卫存在；无数据时零绘制
- [x] 卡片坐标 `(380,233)` 100×56 四角圆内（已验算 max≈199 <233）
- [x] 与 layout0 车速/路名/里程、layout1 限速牌/里程/路名 x/y 区间无重叠
- [x] 颜色全部 RGB565；`drawWxIcon` 的 s=16 为 float；温度 size=2 不用 size=8；度数圈 oy=ty+3 同天气页范式
- [x] `ui::Painter::roundRectCenter(cx,cy,w,h,r,c)` 边框签名核对一致（Painter.h:197）
- [x] 半透明背景：`gfx->getFramebuffer()` + `blend565(px, RGB565(16,17,19), bgAlpha=140)`，clamp 法裁 r=6 圆角；索引 `fb[y*LCD_WIDTH+x]` 与本文件 `drawCruiseExitDialog`、Painter `aaNeedle` 完全一致
- [x] 全文件括号平衡 36/36、231/231；`git diff --check` 干净
- [x] 半透明是每帧全清后叠加（非局部擦除）、无跨 TU 新全局符号、零 iOS/CMake/协议改动
- [x] **不编译、不烧录**（用户铁律）

## 六.1 实施记录（2026-12-11 16:08）

用户确认方案后实施，**仅改 `NavigationPage.h` 一个文件**：
1. 在 `drawCruiseWarnIsland()` 之后、`drawCruiseLayout0()` 之前插入 `static void drawCruiseWeather()`（21 行，含注释）。
2. `drawCruiseLayout0()` 里程块之后、`drawCruiseLayout1()` 预警块之后各加一行 `drawCruiseWeather();`。
3. 微调：初版度数圈 `oy=sy-12` 会把小圈画到温度字上方，按天气页 `oy=文字y+3` 范式修正为 `ty=sy-7`（字顶，size=2 字高≈14 垂直居中）+ `oy=ty+3`。

改动 diff 共 +23 行（1 函数 + 2 调用），无删除、无其它文件改动。未编译未烧录。

## 六.2 变更记录：天气背景半透明（2026-12-11 16:13）

用户追加要求「天气背景半透明」。**仍仅改 `NavigationPage.h` 一个文件**，只动 `drawCruiseWeather()` 内部：
- 原不透明填充 `painter.fillRoundRectCenter(sx,sy,w,h,6,RGB565(16,17,19))` → 改为逐像素 `blend565(px, RGB565(16,17,19), bgAlpha)` 半透明混合；圆角用「最近点 clamp 到内矩形 + 距离判断」裁出，与 GFX 实心圆角几何一致。
- `bgAlpha=140`（0~255，越大越不透明，≈55% 深色）——**调透明度只改这一个常量**。
- 边框 `roundRectCenter(...,RGB565(60,60,60))` 保留实色，负责勾勒轮廓；图标/温度/度数圈不变。
- 数据链路、`wxHave` 守卫、位置尺寸、两布局调用点均不变；帧缓冲索引方式与文件内既有 `drawCruiseExitDialog` 半透明遮罩一致。

静态自检：括号 36/36、231/231，`git diff --check` 干净；未编译未烧录。

## 七、验收清单（用户 build + flash 后）

1. `#W,` 下发天气后，两套布局（` #LAYOUT,0` / `#LAYOUT,1`）右侧中部都出现图标+温度卡片。
2. 图标随 12 种天气码正确变化；温度为整数摄氏度 + 度数圈。
3. `#WXRESET` 或未收到天气时，卡片消失、不留空框。
4. 卡片在杂乱树林背景上可读，不压车速/限速牌/路名/里程。
5. 超速红环闪烁、背景切换、退出确认弹层与新卡片共存无异常。
6. 天气卡片背景呈半透明：可透出底下地图/背景纹理，边框清晰、图标与温度仍可读；若过暗/过亮，调 `bgAlpha`（现 140）即可。
