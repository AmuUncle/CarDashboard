# PLAN-003 中文字库与文本角色

状态：待验收  
验收：待验收  
最后更新：2026-12-17

## 目标

在 HYC/figOS 现有 `stb_truetype` 矢量字体机制上，新增一个覆盖常用中文的字体文件并登记为**新字体角色**，使 UI 可用 `fig_text_*` 系列正常显示中文。不引入 MotoNav 的并行点阵绘制体系。

## 已定决策（用户 2026-12-17 确认）

- 路线：**A — 复用 HYC 现有 stb_truetype 机制，只补中文字形数据**。
- 字集：MotoNav 的 `3500+symbols.txt` 全量（3728 码点：3517 汉字 + 95 ASCII + 116 中文标点/符号）。
- 字体源：MotoNav 的 `HarmonyOS_Sans_SC_Regular.ttf`（OFL，构建期用，不整份进固件）。
- 字号：24 px。
- 接入：作为**新字体角色**（新增 `TF_CN_*` 枚举项），不是缺字回退，不改现有 `FIG_TYPE_*` 角色绑定。

## 背景与依据

- HYC 的渲染管线是 Unicode 通用的：`text.c` 的 `utf8_next()` 支持 4 字节 UTF-8，`glyph_index()` 对 `cp>=256` 直接 `stbtt_FindGlyphIndex`，无 Latin 限制（`components/figos/core/text.c:102,129`）。
- 当前 38 个嵌入字体全部只覆盖 Latin/Latin-1，CJK 覆盖为 0，中文会画成 `.notdef` 方框。缺的是字体数据，不是渲染机制。
- `CKRN` kerning 表是可选的：`text.c:114` 在无 `CKRN` 时回退到 stb_truetype 默认或 0，故中文字体无需 kerning 表。
- `text_fonts.h/.c` 与 `fonts.cmake` 均由 `tools/fonts/build-fonts.py` 生成（文件头 "do not edit"），**必须改生成脚本**，手改会在重跑时被覆盖。

## 范围

### 1. 字体源与字集落地（从 MotoNav 复制，只增文件）
- `HYC/tools/fonts/HarmonyOS_Sans_SC_Regular.ttf`（8,261,060 B，OFL）
- `HYC/tools/fonts/3500+symbols.txt`（10,993 B，UTF-8）
- `HYC/tools/fonts/HarmonyOS-OFL.txt`（许可证，随字体源保留）
- 注：字体源与字集仅构建期使用，不进固件。

### 2. 扩展 `HYC/tools/fonts/build-fonts.py`（单一生成源）
- 新增中文字体构建：读本地 `HarmonyOS_Sans_SC_Regular.ttf` + `3500+symbols.txt`，用 fontTools `subset` 子集化到 3728 码点，输出 24 px 角色用 TTF。
- 沿用现有裁剪策略：`hinting=False`、`glyph_names=False`、去 GSUB/GPOS/GDEF 等（中文字体本就无可变轴，不做 instancer；不生成 CKRN）。
- 固定时间戳保证可重现（与现有 `build_instance` 一致）。
- 在注册表生成里追加：一个新枚举项 `TF_CN_24`（外部字体 `EXTERNAL` 风格，无需可变轴参数）、`text_fonts[]` 表项、`fonts.cmake` 的 `EMBED_FILES` 项。
- 新增一个中文文本角色常量，例如 `FIG_TYPE_CN_24` / `TF_CN` 宏（size 24 px、行高与 tracking 待定，建议 24/28/0），写入生成的 `text_fonts.h`。
- 在 `MANIFEST.txt` 记录中文字体的字节数与 sha256。

### 3. 生成产物（运行脚本产出，不手改）
- `components/figos/assets/fonts/HarmonyOSSansSC-24.ttf`（子集化后，预估 1–3 MB，以实际为准）
- 更新 `components/figos/assets/fonts/fonts.cmake`
- 更新 `components/figos/core/text_fonts.h`、`text_fonts.c`
- 更新 `components/figos/assets/fonts/MANIFEST.txt`

### 4. 用法（不改渲染核心）
- 调用方用新的 `FIG_TYPE_CN_24` 样式或 `st->font = TF_CN_24` 绘制中文，例如把某个 `fig_text_style_t` 的 font 指向 `TF_CN_24`。
- 本计划只提供"能显示中文"的能力与字体角色，不逐屏替换 UI 文案（文案替换是另一个计划）。

## 不做

- 不移植 MotoNav 的 `cn_assets.py` / `CnText.h` / 点阵字库（那是并行绘制体系，会造成渲染分裂）。
- 不把中文做成缺字回退（不改 `run()` 的 fallback 逻辑，避免影响所有现有 Latin 文本）。
- 不修改 `text.c` 的 UTF-8 解码 / 光栅化 / 缓存逻辑。
- 不逐屏改 UI 文案、不动 BLE/语音。
- 不编译、不烧录、不 git 提交（除非用户当轮明确授权）。

## 阶段

| 阶段 | 内容 | 状态 | 验收 |
|---|---|---|---|
| 1 | 调研两套字体方案（已完成） | 已完成 | 是 |
| 2 | 用户确认路线 A 与四项决策（已完成） | 已完成 | 是 |
| 3 | 复制字体源/字集，扩展 `build-fonts.py` | 已完成 | 是 |
| 4 | 运行生成脚本产出子集字体与注册表 | 已完成 | 是 |
| 5 | 静态校验（cmap 覆盖、注册表、体积、主机兼容） | 已完成 | 是 |
| 6 | 用户本地 build/flash 后实测中文显示 | 未开始 | 否 |

## 验收标准

- 子集字体 cmap 覆盖 3500+symbols.txt 全部 3728 码点（缺字码点数为 0 或有明确清单）。
- `text_fonts.h/.c`、`fonts.cmake`、`MANIFEST.txt` 由脚本生成且一致，重跑脚本产物字节稳定。
- 新增字体角色 `TF_CN_24` 可被 `fig_text_*` 选用；现有字体角色与文本渲染无回归。
- 主机模拟器（`tools/host`）构建不受影响（字体文件通过 CMake 嵌入，host 走 stub，需确认不引入新的 host 依赖）。
- 固件体积增加在可接受范围（实测子集 TTF 大小后与用户确认；app0 分区上限需核对）。
- 用户本地编译、烧录后，用 `TF_CN_24` 渲染的中文字符正常显示（非方框）。

## 风险与待确认

- **体积**：HarmonyOS Sans SC 全量 8.26 MB；子集化到 3728 码点后预估 1–3 MB。需在阶段 4 产出实际大小后核对 `partitions.csv` 的 app0 分区是否容纳。若过大，候选缓解：进一步子集化/降低轮廓精度（需用户再决策）。
- **构建环境**：当前 Python 未装 fontTools / uharfbuzz / Pillow；`build-fonts.py` 用 `uv run`（PEP 723 内联依赖），需用户本地具备 `uv` 和联网（下载 GSF 源）。中文字体源走本地文件，不需要额外联网。
- **stb_truetype 对 CJK 的渲染质量**：hinting 已关闭，24 px 下笔画密集汉字的清晰度需实测确认。
- **中文排版**：`fig_text_wrap` 的空格判断仅认 ASCII 空格，中文靠 `fit_chars()` 逐字断行，能用但无标点禁则；如需专业中文排版属于后续计划。

## 记录

- 2026-12-17：调研两套字体方案，确认 HYC 缺字形数据而非渲染机制。
- 2026-12-17：用户确认路线 A 与四项决策，制定计划。
- 2026-12-17：复制 `HarmonyOS_Sans_SC_Regular.ttf` 与 `3500+symbols.txt` 到 `tools/fonts/`（按用户要求，个人验证性项目不附许可证文件）。
- 2026-12-17：扩展 `build-fonts.py`：新增 `build_cn_font()` 子集化、`load_cn_unicodes()`、`TF_CN_24` 枚举/注册项、`FIG_TYPE_CN_24` 样式、`--cn-only` 离线模式（复用已构建的 GSF 字体，避免重新下载）。修正 `#define TF_CN TF_CN_24` 宏笔误。
- 2026-12-17：在 `fig_text.h` 手工声明 `FIG_TYPE_CN_24`（该文件非脚本生成）。
- 2026-12-17：生成 `HarmonyOSSansSC-24.ttf` = 837,476 B（约 818 KB），3729 字形，cmap 3728/3728 覆盖、0 缺失；表结构兼容 stb_truetype（cmap fmt4、glyf/loca/hmtx 齐全）。重跑字节稳定（幂等）。
- 2026-12-17：体积核对——中文字体 818 KB，当前固件 3.8 MiB + 818 KB ≈ 4.6 MiB，仍在 6 MiB app0 分区内，**无需调整分区表**（用户允许最高放大到 15 MB，本计划暂不改动）。
- 2026-12-17：主机兼容确认——`embed.sh` 从文件名生成的符号 `_binary_HarmonyOSSansSC_24_ttf_start` 与 `text_fonts.c` 的 asm 声明一致，字体已进 host `FONTS` 列表。
- 2026-12-17：未编译、未烧录、未 git 提交。等待用户本地 build/flash 后用 `FIG_TYPE_CN_24` 实测中文显示。
- 注意：`鑫`、`蛰` 不在 3500+symbols.txt 基础字集内（MotoNav 是额外追加的）；本次按用户指定字集不追加，若后续文案需要再单列处理。
- 2026-12-30（PLAN-037 / T-158）：导航路名大量缺字，按用户确认将字集扩至 CJK 基本区全量——`3500+symbols.txt` 3,734 → 21,113 码点（+17,379 汉字），`HarmonyOSSansSC-24.ttf` 838,820 → 5,780,112 B（21,114 glyphs，cmap 21,113/21,113、0 缺失，loca long / cmap fmt4 兼容 stb_truetype），MANIFEST 同步；字体角色与 C 代码不变，配合 PLAN-036 的 23.125 MiB `ota_0` 分区。未编译/未烧录/未提交。
