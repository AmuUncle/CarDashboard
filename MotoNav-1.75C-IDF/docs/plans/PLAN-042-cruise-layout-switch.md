# PLAN-042 巡航仪表布局切换（多布局架构 + 新布局）

| 项 | 内容 |
|---|---|
| 编号 | PLAN-042 |
| 日期 | 2026-12-08 |
| 级别 | B |
| 状态 | 已实施，待用户验收 |
| 台账 | T-052 |

## 一、目标

用户提供的布局示意图要求：

1. **引入布局切换参数**：保留当前布局作为 layout 0，新增示意图布局作为 layout 1；架构支持以后加 layout 2/3。
2. **新布局（layout 1）坐标**：
   - 道路名：**顶部居中**（y≈60，原限速牌位置）
   - 车速：**保持原位置**（CX, y=150，80px 七段数码 + 描边）
   - 限速：**移到右上角圆形边缘**
   - 巡航里程：**底部显示**（y≈390，原路名牌位置）
3. **前方道路提示不再与路名合并**：`cruiseWarnTxt` 非空时在**顶部弹出独立横幅**，遮住下方路名；App 发空文本清除后自动露出路名。
4. "临时覆盖、画完还原"= 弹出横幅只是当帧盖住路名，每帧全清重绘天然恢复，不改真实数据。

## 二、已确认的决策

| 决策点 | 结论 |
|---|---|
| 切换方式 | **BLE 命令 + 掉电记忆**：`cruiseLayout` 变量 + NVS 持久化 + `#LAYOUT,0/1` + ACK `LAYOUT,n` |
| 提示收起 | **有内容就常驻**：`cruiseWarnTxt` 非空即显示，发空文本清除后露出路名 |
| "临时覆盖"含义 | **指前方提示弹出层**：当帧盖住路名，全清重绘后自动恢复 |

## 三、状态与命令设计

### 3.1 布局参数（照抄 dialStyle 链路）

`src/core/DeviceContext.h`：
```cpp
#define CRUISE_LAYOUT_MAX 2                 // 以后加布局只需 +1
int cruiseLayout = 1;                       // 0=现有布局，1=新示意图布局（默认 1）
String pendingLayoutAck;
```

`MotoNav.ino` setup 读取段（与 dialstyle 同一 `Preferences pr` 块）：
```cpp
cruiseLayout = pr.getInt("cruiselayout", 1);
if (cruiseLayout < 0 || cruiseLayout >= CRUISE_LAYOUT_MAX) cruiseLayout = 1;
```

`src/protocol/CommandReceiver.h`（在所有 `startsWith("#")` 兜底之前）：
```cpp
if (m.startsWith("#LAYOUT,")) {
  const int id = m.substring(8).toInt();
  if (id >= 0 && id < CRUISE_LAYOUT_MAX) {
    cruiseLayout = id;
    Preferences pr;
    if (pr.begin("motonav", false)) { pr.putInt("cruiselayout", id); pr.end(); }
    cruiseRoadResetScroll();
    navDirty = true;
  }
  pendingLayoutAck = "LAYOUT," + String(cruiseLayout);
  return;
}
```

`src/connectivity/Notifications.h`：`sendPendingAck()` 中追加 `pendingLayoutAck` 发送（与 `pendingDialAck` 同构）。

### 3.2 iOS 侧（最小改动）

`NaviBridge.swift` 增加通用发送方法：
```swift
func sendCruiseLayout(_ layout: Int) {
    sendCommand("#LAYOUT,\(layout)")
}
```
**本轮不加 UI 入口**（先用 BLE 调试工具或 DEMO 真机验证）；如需按钮可后续加。

## 四、绘制重构

### 4.1 结构

`drawCruiseDashboard()` 拆成公共帧头 + 两个布局绘制函数：

```cpp
// 公共：DEMO 快照 → 覆盖 → 选背景 → 贴整屏 → drawStatus() → 画完还原
void drawCruiseDashboard() {
  CruiseDemoSnapshot live;
  const bool demo = cruiseDemoOn;
  if (demo) { cruiseDemoSaveLive(live); applyCruiseDemo(); }
  const bool over = hasCam && camLimit > 0 && speedKmh > camLimit;
  const uint16_t *bg = over ? CruiseBgOver::pixels : CruiseBg::pixels;
  gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t *>(bg), W, H);
  drawStatus();
  if (cruiseLayout == 0) drawCruiseLayout0(over);
  else                   drawCruiseLayout1(over);
  needFlush = true;
  if (demo) cruiseDemoRestoreLive(live);
}
```

共用的文本截取 / 滚动绘制抽成 `drawCruiseText(...)`，两个布局都调用，避免重复。

### 4.2 layout 0（现有布局，保持不变）

- 车速 `drawSpeedBlockCruiseDashboard(over)`（内含顶部中心限速牌 + 黄色距离胶囊）
- 底部 y390 胶囊：warn 优先、否则路名，0.72 固定字号 + 超宽滚动

### 4.3 layout 1（新布局）坐标表

466×466 圆屏，CX=233，圆半径 233；所有元素须满足「中心到 CX,CY 距离 + 半尺寸 < 233」。

| 元素 | 位置 | 说明 |
|---|---|---|
| 道路名 | 胶囊 `CX±95, y=46~84`（宽190/高38） | 顶部居中；y=46 时圆内 x∈[94,372]，胶囊 x∈[138,328] 安全 |
| 前方提示横幅 | 胶囊 `CX±100, y=42~86`（宽200/高44） | **覆盖在路名之上**，黄底黑字（沿用现有 warn 配色），非空时常驻 |
| 车速 | `cx=CX, sy=150`，`cnNumberOutlined(...,1.0f)` | 与 layout 0 完全相同，描边+投影 |
| 限速牌 | 中心 `(370, 96)`，半径 28 | 右上圆形边缘；距圆心 √(137²+137²)=194，+28=222<233 安全 |
| 距离文字 | `x=370, y=132` 下方深色胶囊 | 与限速牌同列，不压车速（车速 x∈[135,331]） |
| 巡航里程 | 胶囊 `CX±130, y=384~420`（宽260/高36） | 底部；实施时按圆内验算修正宽度 300→260，胶囊 x∈[103,363] 完全在圆内 |

里程文本：
```cpp
char buf[48];
int km = cruiseDistM / 1000, mins = cruiseDurS / 60;
snprintf(buf, sizeof(buf), "巡航 %d.%dkm · %dmin", km, (cruiseDistM % 1000) / 100, mins);
cnText(cn24, buf, CX, y, 0x9BB0, 1, 0.58f);
```
仅在 `cruiseDistM > 0 || cruiseDurS > 0` 时画（否则空胶囊也不画）。

### 4.4 前方提示弹出层（两布局共用逻辑）

- 判定 `showWarn = cruiseWarnTxt[0] != 0`；源切换时 `cruiseRoadResetScroll()`（T-047 已有，保留）。
- **layout 0**：warn 与路名共用一个底部胶囊（现有行为，不改）。
- **layout 1**：路名画在顶部胶囊；若 `showWarn`，**再画一层黄底横幅覆盖路名区域**，文字用 warn 内容（复用 `drawCruiseText` 滚动逻辑，`cruiseWarnTxt` 走 `cnTextCap`）。
- 每帧全清重绘，warn 清空后下一帧自然恢复路名——无需擦除代码，符合禁局部擦除铁律。

## 五、改动文件清单

| 文件 | 改动 |
|---|---|
| `src/core/DeviceContext.h` | `CRUISE_LAYOUT_MAX`、`cruiseLayout`、`pendingLayoutAck` |
| `src/core/FunctionDeclarations.h` | 无新增函数（绘制函数在本 TU 内部） |
| `MotoNav.ino` | setup 读取 `cruiselayout`；`drawCruiseDashboard` 分流 |
| `src/protocol/CommandReceiver.h` | `#LAYOUT,` 命令 + NVS 写入 + ACK |
| `src/connectivity/Notifications.h` | 发送 `pendingLayoutAck` |
| `src/pages/NavigationPage.h` | 两布局绘制函数 + 共用文本函数 + 限速牌新位置 |
| `ios/MotoNav/NaviBridge.swift` | `sendCruiseLayout(_:)` 发送方法（不加 UI） |

## 六、静态自检清单（已执行）

- [x] `CRUISE_LAYOUT_MAX=2`，越界值回落 1；`#LAYOUT,` 在 `#` 兜底前解析（第 128 行，`#` 兜底在末尾）
- [x] `pendingLayoutAck` 在 `sendPendingAck()` 中发送并清空（与 dial 同构，Notifications.h:44）
- [x] NVS key `cruiselayout` 不与 `dialstyle` 冲突；写入用 `pr.begin("motonav", false)`
- [x] DEMO 快照 save/restore 仍包住整帧，`#LAYOUT` 不改真实 BLE 数据
- [x] 所有新坐标在圆内（限速牌 (370,96) 距圆心≈194+28=222<233；里程胶囊实施时修正为 260 宽，x∈[103,363] 全在圆内）；RGB565 颜色合法
- [x] layout 0 行为等价：裁剪区 CX±79/394~420、avail=150、scale=0.72 与原版逐项一致
- [x] warn 弹出层不写全局、不局部擦除；warn 清空后靠全清恢复
- [x] `git diff --check` 干净；所有消费者（StatusWidgets/NavigationPage/CommandReceiver/Notifications）在 DeviceContext.h(行7) 之后 include
- [x] **不编译、不烧录**（用户约束）

## 七、验收清单（用户 build + flash 后）

1. BLE 发 `#LAYOUT,1` → 切到新布局：路名顶部、车速原位、限速右上、里程底部。
2. 发 `#LAYOUT,0` → 回到现有布局，各元素位置与改动前一致。
3. 掉电重启 → 布局保持最后一次选择（NVS 生效）。
4. layout 1 下 DEMO 模式发 warn → 顶部黄底横幅盖住路名；清 warn → 路名恢复。
5. 长路名在顶部胶囊内滚动，不溢出圆屏；超速时红环背景仍正常。
