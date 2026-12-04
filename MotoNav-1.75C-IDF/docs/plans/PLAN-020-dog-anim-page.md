> **已作废（2026-12-03 18:40）**：用户决定整体移除 page8 招财犬功能，本文所有实施内容（DogPage.h / DogAnim.h / dog_frames 资源 / 七页环 / MAX_PAGES=10）已全部回退删除。保留本文仅作历史记录，勿按此文档恢复。

# PLAN-020 招财犬动画页（page8）

- 级别：A（新资源链路 + 新页面 + 导航扩展 + CMake 变更）
- 日期：2026-12-03
- 状态：待验收（改动与静态校验已完成；编译/烧录由用户本地执行）
- 触发：用户 12-03「ffat 那批 24 帧怎么改，给个降帧方案」→ 实测后改为「不降帧、改编码」→ 用户拍板三点：
  ① 新增独立页面 ② 24 帧全保留 ③ 填黑底

## 1. 诉求与结论

原素材 `解包资源/小财犬/images/img_arr_0000_00..23.png` 共 24 帧 RGBA 388×331，
原计划「闲置 ffat + PSRAM 运行时加载」，但 T-017 已删 ffat，路线作废。

**实测结论：不需要降帧。** 真正的问题是存储编码，不是帧数：

| 存法（24 帧全保留） | 体积 | 可行性 |
|---|---|---|
| RGB565 源码 const 数组 | 5.53 MiB | 源码约 39 MB 文本，编译不可行 |
| RGB565 二进制 RLE | 2.12 MiB | 源码约 10.6 MB，可编但慢 |
| 8bit 索引（3-3-2 粗量化）+ RLE | 0.85 MiB | 可编，但有可见色带（绿仅 8 级） |
| **8bit 索引（256 色 median cut）+ RLE** | **1.38 MiB** | **本方案**，平均通道误差 1.04/255（视觉无损） |

XIP 预算：16 MB 边界 − app0 起始 = **15.94 MiB** 可用；当前镜像 2.19 MiB；
加 1.38 MiB 后 **3.57 MiB**，余量 12.4 MiB。分区 size 只是容器上限，不触发 §4 的 16 MB 问题。

降帧档位（RLE 实测，仅供对照）：12 帧 0.42~0.44 MiB、8 帧 0.28 MiB、6 帧 0.21 MiB。
**不采用**：24 帧全保留只要 1.38 MiB，降到 6 帧仅省 1.17 MiB，却把动作毁掉。

补充核实：这 24 帧**不是两个重复周期**（`i` vs `i+12` 平均差异 28.1%，仅 `0 vs 12` 巧合 8.3%），
所以「截前 12 帧」会丢动作，不做。

## 2. 素材处理链路（tools/dog_frames.py）

1. 读 `img_arr_0000_*.png` 24 张（按文件名排序）
2. 合并全部帧 `alpha > 8` 的包围盒 → **373×324**（原 388×331，裁掉四周透明边）
3. **alpha 预乘黑底**：`rgb' = rgb × alpha/255`。这样半透明边缘自然过渡到黑，解码时不需要透明判断，
   整块矩形不透明直接贴（页面本身就是黑底，视觉无差别）。用户已拍板「填黑底」。
4. **联合 256 色 median cut**：24 帧像素拼一起量化一次，保证跨帧调色板一致（避免逐帧量化导致闪烁）。
   实测唯一色 1304 个，量化后平均通道误差 1.04、最大 55（集中在抗锯齿孤立像素）。
5. **RLE 编码**：`[count-1 (1B)][palette index (1B)]`，count 1..128，全图连续（跨行合并 run）。
6. 生成 `main/app/resources/dog_frames.{h,cpp}`。

脚本支持 `--colors N`（默认 256）：降到 128/64 可进一步压体积，代价是色带。

**关键坑（已规避）**：RLE 压缩率与量化粒度强相关——量化越粗 run 越长、体积越小。
3-3-2（0.85 MiB）比 median cut（1.38 MiB）小，但前者是 32/8/4 级量化，金色渐变会出现色带。
本方案选后者，XIP 余量充足，没必要为 0.5 MiB 牺牲画质。

## 3. 数据格式

```c
// dog_frames.h（脚本生成，勿手改）
extern const uint16_t dog_pal[256];   // RGB565 调色板，512 B
extern const uint8_t  dog_rle[];      // 全部帧 RLE 串联，约 1.38 MiB
extern const uint32_t dog_offs[25];   // 第 i 帧起始偏移，offs[24] = 总长
extern const uint16_t dog_w;          // 373
extern const uint16_t dog_h;          // 324
extern const uint8_t  dog_frames;     // 24
```

解码（`src/core/DogAnim.h`）：

```
p = dog_rle + dog_offs[f];  e = dog_rle + dog_offs[f+1];
while (p < e) { n = *p++ + 1; c = dog_pal[*p++]; while (n--) *o++ = c; }
```

输出恰好 `373×324 = 120,852` 像素；解码器末尾做一次越界钳制（`o < dstEnd`）防脏数据写爆缓冲。

## 4. 内存与性能

| 项 | 值 | 说明 |
|---|---|---|
| 解码缓冲 | `373×324×2 = 241,704 B`（236 KiB） | `ps_malloc` 一次性常驻，PSRAM OCT 8MB |
| 解码耗时 | 约 1~2 ms/帧 | 120K 像素写 + 约 60K 次 RLE 头解析，240 MHz |
| 播放帧率 | 12 fps（83 ms/帧） | 24 帧一轮 2 s；CPU 占用约 2% |
| 贴图 | `p.image(46, 71, buf, 373, 324)` | 居中：`(466-373)/2=46`、`(466-324)/2=71` |

PSRAM 分配先例：`MotoNav.ino:124` 的 `iconBuf = ps_malloc(...)`、`FpsSelfTest.h` 的 `reference`。

## 5. 页面设计（src/ui/pages/DogPage.h）

- 继承 `ui::Page`，`draw()` 首行 `p.clear(C_BLACK)` 全屏重绘
- 首帧 `ensureBuf()`：`ps_malloc` 失败则画一行提示并返回（不崩）
- 帧号 = `((基准时间差) / 83ms) % 24`，循环播放
- `tap()`：暂停/继续。暂停时冻结相位并在底部画 size1 灰字 `PAUSED`；继续时重设基准时间
- `tick()` 不实现（由调度层 `dogPageTick()` 驱动，与 G 仪表/时钟页范式一致）
- 分页点读 `ctx.page`（不读全局 page），颜色全 RGB565

## 6. 导航扩展

- `FixedPageLayout::move`：竖向闭环 0→3→4→5→6→7→8→0（双向），page8 插在时钟页之后
- `drawPageDots`：右侧纵向点 **6 → 7 个**，`sel` 映射 0/3/4/5/6/7→0..6、page8→6
- `ui::PageRegistry::MAX_PAGES`：**8 → 10**（槽位 0..9，当前最大页号 8，留一个余量）
- `PageNavigation`：`renderPage` 的 `p==4||5||6||7` → 加 `p==8`；`slideCommit`/`slideCancel` 同步
- `HomePage::drawWaiting`：`page==4||5||6||7` → 加 `8`
- `MotoNav.ino`：include `DogPage.h`、`setup()` 注册 `ui::uiPages.add(8, &dogPage)`、主循环加 `dogPageTick()`

## 7. 影响面清单

| 文件 | 改动 |
|---|---|
| `tools/dog_frames.py` | 新增（生成脚本） |
| `main/app/resources/dog_frames.h/.cpp` | 新增（生成产物，约 1.38 MiB 数据） |
| `main/CMakeLists.txt` | SRCS 加 `"app/resources/dog_frames.cpp"`（与 cn_assets.cpp 同模式） |
| `main/app/src/core/DogAnim.h` | 新增（PSRAM 缓冲 + RLE 解码） |
| `main/app/src/ui/pages/DogPage.h` | 新增（page8 页面） |
| `main/app/src/ui/PageRegistry.h` | `MAX_PAGES` 8 → 10 |
| `main/app/FixedPageLayout.h` | 导航闭环 + 7 个分页点 |
| `main/app/src/pages/PageNavigation.h` | `renderPage`/`slideCommit`/`slideCancel` 加 page8 + `dogPageTick` |
| `main/app/src/pages/HomePage.h` | `drawWaiting` 加 page8 |
| `main/app/MotoNav.ino` | include + 注册 + 主循环 tick |
| `sdkconfig` / 业务逻辑 | **不改** |

## 8. 验收项

1. `tools/dog_frames.py` 跑通，生成数据总字节 ≈ 1.38 MiB；脚本内置自解码校验（解码回 RGB 与量化源比对，PSNR 报告）
2. `idf.py build` 零错误（新增 1.38 MiB 数组与 cn_assets 同模式，独立编译单元）
3. 主页下滑依次到 G仪表 → 字体 → 测试1 → 测试2 → 时钟 → **招财犬** → 回主页；上滑反向也通
4. 右侧 7 个分页点高亮正确
5. 动画居中、循环流畅、无撕裂；点按暂停/继续生效（暂停时底部显示 PAUSED）
6. 其余页面无回归；运行 `heap_caps_get_free_size(MALLOC_CAP_SPIRAM)` 确认分配 236 KiB 后余量正常

## 9. 实施与验收记录

### 9.1 变更文件

| 文件 | 改动 |
|---|---|
| `tools/dog_frames.py` | 新增（约 190 行，带 `--src/--out-dir/--colors/--fps` 参数与自校验） |
| `main/app/resources/dog_frames.h` | 新增 550 B（宏 + extern 声明） |
| `main/app/resources/dog_frames.cpp` | 新增 5.45 MB 源码 → 1,447,044 B 数据（1.380 MiB） |
| `main/CMakeLists.txt` | SRCS 加 `"app/resources/dog_frames.cpp"`（与 cn_assets.cpp 同模式） |
| `main/app/src/core/DogAnim.h` | 新增（`ps_malloc` 缓冲 + RLE 解码） |
| `main/app/src/ui/pages/DogPage.h` | 新增（page8，12fps 循环 + tap 暂停 + 首次绘制对齐第 0 帧） |
| `main/app/src/ui/PageRegistry.h` | `MAX_PAGES` 8 → 10 |
| `main/app/FixedPageLayout.h` | 导航闭环加 page8；分页点 6 → 7 个（`(i-3)*10` 居中） |
| `main/app/src/pages/PageNavigation.h` | 新增 `dogPageTick()`（83 ms）；3 处 `4/5/6/7` 或链加 8 |
| `main/app/src/pages/IncomingCall.h` | `touchPoll` 新增 page8 点按分发到 `ui::uiPages.tap` |
| `main/app/src/pages/HomePage.h` | `drawWaiting` 或链加 8 |
| `main/app/MotoNav.ino` | include `DogPage.h`、`setup()` 注册 page8、主循环调 `dogPageTick()` |
| `sdkconfig` / 业务逻辑 | 未改动 |

### 9.2 生成脚本输出

```
帧数        : 24
裁切尺寸    : 373x324 (原 15,7 起)
调色板      : 256 色 (RGB565 512 B)
RLE 总字节  : 1447044 = 1.380 MiB
解码缓冲    : 241704 B = 236 KiB
量化质量    : MSE=7.894  PSNR=39.16 dB (视觉无损)
```

### 9.3 静态校验（从生成文件反解，非编译）

- `dog_pal` 长度 256 ✓；`dog_rle` 长度 1,447,044 ✓；`dog_offs` 长度 25 ✓
- 偏移表单调递增、首项 0、**末项 1,447,044 = RLE 总长** ✓
- 逐帧解码输出精确等于 `373×324 = 120,852` 像素（无多写/少写）✓
- 解码结果 vs 源图（同样 alpha 预乘 + 裁切）：平均通道误差 1.04/255；
  最大 58 出现在抗锯齿边缘的孤立像素（量化 + RGB565 双重误差叠加，非数据错位）✓
- 24 位色：DogPage/DogAnim/PageRegistry 零命中 ✓
- include 顺序：`DogPage.h`(30) → `IncomingCall.h`(33) → `PageNavigation.h`(35)，`DOG_FPS` 可见 ✓
- `dogPageTick` 中 `1000u / DOG_FPS` = 83，宏来自 `dog_frames.h` ✓
- 导航闭环 0→3→4→5→6→7→8→0 双向闭合 ✓；`sel` 映射 0/3/4/5/6/7→0..5、8→6 ✓
- 符号冲突：`dog_pal/dog_rle/dog_offs/dogPage` 全工程唯一 ✓

### 9.4 编译风险提示

`dog_frames.cpp`（5.45 MB 源码）+ `cn_assets.cpp`（4.67 MB）合计约 10.1 MB 的初始化列表，
编译时间与内存占用会比之前明显上升（预估多 30~60 s，峰值内存 +200~400 MB）。
若编译过慢，可用 `python tools/dog_frames.py --colors 128` 重生成（体积约 0.7 MiB，轻微色带）。

### 9.5 验收结论

**待验收**。待用户本地 `idf.py build` + `flash monitor` 后确认 §8 的 6 项。
未拿到烧录结论前，T-018 停在「待验收」。
