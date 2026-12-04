# PLAN-021 滑动换页单缓冲改造（T-019）

日期：2026-12-03
级别：B（修复回归 bug，涉及刷屏层与滑动层，不改视觉设计）

## 1. 现象与证据

T-018 之后真机反馈：**点按正常，上下/左右滑动换页完全无效**。

用户串口 `$STAT`：

```
STAT heap=76779/246619 psram=198844/4736792 uptime=471662 flushFrames=20 flushAvgMs=23
```

- PSRAM 总量 4,736,792 B ≈ 4.5 MB（不是 8 MB）
- 空闲仅 198,844 B ≈ 194 KB

原 `slidePrepare()` 每次向系统申请两块全屏缓冲：

```
2 × (466 × 466 × 2) = 868,624 B ≈ 848 KB
```

必然 `nullptr` → `slidePrepare` 返回 false → `dragMove` 直接 return → `dragging` 永远不成立。
`touchPoll` 的松开分支走 tap 路径，所以**点按完好、滑动全废**，与现象完全吻合。

T-018 新增的招财犬解码缓冲（373×324×2 = 236 KB，常驻 PSRAM）是压垮余量的最后一根草。

## 2. 方案

不再向系统要内存，改为**借用刷屏双缓冲的"另一块"**做旧画面备份，新页面直接画在当前画布上**原地合成**。

### 2.1 关键约束

`flushAsync()` 每帧执行 `fbCur ^= 1; gfx->setFramebuffer(fbBuf[fbCur])`，两块画布是轮换的：

- 若强制把画布切到 `fbBuf[0]`，拿到的可能是**上一帧**的陈旧内容；
- 若合成期间发生换块，`slideOld` 会被下一帧的绘制覆盖。

因此：

1. `slideNew = gfx->getFramebuffer()`（当前画布，就是屏幕最新画面）；
2. `slideOld =` 另一块（`slideNew == fbBuf[0] ? fbBuf[1] : fbBuf[0]`）；
3. 新增全局 `slideFbFixed`，滑动期间 `flushAsync()` **只推不换块**。

### 2.2 原地合成的安全性

合成时 `slideNew == fb`，源和目标同块：

| 方向 | 搬移 | 处理 |
|---|---|---|
| 横向 `dragSign>0` | 同一行内左移 | 源偏移 `W-p+a` 可能落在目标区间内 → 改用 `memmove` |
| 横向 `dragSign<0` | 同一行内右移 | 同上 → `memmove` |
| 纵向 | 跨行搬移（源行 = 目标行 ± (H-p)） | 行不重叠；`p==H` 时同址，统一 `memmove` |

### 2.3 信号量配平

`slideCompose()` 写画布前必须等上一帧推完（否则撕裂正在 DMA 的缓冲）：

```cpp
flushWait();                  // 消费 flushDone：等推完
xSemaphoreGive(flushDone);    // 归还"空闲"，供紧随的 flushAsync 消费
... 写 fb ...
flushAsync();                 // 内部再 take → 发 flushReq → 任务推完 give
```

每帧净 0 次计数变化，二值信号量语义不变。

### 2.4 招财犬内存

- `doganim::releaseBuf()` 新增；`bufferRef()` 暴露指针引用；
- `dogPageTick()` 在 `page != 8` 时调用 `dogPage.onLeave()`（靠 `started_` 幂等）：释放 236 KB + 复位相位；
- `DogPage::draw(ctx.preview)` **绝不分配**：缓冲在则画当前帧，不在则画 "DOG" 占位，避免滑动预渲染抢内存。

## 3. 改动清单

| 文件 | 改动 |
|---|---|
| `src/display/DisplayPipeline.h` | 新增 `bool slideFbFixed`；`flushAsync()` 在该标志下不换块 |
| `src/pages/PageNavigation.h` | `slidePrepare` 改借用 + 原地合成；`slideCompose` 加同步、`memcpy→memmove`；`slideCommit` 去掉冗余 memcpy；`slideCancel/dragAbort` 解锁画布；`dogPageTick` 接 `onLeave`；`dragMove` 加失败日志 |
| `src/core/DogAnim.h` | `bufferRef()` / `releaseBuf()` |
| `src/ui/pages/DogPage.h` | preview 分支不分配；新增 `onLeave()` |
| `src/pages/IncomingCall.h` | 松开时打印 `hold/gap` 诊断（`$LOG,2`） |

## 4. 风险与回退

- **`fastFlushOn=false`（无 `fbBuf[1]`）**：`slidePrepare` 直接返回 false，退回"只能点按"，与修复前行为一致，不崩。
- **滑动帧率**：受推屏 23 ms 限制 ≈ 43 fps（原地合成必须等推完），跟手仍流畅。
- **回退**：`slideFbFixed` 恒 false + 恢复 `slidePrepare` 原 malloc 版本即可。
- **画布锁死保护**：`dragAbort()` 无条件清 `slideFbFixed`，避免异常路径永久锁块。

## 5. 验收点

1. 主页上下滑 → G 仪表 / 招财犬页，跟手动画正常；
2. 左右滑 → 音乐 / 天气，正常；
3. 松手不过 30% → 弹回原页，无残留；
4. 各页点按功能不回归（切表盘 / 暂停 / G 仪表按钮 / 音乐按钮）；
5. 进招财犬页动画正常，离开后 `$STAT` 的 psram 应回升约 236 KB；
6. 串口无 `DRAG prep fail` 报错。

## 6. 拖影回归与修复（2026-12-03 17:45，T-021）

### 现象

烧录后滑动出现**满屏拖影**（画面像被反复叠加）。

### 根因

`slidePrepare` 里 `slideNew = gfx->getFramebuffer()`，`slideCompose` 里 `fb` 也是同一块内存：

```
fb == slideNew   （同一个 uint16_t*）
```

合成时既读 `slideNew`（新页）又写 `fb`，写入立刻抹掉新页数据。下一帧再从 `slideNew` 读，
拿到的是上一帧的混合结果 → **逐帧累积**，界面呈现满屏拖影。这是"单缓冲原地合成"方案的固有缺陷，
不是实现细节错误。

### 修复

`slideCompose()` 在 `flushWait()` 之后、取 `fb` 之前插入一行：

```cpp
renderPage(dragTarget, dragWeatherDetail);
```

每帧先把新页整屏重画一遍（`renderPage` 走 `preview=true`，无副作用），把上一帧的污染清零，
再做合成。污染不再跨帧累积。

- 内存：**0 新增**；
- 代价：滑动期间每帧多一次 `renderPage`。项目本来就是每帧全清重绘，表盘/仪表页无额外负担；
- 帧率：仍受推屏 23 ms 约束，预期 30~43 fps；
- 正确性：`p=full` 时新页占满全屏、旧页循环不执行，`slideCommit` 直接沿用该帧结果。

### 若仍有残留

说明单靠"每帧重建"仍不够（例如某页 `draw()` 未全屏清底），退路是：
临时向 PSRAM 申请一块 434 KB 作合成输出（当前空载 626 KB 可满足），用完即释放；
或在 `flushAsync` 侧直接以该块为推屏源，避免回拷。

## 7. 三缓冲改造（2026-12-03 17:52，T-022）

### 为什么每帧重建还有残影（代码级定位）

**缺陷 A：纵向逐行 memmove 无法感知跨行重叠。**

原纵向循环一行内同时决定"画新页还是画旧页"，逐行 `memmove`：

```cpp
bool isNew = dragSign > 0 ? y < p : y >= H - p;
if (isNew) {
  int sy = dragSign > 0 ? y + (H - p) : y - (H - p);
  memmove(row + xa, slideNew + sy * W + xa, (xb - xa) * 2);
```

`dragSign < 0`（新页从下方进入）时 `sy = y - (H - p)`。当 `p > H/2`：

```
H = 466, p = 300 → H - p = 166
y = 332 时 sy = 166
但第 166 行在 y = 166 那次迭代里已经被写入（当时是 sy = 0 的内容）
→ 读到的是"搬过去的结果"，不是原始新页
```

逐行 memmove 只保证**单行内**重叠正确，跨行完全不知道彼此的存在。

**缺陷 B：`fb` 与 `slideNew` 同块。**

合成既要读新页又要写输出，同块必然互相踩。T-021 的"每帧重建"只是把污染在帧边界清掉，
帧内（尤其纵向）的重叠依然存在。

### 改造

1. `DisplayPipeline.h` 新增 `uint16_t *flushSrcOverride`，`flushAsync()` 优先推它；
2. `PageNavigation.h` 新增 `slideOut`：滑动开始时 `heap_caps_malloc(434 KB)`，`memset` 清零
   （圆外不留未初始化像素），结束在 `slideTeardown()` 释放；
3. 三块职责分离：`slideOld`（旧页，只读）、`slideNew`（新页，只读）、`slideOut`（输出，只写）；
4. 纵向改为**两遍扫描**：先整块 `memmove` 把新页搬到位，再逐行画旧页——
   即使降级为原地合成，整块 memmove 也能正确处理重叠；
5. 旧页区边界修正为 `dragSign>0 ? [p,H) : [0,H-p)`（`p=H` 时为空区间）。

### 降级路径

`slideOut` 分配失败（导航中内存紧张）时不返回 false，退回"原地合成 + 每帧重建"：
滑动仍可用，仅重叠区可能轻微残影。`flushSrcOverride` 为 null 时 `flushAsync` 自动推画布块。

### 令牌配平

`slideTeardown()` 里 `flushWait()` 之后必须 `xSemaphoreGive(flushDone)`，
与 `slideCompose` 开头一致；否则空闲令牌被吃掉，后续 `flushAsync` 等到 3 秒超时
会触发 `saveAndRestart`。同时把 `flushSrc` 改回 `fbBuf[fbCur]`，避免悬空指针。

## 8. 验收记录（12-03 17:54）

用户烧录反馈：**"目前不存在拖影了"** → T-019 / T-021 / T-022 全部验收通过。

实测 `$MEM`（滑动结束后）：

```
MEM psram free=394916 total=4736248 largest=393216 minEver=198308
```

| 项 | 预期 | 实测 | 判定 |
|---|---|---|---|
| `minEver` | `640680 − 434312 = 206368`（滑动中三缓冲峰值） | 198308（再低 8060，临时小分配） | 说明 `slideOut` 确实分配过并已释放 |
| `free` | 若停在第 8 页：`640680 − 241704 = 398976` | 394916（再低 4060） | 与狗页解码缓冲吻合 |
| `free − largest` | ≈ 1700（零碎片） | 1700 | 无碎片累积 |

结论：**滑动缓冲无泄漏**（`slideTeardown` 三条出口都归还 434 KB），
差额 245,764 B 中 241,704 B 是招财犬解码缓冲（`373×324×2`），其余 4 KB 为临时小分配。
滑离第 8 页后 `dogPage.onLeave()` 归还该块，`free` 应回到 ~640,680。

### 已知边界：从第 8 页往外滑时 `slideOut` 分配会失败

拖拽开始时 `page` 仍为 8、`dogPageTick()` 因 `sliding` 提前返回，狗缓冲 241,704 B 尚未释放：

```
可用 394,916  <  需要 434,312   →  heap_caps_malloc 返回 null
```

于是该方向退回原地合成。T-022 的两遍扫描（纵向先整块 `memmove` 再画旧页、横向单行内
`memmove`）恰好使原地合成在数学上也正确，所以**不会出现残影**，只是没有三缓冲保证。
若要严格消除这条降级路径，可在 `slidePrepare()` 里对 `page==8 && target!=8` 先调
`dogPage.onLeave()` 回收 241,704 B（待评估，未实施）。


