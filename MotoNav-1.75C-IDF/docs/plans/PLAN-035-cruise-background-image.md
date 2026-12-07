# PLAN-035 巡航仪表背景图替换为实拍风格夜景图

| | |
|---|---|
| **日期** | 2026-12-07 |
| **状态** | 已实施待验收（用户选项确认：全删几何装饰 + 裸 RGB565 数组；静态自检全过，未编译未烧录） |
| **级别** | B（新增图片资源生成链 + 巡航页绘制调整，无协议/状态机变更） |
| **台账** | T-034 |

## 1. 目标与验收

把巡航精简仪表（`drawCruiseDashboard()`）的纯黑底 + 代码绘制装饰，换成用户提供的 `background.png`（466×466 深蓝夜景公路 + 车尾 + 发光车道）。图片本身已有车和车道，所以删掉代码画的几何车模 / 5 条透视车道线 / 3 条横向刻度 / 左右弧光带，**只保留数据层**叠加在图片上。

验收：
- `#z,1` 巡航后整屏显示背景图（铺满圆屏），图上叠加：状态栏、车速 + 限速牌、超速红环、前方设施预警行、道路名牌、巡航里程/时长。
- 背景图静态一次贴图，不随每帧数据重绘而"重画车"，无撕裂/拖影。
- 各数据文字在图片对应亮度区域可读；其余表盘、导航、地图、BLE 无回归。
- 编译通过、烧录后效果符合预期（用户本地执行，助手不编译）。

## 2. 素材分析（已实测）

| 项 | 值 |
|---|---|
| 文件 | `C:\Users\hudejie\Downloads\background.png` |
| 尺寸 / 模式 | 466×466 / RGBA（alpha 全 255，完全不透明） |
| 与屏幕关系 | 与 466×466 圆屏同尺寸，可直接 0,0 铺满 |
| 裸 RGB565 | 434,312 B = 424.1 KiB（源码文本约 1.66 MB） |
| RLE 压缩（备选，未采用） | 73,672 pair / 221,016 B = 215.8 KiB，但每帧需解码 |
| 车速区 y50–145 | 亮度 11–19（很暗）→ 白字清晰 |
| 限速牌区 | 亮度 46 → 红白圆牌自带底色，清晰 |
| 预警行 y272 | 亮度 69（局部车尾灯 max 247）→ 青字对比偏弱，需加深色胶囊底 |
| 路名牌 y330 | 亮度 41 → 已有深色胶囊底，清晰 |
| 里程 y384 | 亮度 28 → 浅蓝字清晰 |

选择裸 RGB565：Flash 余量极充裕（app0 31.875 MiB，当前镜像约 3.6 MiB），一次 `draw16bitRGBBitmap` 直接把 Flash 数组刷进 framebuffer，无解码开销、无 PSRAM 占用（rodata 走 XIP），比 RLE 更适合静态背景。

## 3. 改动清单

### 3.1 新增生成脚本 `tools/cruise_bg.py`
- 输入：`background.png`（默认取用户给的路径，可用命令行参数覆盖）
- 转换：RGB888 → RGB565（`(r&0xF8)<<8 | (g&0xFC)<<3 | b>>3`），alpha 丢弃（实测全 255）
- 输出：
  - `main/app/resources/cruise_bg.h`：`extern const uint16_t cruiseBgPixels[];` + W/H 常量
  - `main/app/resources/cruise_bg.cpp`：`const uint16_t cruiseBgPixels[466*466] = {...};`
- 独立 TU（照 `cn_assets.cpp` 范式），避免 1.66 MB 初始化列表拖慢主编译单元。

### 3.2 编译链接入
- `main/CMakeLists.txt`：SRCS 加 `"app/resources/cruise_bg.cpp"`（紧跟 cn_assets.cpp）。
- `main/app/MotoNav.ino`：在 `resources/cn_assets.h` 附近 include `resources/cruise_bg.h`（纯声明，无 gfx 依赖，位置不敏感）。

### 3.3 巡航页绘制 `src/pages/NavigationPage.h` 的 `drawCruiseDashboard()`
- 首行 `gfx->fillScreen(C_BLACK)` → `gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t*>(cruiseBgPixels), 466, 466)`（GFX 接口要 `uint16_t*`，照 BrandMark 用法 const_cast）。
- 删除：左右 `arcBand`、`fillRingBand` 超速环之外的静态几何（5 条透视线、3 条横向刻度、几何车模）。
- 保留数据层：`drawStatus()`、`drawSpeedBlock(over)`、超速红环 `fillRingBand(0,1,228,233,C_RED)`、预警行、道路名牌、里程。
- 预警行加深色胶囊底（图片 y272 区域偏亮），提升青字对比；胶囊为每帧重绘的正常叠加，非局部擦除。
- 纯数据/位置调整，不改任何 BLE 命令、状态变量、导航分支。

## 4. 约束与风险

- **颜色**：一律 RGB565；颜色常量用 uint16_t。
- **架构**：每帧全清重绘——本方案先整屏贴图（等价于全清 + 内容），再叠数据，不引入"先擦后画"的局部擦除矩形（历史黑块 bug 根源）。
- **内存**：新增 424 KiB rodata 走 Flash XIP（非 PSRAM），不影响 `$MEM` 水位；app0 余量足够，16MB XIP 边界仍远未触及。
- **编译代价**：cruise_bg.cpp 约 1.66 MB 源码，单次编译稍慢，与 cn_assets.cpp 同量级。
- **合法图像数组取址**：GFX `draw16bitRGBBitmap` 签名要 `uint16_t*`，用 `const_cast` 转换 Flash 常量区指针，只读不写，安全。
- **素材可复现**：脚本从 PNG 重跑可重建数组，改图后重跑脚本即可。

## 5. 静态自检项

- [ ] cruise_bg.cpp 数组长度 = 466×466 = 217156
- [ ] RGB565 转换公式正确（高 5 位 R / 中 6 位 G / 低 5 位 B）
- [ ] CMakeLists SRCS 含 cruise_bg.cpp；MotoNav.ino include cruise_bg.h
- [ ] drawCruiseDashboard 贴图接口 const_cast 正确、坐标 0,0、尺寸 466×466
- [ ] 删除的几何装饰无残留引用；数据层全部保留
- [ ] 无局部擦除；无 24 位色；无新增 PSRAM 申请
- [ ] 未编译未烧录（用户约束），脚本可重跑复现

## 6. 换图迭代（14:04）

用户把源图放到项目内 `res/background.png`（466×466 RGBA 全不透明），替换原 Downloads 图。已把脚本默认源路径改为该文件，重跑脚本重新生成数组（217156 像素 / 424.1 KiB / cpp 1.79 MB，首/中/末像素与新图一致，无双逗号）。以后换图的操作指南见 `docs/HOWTO-更换巡航背景图.md`。
