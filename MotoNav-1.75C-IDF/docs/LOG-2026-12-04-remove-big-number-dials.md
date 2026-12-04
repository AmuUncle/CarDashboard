# LOG-2026-12-04 移除橙色/绿色大字表盘

## 方案

- 移除表盘 8「橙色大字」和 9「绿色大字」的固件入口与独立源码。
- 保留原 0–7 表盘编号；渐变纯速度表盘从 10 调整为 8，`DIAL_COUNT` 调整为 9。
- NVS 中旧编号 10 自动迁移到 8；旧编号 8/9 因对应款式已删除，启动时回到经典表盘。
- BLE `#DIAL,10` 作为旧编号兼容别名指向新编号 8；有效范围为 0–8。

## 实施

- 从 `DeviceContext.h` 移除两款枚举值并重排渐变速度编号。
- 从 `HomePage.h` 移除两款 include 和绘制分支，并删除 `DialBigOrange.h`、`DialBigGreen.h`。
- 更新 `MotoNav.ino` 的 NVS 迁移逻辑及 `CommandReceiver.h` 的命令范围/兼容别名。

## 静态检查

- 检查编号连续为 0–8、`DIAL_COUNT=9`，主页循环和 NVS 范围保持一致。
- 搜索确认固件中不再引用 `DIAL_BIGORANGE`、`DIAL_BIGGREEN`、`DialBigOrange`、`DialBigGreen`。
- `git diff --check` 通过；未编译/烧录，待用户本地验收表盘循环、`#DIAL,8`、旧 NVS 迁移和 `#DIAL,10` 兼容行为。
