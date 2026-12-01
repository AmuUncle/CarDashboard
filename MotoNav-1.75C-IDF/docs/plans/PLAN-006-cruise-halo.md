# PLAN-006：MotoNav-Halo 巡航功能（矢量小地图）

状态：**待确认**（按协作规则，确认后开工）
前置：PLAN-005 P0/P1/P2 已真机闭环（时钟页、导航页均验收通过）。

---

## 1. 目标

在 MotoNav-Halo-IDF 上增加**巡航模式**：手机 App 开启巡航后，圆屏显示实时小地图——
矢量道路底图 + 车头位置与朝向 + 车速，没有目的地、没有路线，纯"看看路"模式。
导航时保持现有极简导航页不变。

## 2. 可行性结论：✅ 可以做到，且 **App 一行都不用改**

三方取证（2026-12-01）：

| 项 | 结论 |
|---|---|
| **App 端** | New-MotoNav App（Android 8.3.x / iOS 0.16.0）**已有巡航入口**（"首页靠前的巡航入口"），开巡航即发 `#z,1`，关发 `#z,0` |
| **协议** | 巡航数据链全部已存在：`#p,frame,x,y,hdg,kmh`（GPS 位置 0.1m 分辨率 + 朝向 + 车速）、M 帧 type 1 矢量地图块（道路/绿地/水系多边形，手机米制坐标系）、电子眼/限速/安全提示指令 |
| **固件数据链** | parseMap（地图块索引）/parseRoute/MapState 全局（posX/posY/posHdg/posKmh/viewHdg/viewScale/mapTheme）**已随业务子集进固件**，只是没有渲染层 |
| **渲染原语** | halo **没有**折线/多边形原语，但开放逐行帧缓冲（`halo_row`/`halo_span`/`halo_blend`/`halo_clip_circle`）→ 自写软件光栅化（LVGL 版 drawMap 同样的做法） |
| **先例** | LVGL 版 v4.8~v7.6 已完整实现巡航（小地图 + 车速 + 电子眼 + 限速，巡航不画路线/红绿灯/终点），行为可逐条对照移植 |

## 3. "矢量路线缩略图"是什么（已在对话中出示效果图）

- **方案 A · 路线缩略图**：黑底 + 路线折线（routeX/routeY 已解到内存）+ 起终点标记 + 车头三角，**不画街区底图**。成本最低，适合导航页增强。
- **方案 B · 巡航小地图**：矢量道路线网（地图块要素）+ 车头朝向 + 车速 + "巡航"标记，地图随手头旋转/跟随。本计划主做 B。

## 4. 实现设计

新增 `main/ui/CruiseMap.h`（巡航页）+ `main/ui/MapRaster.h`（软件光栅化小工具）：

```
draw 侧逐行渲染（frame_task 内）：
  halo_clip_circle(233,233,233)          // 圆形裁剪
  黑底 halo_rect 全屏
  遍历 mapShow 要素（featOff/featNp/featCls）：
    道路（线）→ 逐段 DDA 直线，按 viewScale 定线宽，halo_span 填充
    绿地/水系（面）→ 扫线多边形填充（C2 再做，C1 先只画道路线网）
  路线（导航时）→ routeX/routeY 折线，route 色
  车头 → 蓝色三角（posHdg 旋转），手绘 span 或 HaloMask
  车速 → t20/n_dist 文本；"巡航"小字
update 侧：
  #z → cruiseOn；cruiseOn && !inNav → halo_nav_open(CRUISE_SCREEN)
  posFrame 变化 → viewHdg 平滑追 posHdg（复用源工程语义，简化版）
```

- 配色：纯黑底 + 灰色道路线网（AMOLED 夜骑省电、与现导航页风格一致）；夜间 `#n` 自动切换。
- 旋转：先做"北朝上 + 车头旋转"（简单）；"车头朝上 + 地图旋转"（cos/sin 全要素变换）留 C2 评估帧率后再决定。

## 5. 阶段计划（每阶段 AI 编译，用户烧录验收）

| 阶段 | 内容 | 验收 |
|---|---|---|
| **C0 通路** | `#z` 解析进 CommandReceiver（目前裁剪版没留）→ cruiseOn；CRUISE_SCREEN 骨架：黑底 + 车速 + "巡航"标记 + 状态点 | App 开巡航，屏上车速实时变化 |
| **C1 底图** | MapRaster.h 道路 polyline 光栅化 + 车头三角朝向 + 位置跟随 | 巡航时看到道路网随移动前进，车头转向 |
| **C2 打磨** | 绿地/水系面填充、导航页与巡航页互切回归、帧率实测、（可选）地图旋转朝向 | 完整巡航体验 + 性能数据 |

## 6. 风险表

| # | 风险 | 对策 |
|---|---|---|
| R1 | halo 无多边形原语，光栅化要自己写 | 只写"逐行扫描 + halo_span"约 100 行；面填充可后置 |
| R2 | 帧率：地图跟随每帧全屏 damage（434KB ≈ 理论 38fps @16MB/s） | C0 先测骨架帧率；道路要素按 bbox 裁剪，视野外不画 |
| R3 | App 巡航时是否持续发矢量块未实测（LVGL 版行为如此） | C0 真机验证，串口打印 M 帧到达计数 |
| R4 | 视角旋转（车头朝上）数学量大 | C1 先北朝上，C2 再评估 |

## 7. 待确认项（请逐条拍板）

1. **方案**：主做 B（巡航小地图），方案 A 缩略图作为导航页增强以后再说——同意吗？
2. **C1 底图范围**：先只画道路线网（不画绿地/水系面）够吗？还是 C1 就要面填充？
3. **配色**：黑底 + 灰路（夜骑省电风）为默认——同意吗？
4. **视角**：C1 先"北朝上 + 车头旋转"——同意吗？

确认后按 C0 开工。

---

## 8. 待确认项拍板（2026-12-01 用户确认）

1. 方案：**主做 B（巡航小地图）** ✅
2. C1 底图范围：**C1 就要面填充**（绿地/水系面与道路网同期做）✅
3. 配色：**黑底 + 灰路（夜骑省电风）为默认** ✅
4. 视角：**C1 先"北朝上 + 车头旋转"**（车头三角按 posHdg 旋转，地图不转）✅

## 9. C0 完成记录（2026-12-01 ✅ 编译通过，待烧录验收）

**意外顺利**：取证发现 `#z` 解析、type 1 矢量地图块 parseMap、路线/ghost 解析在 PLAN-005 裁剪时**全部已保留**在固件里——C0 只需补 UI 层：

| 改动 | 文件 | 内容 |
|---|---|---|
| 新增巡航页 | `main/ui/CruiseMap.h` | 黑底 + "巡航"标记（新字库 c_cn 34px，仅 2 字形 1.1KB）+ 车速大字（n_dist 72px，posKmh）+ km/h 小字 |
| 三态切页状态机 | `main/app_main.cpp` | want = !inNav→表盘 / inNav&&cruiseOn→CRUISE / inNav&&!cruiseOn→NAV；巡航↔导航互切走「back→home→open」 |
| #z,0 退出逻辑 | `CommandReceiver.h` | 关巡航时若为巡航独占状态（navDir=="S"&&navDist==0）则 inNav=false，真实导航帧会立即重开 |
| R3 取证日志 | `BulkReceiver.h` | 新矢量块到达时串口打印 `[map] M type1 id/parts/bytes`——验证 App 巡航时是否持续发底图块 |

**产物**：bin **852,112 B**（app 分区剩 82%）；`dist/merged_flash_motonav_halo.bin` **917,648 B**（@0x0）。

**C0 验收清单（烧录后）**：① App 开巡航 → 自动切到黑底"巡航"页；② 骑行/移动时车速实时变化；③ App 关巡航 → 自动回时钟页；④ 开巡航期间串口出现 `[map] M type1 ...`（R3 通过，C1 有底图数据可用）；⑤ 开导航仍正常切 NAV 页（回归）。

---

## 10. C1 完成记录（2026-12-01 ✅ 编译通过，待烧录验收）

**C0 真机验收通过**（用户确认：巡航切页/车速变化/串口 map 块日志均正常）。

**新增 `main/ui/MapRaster.h`（C1 核心，~200 行软件光栅化）**——语义逐条对照 LVGL 版 drawMapFrame/MapPrimitives.h：
- 投影（北朝上，拍板方案）：sx = 233 + sc·dx，sy = MAP_PY − sc·dy；predictPose 0.3s 预判 + 缩放按 1.2s 时间常数平滑（v3.7 同款公式）。
- 要素分类与 LVGL 完全一致：cls&0x80=面（0x7F==11 水系，其余绿地）；道路 c=cls&0x7F，线宽 roadW[6]={0,15,12,10,7,5}·wk（wk=sc/0.6，最小 2px）；文件序即绘制序（水面→绿地→细路→粗路）。
- 配色（拍板：黑底灰路夜骑）：水系 0x0A1826 / 绿地 0x0E1C10 / 道路按等级 0xB4B4B4→0x4E4E4E / 车头白填充黑描边（LVGL 默认四点箭头 {0,-13},{-10,10.5},{0,5},{10,10.5}，1.35 倍描边 pass + 填充 pass，按 posHdg 旋转）。
- halo 适配：无折线/多边形原语 → 自写逐行扫描：凸多边形行区间（quad+车头）、奇偶扫描线填充（面，缓存行交叉点排序）、胶囊线段（quad+两端圆头盘）；全部感知 band（hb.y/rows/x0/x1），圆屏裁剪内置（行内 x 区间直接收缩，不画圈外）。
- HaloView 融合：几何仿射（crTX/crTY）+ 颜色 halo_dim(v.a·256)，页面切换动画时地图随动缩放/平移/淡出。
- 块新鲜度：LVGL 要求 mapFrame==posFrame；放宽为「或 vectorAt 5s 内」（App 发块频率低于定位时的兜底）。

**CruiseMap.h 布局调整**：HUD（巡航/车速/km/h）上移到 y=60/170/206，避开车头位置 MAP_PY=262 的箭头区域。

**产物**：bin **856,912 B**（+4.8KB vs C0）；`dist/merged_flash_motonav_halo.bin` **922,448 B**。

**C1 验收清单**：① 开巡航看到灰色道路网（主干道亮、小路暗）；② 绿地/水系有暗色面填充；③ 移动时地图跟随、车头箭头按行进方向旋转；④ 转弯/变速时缩放平滑变化；⑤ 页面切换（开/关巡航）时地图随动画缩放淡入淡出；⑥ 导航页回归正常。

---

## 11. C1 真机反馈：地图未显示 + 排查日志版（2026-12-01）

**现象**：烧录 C1 后开巡航，屏幕仍是黑底+"巡航"+车速，无矢量底图。

**代码侧排查结论**（静态走查全部通过）：数据路由完整（#p→posFrame、'M'→handleBulk→type1 交换 mapShow→parseMap→vectorAt）；parseMap 的 featBox 序（minx,miny,maxx,maxy）与 MapRaster 裁剪一致；投影公式与 LVGL drawMapFrame 等价；halo band 机制正确（FaceClock 的 halo_roll_draw 同上下文已验证）。

**加三层排查日志（本版固件）**：
1. `BulkReceiver`：type1 块被拒收时打印 `[map] M type1 REJECT total/cap/parts/seq`；收齐解析后打印 `[map] type1 parsed: frame/posFrame/featN/ox/oy`。
2. `CruiseMap.cruise_update`：每秒打印 `[cruise] draw= mapValid= featN= mapFrame= posFrame= vecAge= posAge= pos= kmh= sc=`（门控全量状态快照）。
3. 屏上指示：巡航页无矢量数据时显示红字 `NO MAP`（不接串口也能发现）。

**版本号**：首页时钟下方新增编译时间戳（`__DATE__ __TIME__` 编译期常量，每次重编自动更新），防止烧错版本。

**产物**：bin 857,792 B；`dist/merged_flash_motonav_halo.bin` 923,328 B（@0x0）；另附 `dist/ota_data_initial.bin`（@0xe000，只补 App 时用）。

**判定表（烧录后看 [cruise] 行）**：
- posAge 持续增大 / posFrame=-1 → App 没发 #p（GPS 未定位或巡航未真正启动）
- 无 [map] M type1 行 → App 没发矢量块（需查 App 巡航地图下发条件）
- featN=0 → 块收到但解析为空（协议格式问题）
- draw=1 但屏幕黑 → MapRaster 绘制层 bug（再深入排查）

---

## 12. C1 方案转向：矢量 → 栅格（2026-12-01，已拍板并完成）

**关键取证（App 源码级）**：`MapGeo.encodeChunk`（type 1 矢量块编码）在全工程**零调用**——死代码；所有 `acceptChunk` 调用点全部 `type: TYPE_RASTER(3)`。**当前 App 只发 type 3 栅格底图（高德无字底图 2m/px，或卫星图带调色板）**，type 1 永远不会到来 → C1 矢量方案在当前 App 下无图可画。块触发与位置无关：巡航开始 + 首次 GPS 定位即发第一块（`needsMap = !haveChunk`），之后走出块中心 650m 才发下一块。

**用户拍板**：C1 改渲染 type 3 栅格底图；配色夜骑压暗；矢量道路网（MapRaster 矢量路径）保留降级备用。

**实现**：
1. 新增 `main/app/src/map/RasterDecoderHalo.h`：极简 type 3 解码（LVGL parseRasterLegacy 主路径，裁掉 VCE 轮廓/平滑瓦片/双缓冲/建筑携带），4bpp RLE → rasterBuf（16×16 宏块），支持 16 色调色板（卫星图）。
2. `BulkReceiver` type 3 分支：从"收下不画"改为 `parseRasterHalo` 解码，K ACK 语义不变；日志 `[ras] type3 parsed: frame/posFrame/WxH/pal`。
3. `MapRaster.h`：`cruRasOK` 门控（rasterFrame==posFrame 或 rasterAt 5s 内）；`crRasterBand()` 逐屏像素 16.16 定点采样（北朝上，HaloView 过渡 vS 一起缩放，圆屏裁剪内置）；夜骑调色板——卫星图 `halo_dim(自带的565转888, 110)`（LVGL nightOn 同款），无字底图固定夜骑色（底黑/路 0x8A8A8A/绿地 0x0E1C10/水 0x0A1826/屋顶 0x232323·0x3C3C3C）；`map_draw_band` 改为「栅格优先、矢量降级」，车头箭头抽成 `crPlayer()` 两路共用。
4. `[cruise]` 每秒快照补栅格状态（ras/rasFrame/rasAge）；屏上 NO MAP 指示继续有效。

**产物**：bin 859,552 B；`dist/merged_flash_motonav_halo.bin` 925,088 B（@0x0）。

**验收点**：① 开巡航（室外）→ 栅格底图出现（夜骑压暗色调）；② 原地不动也有图（第一块即发）；③ 移动时地图跟随、车头按朝向旋转；④ 走出 650m 自动换下一块；⑤ 切页动画地图随动；⑥ 串口 `[ras] type3 parsed` 行；⑦ 导航页回归。

---

## 13. 排查日志第 2 轮：日志判定（2026-12-01 用户日志分析）

**用户首份串口日志解读**：`#p` 正常（posFrame=14295、posAge 周期归零）；`rasFrame=-1`、`featN=0`、全程无任何 [map]/[ras] 行；但 BLE 有海量 `chr WRITE len=500`——数据到了 BLE 通道，却在 handleBulk 之前/之内静默消失。旧固件 type 3 的「新块/拒收」路径无日志（只有 type 1 有），无法定位。

**本轮全链路探针（第 16 轮编译）**：
1. `RxCB`：rxMsgTotal/rxBytesTotal 总量计数（不区分内容，判定 BLE 收没收到）。
2. `handleMessage`：`[rx] B n=`（歌词图片帧）、`[rx] unk d0=0x.. n=`（非 #/M/B 消息）。
3. `handleBulk`：`[map] M too short` / `[map] M bad type=` / **所有类型的 REJECT 都打日志**（含 cap，判定 mapInit 是否成功）/ type3 新块 `[ras] M type3 id= parts= bytes=`。
4. `[cruise]` 快照尾部追加 `rx=<条数>/<KB>`。

**判定表（烧录后）**：
- `rx` 计数不增长 → App 没发任何东西（isReady/map 流水线问题，查 App）
- rx 增长但无 [rx]/[ras] 行 → 500B 写全是 B 帧（歌词图片），App 确实没发 M 帧 → 查 App 地图流水线（canCapture/缓存）
- `[ras] M type3` 出现但无 parsed → 分片不齐（丢片/rxq 溢出），看 REJECT 与 got
- `[map] M type3 REJECT cap=0` → mapInit 的 ps_malloc 失败
- `[ras] type3 parsed` 出现 → 数据链全通，问题在渲染门控（cruRasOK）

**产物**：bin 859,824 B；`dist/merged_flash_motonav_halo.bin` 925,360 B（@0x0）。

---

## 14. 探针版判定（2026-12-01）：固件链全通，卡点在 App 侧地图流水线

用户烧录探针版（Compile 15:34:42，屏幕 15:36:22 确认）后日志：`rx=28/3KB→209/65KB` 持续增长（BLE 接收链 ✅）；所有 500B 大写全部是 `[rx] B`（歌词/通知位图帧），**零 M 帧、零 [map]/[ras] 行**——**App 在巡航时从未下发地图块**。固件渲染层就位，等数据即可。

**App 侧闸门（源码实证，MapFeeder.swift）**：
1. `enabled = Settings.mapOn`（:103）——设置→屏幕的「小地图」开关，默认 true（:235）。
2. `canCapture = renderingAvailable && applicationState == .active`（:99）——**App 必须前台活跃**才能截高德底图；后台/锁屏时只走缓存（useCachedMap/RouteMapCache），无缓存则 status="此处底图尚未缓存，保留已有地图；回前台补充"（:291-292），不发 M 帧。
3. `fetchChunk`（:441）→ `AmapSdkRaster.build`——需网络 + 高德 SDK 合规；失败 lastFetchFail 15s 重试。
4. 首次定位 needsMap=true（!haveChunk），前台即发第一块。

**给用户的核对清单**：小地图开关 / App 保持前台（屏幕亮、最前）/ 手机有网 / 底图来源=高德 / 观察 App 巡航页状态文字。

---

## 15. C1 验收反馈两症状修复（2026-12-01）：换图闪烁 + 底图锯齿

用户真机复测（按 §14 清单操作后）**地图显示成功**——App 闸门全部确认，M 帧正常下发。但两个观感问题：

### 症状与根因
1. **光标（车头）闪烁**：`parseRasterHalo` 入口先 `rasterValid=false`，再 memset+解码**直接写进正在显示的 rasterBuf**（无双缓冲，`rasterBackBuf` 只声明未分配）。每来一块，解码的几十 ms 内 `cruMapOK` 翻 false → 地图+车头整页消失（黑帧），解完又出现 → 周期性闪烁。叠加门控 `rasterFrame==posFrame || age<5000`：块间 >5s 也会整页熄灭。
2. **锯齿严重**：底图 2m/px、屏幕采样步长 ~1.2-1.4m/px（cruSc 0.38-0.85）→ 降采样 0.6-0.8 底图 px/屏 px，最近邻采样丢点 → 路缘阶梯状锯齿 + 平移时蠕动。

### 修复（第 17 轮编译）
1. **双缓冲**（RasterDecoderHalo.h + VectorMapReceiver.h）：`mapInit` 分配 `rasterBackBuf`（860KB PSRAM，余量充足）；解码写 back buf，全程不动 `rasterValid`（旧图继续显示），解完一次性交换指针+头部；无 back 缓冲时退回旧直写语义。
2. **双线性插值**（MapRaster.h crRasterBand 重写）：4 tap RGB 通道插值（16 级调色板是类别值，序号插值无意义）；`palLin`（正常 565 位域，插值用）/`palOut`（显示序 bswap，直写用）双调色板表；单色平坦区快速路径（黑底/水/绿地大片直查表）；正落整数栅格免插值。压暗顺带统一：卫星图 110 × vA（页面过渡亮度），无字底图也随 vA（原版漏了 vA）。
3. **门控放宽**：`cruRasOK = rasterValid`（App 下发的块总对准当前帧，旧块越界自然落黑底，比闪黑好）。
4. **车头移出地图门控**：`!cruMapOK` 时也画车头——定位在，箭头就在。

### 产物
bin **860,720 B**（上版 859,824）；`dist/merged_flash_motonav_halo.bin` **926,256 B**（@0x0）+ `ota_data_initial.bin`。

### 待验收
- 换块（~650m 移动触发）时地图无黑帧/闪烁。
- 道路边缘平滑（轻微柔化属正常——插值代价）。
- 若帧率明显下降（双线性 ~170K px × 4 tap），报观感，可做"高速降采样近似"降级。
