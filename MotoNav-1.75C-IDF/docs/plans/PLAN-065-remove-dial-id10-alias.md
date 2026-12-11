# PLAN-065 彻底去除表盘 id=10 占位别名（编号填平）

- 日期：2026-12-11
- 级别：B（枚举重编号 + 协议 + NVS 迁移，跨 4 文件）
- 关联任务：T-088
- 前置方案：PLAN-062（引入表情表盘）、PLAN-064（表情待机插播逻辑）
- 状态：方案确认

## 1. 背景与目标

表情表盘引入时，为兼容旧 BLE `#DIAL,10`（老 App 用它指向渐变速度），把 id=10 留成"占位洞"：枚举不占名、`DIAL_ROBO_FACE=11`、`DIAL_COUNT=12`。后果：

- 选择器按 `% 12` 循环，会滑过 id=10 这张"幽灵卡"——缩略图被映射成渐变速度，但实际绘制 `drawHomeClock` 没有 case 10、掉进 default 画成经典盘，缩略图与实际不一致。
- 名义 12 个槽位，实际只有 11 款表盘，多一个重复项。

**用户决策（09:50）**：彻底去除 id=10，不需要兼容旧的。

目标：编号填平为 0~10 连续 11 款，`DIAL_COUNT=11`，删除所有占位/别名代码，BLE `#DIAL,10` 不再特殊处理。

## 2. 改动后编号

| id | 表盘 | 变化 |
|---|---|---|
| 0~9 | 经典 / 数字 / 运动 / 速度 / 罗马 / 阿拉伯 / 黑盘 / 极简 / 渐变速度 / 招财犬 | 不变 |
| 10 | **Robot Face 表情** | 从 11 挪到 10 |
| — | （原 10 占位洞） | 删除 |
| DIAL_COUNT | **11** | 12 → 11 |

## 3. 具体改动

### 3.1 `DeviceContext.h:37-42` 枚举

```cpp
// 表盘样式：0~9 现有款（8=渐变速度、9=小财犬）；10=robot-face 表情
enum DialStyleId { DIAL_CLASSIC = 0, DIAL_DIGITAL = 1, DIAL_SPORT = 2, DIAL_SPEED = 3,
                   DIAL_ROMAN = 4, DIAL_ARABIC = 5, DIAL_BLACK = 6,
                   DIAL_MINIMAL = 7, DIAL_GRADIENT_SPEED = 8, DIAL_DOG = 9,
                   DIAL_ROBO_FACE = 10, DIAL_COUNT = 11 };
```
删除"10 保留别名"注释。

### 3.2 `HomePage.h` 名字数组 `:170-173`

12 项 → 11 项，删除 `"Gradient(legacy)"`，表情移到第 10 位（下标 10）：

```cpp
static const char *names[DIAL_COUNT] = {
  "Classic", "Digital", "Sport", "Speed", "Roman", "Arabic", "Black", "Minimal",
  "Gradient", "Lucky Dog", "Robot Face"
};
```

### 3.3 `HomePage.h` 删除两处 `case 10:` 占位

- `drawDialMini` `:264` 的 `case 10:`（fallthrough 到渐变速度）删除
- `dialPickerCapture` `:308` 的 `case 10:` 删除

### 3.4 `CommandReceiver.h:118-125` BLE 分支

去掉 id=10 特殊别名，改为普通范围检查（id=10 现在是表情表盘，自动生效）：

```cpp
// 表盘样式切换：#DIAL,0..10（8 渐变纯速度、9 小财犬、10 robot-face 表情）。回 ACK "DIAL,n"。
if (m.startsWith("#DIAL,")) {
  const int id = m.substring(6).toInt();
  if (id >= 0 && id < DIAL_COUNT) dialStyleSet(id);
  pendingDialAck = "DIAL," + String(dialStyle);
  return;
}
```

### 3.5 `MotoNav.ino:113-125` NVS 读取与迁移（重点）

旧逻辑用 `dialrev` 区分两代编号。重编号后需要处理"用户已存过表情表盘 id=11"的情况——11 现在越界。方案：把 `dialrev` 提升到 2，开机检测 `savedDialRevision < 2` 时做一次迁移：

- 旧值 11（表情表盘）→ 新值 10
- 旧值 10（legacy 占位，实际是渐变速度语义）→ 新值 8（渐变速度）
- 旧值 0~9 → 原样保留

```cpp
const int savedDialStyle = pr.getInt("dialstyle", DIAL_CLASSIC);
const int savedDialRevision = pr.getInt("dialrev", 0);
const bool migrateDialStyle = savedDialRevision < 2;
if (migrateDialStyle) {
  if (savedDialStyle == 11) dialStyle = DIAL_ROBO_FACE;        // 旧表情 id → 新 10
  else if (savedDialStyle == 10) dialStyle = DIAL_GRADIENT_SPEED;  // 旧 legacy 别名 → 渐变速度
  else if (savedDialStyle >= DIAL_CLASSIC && savedDialStyle <= DIAL_DOG)
    dialStyle = savedDialStyle;
  else dialStyle = DIAL_CLASSIC;
} else {
  dialStyle = (savedDialStyle >= 0 && savedDialStyle < DIAL_COUNT)
      ? savedDialStyle : DIAL_CLASSIC;
}
```

迁移写回处 `:140-147`：`migrateDialStyle` 为真时写 `dialrev=2`。`dialStyleSave()`（HomePage.h:456）当前写的是 `dialrev=1`，需同步改为 **2**（否则用户下次换表盘会把 rev 写回 1，导致每次开机都重新迁移）。

### 3.6 注释清理

- `HomePage.h:501` 表情分支注释"23 种洗牌轮播，每 10s 换"已过时（PLAN-064 改成待机插播），顺手修正。
- `FunctionDeclarations.h` 无编号相关，不动。

## 4. 影响评估

- **表盘数量**：12 槽位 → 11 款，选择器分页点 12→11（`:400-401` 用 DIAL_COUNT 自动算，无需改）。
- **BLE**：`#DIAL,0..10`；`#DIAL,10` 现在切表情表盘（旧 App 语义改变，用户已明确不要兼容）。`#DIAL,11` 越界被忽略，ACK 回当前值。
- **NVS**：通过 dialrev=2 迁移，老用户已存的表情盘(11)→10、legacy(10)→8，不会白屏。迁移是一次性的，写回后不再触发。
- **渲染/逻辑**：表情表盘内部逻辑（PLAN-064 待机插播）、缩略图、CMake、库代码全部不动。
- **iOS App**：全项目搜索无 `#DIAL,10/11` 硬编码（表盘由板端长按选择器切换），无需改 App。

## 5. 验收步骤（用户本地 build + flash）

1. 长按主页打开选择器：确认只有 **11 张卡、11 个分页点**，无 Gradient(legacy) 幽灵卡。
2. 滑到最后一页是 Robot Face，确认缩略图（固定 HAPPY 卡通眼）与实际（待机插播表情）一致。
3. 选中表情盘后重启，确认开机仍是表情盘（NVS 保存/读取正常）。
4. BLE `#DIAL,10` 能切入表情盘；`#DIAL,8` 切渐变速度；`#DIAL,11` 无效（ACK 回当前）。
5. 迁移回归：若此前 NVS 存过 11/10，烧录后开机应分别变为表情盘/渐变速度，不白屏。
6. 表情盘待机插播逻辑（PLAN-064）仍正常：neutral 待机 → 随机 10~60s → 插播 8s → 回 neutral。

## 6. 回滚

改动集中在 3 个头 + MotoNav.ino 的 NVS 段，按 §3 逆向恢复即可。若已升级 dialrev=2 的用户回退到旧固件，旧固件 `dialrev>=1` 分支会把 10 当合法值（旧代码 DIAL_COUNT=12，10 是洞）→ 显示经典盘，不会崩溃，可接受。

## 7. 用户确认记录

- 09:38 用户发现 id=10 缩略图与实际不一致；助手定位为 drawHomeClock 缺 case 10。
- 09:41 用户追问实际表盘数量，助手确认 11 款、id=10 是幽灵卡。
- 09:50 用户决定：彻底去除 id=10，不需要兼容旧的。
- 助手查证 iOS App 无硬编码、NVS 有 dialrev 迁移机制，出本案。方案确认后实施。
