# PLAN-017 六款表盘 1:1 还原（mn1/mn2/mn4/mn5/mn6/mn7）

状态：实施完成，待用户编译+实机验收（阶段 1-5 代码完成）  
验收：否  
最后更新：2026-12-18  
前置依赖：PLAN-016（表盘注册骨架、`fig_cruise` 车速读取、`assets_1` 资源库）  
参考源码（只读对照）：
- `MotoNav-1.75C-IDF/main/app/src/pages/dials/DialCommon.h`、`DialClassic.h`、`DialPocket.h`、`DialDigital.h`、`DialSport.h`、`DialRoman.h`、`DialArabic.h`、`DialBlack.h`、`DialMinimal.h`
- `MotoNav-1.75C-IDF/main/app/src/graphics/ProgressRings.h`（`aaDisc`/`arcBand`）、`VectorDrawing.h`（`thickLine`/`printCentered`）、`main/app/resources/BrandMark.h`
- `HYC/components/figos/sys/face.c:934-1154`（现状实现）、`face_classic.c`（品牌铭牌 `classic_brand_rgb888.h` 用法）

> 用户口径（2026-12-18）：六款表盘要做到与 MotoNav **1:1**（几何、颜色、元素、状态分支、指针/圆弧抗锯齿质感）；**不新增点阵字体**，所有文字统一用 HYC 现有字体角色，按参考尺寸缩放、位置对齐即可。

---

## 1. 差异清单（现状 vs MotoNav）

### 1.1 共性差异（六款都涉及）

| 编号 | 项 | MotoNav 原版 | HYC 现状 | 处理 |
|---|---|---|---|---|
| D-01 | 字体系 | GFX 内置 6×8 位图字，`printCentered(s,x,y,size,c)`：整串宽 `len*6*size`、高 `8*size`，`y` 是**顶边**；`DialPocket::label(s,cx,cy,size,c)` 的 `cy` 是**视觉中心** | figOS 矢量比例字体角色，`fig_text_mid` 按 cap-height 居中 | 新增 `mn_text_top(s,x,y,size,c)`（模拟 `printCentered`，墨迹高 7*size、视觉中心 `y+3.5*size`）与 `mn_text_mid(s,cx,cy,size,c)`（模拟 `label`，中心 `cy-0.5*size`），内部用现有角色 + `fig_text_scaled` 把 cap-height 缩到 `7*size`（§2.2） |
| D-02 | 品牌铭牌 | `DialCommon::brandMark()`：60×50 位图，固定 `(CX-30,118)`；mn1、mn2（及非本次的 mn0）画 | 仅 mn0 画（`face_classic.c:402` 用 `classic_brand_rgb888`），mn1–mn7 均缺失 | mn1、mn2 补 `fig_image_draw_rgb888(f, classic_brand_rgb888, …, C-30, 118, 1, 400)` |
| D-03 | 暗底双环 | `baseRings()`：`r210` 色 `0x2187`、`r176` 色 `0x10C4`（各 1px 圆） | mn1/mn2 用 `r214/188`、2px、色 `0x24343a` 的近似环；mn4-7 无 | mn1/mn2 改为 `baseRings()` 精确两环 |
| D-04 | 颜色体系 | 全部 RGB565 精确常量（白 `0xFFFF`、红 `0xF800`、灰 `0x7BEF`、蓝 `0x1B6D`、底环 `0x2187/0x10C4` 等） | 手写近似 24 位色（`0xff3b30`/`0xf8f2fa`/`0x50e6ff`/`0x2a2a2a`/`0x050505` 等） | 新增 `mn565(uint16_t)`：按 RGB565→8bit 位扩展成 `fig_color_t`，所有颜色逐值照抄 MotoNav |
| D-05 | 抗锯齿几何 | `DialClassic::hand()` 锥形针（含 18px 尾杆，宽 baseW→tipW 线性渐变，逐像素覆盖率混合）；`aaNeedle()` 抗锯齿细线（胶囊）；`aaDisc()` 抗锯齿圆；`arcBand()` 抗锯齿弧带 + 圆头端帽；`thickLine()` 粗线（终点圆头） | `mn_needle` 用 `fig_gfx_fill_poly` 画无尾杆矩形；`mn_arc` 无端帽语义；`mn_ring`/`fig_circle` 无 AA 光栅；`mn_line` 直接映射 | 在 `face.c` 内新增表盘专用工具层（§2.3）：`mn_hand`（fill_poly 锥形+尾杆，figOS shapes 自带覆盖率 AA）、`mn_needle`（`fig_gfx_line` 圆头 AA）、`mn_disc`（`fig_gfx_fill_circle` AA）、`mn_arcspan`（`fig_gfx_arc` 圆头 AA，deg→rad 换算）、`mn_thick`（`fig_gfx_line`）；参数语义照抄原版 |
| D-06 | 角度与换算 | `point(deg,r)`：0°=12 点，顺时针，`x=CX+cos(deg-90)*r` | `fig_gfx_arc` 弧度制、0=3 点、屏幕坐标顺时针 | 统一 `mn_point(deg,r)` + `deg→rad=(deg-90)*π/180`，与原版一致 |
| D-07 | 无效时间 | `valid=false` 时多处画灰色 `--:--` 占位 | 多数款未处理（mn1/mn2 改成红色 `NO TIME SYNC` 居中；mn4-7 无占位） | 各款恢复 `valid` 分支（见各款表） |
| D-08 | 速度窗口径 | `speedKmh>=0 && millis()-speedAt < 5000` 才画「数字 + km/h」组合 | `mn_speed()` 用 `fig_cruise_stale()`/6s，且布局与单位缺失 | 维持 HYC 数据源（`fig_cruise_speed/_valid/_stale`），可视元素按各款原版布局重画；**超时口径已定稿：沿用 `fig_cruise_stale()` 6s**（与其余表盘/巡航胶囊一致） |

### 1.2 mn1 数字（`DialDigital.h`）

| 编号 | 元素 | MotoNav 目标参数 | HYC 现状（`face.c:1057-1078`） |
|---|---|---|---|
| D-10 | 底色 | `fillScreen(0x0000)` | `0x050505` |
| D-11 | 底环 | `baseRings()`（r210 `0x2187` + r176 `0x10C4`） | 无 |
| D-12 | 秒进度弧 | `arcSpan(8°, 8°+344°×second/60, r199–205, 0x1B6D)`（无暗底轨，宽 6） | r214 宽 8，暗底 `0x24343a` + 青 `0x50e6ff` 进度 |
| D-13 | 品牌铭牌 | `brandMark()` @ `(CX-30,118)` | 无 |
| D-14 | 时间 | `HH:MM`；`printCentered(CX, 205, size 8)`，有效白 `0xFFFF`、无效灰 `0x7BEF` 的 `--:--` | `FACE_MODULAR` @ `(C, C-18=215)`；无效不画 `--:--` |
| D-15 | 日期 | 有效：`homeClockDate`（**`YYYY-MM-DD`**）`printCentered(CX, 300, size 2, 0x9536)`；无效：`NO TIME SYNC` @ `(CX,300)` size 2 `0x7BEF` | 有效：`MM/DD`（`%02d/%02d`）琥珀 `0xc8a64b` `TITLE_SMALL` @ `C+78=311`；无效：红 `NO TIME SYNC` 居中 |
| D-16 | 分隔短线 | `drawFastHLine(CX-26, 330, 52, 0x2187)` | 无 |

### 1.3 mn2 运动（`DialSport.h`）

| 编号 | 元素 | MotoNav 目标参数 | HYC 现状（`face.c:1080-1094`） |
|---|---|---|---|
| D-20 | 底色/底环 | 纯黑 + `baseRings()` | `0x050505` + 单环 `r214` 2px `0x2a2a2a` |
| D-21 | 秒弧 | 暗底 `arcSpan(8°,352°, r197–207, 0x4882)` + 进度 `8°→8°+344°×second/60`，`r197–207`，`C_RED 0xF800` | 暗底 `0x2a2a2a`/红 `0xff3b30`，r214 宽 8，起点偏移写法近似但参数不符 |
| D-22 | 分弧 | 暗底 `arcSpan(8°,352°, r180–188, 0x29A7)` + 白色进度 `344°×minP`，`minP=(minute+second/60)/60`（含秒平滑）；`valid=false` 时进度为 0 | 暗底 `0x2a2a2a`/白 `0xf8f2fa` r188 宽 8；进度 `atoi(mm)/60`（无秒项、无无效清零） |
| D-23 | 品牌铭牌 | `brandMark()` | 无 |
| D-24 | 时间 | `printCentered(CX, 208, size 7)` 白 / `--:--` 灰 `0x7BEF` | `FACE_BOLD` @ `(C, C-10)`；无效改画红 `NO TIME SYNC` |
| D-25 | SPORT | `printCentered(CX, 318, size 2, 0xF800)` | `TITLE_MEDIUM` 红 `0xff3b30` @ `C+92=325` |
| D-26 | 装饰点 | 4 个 `0x1B6D` 实心圆 r3，位于 120°/150°/210°/240°、半径 152 | 无 |

### 1.4 mn4 罗马 / mn5 阿拉伯 / mn6 黑金（`DialPocket.h` + 三个 Style）

**已知 bug（优先修）**：`face.c:1244` 调用 `mn_pocket(f, a, fi - F_MN4)` 传 `0/1/2`，函数内却判断 `style == 4`（副秒盘）、`style != 6`/`style == 6`（黑盘调色板/中心毂）→ **三个分支全是死代码**：罗马不画副秒盘、三款全用奶油盘 + 黄铜壳 + 深墨色、全画中央红秒针。正确做法：用 `Style` 结构体字段（已实施，死代码已消除）。**旧建议"传表盘编号 `fi`（4/5/6）"是错的**：`F_MN4=8`（前面有 4 个基础 face），传 `fi` 会越界；2026-12-21 编译暴露 `-Werror=array-bounds`，已改为 `MN_POCKET[0..2]` 紧凑索引 + `draw_mn_dial` 显式传 0/1/2。

三款 Style 目标参数（`DialPocket::Style` 逐字段）：

| 字段 | mn4 罗马（`DialRoman.h`） | mn5 阿拉伯（`DialArabic.h`） | mn6 黑金（`DialBlack.h`） |
|---|---|---|---|
| 数字串 | `XII I II III IIII V VI VII VIII IX X XI` | `12 1 2 … 11` | `12 1 2 … 11` |
| 数字字号 / 半径 | size 3 / `R-72=161` | size 4 / `R-74=159` | size 5 / `R-92=141` |
| 副秒盘 | **有**：中心 `(CX, CY+88=321)`、半径 46、边圈 2px、12 刻度、红秒针 | 无 | 无 |
| 外圈分钟数字 | 无 | 无 | **有**：`60,5,10,…,55`，`point(i*30, R-31=202)`，size 1，`accent` |
| 外圈表壳环 | 无 | 无 | **有**：`drawCircle(CX,CY,229, bezel 0xCE9A)` |
| 调色板 dial/sub/ink/accent/bezel/bezelEdge/hand/secColor | `F75A / EEF8 / 2902 / 9943 / B447 / 7AC4 / 2902 / C145` | 同 mn4 | `0020 / 1082 / F77B / 9CD3 / CE9A / 7C31 / DEFC / DEFC` |
| 时/分针长（×R） | 0.52 / 0.80 | 0.52 / 0.80 | 0.48 / 0.74 |
| 时/分/秒针宽 | 12 / 8 / 2 | 12 / 8 / 2.5 | 6 / 4 / 2 |
| 秒针长度（×R） | 副盘内（不计） | 0.86 | 0.82 |
| 速度窗 `speedY` / 字号 | 150 / 3 | 320 / 3 | 320 / 3 |

**共用绘制顺序（`DialPocket::draw`，逐层照搬）**：
1. `fill(dial)`；`bezelRing` → `drawCircle(r229, bezel)`。
2. 60 格分针刻度：`rOut = minuteNumbers ? 185 : 208`；`five=i%5==0`；`rIn = minuteNumbers ? (five ? rOut-12 : rOut-8) : (five ? rOut-20 : rOut-9)`；刻度线 `point(i*6,rIn) → point(i*6,rOut)`；颜色 `minuteNumbers ? accent : ink`；`five` 用 `thickLine`（`minuteNumbers ? 3 : 4`），其余 1px 细线。
3. `minuteNumbers` → 12 个分钟数字（size 1，`accent`，`point(i*30,202)`）。
4. 12 个主数字：`point(i*30, R-inset)`，`label` 居中，`fontSize`，`ink`。
5. `subSeconds`（仅 mn4）→ 副盘先于时分针：`aaDisc(48, bezelEdge)`、`aaDisc(46, sub)`、12 根副盘刻度（`polar(i*30, 46-9=37) → polar(i*30, 46-3=43)`，1px `ink`）、秒针 `aaNeedle(polar(sec*6, -6) → polar(sec*6, 40), 宽 secW, secColor)`。
6. `!valid` → `label("--:--", CX, CY-60=173, size 2, ink)`。
7. 速度窗（有效且 5s 内）：`numW = len(b)*6*speedSize`，`unitW = 24`，`x = CX-(numW+4+unitW)/2`；数字 `label(b, x+numW/2, speedY, speedSize, accent)`；单位 `label("km/h", x+numW+4+unitW/2, speedY+(speedSize-1)*4, size 1, ink)`。
8. 时分针：`hand(((h%12)+m/60)*30, R*hourLen, hourW, hourW*0.6, hand)`；`hand((m+sec/60)*6, R*minLen, minW, minW*0.6, hand)`。
9. 秒针 + 中心毂：
   - `subSeconds`（mn4）：`aaDisc(CX,CY,9, accent)` + `aaDisc(CX,CY,7, hand)`。
   - 否则（mn5/mn6）：方向单位向量 `d`（`point(sec*6,1)-C`），`aaNeedle(C - d*0.20R → C + d*(secLen*R), secW, secColor)`；`aaDisc(CX,CY,9, hand)` + `aaDisc(CX,CY,5, secColor)`。

**HYC 现状差异**：60 格刻度整块缺失；分钟数字/表壳环/副秒盘缺失；数字统一 `r166` + `FIG_TYPE_NUMERAL_MEDIUM`；三款同一套近似色（`0xf3ead6/0xc9a24d/0x2a2118/0xc62828`）；指针为直多边形（时 104px/7px、分 148px/5px，无尾杆、无锥度、无 AA）；无 `--:--`；速度只有底部 `C+133` 的 `NUMERAL_SMALL` 数字（无 `km/h`、无超时、无 `accent` 色、无效不消失）；中心毂逻辑随死分支失真。

### 1.5 mn7 极简（`DialMinimal.h`）

| 编号 | 元素 | MotoNav 目标参数 | HYC 现状（`face.c:1132-1154`） |
|---|---|---|---|
| D-70 | 底色 | `0x0000` | `0x020202` |
| D-71 | 五分钟条 | 共 8 条（跳过 12/3/6/9 方位），`point(deg,206)→point(deg,224)`，`thickLine` 宽 4，`0xFFFF` | 12 条全画，`r190→210` 宽 5 |
| D-72 | 四大数字 | `12/3/6/9`，`point(deg, R-42=191)`，`label` 居中 size 4，白 | `r148`，`FIG_TYPE_NUMERAL_LARGE` |
| D-73 | 无效占位 | 中心 `label("--:--", CX, CY, size 2, 0x6B4D)` | 无 |
| D-74 | 速度窗 | **无底框**：数字 `label(b, x+numW/2, CY+120, size 3, 0xFFFF)` + `km/h` `label(…, CY+124, size 2, 0x6B4D)`；原版写 `numW=len*12`、`unitW=24`（见下方注）、整体水平居中；有效且 5s 内才画 | 多画 80×28 圆角底框 `0x2a2a2a`；橙色数字 `NUMERAL_SMALL` @ `C+130`；无 `km/h`；无超时 |
| D-75 | 时针 | `hand(((h%12)+m/60)*30, 145, 10, 6, 白)` | 直针长 106 宽 6 |
| D-76 | 分针 | `hand((m+sec/60)*6, 205, 8, 4, 白)` | 直针长 154 宽 4 |
| D-77 | 秒针 | `aaNeedle(C-d*46 → C+d*(R*0.92=214.36), 宽 3, 0xFD20)`（带 46px 尾） | 直针长 176 宽 2，橙 `0xff8c42` |
| D-78 | 中心毂 | `aaDisc(CX,CY,9,0xFFFF)` + `aaDisc(CX,CY,4,0xFD20)` | 圆 r10 白 + r4 橙 |

> **D-74 注（实施时核实）**：MotoNav 提交 `856233a` 把两处标签从字号 2/1 提升到 3/2、y 从 `+80/+84` 移到 `+120/+124`，但 `numW=len*12`、`unitW=24` 仍是字号 2/1 的宽度。照抄会让数字（实占 `18n`）与 `km/h`（实占 `48`）横向互压约 14px（两位数速度），picker 缩略图（固定 88）也可见。HYC 实现按实际字号取 `numW=len*18`、`unitW=48`，其余（居中公式、4px 间隔、y 位置 `CY+120/CY+124`、字号 3/2、配色白/`0x6B4D`、无底框）照原版；若要字面照抄原版互压版，改 `face.c: mn_minimal` 里这两个宽度常量即可。

---

## 2. 统一实现口径

### 2.1 坐标与变换
- 全部按 466 参考像素写死坐标/长度（`CX=CY=233`），绘制仍经 `fig_xf_t *f` 变换（`FIG_X/FIG_Y/…*f->k`），保证 240 面板与转场动画正确。
- 颜色：`static inline fig_color_t mn565(uint16_t c)`，按 `r=((c>>11)&31)/31`、`g=((c>>5)&63)/63`、`b=(c&31)/31` 得到 `fig_color_t`。

### 2.2 文字映射（不新增点阵字）
MotoNav 的 6×8 点阵：每字占宽 `6*size`，**墨迹高 `7*size`**（第 8 行是行距；`printCentered` 的 y 是字框顶，`label` 的 cy 是字框中线）。实施按**墨迹高 `7*size`** 对齐现有字体的 cap-height（若按字框 `8*size` 取，字会被放大约 14%，且与 `6*size` 占宽不成原版 7:6 比例）：

| MotoNav size | 目标墨迹高 | 选用现有角色（基底） | 缩放 |
|---|---|---|---|
| 8（mn1 时间） | 56 px | `FIG_TYPE_NUMERAL_LARGE`（100） | `k = 56 / fig_text_cap_height(base)` |
| 7（mn2 时间） | 49 px | `FIG_TYPE_NUMERAL_LARGE` | `k = 49 / cap` |
| 4（mn7 四数字、mn5 数字） | 28 px | `FIG_TYPE_NUMERAL_MEDIUM`（80） | `k = 28 / cap` |
| 3（mn4 数字、怀表速度数字、mn7 速度数字） | 21 px | `FIG_TYPE_NUMERAL_MEDIUM` | `k = 21 / cap` |
| 2（日期、`NO TIME SYNC`、`SPORT`、`--:--`、`km/h`） | 14 px | 数字/符号用 `FIG_TYPE_NUMERAL_SMALL`（60）；含字母的词（含罗马数字）用 `FIG_TYPE_LABEL_SMALL` | `k = 14 / cap` |
| 1（mn6 分钟数字、`km/h` 小字） | 7 px | `FIG_TYPE_NUMERAL_SMALL` / `FIG_TYPE_LABEL_SMALL` | `k = 7 / cap` |

- 实现（`face.c: mn_text`）：按 `(size, 是否含字母)` 缓存 `fig_text_scaled(base, 7*size / fig_text_cap_height(base))`；字符串含 `A-Z/a-z` 用词角色，其余用数字角色（`--:--`、日期、数字走 NUMERAL；`SPORT`、`NO TIME SYNC`、`km/h`、`XII` 等走 LABEL_SMALL）。
- `mn_text_top(s, x, y, size, c)` ≡ `printCentered(s, x, y, size, c)`：墨迹顶边 = y，视觉中心 = `y + 3.5*size`（不是 4*size）。原版设计点验证：mn1 `y=205,size 8` → 中心正好 `233=CY`；mn2 `y=208,size 7` → `232.5`。
- `mn_text_mid(s, cx, cy, size, c)` ≡ `DialPocket::label(s, cx, cy, size, c)`：cy 是字框中线，墨迹中心 = `cy − 0.5*size`。
- **字距/总宽**：整串占宽对齐 `len*6*size`：`st.tracking += (len*6*size − fig_text_width(&st, s)) / len`（`text.c:317` `run()` 对每字含末字都加 `tr`，且每字前后各半，墨迹仍以 cx 为中心，无需再减 `tr/2`）。实测 tracking 修正很小（数字/时间约 −1.8 ~ +0.6 px/字；`NO TIME SYNC` +0.8、`SPORT` −2.2；罗马数字因 `I` 等窄字母拉开约 5~7 px/字，正合原版等宽格子观感）。

### 2.3 表盘几何工具层（已按此实现在 `face.c` 的 MotoNav dials 区）
- `mn565(uint16_t)`：RGB565 → `fig_color_t`（r/31、g/63、b/31）；所有颜色逐值照抄 MotoNav。
- `mn_polar(cx, cy, deg, r, &x, &y)` / `mn_point(deg, r, ...)`：0°=12 点、顺时针，`t=(deg-90)*π/180`。
- `mn_ring(f, a, cx, cy, r, w, c)`：`fig_gfx_arc(…, 0, 2π)` 整圆环（1px 环即 `drawCircle`）。
- `mn_arcspan(f, a, deg0, deg1, rIn, rOut, c)`：`r=(rIn+rOut)/2`、`w=rOut-rIn`、`a=(deg-90)π/180`，`fig_gfx_arc`（原生圆头端帽，端帽位置/半径与 `arcSpan` 的 `aaDisc` 端帽一致）。
- `mn_line(f, a, x0, y0, x1, y1, w, c)`：`fig_gfx_line`（圆头 AA）——统一承担原版 `drawLine`（w=1）、`thickLine`（w=3/4）、`aaNeedle`（秒针 w）。
- `mn_disc(f, a, cx, cy, r, c)`：`fig_gfx_fill_circle`（AA，语义同 `aaDisc`）。
- `mn_hand(f, a, deg, len, baseW, tipW, c)`：18px 尾杆 + 锥形四顶点多边形（尾端宽 baseW，尖端宽 tipW，反向尾 `-18`），**`fig_gfx_fill_poly`**（shapes 覆盖率 AA）；不做逐像素 `gfx_blend` 版，若实机边缘观感不佳仅替换本函数内部。
- `mn_base_rings(f, a)`：r210 `0x2187` + r176 `0x10C4`；`mn_brand_mark(f, a)`：`fig_image_draw_rgb888(f, classic_brand_rgb888, 60, 50, C-30, 118, a, 400)`（与 `face_classic.c` 同 token）。
- `mn_hline(f, a, x, y, w, c)`：`fig_gfx_fill_rect` 1px 横线（mn1 y330 分隔短线）。
- 文字：`mn_text/mn_text_top/mn_text_mid`（§2.2）；时间/日期来源：`mn_classic_time()`（含秒小数平滑；`valid=!fig__clock_now`），日期 `mn_fmt_ymd()` 写 `YYYY-MM-DD`（缩略图在 `mn_thumb_snap()` 捕获当天）。
- 删除旧近似实现：`mn_needle`、`mn_arc`、`mn_ticks`、`mn_clock` 已移除；`mn_pocket` 传参 bug 修复（Style 结构体字段替代死代码判断；`MN_POCKET[0..2]` 紧凑索引，`draw_mn_dial` 显式传 0/1/2，**不可传 `fi`**）。

---

## 3. 实施计划（分阶段）

| 阶段 | 内容 | 文件 | 验收 |
|---|---|---|---|
| 0 | 用户审核本计划与口径（字体映射、抗锯齿实现方式、速度窗超时口径） | 本文 | ✅ 2026-12-18 已确认（见 §5） |
| 1 | 工具层 + bug 修复：`mn565`、`mn_text_top/mn_text_mid`、`mn_point/base_rings/brand_mark/hand/aa_needle/disc/thick_line/arcspan`；修 `mn_pocket` 传参（显式传 0/1/2） | `components/figos/sys/face.c` | 静态检查通过；不影响 mn0/mn3/mn8/mn9–13 现有输出 |
| 2 | **mn7 极简**（样板）：按 D-70…D-78 逐项重写 | `face.c: mn_minimal` | 底色/8 条刻度/四数字 r191/`--:--`/无底框速度窗+`km/h`/锥形带尾时分针/橙色尾针/双毂 全部吻合 |
| 3 | **mn1 数字**：D-10…D-16 + brandMark | `face.c: mn_digital` | 双底环/秒弧 r199-205 `0x1B6D`/铭牌/`y205` size8 时间/`YYYY-MM-DD` `y300` size2 `0x9536`/无效双行提示/y330 短线 |
| 4 | **mn2 运动**：D-20…D-26 + brandMark | `face.c: mn_sport` | 双弧轨道色 `0x4882/0x29A7`、半径 197-207/180-188、分弧含秒平滑、`y208` size7、SPORT `y318`、4 个装饰点 |
| 5 | **mn4/5/6 怀表**：按 `DialPocket` 模板 + 3 个 Style 常量重写，替换现 `mn_pocket` | `face.c: mn_pocket` + 3 组常量 | 三款逐字段吻合 §1.4 表：刻度/分钟数字/壳环/副秒盘/调色板/针长宽/速度窗/`--:--`/中心毂 |
| 6 | 验收：用户本地 `idf.py -p COM3 flash monitor` 逐盘与 MotoNav 实机/截图并排核对；`$MEM` 记录到 `docs/内存记录.md`；同步 `计划总表.md` 与 PLAN-016（其中 Speed/Gradient 仍隐藏不动） | 文档 | 六款逐项签收无遗留；HOST golden 若受影响由用户 `make update-goldens && make test` 重生成 |

> 实施状态（2026-12-18）：**阶段 1–5 代码已完成**，只改 `components/figos/sys/face.c`（+ 文档）。待阶段 6：用户本地编译 + 烧录 + 六款逐项目视验收（含速度窗有/无 `#v`、未校时 `--:--` 态、picker 缩略图、`$MEM`）。

---

## 4. 明确不做
- 不新增点阵/位图字体、不改 `build-fonts.py`、不改现有 `FIG_TYPE_*` 角色定义。
- 不改 mn0（经典，独立实现于 `face_classic.c`）、mn3（速度，隐藏）、mn8（渐变，隐藏）、mn9–mn13（重美术盘）。
- 不改 `#DIAL`/`#v`/`#TIME` 协议、车速数据源、`fig_cruise` API、picker 顺序与数量。
- 不做 `mini()` 缩略图（picker 缩略图机制不同，另议）。

## 5. 已确认口径（2026-12-18 用户逐项确认）
1. **速度窗超时**：沿用 HYC `fig_cruise_stale()` 6s（统一数据口径，不改 5s）。
2. **抗锯齿实现**：`mn_hand` 用 `fig_gfx_fill_poly` 四边形（shapes AA），不写逐像素 `gfx_blend` 版；实机不满足再单点替换。
3. **文字宽度**：数字/时间/大写短词按原版总宽 `len×6×size` 补 tracking（公式见 §2.2）。

## 6. 记录
- 2026-12-18：用户指出 mn1/mn2/mn4–mn7 与 MotoNav 差距大，要求 1:1 移植；逐文件对照 `DialCommon/DialClassic/DialDigital/DialSport/DialPocket/DialRoman/DialArabic/DialBlack/DialMinimal` 与 `face.c:934-1154` 形成本文差异清单。用户补充口径：不新增点阵字体，全部用 HYC 现有字体、大小位置对齐。
- 2026-12-18：用户逐项确认 §5 三项（6s 超时 / fill_poly 抗锯齿 / 总宽补 tracking），阶段 0 完成，可进入阶段 1（工具层 + `mn_pocket` 传参 bug 修复）。
- 2026-12-18：用户令"直接按任务把所有表盘都处理好" → 阶段 1–5 已实施（`components/figos/sys/face.c`）：新增 `mn565/mn_polar/mn_point/mn_ring/mn_arcspan/mn_line/mn_disc/mn_hand/mn_base_rings/mn_brand_mark/mn_hline/mn_text/mn_text_top/mn_text_mid`；重写 `mn_digital`（DialDigital）、`mn_sport`（DialSport）、`mn_pocket`+`MN_POCKET[0/1/2]` 常量表（DialPocket/DialRoman/DialArabic/DialBlack）、`mn_minimal`（DialMinimal）；`s_mn_ts` 文字样式缓存；修 `mn_pocket` 传参（`draw_mn_dial` 显式传 0/1/2）；删旧 `mn_needle/mn_arc/mn_ticks/mn_clock`。实施中两处细化：① 文字按点阵墨迹高 `7*size` 对齐（非字框 `8*size`；原版第 8 行是行距），`mn_text_top` 中心 `y+3.5*size`、`mn_text_mid` 中心 `cy-0.5*size`；② mn7 速度窗 `numW/unitW` 按字号 3/2 实宽取（原版 856233a 遗留间距常量会互压 14px，见 §1.5 注）。未编译未烧录，待用户本地 build/flash 验收；HOST golden 若变由用户 `make update-goldens && make test`。
- 2026-12-21：用户本地 `idf.py build` 报 `-Werror=array-bounds`：`mn_pocket` 里 `&MN_POCKET[style]` 收到 `style=8` 越界。根因是旧"改传 `fi`"方案——`F_MN4=8`（前面 4 个基础 face），而数组是 `MN_POCKET[7]`（合法 0~6）、只初始化了 `[4][5][6]`，`fi=8/9/10` 全部越界（编译器内联后 static 分析抓到，实际运行会读到相邻常量）。修复：`MN_POCKET[7]`→`[3]` 紧凑索引 `[0/1/2]`，`draw_mn_dial` 三 case 显式传 `0/1/2`（mn4 罗马 / mn5 阿拉伯 / mn6 黑金）。同步更正本文 §1.4 已知 bug 与 §2/§3/§6 中"传 `fi`"的错误表述。
- 2026-12-21（性能）：用户实机切 mn1 数字盘持续 `slow frame: drawing 47ms, 0 glyphs rasterised, face 46.9`——约 10–16fps。根因：移植盘逐元素实时重画、**无 figOS 原生经典盘的预烘焙底板 `s_base`**（静态部分只画一次存图，每帧只 blit + 画指针）；mn1 秒弧用连续秒（`344°×sec/60`）每帧角度变 → 帧 hash 每帧变 → 脏检查无法跳过 → 每帧全屏 47ms。对照 MotoNav `DialDigital.h` 原版本就是连续秒，非移植错误，是 Arduino Canvas → figOS 软件光栅化的架构差异。**修复（用户选"秒弧量化"方案）**：`mn_digital`/`mn_sport` 加 `sec_q = floorf(sec*4+0.5)/4`（1/4 秒步进 = 1.43° ≈ 5px 弧长，视觉连续），秒弧/分弧用 `sec_q`。静止帧可被脏检查跳过，约 4 次/秒重画。**未改** mn4/5/6/7 的指针量化（指针跳变比弧明显，待用户定）。PSRAM 仅剩 276KB、底板要 651KB，"预烘焙底板"方案不可行。未编译未烧录。
