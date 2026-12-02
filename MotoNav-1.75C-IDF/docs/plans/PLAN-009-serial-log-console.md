# PLAN-009 全局串口日志模块与串口命令

日期：2026-12-02 / 状态：**实施中（待验收）**
任务台账：T-007

## 1. 目标与背景

现状：全项目约 40+ 处裸 `Serial.printf/println`（不含第三方库），无级别控制、无开关，调试时噪音大；串口只出不进，没有本地调试命令（所有命令都靠手机 App 走 BLE）。

目标：

1. 新增日志模块：`error / warn / info / debug` 四级，**默认只显示 warn 及以上**
2. 日志级别可经串口命令修改，**NVS 持久化，重启有效**
3. 串口命令支持：改日志级别、**重启**、**关机**、**查看蓝牙状态**等

验收标准：

- [ ] 默认烧录后串口只见 error/warn，info/debug 不输出
- [ ] `$LOG,3` 后 debug 全部出现；重启后级别仍为 3（NVS 生效）
- [ ] `$REBOOT` 设备重启；`$OFF` 走正常关机；`$BT` 打印蓝牙状态
- [ ] 全部输出带级别前缀，格式统一

## 2. 现状分析

- `Serial.begin(115200)` + `setTxTimeoutMs(0)` 在 `setup()` 最早处，输出路径唯一
- 无 `Serial.available` 读取：串口输入是全新链路，但只在 `loop()` 主线程做，无并发问题
- 重启：`ESP.restart()`；关机：复用 `idlePowerOffShutdown()`（含 PMIC 断电 + 深睡回退，现成且安全）
- 蓝牙状态全局量现成：`bleConnected / bleAuthed / bleName / bleConnHandle / bleConnAt / mediaConnectionEpoch`
- 级别持久化：复用 `Preferences("motonav")`，键 `loglevel`，与 dialstyle 同款读写模式

## 3. 设计方案

### 3.1 日志模块 `src/core/Log.h`

```cpp
// 级别：数值越大越啰嗦
enum : uint8_t { LOG_ERROR=0, LOG_WARN=1, LOG_INFO=2, LOG_DEBUG=3 };
uint8_t logLevel = LOG_WARN;                    // 默认只显示 warn 及以上

#define LOGE(...) logPrintf(LOG_ERROR,"E",__VA_ARGS__)
#define LOGW(...) logPrintf(LOG_WARN ,"W",__VA_ARGS__)
#define LOGI(...) logPrintf(LOG_INFO ,"I",__VA_ARGS__)
#define LOGD(...) logPrintf(LOG_DEBUG,"D",__VA_ARGS__)

inline void logPrintf(uint8_t lv, const char *tag, const char *fmt, ...) {
  if (lv > logLevel) return;
  char buf[256];
  va_list ap; va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.printf("[%s][%lu] %s\n", tag, millis(), buf);   // [E][15230] 内容
}
```

要点：

- 单翻译单元架构下 header-only + 全局 `logLevel`，与项目现有模式一致
- 级别语义：`lv > logLevel` 则丢弃 → `logLevel=LOG_WARN` 时 error/warn 通过
- **不引入 tag 参数负担**：转换现有调用时按语义选宏即可，格式统一 `[级别][毫秒]`
- NVS：`pr.putUChar("loglevel", logLevel)`；`setup()` 的 NVS 读取块加 `logLevel = pr.getUChar("loglevel", LOG_WARN)`，越界 clamp 到 0~3
- 开机早期（NVS 读取前）用默认 WARN，NVS 读取后立即生效——启动关键路径日志用 LOGE/LOGW 保证默认可见

### 3.2 串口命令行 `src/core/SerialConsole.h`

`loop()` 每轮 `serialConsoleTick()`：读 `Serial.available` 逐字符入缓冲（≤64 字节，溢出丢弃整行），`\n`/`\r` 触发解析。**命令用 `$` 前缀**，与 BLE 的 `#` 命令区分，互不干扰：

| 命令 | 功能 | 说明 |
|---|---|---|
| `$LOG,n` | 设日志级别 0~3 | 0=error 1=warn 2=info 3=debug；立即生效 + NVS 持久化，回显确认 |
| `$LOG?` | 查当前级别 | |
| `$REBOOT` | 重启 | `ESP.restart()` |
| `$OFF` | 关机 | 调 `idlePowerOffShutdown()`（PMIC 断电，失败自动深睡） |
| `$BT` | 蓝牙状态 | 连接/认证/名称/handle/连接时长/media epoch |
| `$STAT` | 系统状态 | 堆内存（内部+PSRAM）、运行时长、刷屏帧数与平均耗时（`flushCnt/flushMsAcc` 现成） |
| `$HELP` | 打印命令列表 | |

无效命令回显 `ERR unknown, $HELP for list`。

### 3.3 全量转换现有串口输出

40+ 处按语义归类（一次性机械替换，无逻辑改动）：

- 失败/异常（gfx begin failed、缓冲分配失败等）→ `LOGE`
- 状态变化/重要事件（TL OVERLAY、MEDIA AMS、连接相关）→ `LOGI`
- 高频/调试性（perf、prof、TL JUNCTION DRAW 明细）→ `LOGD`
- 启动横幅（Reset reason、MotoNav ready）→ `LOGI`（NVS 读取后可见性随级别）
- 第三方库（SensorLib/GFX_Library）**不动**

## 4. 改动清单

| 文件 | 改动 |
|---|---|
| `src/core/Log.h` | **新增**：级别枚举、`logLevel`、四个宏、`logPrintf` |
| `src/core/SerialConsole.h` | **新增**：`serialConsoleTick()` 串口命令解析 |
| `src/core/FunctionDeclarations.h` | + `serialConsoleTick()` 声明 |
| `MotoNav.ino` setup() | include 两个新头；NVS 块读 `loglevel`；`loop()` 加 `serialConsoleTick()`（紧跟 `pumpRx()` 之后） |
| 全项目 app 代码 | ~40 处 `Serial.printf/println` → `LOGx` 宏（按 §3.3 语义） |

## 5. 风险与边界

- **串口输入丢字符**：115200 下 loop() 每轮 ~16ms（60fps 刷新时最多 ~50 字符缓冲需求），64 字节缓冲 + 每轮全量读取足够；flushSync 期间（~43ms 推屏）可能丢字 → 命令打完回车重发即可，风险可接受
- **`$OFF` 时机**：关机路径会等 flush 完成再断屏，主线程调用安全
- **宏展开长度**：`buf[256]` 上限，超长截断不影响安全
- **包含顺序**：`Log.h` 放 `DeviceContext.h` 之后（用到 millis/Serial 无前置依赖，实际无约束）；`SerialConsole.h` 需在 `Shutdown.h`、`Bluetooth.h` 之后（用到 `idlePowerOffShutdown`、蓝牙状态）——放在 `MotoNav.ino` 现有 `#include "src/power/Shutdown.h"` 之后的 include 区或直接由 `loop()` 可见处处理
- 转换是纯机械替换，不改变任何控制流

## 6. 实施步骤

1. 新建 `Log.h` + NVS 读写 + setup/loop 接线 → 自检宏展开与包含顺序
2. 新建 `SerialConsole.h` + 7 条命令 → 静态走查解析路径
3. 全量转换 40+ 处串口输出（分文件批量替换，每文件过一遍语义）
4. 交付用户烧录验收（对照 §1 验收标准）

## 7. 回滚方式

- 新模块独立文件，删除两个 .h + 三处接线即完全回滚
- NVS 新键 `loglevel` 独立，不触碰既有键；协议（BLE `#` 命令）零改动
- 宏替换回滚 = git diff 反向应用
