# PLAN-073 · ui::Painter 增加带透明度的填充图元 API

| 项 | 内容 |
|---|---|
| 编号 | PLAN-073 |
| 关联任务 | T-096 |
| 级别 | B（公共 API 扩展，向后兼容；改 2 个文件） |
| 状态 | 已实施，待用户验收 |
| 日期 | 2026-12-11 |

## 一、背景与目标

PLAN-072/T-095 给巡航天气卡片加半透明背景时，是在 `NavigationPage.h::drawCruiseWeather()` 里**手写**了一段逐像素 `blend565` + 圆角判定（约 16 行）。项目里 `needle`/`aaNeedle`（Painter.h:105/147）也各自手写了逐像素混合。半透明底板是高频需求（卡片、遮罩、胶囊），值得收进 `ui::Painter` 统一封装。

**目标**：给 `Painter` 的 5 个填充图元加一个可选的 `alpha` 尾参数，老调用零改动、零性能损失；`alpha<255` 时逐像素混合，`alpha>=255` 走 GFX 原生快路径。并把天气卡片的手写混合代码改用新 API 验证。

## 二、用户决策记录（2026-12-11 16:24）

| 决策点 | 用户选择 |
|---|---|
| API 形态 | **现有方法加默认 `alpha` 参数**（非新增 `*Alpha` 方法） |
| 覆盖范围 | **填充类 5 个**：`fillRect` / `fillRoundRect` / `fillRoundRectCenter` / `disc` / `fillEllipse` |
| 天气卡片 | **顺带简化**：手写混合代码改用新 API |

未纳入本次范围（保留为后续按需扩展）：描边类 `rect`/`roundRect`/`circle`/`ellipse`/`line`、`text`/`cnText` 的透明度；离屏画布的半透明支持（见 §七）。

## 三、API 设计

### 3.1 签名（Painter.h，均加尾参数 `int alpha = 255`）

```cpp
void fillRect           (int x, int y, int w, int h,           uint16_t c, int alpha = 255);
void fillRoundRect      (int x, int y, int w, int h, int r,     uint16_t c, int alpha = 255);
void fillRoundRectCenter(int cx,int cy,int w,int h,int r,       uint16_t c, int alpha = 255);
void disc               (int cx,int cy,int r,                   uint16_t c, int alpha = 255);
void fillEllipse        (int cx,int cy,int rx,int ry,           uint16_t c, int alpha = 255);
```

### 3.2 参数语义

| alpha | 行为 |
|---|---|
| `<= 0` | 完全透明，不画（直接 return） |
| `0 < alpha < 255` | 逐像素 `blend565(px, c, alpha)`——与项目 `blend565` 语义一致：**越大越不透明** |
| `>= 255` | 不透明，走原 GFX 原生 `g_->fillXXX()`（快路径，与改动前逐字节等价） |

默认值 255 保证**所有现有调用零改动、零行为变化、零性能开销**。

### 3.3 调用示例

```cpp
ui::Painter painter(gfx);
painter.fillRoundRectCenter(380, 233, 100, 56, 6, RGB565(16,17,19), 140);  // 半透明天气底板
painter.fillRect(10, 10, 50, 30, C_BLACK, 96);                             // 半透明矩形
painter.disc(CX, CY, 20, C_WHITE, 180);                                    // 半透明圆
```

## 四、实现设计

### 4.1 统一私有辅助 `blendFill_`（模板 + 判定 lambda）

放在 `private:` 区（Painter.h 末尾 `g_` 之前）：

```cpp
// 逐像素混合填充：遍历 [x0,x1]×[y0,y1]，对满足 inside(x,y) 的像素做 blend565(px,c,alpha)。
// 返回 true=已完成混合；false=无 framebuffer，调用方须降级为不透明原生填充。
template <typename Inside>
bool blendFill_(int x0, int y0, int x1, int y1, uint16_t c, int alpha, Inside inside) {
  uint16_t *fb = gfx->getFramebuffer();   // Arduino_Canvas 成员，同 needle/aaNeedle
  if (!fb) return false;
  x0 = x0 < 0 ? 0 : x0;  y0 = y0 < 0 ? 0 : y0;
  x1 = x1 > LCD_WIDTH - 1  ? LCD_WIDTH  - 1 : x1;
  y1 = y1 > LCD_HEIGHT - 1 ? LCD_HEIGHT - 1 : y1;
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x)
      if (inside(x, y)) {
        uint16_t &px = fb[y * LCD_WIDTH + x];
        px = blend565(px, c, alpha);
      }
  return true;
}
```

要点：
- **五个方法共用一套遍历**，各图元只提供形内判定 lambda，避免复制粘贴。
- 帧缓冲索引 `fb[y*LCD_WIDTH+x]` 与本文件 `needle`/`aaNeedle`、`NavigationPage.h::drawCruiseExitDialog` 完全一致。
- 边界裁剪防止画布外越界写。
- 返回 bool 让调用方决定降级，无 fb 时行为正确（不透明）而非静默丢失。

### 4.2 各图元实现骨架

统一结构（以 `fillRoundRectCenter` 为例）：

```cpp
void fillRoundRectCenter(int cx,int cy,int w,int h,int r,uint16_t c,int alpha=255) {
  if (alpha <= 0) return;
  const int x = cx - w/2, y = cy - h/2;
  if (alpha < 255 && blendFill_(x, y, x+w-1, y+h-1, c, alpha,
      [x,y,w,h,r](int px,int py) {
        const int nx = px < x+r ? x+r : (px > x+w-1-r ? x+w-1-r : px);
        const int ny = py < y+r ? y+r : (py > y+h-1-r ? y+h-1-r : py);
        const int dx = px-nx, dy = py-ny;
        return dx*dx + dy*dy <= r*r;
      })) return;
  g_->fillRoundRect(x, y, w, h, r, c);   // alpha>=255 或无 fb 降级
}
```

其余四个（同结构，只换判定与退化调用）：

| 方法 | 遍历边界 | 形内判定 `inside(px,py)` | 降级/原生调用 |
|---|---|---|---|
| `fillRect` | `x..x+w-1`, `y..y+h-1` | `return true;` | `g_->fillRect(x,y,w,h,c)` |
| `fillRoundRect` | `x..x+w-1`, `y..y+h-1` | 同 `fillRoundRectCenter` 的 clamp 圆角判定 | `g_->fillRoundRect(x,y,w,h,r,c)` |
| `fillRoundRectCenter` | 换算 `x=cx-w/2,y=cy-h/2` | clamp 圆角判定 | `g_->fillRoundRect(x,y,w,h,r,c)` |
| `disc` | `cx-r..cx+r`, `cy-r..cy+r` | `(px-cx)²+(py-cy)² <= r²` | `g_->fillCircle(cx,cy,r,c)` |
| `fillEllipse` | `cx-rx..cx+rx`, `cy-ry..cy+ry` | `dx²/rx²+dy²/ry² <= 1`（dx=px-cx, dy=py-cy） | `g_->fillEllipse(cx,cy,rx,ry,c)` |

**圆角判定**沿用 PLAN-072 已验证的 clamp 法（最近点钳到内矩形 + 距离判断），几何与 GFX 实心圆角一致。
**圆/椭圆判定**用几何距离，与 GFX 中点画圆算法在边缘 1px 内可能有差异——半透明底板场景可接受，不追求逐像素等同 GFX。

### 4.3 天气卡片简化（NavigationPage.h）

`drawCruiseWeather()` 内删除手写逐像素混合整段（`bgAlpha`/`x0..y1`/`fb`/双层 for/if/混合，约 16 行），替换为一句：

```cpp
ui::Painter painter(gfx);
painter.fillRoundRectCenter(sx, sy, w, h, r, RGB565(16, 17, 19), 140);  // 半透明背景
painter.roundRectCenter(sx, sy, w, h, r, RGB565(60, 60, 60));           // 实色边框（不变）
```

- 混合顺序与原手写代码完全一致（`blend565(px, 深色, 140)`），**视觉零变化**。
- 圆角判定同为 clamp 法，几何一致。
- 图标/温度/度数圈/`wxHave` 守卫/位置尺寸/两布局调用点均不变。
- 删掉局部 `bgAlpha` 常量，透明度直接写在调用处（140）。

## 五、改动清单

| 文件 | 改动 |
|---|---|
| `src/ui/Painter.h` | 5 个填充方法签名加 `int alpha=255` + 各自实现；`private:` 加 `blendFill_` 模板辅助；类头注释补一句 alpha 语义 |
| `src/pages/NavigationPage.h` | `drawCruiseWeather()` 手写混合段 → 一句 `fillRoundRectCenter(...,140)` |

零新增文件；零协议/iOS/CMake/pbxproj 改动；零新增跨 TU 全局符号。

## 六、静态自检清单（已执行）

- [x] 5 个方法签名均带默认 `alpha=255`，现有调用点无需改动即可编译
- [x] `alpha<=0` 直接 return；`alpha>=255` 走 GFX 原生；`0<alpha<255` 走混合
- [x] `blendFill_` 为 private 模板、类内定义（C++ 类作用域：成员函数体可见后声明成员，顺序合法）；lambda 捕获列表正确
- [x] 帧缓冲索引 `fb[y*LCD_WIDTH+x]` 与 `needle`/`aaNeedle` 一致；边界裁剪到 `[0, LCD_WIDTH/HEIGHT-1]`
- [x] 无 fb 时返回 false 且调用方降级为不透明原生填充
- [x] `fillRoundRectCenter` 的 clamp 圆角判定与 PLAN-072 手写版几何一致；天气卡片视觉零变化
- [x] 颜色全部 RGB565；无局部擦除、无堆分配；括号 Painter.h 60/60、NavigationPage.h 33/33 平衡；`git diff --check` 干净
- [x] **不编译、不烧录**（用户铁律）

## 六.1 实施记录（2026-12-11 16:28）

用户确认后实施，**仅改 2 个文件**：

1. `src/ui/Painter.h`（+77/-2）：
   - `disc` / `fillEllipse` / `fillRect` / `fillRoundRect` / `fillRoundRectCenter` 五方法签名加 `int alpha=255`，各自实现三分支（不画 / 混合 / 原生）。
   - `private:` 新增模板 `blendFill_(x0,y0,x1,y1,c,alpha,inside)`：取全局 gfx fb、边界裁剪、逐像素 `::blend565`、返回 bool 供降级。
   - 类头注释补 alpha 语义说明。
2. `src/pages/NavigationPage.h`（+2/-15）：`drawCruiseWeather()` 删手写逐像素混合段，改为一句 `painter.fillRoundRectCenter(...,140)`。

**注意**：实施时发现 `drawCruiseWeather()` 的 `sy` 已由用户在会话间手动从 233 改为 293，本次只替换混合代码段、未改动坐标（用户的手调位置保留）。

未编译未烧录；待用户 build + flash 按 §八五项验收。

## 七、已知边界与限制

1. **离屏画布**：`getFramebuffer()` 是 `Arduino_Canvas` 成员，`Arduino_GFX*` 基类没有——与 `needle`/`aaNeedle` 相同，alpha 绘制固定走全局 `gfx` 的 framebuffer。若 Painter 构造时传入离屏画布，半透明填充会写到全局画布（不透明模式 `alpha=255` 不受影响，仍走 `g_->fillXXX`）。本轮不解决，方案文档中标注。
2. **无抗锯齿边缘**：半透明图元用整数像素形内判定，边缘无覆盖率混合；底板/遮罩场景可接受，观感敏感的细图形请用现有 `aaCircle`/`aaNeedle`。
3. **圆/椭圆边缘**：几何判定与 GFX 中点算法可能有 1px 差异，非精确等同。

## 八、验收清单（用户 build + flash 后）

1. 现有界面（不传 alpha 的调用）显示与改动前完全一致——默认参数零回归。
2. 天气卡片半透明背景视觉与改动前手写版一致（透出底图、边框清晰、图标温度可读）。
3. 临时在某处试调 `alpha=96` / `alpha=200`，半透明程度随数值单调变化；`alpha=0` 不画、`alpha=255` 完全不透明。
4. `fillRect`/`fillRoundRect`/`disc`/`fillEllipse` 各传一个 <255 的 alpha，均能正常混合、无残影、无越界。
5. 每帧全清重绘下无累积叠加（同一位置反复绘制不会越来越不透明）。
