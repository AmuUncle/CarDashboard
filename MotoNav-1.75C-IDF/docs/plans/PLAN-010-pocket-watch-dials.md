# PLAN-010 — 参考 electric-pocket-watch 扩充表盘（新增 3 款指针盘）

日期：2026-12-02 / 状态：**实施完成（待验收）**
任务：T-008（docs/TASKS.md）

## 一、目标与来源

参考 `F:\develop\workbench\esp32\S3\Validation\HaloCore` 同目录下的
`electric-pocket-watch-main`（LVGL 怀表，6 款表盘）的**视觉风格**，在现有
命令式 framebuffer 体系（非 LVGL，不能搬代码只搬设计）中新增 3 款指针表盘：

| 新增 ID | 名称 | 来源样式 | 特征 |
|---|---|---|---|
| 4 | `DIAL_ROMAN` | face_roman | 奶油色盘面 + 深棕罗马数字 XII~I，**6 点位小秒针副表盘**（主盘无秒针） |
| 5 | `DIAL_ARABIC` | face_arabic | 奶油色盘面 + 阿拉伯数字 1~12，**红色中央扫秒针** |
| 6 | `DIAL_BLACK` | face_black | 黑盘银壳风：黑底奶油大数字，外圈 5~60 分钟数字，银色细指针 |

现有 4 款（CLASSIC/DIGITAL/SPORT/SPEED）不动，总数 4 → **7**。

## 二、设计（沿用参考项目的"样式参数化"思想）

### 1. 一份模板派生三款：新增 `dials/DialPocket.h`

借鉴 `face_analog.c` 的 `analog_style_t` 结构，在 RGB565 体系里重建：

```cpp
namespace DialPocket {
struct Style {
  const char *const *numerals;   // 12 个数字串（从 12 点起）
  int   numInset;                // 数字距边缘内缩
  bool  subSeconds;              // 6 点位副秒盘 vs 中央秒针
  bool  minuteNumbers;           // 外圈 5..60 分钟数字
  // 调色板（RGB565）
  uint16_t dial, ink, accent, hand, secColor;
  float hourLen, minLen, secLen; // 针长（半径比例）
  float hourW,  minW,  secW;     // 针宽
};
inline void draw(const Style &s, bool valid, int h, int m, float sec);
inline void mini(const Style &s, int cx, int cy, float r);
}
```

- 盘面几何换算：参考项目 466px 直径 → 同屏直用；`SUB_R = 屏径/10`、
  `SUB_CY = CY + 0.19*直径`（6 点位副盘）。
- 绘制全部复用现有原语：`DialClassic::hand`（抗锯齿锥形针）、
  `aaDisc`（圆头/轴心）、`thickLine`、`printCentered`、`DialCommon::point`。
- 刻度：60 格分针刻度（5 的倍数加粗）+ 数字；BLACK 款外圈再加
  `60,5,10,...,55` 12 个小号分钟数字（参考项目同布局）。
- 罗马数字表：`XII I II III IIII V VI VII VIII IX X XI`（怀表用古典 IIII）。
- 顶部状态区沿用惯例：0°/6°/354° 三格刻度留空（与 DialClassic 一致，
  避免与状态层冲突）。
- 无效时间（未校时）：盘心显示 `--:--`。

### 2. 三款包装文件（极薄，各 ~15 行）

`DialRoman.h` / `DialArabic.h` / `DialBlack.h`：定义各自 `Style` 常量，
`draw/mini` 直接转发 `DialPocket`。调色板 RGB565 预先换算好
（如奶油盘 `0xF4EBD3 → 0xDEDB`、墨色 `0x2A2016 → 0x20C0`、
红秒针 `0xC62828 → 0x9812`、银针 `0xD9DCE0 → 0xDE7B`）。

### 3. 枚举与持久化

- `DeviceContext.h`：`DIAL_COUNT = 4 → 7`，追加三个枚举值。
- NVS `dialstyle` 键不变；加载处 `constrain` 用 `DIAL_COUNT-1` 自动覆盖新值。

### 4. 接线点（逐处列明）

| 文件 | 改动 |
|---|---|
| `HomePage.h` | include 3 个新头；`drawHomeClock` switch 加 3 个 case |
| `DialSettings.h` | `NAMES` 补 3 项；**布局重排**：7 行放不下 → `ROW_H 68→52`、`ROW_TOP 78→62`、`MINI_R 27→22`，底部提示移至 y=440 |
| `CommandReceiver.h` | 无需改——`#DIAL` 校验已用 `DIAL_COUNT`，范围自动扩到 0~6 |
| `Notifications.h` | 无需改——ACK 直接回 `dialStyle` 当前值 |
| iOS App | 侧栏表盘选择器如有 0~3 硬编码需同步（实施时检查 `ios/` 中 `DIAL` 相关代码） |

### 5. 不做什么（边界）

- 不引入 LVGL，不改刷新架构（每帧全清重绘保持不变）。
- 不搬 calendar / railroad / railroad-night 三款（信息密度低、与车机场景弱相关；
  罗马盘的副秒盘结构已覆盖"最想看"的怀表味，先验证 3 款，喜欢可再加）。
- 不改 BLE 协议格式，只自然扩大取值范围。

## 三、风险与自检

- **设置页 7 行溢出**：已按 466 高度重算行高（62 + 7×52 = 426 < 440），缩略图同步缩小。
- **性能**：三款均为指针盘，绘制量与 DialClassic 同级（罗马盘少一根中央秒针、
  Black 款多 12 个小数字），60fps 预算内。
- **RGB565**：调色板逐个换算并加注释；新文件纳入静态自检清单。
- **前向声明**：`dialStyleSet` 已有声明，新文件只调用已有符号，无新跨文件变量。

## 四、验收标准

1. 编译通过（用户本地 `idf.py -p COM3 flash monitor`）。
2. 首页点按循环 7 款；设置页 7 行列表点选生效，选中态正确。
3. 罗马盘：副秒盘逐秒扫动；阿拉伯盘：红色中央秒针平滑扫秒；
   Black 盘：外圈分钟数字完整、不被圆屏裁切。
4. BLE `#DIAL,4/5/6` 可切、ACK 回显正确；`#DIAL,9` 无效值回当前盘。
5. 断电重启后表盘选择保持（NVS）。

---

## 五、实施与验收记录

### 实施结果（12-02，完成）

| 文件 | 变更 | 规模 |
|---|---|---|
| `src/pages/dials/DialPocket.h` | 新增参数化指针盘模板（Style 结构体 + 通用 draw） | 新增 |
| `src/pages/dials/DialRoman.h` | 新增款 4：奶油盘 + 罗马数字 + 6 点位副秒盘 | 新增 |
| `src/pages/dials/DialArabic.h` | 新增款 5：奶油盘 + 红色中央秒针 | 新增 |
| `src/pages/dials/DialBlack.h` | 新增款 6：黑盘 + 外圈 5~60 分钟数字 | 新增 |
| `src/core/DeviceContext.h` | `DIAL_COUNT 4→7`，追加 `DIAL_ROMAN/ARABIC/BLACK` | 3 行 |
| `src/pages/dials/DialSettings.h` | 7 行重排：`ROW_TOP 78→62`、`ROW_H 68→52`、`MINI_R 27→22`、footer `412→440`；补 3 个 mini 预览 case | 布局参数 |
| `src/pages/HomePage.h` | 4 个 include + `drawHomeClock` switch 加 3 个 case | 7 行 |
| `src/core/CommandReceiver.h` | 无需改：`#DIAL` 校验已用 `DIAL_COUNT`，自然扩到 0~6（仅更新注释） | 0 |
| iOS App | 已核查：无 `DIAL` 硬编码引用，无需同步 | 0 |

设计要点（实施中确认）：
- **一份模板三款皮肤**：`DialPocket::Style` 承载数字表/字号/内缩/副秒盘/分钟数字/表壳环 + RGB565 调色板 + 针长针宽，三款薄包装只填 Style 常量。
- **绘制顺序**（关键，避免遮挡）：盘面 → 表壳环 → 刻度 → 分钟数字 → 主数字 → 副秒盘（盘底 + 刻度 + 秒针，位于时分针**之下**）→ 时分针 → 中心毂。
- **避免每帧堆分配**：`label()` 直走 `gfx->print(const char*)` 重载，不走 Arduino `String`（罗马盘 12 个数字 + 黑盘 12 个分钟数字，每帧 24 次 String 在 60fps 下会造成堆碎片）。
- **调色板换算留痕**：三个头文件内保留 24 位原色注释 + RGB565 换算值（如奶油盘 `0xF5EFE0 → 0xF7BC`、红秒针 `0xC62828 → 0x9812`）。
- 离线验证：`scripts/sim_pocket.py` 按同几何渲染三款 PNG，确认数字不重叠、黑盘外圈不被圆屏裁切、副盘不压 VI 标记。脚本保留可复用，临时图片已清理。

### 验收结论（12-02 15:46）

用户烧录验证：**7 款表盘全部可用，验收通过**。首页点按循环正常、设置页 7 行列表点选生效、新三款风格符合预期，T-008 关闭。

遗留可选项（未做，用户可按需追加）：electric-pocket-watch 的 calendar / railroad / railroad-night 三款信息密度低、与车机场景弱相关，未移植。若要继续扩，只需新增一个薄包装头 + 一行 switch case + 一行动画设置项，模板已铺好。
