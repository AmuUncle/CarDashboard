# PLAN-013 — 中文点阵字体工具链移植（PC 生成器 + 板端消费层）

- 任务编号：T-011（A级）
- 日期：2026-12-02
- 状态：方案待确认
- 参考实现：`F:/develop/workbench/esp32/S3/HaloWatch-IDF/tools/halo_assets.py` + `components/halo/src/halo_draw.cpp`

## 一、需求与边界（用户已明确）

| 项 | 决定 |
|---|---|
| PC 端 | **只移植生成脚本**（HaloWatch 的 `halo_assets.py`） |
| 板端 | **只写消费层**，不改现有表盘逻辑 |
| 中文字集 | **全量 `3500+symbols.txt`**（3517 汉字 + ASCII + 中文标点，实测 3728 唯一码点） |
| 图片 | **暂不做**（`icon/mask/image` 分支不移植） |
| 现有 UI | 零改动；新增 API 供后续按需调用 |

目标：建立一套「PC 预渲染 → C 数组 → 板端查表绘制」的中文字体管线，让项目具备显示中文的能力，但不主动把任何现有英文文案换成中文。

## 二、调研结论（决定方案的关键事实）

### 2.1 字体格式

Halo 字体是 **4bit 抗锯齿掩码**，不是矢量：

```
每个字符 → 独立位图（trim 掉空白边）+ 4bit 灰度（0..15）
HaloMask { w,h, ox,oy,adv, bits[], ext[] }
  bits: 每行 (w+1)/2 字节，左像素在高 4bit
  ext:  每行首/末非空列 → 绘制时跳过空白，无逐像素判断
HaloFont { size,line,ascent, count, codes[], glyphs[] }
  codes 升序 → 二分查找码点
```

PC 端用 Pillow + FreeType 按目标字号一次性渲染（带抗锯齿），板端只做「查表 + 混合」，零字体解析开销。

### 2.2 字节序：文字产物天然兼容（重要）

`halo_assets.py` 中 `do_image()` 有一行 `__builtin_bswap16` 适配 Halo 的大端 framebuffer，**但 `do_font()` 生成的掩码是纯 4bit 字节流，没有任何 bswap**。本项目只需文字 → 这条坑自动消失，产物可直接用。

板端混合用项目现有的 `blend565(dst, color, v*17)`（`ProgressRings.h:45`，标准小端 RGB565），抗锯齿边缘平滑。

### 2.3 字库 Flash 占用（实测 HaloWatch 生成产物）

| 字号 | bits | ext | glyphs+codes | 合计 |
|---|---|---|---|---|
| 24px | 913 KB | 162 KB | 627 KB | **≈ 1.66 MB** |
| 20px | 641 KB | 134 KB | 627 KB | ≈ 1.37 MB |

`glyphs/codes` 那 627 KB 是固定开销（3728 字 × 20B + 4B），与字号无关；字号越小 bits 越少。

本项目 `app0` 分区 **0x480000 = 4.5 MB**，当前固件 **1.1 MB**。

- 加一个 cn24 → 约 **2.8 MB**，余 1.7 MB ✓
- 加两个字号（24+20）→ 约 4.1 MB，余量仅 0.4 MB ✗ 不建议

**决策：只生成一个字号 `cn24`（1.66 MB），板端消费层支持 `scale` 缩放**（`mask_scaled` 双线性插值思路，从 Halo 精简），一个字号覆盖 12~36px 各级显示。需要其他字号时改配置一行重生成即可，但每加一个约 +1.4~1.7 MB。

### 2.4 构建接入

`main/CMakeLists.txt` 是**显式 SRCS 列表**（不是 glob）。新增 `cn_assets.cpp`（纯数据、不碰业务符号）需登记一行，与 GFX 库 .cpp 的处理方式相同，不违反单编译单元原则。

字体文件 `HarmonyOS_Sans_SC_Regular.ttf`（8.2 MB，OFL 授权）从 HaloWatch `tools/fonts/` 复制到本项目 `tools/fonts/`——仅构建期使用，**不进固件**。

## 三、方案设计

### 3.1 整体链路

```
tools/fonts/HarmonyOS_Sans_SC_Regular.ttf  +  tools/3500+symbols.txt
                    ↓  tools/cn_assets.py（PC，Pillow/FreeType 预渲染）
main/app/resources/cn_assets.cpp  ≈1.66MB（C 数组）
main/app/resources/cn_assets.h    （extern 声明）
                    ↓  编译进 app0
src/core/CnText.h  （板端消费层：UTF-8 解析 + 二分查表 + 掩码混合）
                    ↓
业务代码按需调用  cnText("中文", x, y, color)
```

### 3.2 PC 端：`tools/cn_assets.py`

从 `halo_assets.py` 复制并精简：

- **保留**：`SETS`（含 `cn3500`）、`_load_cn_symbols()`、`q4/q4`、`pack4`、`render_glyph`、`trim`、`Out`、`do_font`、`font_path`、`set_axes`、`main()` 的 `font` 分支。
- **删除**：`do_icon` / `mask_out` / `load_png` / `do_image` 及 `icon/mask/image` 分支（用户不要图片）。
- **改路径**：`ROOT = 本项目根`，`FONTS = ROOT/tools/fonts`，输出 `main/app/resources/cn_assets.{h,cpp}`。
- **配置**：新建 `tools/cn.conf`，一行：
  ```
  font cn24 HarmonyOS_Sans_SC_Regular.ttf 24 latin punct cn3500
  ```
- 生成时打印缺字提示（FreeType 无字形的字跳过），预期 3728 字基本齐全。

### 3.3 板端消费层：`src/core/CnText.h`

从 `halo_draw.cpp` 精简出纯文字路径（**不含** Halo 的脏矩形体系、bswap16、Paint LUT 抖动、subpixel）：

| 函数 | 来源 | 说明 |
|---|---|---|
| `struct CnMask/CnFont` | `Halo.h` 原样 | 字段与生成产物一一对应 |
| `cnNib()` | `nib()` | 取 4bit 掩码值 |
| `cnUtf8Next()` | `halo_utf8_next()` | UTF-8 逐码点解析 |
| `cnGlyph()` | `halo_glyph()` | `codes[]` 二分查找，返回 nullptr 表示缺字 |
| `cnTextWidth()` | `halo_text_width()` | 文本宽度（用于居中/右对齐） |
| `cnText()` | `halo_text()` 精简 | 核心绘制；align 0=左/1=居中/2=右；scale 缩放 |
| `cnMask()` | `mask_1x` + `mask_scaled` 精简 | 单字形绘制（内部） |

`cnText()` 绘制核心（scale=1 路径）：

```cpp
uint16_t *fb = gfx->getFramebuffer();
const int W = gfx->width(), H = gfx->height();
// 遍历字形 → ext 指示的非空行区间 → nib 取 0..15
// v==15 直接写 color；0<v<15 走 blend565(fb[i], color, v*17)
// 屏幕裁剪：x/y 越界钳制，与现有 aaDisc/arcBand 一致
```

引擎特性保留：UTF-8 缺字静默跳过（不崩溃）、`scale` 双线性缩放、`spacing` 字距、`align` 三种对齐。

**不保留**：Halo 的 `halo_subpixel`（亚像素垂直平滑）、`bg` 纯色底快速路径、`halo_text_arc`（弧形文字）——这三项目前无需求，后续可按需加回。

### 3.4 构建接入

`main/CMakeLists.txt` 的 `SRCS` 增加一行：
```
"app/resources/cn_assets.cpp"
```

`MotoNav.ino` 的 include 链**不主动引入** `CnText.h`（避免无谓编译开销）；哪个页面要用中文，就在那个头里 `#include "core/CnText.h"`。

## 四、API 定义（给后续业务用）

```cpp
// src/core/CnText.h
extern const CnFont cn24;                       // 24px 全量中文字体

int  cnTextWidth(const char *utf8, int spacing = 0);  // 文字像素宽度
void cnText(const char *utf8, int x, int y, uint16_t color,
            int align = 0, float scale = 1.f, int spacing = 0);
// x/y = 行左上角（align=0）/ 水平锚点（align=1 居中、2 右对齐）
// scale：1 = 原始 24px；0.5 = 12px；1.5 = 36px（双线性）
```

用法示例（本次不接入）：
```cpp
#include "core/CnText.h"
cnText("表盘样式", CX, 30, C_WHITE, 1, 0.75f);   // 居中，18px 显示
```

## 五、改动清单

| 文件 | 变更 | 备注 |
|---|---|---|
| `tools/cn_assets.py` | 新增（从 halo_assets.py 精简） | PC 生成器 |
| `tools/cn.conf` | 新增（1 行字体配置） | |
| `tools/fonts/HarmonyOS_Sans_SC_Regular.ttf` | 复制（8.2MB，构建期） | 不进固件 |
| `tools/3500+symbols.txt` | 复制（11KB） | 字集 |
| `main/app/resources/cn_assets.h/.cpp` | **脚本生成** | ≈1.66MB C 数组 |
| `main/app/src/core/CnText.h` | 新增 | 板端消费层 |
| `main/CMakeLists.txt` | SRCS +1 行 | 登记 cn_assets.cpp |
| `TASKS.md` / 方案文档 / 流水日志 | 收尾 | 流程规范 |

**不改动**：任何现有表盘、页面、`DeviceContext`、`HomePage`、`DialSettings`、iOS 侧。

## 六、验收方案

工具链交付的验收分两层：

1. **生成层**：本机执行 `python tools/cn_assets.py`，确认输出 `cn_assets.cpp` 约 1.6~1.8 MB，无缺字提示（或列出缺字），预览 PNG 中文清晰。
2. **显示层**：需要一个可见的调用点。两个选项——
   - **A（推荐，改动最小）**：在设置页标题下方临时加一行 `cnText("表盘样式", ...)`，烧录后能看到中文即验通过；验完保留或删除由用户定。
   - **B（零 UI 改动）**：通过 BLE 命令加一个临时分支 `#CN,<utf8>`，收到后显示在首页中央；验完删除。
   
   用户确认时选 A 或 B；默认按 A 执行。

## 七、风险与边界

- **Flash 占用**：单字号 1.66 MB，固件 1.1→2.8 MB，app0 4.5 MB 余 1.7 MB。OTA 槽每个 4.5 MB，同样够。
- **RAM**：字库全在 Flash（`static const`），不入 RAM；消费层只有 64 个字形指针的栈数组（512 B）。
- **缺字**：`3500+symbols.txt` 不含生僻字/ emoji；动态导航路名若含生僻字会静默跳过（显示空白），这是字集边界，非 bug。
- **字号单一**：只有一个 24px 字号，靠 scale 缩放；放大到 2x 以上会有插值模糊，需要更大字号时重生成（+1.4~1.7 MB）。
- **编译时间**：`cn_assets.cpp` 约 1.7 MB C 数组，首次编译比现在慢，但只编一次（后续增量编译快）。
- **与现有字体并存**：本次是**新增**一套 API，GFX 内置 5×7 字体照旧可用，两边互不影响。

## 八、实施顺序

1. 复制脚本/字集/字体到 `tools/`，精简脚本 + 写 `cn.conf`。
2. 本机跑生成脚本，核验产物大小与预览图（**助手可做**，不需要烧录）。
3. 写板端 `CnText.h`（消费层）。
4. 登记 `CMakeLists.txt` + 按验收方案加一个可见调用点。
5. 静态自检 → 交用户烧录验收。

---

## 九、实施记录（12-03 09:20，待验收）

### 9.1 实际改动清单

| 文件 | 变更 | 规模 |
|---|---|---|
| `tools/cn_assets.py` | 新增，从 halo_assets.py 精简（删 icon/mask/image 与可变字体轴/自动下载，输出类型改 CnMask/CnFont） | 190 行 |
| `tools/cn.conf` | 新增：`font cn24 HarmonyOS_Sans_SC_Regular.ttf 24 latin punct cn3500` | 1 行 |
| `tools/fonts/HarmonyOS_Sans_SC_Regular.ttf` | 从 HaloWatch 复制（8.2MB，仅构建期） | 不进固件 |
| `tools/3500+symbols.txt` | 从 HaloWatch 复制 | 11KB |
| `main/app/resources/cn_assets.h/.cpp` | **脚本生成**：3732 字形，bits 935412B + ext 165456B + codes 14928B + glyphs 74640B | **Flash ≈1.14MB**（比方案预估的 1.66MB 小——glyphs 占用此前高估） |
| `main/app/src/core/CnFontDefs.h` | 新增：CnMask/CnFont 纯结构（供独立编译单元 cn_assets.cpp 使用） | 20 行 |
| `main/app/src/core/CnText.h` | 新增：cnNib/cnUtf8Next/cnGlyph(二分)/cnTextWidth/cnBlend/cnPut/cnMask1x/cnMaskScaled(双线性)/cnText/cnTextCentered | 180 行 |
| `main/CMakeLists.txt` | SRCS 登记 `app/resources/cn_assets.cpp` | +3 行 |
| `main/app/src/pages/dials/DialSettings.h` | 验收点（方案A）：标题上方 `cnText(cn24, "表盘样式", CX, 12, 0x9536, 1, 0.5f)`，12px 居中 | +2 行 |

### 9.2 实施中的两处设计修正

1. **结构定义从 CnText.h 拆出独立 `CnFontDefs.h`**：cn_assets.cpp 是独立编译单元，只允许 include 纯结构头；CnText.h 的绘制函数引用 DeviceContext.h 的全局 `gfx`，独立 TU include 它会造成全局变量重复定义。生成脚本的 include 相应改为 `core/CnFontDefs.h`。
2. **混合函数命名 `cnBlend` 不复用现有 `blend565`**：后者在 ProgressRings.h 定义（static inline），同编译单元重复定义会编译错；且不依赖 FunctionDeclarations.h 的声明顺序，防御 include 顺序敏感问题。

### 9.3 静态自检

- RGB565：cnText 全程 uint16_t 实色 + cnBlend，无 24 位色 ✓
- 宏名冲突：无新颜色常量（设置页验收行用既有字面量 0x9536），函数全 cn 前缀，全项目无冲突 ✓
- 每帧堆分配：无 String/malloc/new，字模指针栈数组 64×4B ✓
- include 顺序：DialSettings.h（HomePage.h 链内，DeviceContext.h 之后）才 include CnText.h ✓
- 数据一致性（Python 校验）：codes 3732 == glyphs 3732；最大 bits 偏移 935268 < 935412、ext 165420 < 165456 全部合法 ✓；bits/ext 数量与 HaloWatch 参考 cn24 **完全一致**（字节级对齐参考实现）
- 缺字：仅全角空格 U+3000 无字形被跳过（预期，空白字符无意义）✓
- 字形预览 `tools/preview/font_cn24.png` 人工核验：ASCII/汉字/标点清晰、抗锯齿自然 ✓
- UTF-8 解码带截断保护（续字节非法返回 '?'，不越界）✓

### 9.4 验收步骤（用户）

1. 烧录（编译会明显变慢一次，cn_assets.cpp 4.5MB 源码首次编译）。
2. 进表盘设置页 → 标题 "DIAL STYLE" 上方应显示居中的灰色小字 **「表盘样式」**（12px，抗锯齿平滑，与位图字体观感明显不同）。
3. 中文显示正常即 T-011 验收通过；验收行保留或删除由用户定（删除不影响工具链）。

### 9.5 已知边界

- 字号只有 24px 一种，scale 0.5~1.5 覆盖 12~36px；>1.5 倍明显发虚。
- 生僻字/emoji 不在字集（3500 常用字 + ASCII + 中文标点），缺字静默跳过。
- Flash：固件 1.1MB + 字库 1.14MB ≈ 2.25MB，app0 4.5MB 余 2.2MB；再全量加一个字号余量就紧张了。

---

## 十、验收结论（12-03 14:06）

用户确认工具链通过，T-011 关闭。

原方案 §9.4 的验收点「设置页标题上方中文『表盘样式』」已随 T-012 移除表盘设置页而不复存在；实际验收由 T-012 字体展示页完成——cn24 中文五档（12/18/24/30/36px）烧录显示正常，用户 14:05 验收「文字展示没问题」，14:06 明确确认工具链通过。生成产物、数据结构、板端消费层均未因 T-012 改动。
