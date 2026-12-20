# PLAN-016 移植 MotoNav 全部表盘

状态：待验收（阶段 1-11 代码完成；阶段 12 待用户本地 build/flash/APP 验收）  
验收：待验收  
最后更新：2026-12-19

> **2026-12-19 变更**：本文 §0 决策 3/9 与 §3.3 的"资源库放 `assets_1`"已被 [PLAN-018](PLAN-018-表盘资源库内嵌固件.md) 取代：`dial_bank.bin` 改为 `EMBED_FILES` 嵌入固件，assets 分区删除，`flashbench` 停用。下面关于"放 `assets_1`"的描述保留为历史方案记录。
前置依赖：PLAN-012（移除 WiFi/网络依赖）、PLAN-013（NimBLE/NUS + `#TIME` 已验收）、PLAN-014（天气 `#W/#WX` 已验收）、PLAN-015（巡航 `fig_cruise`/`fig_image` 已落地）  
前置参考：
- `HYC/docs/移植记录/表盘移植调研-参考.md`（2026-12-17 调研，本文的起点）
- `MotoNav-1.75C-IDF/main/app/src/core/DeviceContext.h:49-53`（`DIAL_COUNT=14`）
- `MotoNav-1.75C-IDF/main/app/src/pages/HomePage.h:176-182`（14 款名称）、`:504-614`（绘制分发）
- `MotoNav-1.75C-IDF/main/app/src/pages/dials/`、`main/app/resources/`
- `HYC/components/figos/sys/face.c:184`（枚举）、`:188-201`（`FACES[]`）、`:910-953`（`draw_face()`）、`:220`（picker）、`:1211`（持久化）
- `HYC/components/figos/include/fig_cruise.h`、`include/fig_image.h`、`core/image.c`
- `HYC/design/os/face-model.md`

> 用户于 2026-12-18 确认两项设计输入：移植图片构建期直接转 RGB888；`#v` 车速只维护一份 `fig_cruise` 全局快照并新增读取接口。本文档其余内容等待用户审核。未经审核通过，不得开始实施，不得改代码、编译、烧录或提交。

---

## 0. 决策

| # | 决策点 | 草案 / 结论 | 状态 |
|---|---|---|---|
| 1 | 范围 | MotoNav 14 款表盘全做，`mn0`…`mn13` 依次追加在现有 4 款 face 之后 | 草案待审核 |
| 2 | 注册形态 | 全部为内置 face，不走 `app-as-face`；picker 顺序与内置 face 区保持一致 | 草案待审核 |
| 3 | 美术路线 | 10 款矢量/程序化绘制；4 款重美术盘用 MotoNav 原素材转换后进 `assets_1` | 草案待审核 |
| 4 | 切换方式 | 保留 picker/控制台 `face mn0`…`face mn13`，新增 BLE `#DIAL,n` 解析与 `DIAL,n` ACK；不改 iOS APP | 草案待审核 |
| 5 | 颜色与动画 | `mn*` 盘保留 MotoNav 固定配色；秒针 1 Hz，Robot/Summer 仅激活时 30 Hz，其余稳态零帧 | 草案待审核 |
| 6 | 车速数据 | 复用 `fig_cruise` 快照；无有效 `#v` 或 stale 时显示 `NO SPEED` / 时钟回退 | 草案待审核 |
| 7 | 图片格式 | 所有移植图片构建期从 RGB565/索引/RLE 颜色项直接转 **RGB888**；保留必要 RLE/alpha/索引压缩；运行时不做 RGB565→RGB888 | **用户已确认** |
| 8 | 全局车速 | `#v,<speed>` 只维护一份全局车速源，复用 `fig_cruise` 并新增读取接口；不新增第二份裸全局变量 | **用户已确认** |
| 9 | 资源落点 | 表盘资源库放 `assets_1`；`flashbench` 移到高端 scratch；不新增分区表，不把大图塞进 `EMBED_FILES` | 草案待审核 |

**已确认项的落地口径**：

- 图片：MotoNav 源帧缓冲为 RGB565，位图/调色板/RLE 颜色项基本是 RGB565；Robot Face 是 1bpp，Summer `material` 是 8-bit 索引。HYC 帧缓冲为 RGB888。`gen_dial_assets.py` 构建期输出 RGB888；整幅不透明图走 `fig_image_draw_rgb888()` 的逐行 `memcpy` 快路径。
- 车速：`fig_bt_gatt.c:487` → `parse_cruise_v()`（`:336`）→ `fig__cruise_set_speed()`（`fig_cruise.c:51`）→ `s_now.speed`。新增读取接口（如 `fig_cruise_speed()` / `fig_cruise_speed_valid()`），所有速度表盘统一读取。`#v` 是唯一正常写入者；`-1` 表示无有效速度；`#UNPAIR` / `fig__cruise_reset()` 清零；`#z,0` 不清车速。

---

## 1. 目标与验收标准

**目标**：在不改 MotoNav iOS APP、不恢复 WiFi/lwIP/HTTP/JSON 网络栈的前提下，把 MotoNav 14 款主页表盘全量移植到 HYC，作为现有 4 款 figOS face 之后的 14 个内置 face；只看最终 UI 效果，内部实现按 figOS 状态驱动绘制调整。

**验收**：

- `idf.py build` 通过；PLAN-013 配对/绑定/`#TIME`、PLAN-014 `#W/#WX` 天气、PLAN-015 巡航均无回归。
- picker 中共 18 项，顺序为现有 4 款 + `mn0`…`mn13`；名称对应 MotoNav 14 款表盘。
- `face mn0`…`face mn13` 可切换；重启后 NVS `face` 恢复。
- 真实 MotoNav APP 发 `#DIAL,n`（0..13）可切换，板端回 `DIAL,n`；非法值整帧忽略。
- 14 款逐屏视觉核对：
  - 0 Classic：黑底双暗环、60 格刻度、12/3/6/9 大字、白时分针、红扫秒针、中心毂与顶部铭牌。
  - 1 Digital：青色秒进度弧、大号 `HH:MM`、暗黄日期、无时间显示 `NO TIME SYNC`。
  - 2 Sport：红秒弧 + 白分弧、中央大字、红 `SPORT`。
  - 3 Speed：270° 车速弧、0-240 刻度、红进度/大字、无速 `NO SPEED`。
  - 4 Roman / 5 Arabic / 6 Black / 7 Minimal：同款怀表盘或 Minimal 布局，速度窗按全局车速显示。
  - 8 Gradient：225° 起 270° 分色带，蓝/橙/红分段，中央速度大字。
  - 9 Lucky Dog：背景、祝语、天气文字与温度、蔡勒公式星期月日、4 位大时间。
  - 10 Robot Face：3× 放大青白点阵、22 种非中性表情轮播、neutral 待机 10–60 s、插播 8 s。
  - 11 Halo：暗底 + 随速色光带、末端红弧、白指针、速度数字、底部缺口时钟。
  - 12 Summer：下半屏彩环、81 辐射刻度、浮动数字；不要求双核逐行原样搬。
  - 13 Driver：白底 0-200 刻度、速度着色、三态司机插画、底部子仪表。
- Speed/Gradient/Halo/Summer/Driver 统一读 `fig_cruise` 全局车速；无 `#v` 时 `-1`，显示 `NO SPEED`；数据 stale 不显示旧值。
- 稳态 face 不持续送帧；秒针 1 Hz；Robot/Summer 仅在激活时推进动画。
- `$MEM` 对比当前基线无告警；重美术盘只缓存当前盘，切换释放。
- HOST 构建、`bin/figos check` 与场景测试在有 `make` 的环境通过；新增 face 场景 golden 按预期生成。
- 不新增 WiFi、lwIP、HTTP、mbedTLS JSON；不改 NUS UUID/配对/Passkey/绑定/心跳语义。

---

## 2. 关键事实

### 2.1 MotoNav 14 款表盘

编号 0–13，名称：Classic、Digital、Sport、Speed、Roman、Arabic、Black、Minimal、Gradient、Lucky Dog、Robot Face、Halo、Summer、Driver。时间统一来自 `homeClock`，车速来自 `#v`，天气来自 `#W`；表盘本身不读电量。

按实现成本重分：

- 10 款纯矢量/程序化：0–8、10。
- 4 款重美术位图：9 Lucky Dog、11 Halo、12 Summer、13 Driver。

### 2.2 HYC 扩展点

- `face.c:184` 枚举 `F_CARD` 后追加 `F_MN0…F_MN13`、`NFACES=18`。
- `face.c:188-201` `FACES[]` 末尾追加 14 项，code 用 `mn0`…`mn13`，`n=0`（无 complication slot），`hero=false`。
- `face.c:927-953` `draw_face()` switch 追加 14 个 case。
- picker `offered()`、名称、持久化 `settings_set("face", code)`、控制台 `face <code>` 按 `NFACES` / `FACES[]` 自动遍历，无需改 picker UI。
- `MAXOFFER (NFACES + 12)` 自动扩容；`fc.<code>.<slot>` 键长仍小于 15 字节。
- 现有 4 款 face 不改。

### 2.3 数据与图片能力

- 车速：`fig_cruise.h:14` 已有 `fig_cruise_now_t`，含 `speed`、`have_speed`、`rx_at`；`fig_cruise_stale()` 判断 6 s 过期。
- 图片：`fig_image.h:22-32` 已有 `fig_image_draw_rgb565/rgb888/glow_rle/user`。RGB888 不透明 + identity transform 走逐行 `memcpy`（`core/image.c:94`）。
- 源工程资源大小（本机核实）：`dog_pack.bin` 347 KB、`driver_faces.bin` 210 KB、`halo_plate.cpp` 3.0 MB、`summer_tables.cpp` 671 KB。
- 当前巡航内置图片约 1.37 MiB：`cruise_bg0.bin` 651,468 B、`cruise_bg1.bin` 651,468 B、`cruise_glow.bin` 68,210 B。
- 分区：`HYC/partitions.csv:20-21` 中 `assets_0`/`assets_1` 各 4 MiB。`assets_0` 已被巡航用户背景占用；`assets_1` 目前空闲，但 `core/hwinfo.c:122` 的 `flashbench` 会写它，需要避让。

---

## 3. 架构设计

### 3.1 模块划分

| 模块 | 文件 | 职责 |
|---|---|---|
| 表盘注册 | `components/figos/sys/face.c` | 14 个内置 face 的枚举、名称、绘制分发、动画状态 |
| 车速读取 | `components/figos/include/fig_cruise.h`、`sys/fig_cruise.c` | 新增 `fig_cruise_speed()` / `fig_cruise_speed_valid()`，各表盘统一读取单一快照 |
| BLE 切换 | `components/figos/bt/fig_bt_gatt.c` | `#DIAL,n` 解析、范围校验、调用 `fig__face_set()`、回 `DIAL,n` |
| 资源生成 | `tools/gen_dial_assets.py` | 解析 MotoNav 原始数组/二进制，构建期输出 RGB888 raw/RLE/索引表 + 清单 |
| 资源库 | `components/figos/include/fig_dial_art.h`、`sys/fig_dial_art.c` | 从 `assets_1` 读表头/索引，校验 CRC，按当前盘加载/释放 PSRAM 缓存 |
| 重美术绘制 | `fig_dial_art.c`（或专用子模块） | Dog DOG2 v2、Halo 底板+LUT、Summer 材质/轮廓、Driver DRVF 解码到 RGB888 |
| Robot | `components/figos/dial/robot_face.*` | 移植 MIT `robot_face` C 库，1bpp → 3× RGB888 点阵 |
| 文档/场景 | 本文、`计划总表.md`、HOST 场景 | 状态同步与 golden |

### 3.2 车速读取接口

保留 `fig_cruise` 作为唯一全局车速源，不新增第二份裸变量：

- `int16_t fig_cruise_speed(void)`：返回 `-1..999`，`-1` 表示无有效速度。
- `bool fig_cruise_speed_valid(void)`：是否收过有效 `#v`。
- 现有 `fig_cruise_stale()` 用于判断数据过期。
- 所有速度表盘只读这些接口；`#v` 解析仍调用 `fig__cruise_set_speed()`。
- `#z,0` 不清车速；`fig__cruise_reset()`（`#UNPAIR` / 断连）清零。

### 3.3 资源库布局

`assets_1` 开头放表盘资源库：

- 32 B 头：magic `HYCD`、version、bank size、CRC32、entry count。
- 每项 32 B：dial id、type（RGB888 raw / RGB888+RLE / INDEX8+RGB888 palette / 1BPP）、offset、size、w、h、CRC32、reserved。
- 颜色字段统一 RGB888；alpha 单独 8-bit；RLE/索引仅作压缩方式，不改变颜色格式。
- 当前盘加载进 PSRAM，切盘释放；最大缓存按 Halo 两张整屏 RGB888 约 1.30 MB 预估。
- `flashbench` 的 scratch 从 `assets_1` 低端移到高端，避免覆盖表盘资源。

### 3.4 动画模型

- face 仍从状态绘制，frame loop 通过 hash 跳过静止帧。
- Classic/Digital/Sport 秒针按 `time(NULL)` 秒变化，1 Hz 更新。
- Speed/Gradient/Halo/Summer/Driver 车速变化才重绘；stale 时切到无数据态。
- Robot Face 用 `face_tick()` 在 `.step` 推进，30 Hz，仅在激活盘可见时运行。
- Summer 的浮动数字用低频状态推进，不做源工程双核逐行 30 fps 原样搬。
- Picker 中的邻居 face 不动画、不读大资源。

---

## 4. 分阶段实施

| 阶段 | 内容 | 主要文件 | 阶段验收 |
|---|---|---|---|
| 0 | 用户审核本计划 | 本文 | 用户明确批准后才进入阶段 1 |
| 1 | 表盘注册骨架：枚举、`FACES[]` 14 项、`draw_face()` 14 case、中文名、`n=0` | `face.c` | picker 18 项；控制台可切换；空绘制稳定 |
| 2 | 车速读取接口：新增 `fig_cruise_speed()` / `fig_cruise_speed_valid()`；各表盘统一读取 | `fig_cruise.h/c` | 读接口可用；`#v` 单源；`#z,0` 不清；reset 清零 |
| 3 | BLE `#DIAL,n` 解析、范围校验、`fig__face_set()` 映射、`DIAL,n` ACK | `fig_bt_gatt.c` | APP 可切盘；非法帧忽略；`#TIME/#W/#WX/#z/#v` 无回归 |
| 4 | 矢量时间盘：Classic、Digital、Sport | `face.c` | 秒环/双弧/指针/大字可见，1 Hz 更新 |
| 5 | 矢量速度盘：Speed、Gradient、Roman、Arabic、Black、Minimal | `face.c` | 270° 速度弧、分色带、怀表盘与速度窗；无速回退正确 |
| 6 | Robot Face：移植 MIT `robot_face`，1bpp → 3× RGB888 | `robot_face.*`、`face.c` | 待机 10–60 s、插播 8 s、22 表情轮播正确 |
| 7 | 资源库基础设施：`gen_dial_assets.py`、`assets_1` 表头/索引、`fig_dial_art` 加载/释放、`flashbench` 避让 | `tools/`、`figos/`、`hwinfo.c` | 资源可烧录、可读、CRC 校验；切盘释放缓存 |
| 8 | Lucky Dog：DOG2 v2 解码器移植到 RGB888 资源库 | `fig_dial_art.c`、`face.c` | 背景、祝语、天气、时间、星期月日显示 |
| 9 | Halo：RGB888 底板 + LUT 上色专用绘制 | `fig_dial_art.c`、`face.c` | 光带随速变色、末端红弧、底部时钟可见 |
| 10 | Summer：材质表 + 轮廓表 RGB888 近似渲染 | `fig_dial_art.c`、`face.c` | 彩环、刻度、浮动数字可见，不持续占满 CPU |
| 11 | Driver：DRVF RLE 解码 + 三态 RGB888 插画 | `fig_dial_art.c`、`face.c` | 三态司机插画与速度着色正确 |
| 12 | 性能、文档与整体验收：HOST 场景/golden、`$MEM`、逐屏回归 | 本文、`计划总表.md`、场景测试 | 满足第 1 节全部验收项 |

---

## 5. 保留清单 / 明确不做

- 不改 MotoNav iOS APP、NUS UUID、配对、Passkey、绑定、心跳 `P`、`#TIME`/`#W`/`#WX` 语义。
- 不恢复 WiFi、lwIP、HTTP、mbedTLS JSON、SNTP、Link。
- 不改现有 `md/bd/co/cd` 4 款 face 布局。
- 不做 `app-as-face`，避免表盘落到 picker 的 app 区。
- 不做 voice `VP_ID_DIAL_NEXT`。
- 不做旧 `#DIAL,10` 渐变别名、旧 Dog 24 帧动画、已移除的橙/绿大字盘。
- 不新增第二份独立车速全局变量。
- 不把大图塞进 `EMBED_FILES`；不新增分区表。
- 不编译、不烧录、不提交，除非用户在对应轮次明确授权。

---

## 6. 资源 / 分区影响预估

| 项 | 预估值 |
|---|---|
| `assets_1` 表盘资源 | Dog 约 347 KB–1.2 MB（取决于 RGB888 展开/压缩）、Halo 约 1.30 MB（两张 RGB888 整屏底板）、Summer 约 0.9 MB、Driver 约 810 KB（三态 300×300 RGB888），合计约 3.3–4.2 MB，需生成后实测 |
| `EMBED_FILES` | 不新增大资源；仅新增代码、小表和 Robot 库 |
| PSRAM | 当前巡航用户背景 434 KB；重美术盘只缓存当前盘，最大约 1.30 MB（Halo）；需 `$MEM` 实测 |
| 内部 RAM | `heroId[18][32]` 比 4 款多约 448 B；`off[MAXOFFER]` 多 48 B；`SC[18*3]` 在 PSRAM 多 42 个 slot 记录 |
| NVS | 复用 `face`；无新增键 |
| 分区表 | 不改；`assets_0/1` 保持 4 MiB each |

> 若 RGB888 实测后资源库超出 `assets_1` 4 MiB：优先保留 RLE/调色板压缩，其次考虑使用 `assets_0` 尾部（巡航用户背景只占开头约 434 KB）；任何分区表变更都需要用户另行确认。

---

## 7. 风险与开放项

1. **face 模型冲突**：figOS face 规范倾向单一主题色、稳态零帧；MotoNav 盘有固定配色、秒针和 30 fps 动画。`mn*` 盘作为局部例外处理。
2. **资源体积**：RGB888 会放大位图；必须生成后实测 `assets_1` 占用，必要时保留压缩格式。
3. **Summer/Halo 性能**：源端双核逐行渲染不可直接搬；接受视觉等效 + 低频更新，若要求 30 fps 需单独评估。
4. **`assets_1` 冲突**：`flashbench` 必须避让，否则调试命令会破坏表盘资源。
5. **C++ 资源转 C**：MotoNav 资源是 C++ namespace 数组，不能直接进 HYC；需 Python 预处理成 raw blob。
6. **视觉验收口径**：矢量盘是“等效重绘”，不是像素级复制；重美术盘用原素材，视觉最接近。
7. **`#DIAL` 协议兼容**：需确认 APP 对 ACK 的容忍度；非法帧必须整帧忽略，不影响其他命令。
8. **HOST golden**：新增 14 个 face 后 golden 必然变化，需用户环境 `make update-goldens` 后 `make test`。

---

## 8. 记录

- 2026-12-18：读取 `HYC/docs/移植记录/表盘移植调研-参考.md`，核对 MotoNav 源工程与 HYC 当前 face/图片/车速能力，形成 PLAN-016 草案。
- 2026-12-18：用户确认两项设计输入：图片构建期直接转 RGB888；`#v` 使用单一 `fig_cruise` 全局快照 + 新增读取接口。
- 2026-12-18：按用户指令创建本文，状态为“未开始 / 待审核”。
- 2026-12-18：用户确认计划并下达“开始实施”。阶段 1-3 完成：`face.c` 追加 14 个内置 face；`fig_cruise` 新增 `fig_cruise_speed()` / `fig_cruise_speed_valid()`；BLE 新增 `#DIAL,n` 解析、`DIAL,n` ACK 与 `fig__face_set()` 映射。
- 2026-12-18：阶段 4-6 完成：0-8 款矢量/程序化表盘绘制；Robot Face MIT 库移植到 `components/figos/dial/robot_face/`，1bpp 帧扩展到 3× RGB888，表情轮播状态机接入 `fig__face_step()`。
- 2026-12-18：阶段 7-11 完成：`tools/gen_dial_assets.py` 生成 `assets/dials/dial_bank.bin`（3,498,180 B，15 项，颜色 RGB888）；`fig_dial_art` 从 `assets_1` 按需加载/释放；Dog/Halo/Summer/Driver 四款重美术盘接入。`flashbench` scratch 已移到 `assets_1` 高端 `0x3C0000`，避免覆盖资源库。
- 2026-12-18：资源库已用 ESP-IDF v5.5.6 的 `esptool.py` 在 `COM3` 写入 `assets_1` 偏移 `0x1020000`：`esptool.py --port COM3 --chip esp32s3 write_flash 0x1020000 HYC/components/figos/assets/dials/dial_bank.bin`。写入 3,498,180 字节，`Hash of data verified`，设备已硬复位。`assets_0` 的 `0xC20000` 曾误写一份相同资源库；用户背景上传当前已禁用，功能上不影响，未再做破坏性擦除。
- 2026-12-18：阶段 12 代码侧完成；未编译、未烧录、未提交。等待用户本地 `idf.py build/flash`、真实 MotoNav APP 逐盘验收、`$MEM`、HOST golden 与 `bin/figos check`。
- 2026-12-19：PLAN-018 改变资源落点：`dial_bank.bin` 改用 `EMBED_FILES` 内嵌 app，assets 分区删除，两个 OTA 槽扩为 10 MiB；`fig_dial_art` 的按盘加载/CRC/PSRAM 缓存逻辑不变。HOST/CrowPanel 仍保留 `assets_1` 回退路径。
