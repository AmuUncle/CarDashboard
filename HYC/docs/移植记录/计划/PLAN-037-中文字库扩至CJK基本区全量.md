# PLAN-037 中文字库扩容：补齐 CJK 基本区全量汉字

## 1. 背景与请求

导航真机验收中大量中文路名显示不了，原因是 cn24 字库 `HarmonyOSSansSC-24.ttf` 仅覆盖 MotoNav UI 文案字集 `3500+symbols.txt`（3,734 码点 / 3,523 汉字），对 GB2312 一级常用字覆盖 90.2%、二级仅 4.4%，地名生僻字抽查 37 字缺 33 字（滘、埔、塱、坳、迳、岐、岙、垌、埗等）。

按 PLAN-036 将 `storage` 缩至 3 MiB、`ota_0` 扩至 23.125 MiB（余量 10.71 MiB）后，用户确认：**把中文字库补到 CJK 基本区全量**。

## 2. 改动

- `tools/fonts/3500+symbols.txt`：保留原有 3,734 码点，追加源字库 `HarmonyOS_Sans_SC_Regular.ttf` 中 CJK 基本区（`U+4E00..U+9FFF`）全部 20,902 个已分配汉字，新增 17,379 字，合计 **21,113 码点**（20,902 汉字 + 211 ASCII/符号），按码点排序、UTF-8 连续字符流，格式与旧文件一致。
- 运行 `uv run tools/fonts/build-fonts.py --cn-only` 重新生成：
  - `components/figos/assets/fonts/HarmonyOSSansSC-24.ttf`：**838,820 B → 5,780,112 B（+4,941,292 B ≈ +4.71 MiB）**，3,735 → 21,114 glyphs，cmap 21,113/21,113 覆盖、0 缺失。
  - `components/figos/assets/fonts/MANIFEST.txt` 同步字节数、glyph 数与 sha256（`3ed78fa4…`）。
- 字体角色 `TF_CN_24` / `FIG_TYPE_CN_*` 与 `text_fonts.{h,c}` 均未变，仍遵循「屏幕文字一律 cn24」铁律；C 代码零改动。

## 3. 字体结构核验

| 表 | 旧大小 | 新大小 | 说明 |
|---|---:|---:|---|
| `glyf` | 780,110 | 5,567,683 | 非空字形 21,111 个，平均 263.7 B/字（新增地名/生僻字笔画更复杂） |
| `cmap` | 20,488 | 416 | 新增连续 CJK 区段后 fmt4 段数反而大幅减少 |
| `loca` | 14,944 | 84,460 | `indexToLocFormat = 1`（long），stb_truetype 支持 |
| `hmtx` / `vmtx` | 14,940 / 7,472 | 84,456 / 42,230 | 每字形 4 B 步进 |
| 合计 | 838,820 | 5,780,112 | cmap 子表 `(0,3)`/`(3,1)` 均为 fmt4，兼容 stb_truetype |

- 边际成本实测：新增 17,379 字共 +4.71 MiB，约 **284 B/汉字**（高于先前按旧集均值估算的 225 B/字，因新增字形笔画更复杂；cmap 缩小部分抵消）。
- 字体以 `EMBED_FILES` 编译进 `flash.rodata`（`ota_0`），XIP 直读；`text.c` 字形缓存固定（1024 槽 + 96 KiB 半区），**静态 DRAM/IRAM 与常驻 PSRAM 均不增**；21,114 glyph index < 65,535，仍落在 `text.c` 16-bit glyph key 范围内。

## 4. 分区余量验算

- 扩容前固件 `build/HYC.bin` = 13,018,432 B（12.42 MiB）；
- 加字后预估 = 13,018,432 + 4,941,292 = **17,959,724 B ≈ 17.13 MiB**；
- `ota_0` = 23.125 MiB（24,248,320 B）→ 余 **6,288,596 B ≈ 6.00 MiB**。

仍可再加约 22,000 汉字（含 CJK 扩展 A 6,582 字约 1.8 MiB 也不成问题）；本轮按用户指定只补 CJK 基本区全量。

## 5. 验收与流程

- 静态：fontTools 精确校验 cmap 21,113/21,113、0 缺失；「滘埔塱坳迳岐岙垌埗冼覃敖谌郗郄邬郦濮翟阙逄嵇芮郅垚焱淼犇」等 33 个原缺地名生僻字全部命中；`git diff --check` 干净。
- 按铁律未编译、未烧录、未提交；用户本地 fullclean（已改 `partitions.csv`）后 build/flash，重点验收导航 `#CN` 路名生僻字显示、ANCS 通知中文与 24 点/系统文案无退化。
