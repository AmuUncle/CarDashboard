# PLAN-039 车速大字换成七段数码管字模

| 项 | 内容 |
|---|---|
| 编号 | PLAN-039 |
| 日期 | 2026-12-07 |
| 级别 | B（新增字模资源 + 改绘制，不动协议/状态机） |
| **状态** | 已实施（用户确认选型 + 指定 80px），静态自检通过，待烧录验收 |
| 关联 | PLAN-034 巡航精简仪表、PLAN-035 背景图、PLAN-038 超速红环 |

## 1. 问题

当前车速大字走 `printCentered(String(speedKmh), sx, y, size, color)`，底层是 GFX 内置 **5×7 点阵整数倍最近邻放大**（普通页 size=5、巡航页 size=8）。放大后是方块马赛克，即用户说的"像素风"。

用户选型确认：**七段数码管风格**（DSEG7 Classic Bold，SIL OFL 1.1 可商用）。

## 2. 技术验证（已实测）

| 项 | 结果 |
|---|---|
| 字体来源 | npm `dseg@0.46.0` 内 `DSEG7-Classic/DSEG7Classic-Bold.ttf`（23,040 B） |
| 授权 | SIL OFL 1.1，可商用；许可证已随字体落地 `tools/fonts/DSEG7-LICENSE.txt` |
| 等宽性 | 64px 字号：所有数字 bbox = 52×64、adv = 52px，**完美等宽**——数字跳动不左右晃 |
| 掩码兼容 | 4bit 灰阶中 88% 像素是 level 15（纯白），仅 12% 中间灰——硬边段码特性保住，不被抗锯齿柔化 |
| 字集 | `digits` = 0~9 共 10 字，够用；km/h 单位仍走原 GFX 点阵（DSEG7 无适配的小写字母） |
| 字模体积 | 约 10 字 × 52×64 × 4bit ≈ **2.1 KiB**（flash 余量充裕） |

## 3. 实施方案

### 3.1 生成字模
- `tools/cn.conf` 加一行：
  ```
  font spd64 DSEG7Classic-Bold.ttf 64 digits
  ```
- 跑 `python tools/cn_assets.py`，生成 `spd64` 字模（`cn_assets.{h,cpp}` 重生成，**cn24 中文全量字模不受影响**——脚本按 conf 逐行生成，两字号共存）。
- 预检查：字模数量 = 10、首/末 code = '0'/'9'、cpp 无双逗号。

### 3.2 绘制层
- 新增辅助（放 `CnText.h`，沿用现有 cnText 机制）：
  ```cpp
  // 七段数码管数字：等宽段码，居中；scale 用于适配不同页的车速字号
  void cnNumber(const CnFont &f, const char *s, int cx, int y, uint16_t color, float scale);
  ```
  内部逐字 `cnTextWidth` 测宽 → 按 adv 等宽定位 → 逐字 `cnText` 画（或直接整串 `cnText` align=1，因等宽结果一致）。
- 替换三处车速大字：
  | 位置 | 原调用 | 新调用 |
  |---|---|---|
  | `StatusWidgets.h` `drawSpeedBlock()` | `printCentered(String(speedKmh), sx, SPEED_Y, 5, ...)` | `cnNumber(spd64, ..., scale≈0.6)` |
  | `StatusWidgets.h` `drawSpeedBlockCruiseDashboard()` | `printCentered(String(speedKmh), sx, sy, 8, ...)` | `cnNumber(spd64, ..., scale≈0.94)` |
  | `DialDog.h` | `printCentered(speedText, CX, 366, 5, ...)` | 暂不动（独立表盘，先不动避免连锁） |

- **不动**：km/h 单位、限速牌数字（点阵小字够清晰，且 DSEG7 无适配字形）、所有中文、DEMO 数据逻辑。

### 3.3 坐标
- 车速字宽变化：原 5×7@size=5 每字 30px，新 spd64 scale≈0.6 每字约 31px——普通页宽度基本不变，Y 坐标不动。
- 巡航页原 size=8 每字 48px，新 scale≈0.94 每字约 49px——宽度基本不变。
- 实际 scale 以烧录后视觉为准，微调只改一个数。

## 4. 风险与对策

| 风险 | 对策 |
|---|---|
| 双字号共存冲突 | cn_assets.py 按 cn.conf 逐行生成不同 namespace，spd64 与 cn24 数组独立，无冲突 |
| 字模缺失字（如超速度显示负号） | digits 只含 0-9；`speedKmh<0` 时原代码直接 return，不受影响 |
| DSEG7 硬边在缩放后发虚 | scale 接近 1 使用（0.6/0.94），且 4bit 掩码下 88% 纯白像素，实测保住硬边 |
| 字模 Flash 占用 | 约 2.1 KiB，app0 31.875 MiB 余量充裕 |

## 5. 验收清单

- [ ] `spd64` 字模生成成功、cn24 中文字模未受影响
- [ ] 普通仪表页车速变七段数码管、无马赛克
- [ ] 巡航仪表页车速变七段数码管、无马赛克
- [ ] 数字跳动时宽度稳定（等宽、不左右晃）
- [ ] 超速时车速变红正常
- [ ] 中文路名/预警、km/h、限速牌显示无回归
- [ ] 静态自检通过；未编译未烧录（用户约束）

## 6. 实施记录（2026-12-07 17:07）

用户确认七段数码管选型，并指定**数字大小 80px**（方案原写 64px，改为 80px）。

**实际改动**：
- `tools/fonts/DSEG7Classic-Bold.ttf` + `DSEG7-LICENSE.txt`：从 npm `dseg@0.46.0` 取字体 + SIL OFL 1.1 许可证，已落地
- `tools/cn.conf`：加 `font spd80 DSEG7Classic-Bold.ttf 80 digits`
- `main/app/resources/cn_assets.{h,cpp}`：重跑脚本生成，spd80 = 10 字 / 19.5 KB，cn24 全量 1162.5 KB 不变
- `src/core/CnText.h`：加 `cnNumber()`（等宽数字居中封装，固定 align=1）
- `src/graphics/StatusWidgets.h`：
  - 巡航页 `drawSpeedBlockCruiseDashboard()`：`cnNumber(spd80, ..., 1.0f)` 真 80px（sy=150，高 81px，150~231 无其它元素）
  - 导航页 `drawSpeedBlock()`：`cnNumber(spd80, ..., 0.5f)` 字高约 40px——**与方案原打算不同**：该函数被导航页复用且图标区从 `ICON_TOP=120` 起，80px 原尺寸会压图标；用 0.5 缩放匹配原点阵尺寸，km/h 位置不动

**坐标验算（静态）**：
- 巡航页 80px 三位数宽 195px、居中 233 → x∈[135,330]，y=150 处圆内 x∈[15,451]，安全
- 导航页 0.5 缩放三位数宽 97.5px，有 cam 时 sx=200 → x∈[151,249]，限速牌 x∈[270,326] 不重叠；字底 y=90 < ICON_TOP=120，不压图标

**静态自检**：include 顺序（cn_assets.h/CnText.h 第 18/19 行早于 StatusWidgets.h 第 24 行）✓；spd80 codes=48~57、字形 10 个、adv 全 65px 等宽 ✓；无双逗号 ✓；snprintf 项目已广泛使用、Arduino.h 已引入 ✓；字模数据无语法错误 ✓

**未做**：未编译未烧录（用户约束），DialDog 表盘车速未换（独立表盘，避免连锁改动）。
