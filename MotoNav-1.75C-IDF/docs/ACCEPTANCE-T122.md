# T-122 验收清单（显示 DMA 减半 + 前置预留 + 语音栈挪 PSRAM）

用途：逐条核对 T-122 是否达成目标。编译烧录由用户执行（助手不碰编译/烧录/提交）。
判据核心：**显示 fast DMA 缓冲拿到连续块 → 无 panel fallback → 时间连续无拖影**，且 T-121 的 BLE 成果不回退。

---

## 阶段 0 · 前提

- 固件版本：当前工作区 T-120/T-121/T-122 改动（git HEAD 仍 `89d5b0c`，未提交）。
- 串口：USB-Serial-JTAG（COM3），波特率对 USJ 无意义，命令照发。
- 本次**不需要 fullclean**（没动 sdkconfig / 分区表），普通 build 即可。若你之前动过配置则必须 fullclean。
- 手机 App 已安装、蓝牙已开，用于阶段 3 的旋转和 BLE 断连测试。

---

## 阶段 1 · 编译烧录

```bash
idf.py -C F:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF -p COM3 -b 115200 flash monitor
```

预期：编译通过（T-121 的 `adv_restart_schedule` 前向声明已补，不应再报 not declared）。
记录：编译结果 □ 通过 □ 失败（贴错误）

---

## 阶段 2 · 启动日志核对（最重要）

烧录后 monitor 会打印启动日志。逐条 grep，把实测值填进"实测"栏。

### 2.1 内存时间线（6 个打点，看顺序 + 数值）

期望顺序：`setup.baseline → after.dmaReserve → after.bleInit → after.voiceUiInit → after.displayInit → before.advStart`

grep 关键词：`[MEMPROBE]`

| 打点 | 关注字段 | 期望 | 实测 |
|---|---|---|---|
| `setup.baseline` | intDMA largest | ≈ 57344 | |
| `after.dmaReserve` | intDMA largest | 预留后仍 ≥ 47104（8KB fastBuf 已锁定） | |
| `after.bleInit` | intDMA free | ≈ 86000（非旧的 91B） | |
| `after.voiceUiInit` | int8 free | ≈ 33000，min 不再见底 | |
| `after.displayInit` | intDMA largest | 应 ≥ 4096（新 fastBuf 每块 4KB） | |
| `before.advStart` | intDMA free | ≈ 7900 | |

□ 顺序正确且数值符合　□ 异常（贴日志）

> 关键：T-122 把 fastBuf 分配提前到 `after.dmaReserve`，所以在 baseline 的 57344 大块里就锁定了。若 `after.dmaReserve` 后 intDMA largest 骤降说明预留成功（8KB 被切走）。

### 2.2 显示 DMA 分配成功（T-122 成败判据）

grep 关键词：`ALLOC fail`、`panel fallback`、`display=`

| 检查项 | 期望（通过） | 失败表现 |
|---|---|---|
| `ALLOC fail resource=display-dma` | **不出现** | 出现即 fastBuf 仍没拿到 |
| `DISPLAY fast DMA unavailable; using panel fallback` | **不出现** | 出现即退回慢速同步绘制（卡顿根源） |
| `$MEM` 的 `display=` | `async-double` | `sync-single` 或其他 |

□ 三项全通过　□ 任一失败（**这是 T-122 的核心目标，失败需贴日志**）

> 注意：旧固件失败日志是 `bytes=8192 largest=7680`；T-122 已把块减半，若仍失败会是 `bytes=4096`。无论哪种，只要出现就是没达标。

### 2.3 语音引擎正常（验栈挪 PSRAM 无副作用）

grep 关键词：`stage=7 done`、`stage=3.2 mn->create`

| 检查项 | 期望 | 实测 |
|---|---|---|
| `stage=3.2 mn->create -> ...` | 成功（非挂死、无重启） | |
| `stage=7 done` | 出现 | |
| `after tasks create` 的 psram | 比旧固件多 ~10KB（栈挪走了） | |

□ 通过　□ 异常（贴日志）

### 2.4 BLE 广播与断连（确认 T-121 成果不回退）

grep 关键词：`adv fields ok`、`ADVERTISING STARTED`、`adv restart callout fired`、`[ASSERT]`

| 检查项 | 期望 | 实测 |
|---|---|---|
| `adv fields ok: flags+appearance+128bit NUS UUID` | 出现（无 rc=519） | |
| `ADVERTISING STARTED name='HYC-2E4A'` | 出现，且广播含 NUS UUID | |
| 手机能扫到 `HYC-2E4A` | 能 | |
| `spinlock` / `[ASSERT]` | **不出现** | |

□ 通过　□ 异常（贴日志）

> 配对握手 `pairing smp_status=8` / 无 `PASSKEY_ACTION` 是已知的独立问题，本轮不计入 T-122 成败，但请如实记录是否仍存在。

---

## 阶段 3 · 串口命令核对

在 monitor 里手动输入以下命令（每条回车）。

### 3.1 `$MEM`

```
$MEM
```

期望输出（数值填实测）：

```
MEM stage=ready seen=0x01
MEM display=async-double mapStorage=lazy/unavailable mapInitFailed=0
MEM psram free=______ total=8388608 largest=______ minEver=______
MEM int8  free=______ total=218027 largest=______ minEver=______
MEM intDMA free=______ total=209915 largest=______ minEver=______
MEM int32 free=______ total=218027 largest=______ (IRAM+DRAM)
MEM rtc   free=______ total=8112
```

判读：
- `intDMA largest` 应 ≥ 4096（能装下 4KB fastBuf）
- `int8 free` 稳态应比旧固件（1999）明显宽裕
- `psram total=8388608` 说明 T-118 XIP 关闭仍生效

### 3.2 `$MEMDUMP`（可选，逐块明细）

```
$MEMDUMP
```

> 该命令的逐块 dump 走 UART0，USB-Serial-JTAG 的 monitor 可能只回显命令本身、看不到 dump 正文。看不到不影响验收，跳过即可。

### 3.3 `$STAT`（刷屏统计）

```
$STAT
```

关注 flush 相关统计，确认刷屏任务在跑。

---

## 阶段 4 · 交互测试（验溢出修复 + 用户体验）

### 4.1 主页滑动（验 T-118 显示恢复）

- 在主页左右滑动翻页。
- 期望：滑动流畅、能翻页，无卡住。
- □ 通过　□ 异常

### 4.2 表盘选择器缩略图（验 T-118）

- 进入表盘选择页。
- 期望：显示**真实缩略图**，不是示意图/默认图。
- □ 通过　□ 异常

### 4.3 时钟走时与拖影（T-122 主诉）

- 观察表盘秒针/数字走动 ≥ 30 秒。
- 期望：走动连续，**无跳秒、无拖影、无残影**。
- □ 通过　□ 异常（这是用户报告的核心症状，必须重点确认）

### 4.4 屏幕旋转（验 FAST_ROW_BLOCK 溢出修复）

旋转通过**手机 App 发命令**（串口 console 只接受 `$` 开头的命令，不能发 `#R`）：

| 操作 | App 发送 | 期望 |
|---|---|---|
| 转 90° | `#R,1` | 画面正常、不花屏、不重启 |
| 转 270° | `#R,3` | 同上 |
| 任意角度 135° | `#D135` | 同上 |

> 这是 T-122 最关键的深度验证：旧代码在旋转/偏移路径用 3728 像素块会写爆新缓冲（2048），已改 1864（4 行对齐）。若旋转后花屏或重启，说明溢出修复有问题。
> 测完请发 `#R,0` 或 `#D0` 转回 0°。

□ 三项全通过　□ 异常（贴日志/现象）

### 4.5 防烧屏偏移（可选深度验证）

- 条件：0° 方向、fastDev 可用、无触摸/拖动/滑动、休眠关闭，静置满 **10 分钟**。
- 期望日志出现：`OLED shift x=.. y=..`，画面整体轻微平移且无花屏。
- □ 通过　□ 未等到 10 分钟（跳过，不影响验收）
- 说明：该路径也依赖 FAST_ROW_BLOCK 修复，但默认 10 分钟才触发一次，等不起可跳过；4.4 的旋转已覆盖同一段代码。

### 4.6 语音唤醒与命令

- 说「你好小鑫」→ 期望有唤醒胶囊显示。
- 说「开启巡航 / 关闭巡航 / 切换表盘」→ 期望有命令胶囊显示。
- □ 通过　□ 异常

### 4.7 BLE 断连重连

- 手机 App 断开连接，观察日志：应出现 `adv restart callout fired`，无 `[ASSERT]` / `spinlock`。
- 手机重新扫描，应能再次发现并连接 `HYC-2E4A`。
- □ 通过　□ 异常

---

## 阶段 5 · 总判定

### 通过（GO）标准 —— 全部满足才算 T-122 验收通过

1. □ 编译通过
2. □ 无 `ALLOC fail resource=display-dma`
3. □ 无 `DISPLAY fast DMA unavailable; using panel fallback`
4. □ `$MEM display=async-double`
5. □ 时间走动连续、无拖影（主诉症状消失）
6. □ 旋转 90°/270°/任意角度 不花屏不重启
7. □ 语音 `stage=7 done`，唤醒/命令胶囊正常
8. □ BLE `ADVERTISING STARTED`，断连 `callout fired` 无 ASSERT
9. □ 主页滑动、表盘缩略图正常（T-118 不回退）

### 失败分支处理

| 失败项 | 含义 | 下一步 |
|---|---|---|
| 2.2 display-dma 仍失败 | 连续块仍不够 | 贴 `$MEM` + `[MEMPROBE]`，考虑 FAST_PIX 再减半或砍 BLE controller 缓冲 |
| 4.4 旋转花屏/重启 | 溢出修复遗漏 | 贴现象 + backtrace，核对 `FAST_ROW_BLOCK` 所有应用点 |
| 2.3 语音异常 | 栈挪 PSRAM 影响实时性 | 贴 `[SRINIT]`，必要时把栈挪回 internal |
| 2.4 BLE 回退 | 前置/异步被破坏 | 贴 `[BLEMEM]` 全量 |

---

## 附：贴日志时请包含

1. 完整启动日志（从 `boot:` 到 `MotoNav ready`），不要过滤——内存打点和显示分配在中间。
2. `$MEM` 输出全文。
3. 若旋转测试异常，附当时的日志和 backtrace。
4. 明确写出阶段 4 的主观现象（走时是否连续、拖影是否消失、旋转是否花屏）。

> 已知的独立问题（本轮不计入成败）：`pairing smp_status=8`、无 `PASSKEY_ACTION`——App 能连能订阅但配对握手未完成，疑似 iOS 忽略 Slave Security Request，待显示验收通过后单独处理。
