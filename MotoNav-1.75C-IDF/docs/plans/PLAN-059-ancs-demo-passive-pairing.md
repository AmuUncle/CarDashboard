# PLAN-059 — ble_ancs 官方 demo 改用被动配对（Apple 规范）

日期：2026-12-10
状态：已实施（用户 11:38 选 A「规范被动配对」；11:4x 改完 6 处，静态自检通过），待用户烧录验收
级别：B（改官方 demo 配对触发逻辑 + 补写 CCCD，不动 CarDashboard 业务代码）
关联任务：T-082
目标工程：`F:\develop\workbench\esp32\S3\esp-idf-release-v5.5\examples\bluetooth\bluedroid\ble\ble_ancs`（用户实际编译目录；框架在 D 盘 v5.5.6）

## 1. 背景与诊断结论

T-082 目标：先在官方 `ble_ancs` demo 上跑通 iOS ANCS 链路（配对/发现/订阅/收通知），再决定接入 CarDashboard。

两轮烧录日志对比：

| 轮次 | 认证参数 | 配对协商 | 失败点 | auth_mode |
|---|---|---|---|---|
| 首版 | SC_BOND + IO_CAP_NONE（Just Works） | Just Works sec_level=1 | BOND_PENDING 收 `PAIRING_FAILED_EVT` → 30s 断链 | 0x0 |
| 第二轮 | SC_MITM_BOND + IO_CAP_IO（Numeric Comparison） | **全部成功**：model=5、数字 606067、DHKey 匹配、encr_enable=1、LTK/IRK 写入 sec_level=4 | **同样** BOND_PENDING 收 `PAIRING_FAILED_EVT` → 25s 断链 | 0x0 |

关键结论：**换认证方式无效**——两次都卡在 bond 提交阶段，`auth_mode` 恒为 0x0。根因不是认证参数，是**配对发起时机/方式**。

证据链：
- Apple《Accessory Design Guidelines》23.10（旧版 3.9）："The accessory should not request pairing until an ATT request is rejected using the Insufficient Authentication error code."
- Nordic DevZone 46345 / 36312：连接即 `pm_handler_secure_on_connection()` 请求配对 → iOS 30s 断链 `0x13`；改为 `pm_handler_secure_on_error()`（等 ATT Insufficient Authentication 再配对）→ 解决。
- 本 demo `ESP_GATTC_OPEN_EVT` 一连接就 `esp_ble_set_encryption(..., ENCRYPT_MITM)` 主动请求配对，正是 Apple 禁止、Nordic 踩过的坑。

## 2. 目标与验收

目标：iOS 侧出现带 ⓘ 的已配对设备、不再 25s 断链、通知授权开关常驻、能收到通知。

验收标准（用户本地 `idf.py build flash monitor` 逐项确认）：
1. 串口出现新增诊断打印（见 §4 标记串）。
2. 没有连接瞬间的主动加密请求；CCCD 写先返回 `0x05 (Insufficient Authentication)`，随后触发配对。
3. 配对 `pair status=success`、`auth_mode=0x4`、`bonded device num=1`，不再有 `fail reason=0x66` / `rsn=0x13`。
4. iOS 蓝牙列表出现 ⓘ，详情页「显示通知」开关常驻，连接稳定超过 60s。
5. 发短信/微信，串口打出通知事件与 Title/Message（来电会自动拒接，测试用短信）。

## 3. 设计方案

核心：**把配对从「连接即请求」改为「ATT 按需触发」**。

```
连接 → 发现服务 → 注册 notify → 写 CCCD
                        │
                        ├─ 成功 (0x00) → 订阅完成（链路已加密，无需配对）
                        └─ 0x05 Insufficient Authentication
                                   │
                                   ▼
                         esp_ble_set_encryption(ENCRYPT_MITM)
                                   │
                         配对 NC / DHKey / 加密 / bond
                                   │
                        AUTH_CMPL success → 补写 CCCD → 订阅完成
```

### 3.1 改动点（均在 `ble_ancs_demo.c`）

1. **全局状态**（新增，紧邻 `gl_profile_tab`）：
   - `static bool cccd_auth_pending`（是否因 0x05 挂起补写）
   - `static uint16_t pending_cccd_handle`（触发 0x05 的那个 CCCD 句柄）
   - `static uint8_t pending_notify_en[2]`（暂存 `0x01,0x00`）

2. **`ESP_GATTC_OPEN_EVT`**（约 388 行）：**删除** `esp_ble_set_encryption(...)` 主动加密调用，保留 MTU 请求。改为打印说明"等待 CCCD 触发配对"。

3. **`ESP_GATTC_REG_FOR_NOTIFY_EVT`**（约 497 行）：写 CCCD 用的 `notify_en` 与 CCCD 句柄改为也写入全局 pending 变量（在 `esp_ble_gattc_write_char_descr` 调用处同步记录 `descr_elem_result[i].handle`）。

4. **`ESP_GATTC_WRITE_DESCR_EVT`**（606-612 行）：新增分支——`param->write.status == ESP_GATT_INSUF_AUTHENTICATION (0x05)` 时：
   - 记录 `cccd_auth_pending=true` + 保存 pending 句柄；
   - 调 `esp_ble_set_encryption(remote_bda, ESP_BLE_SEC_ENCRYPT_MITM)` 触发按需配对；
   - 打印诊断。其余非 OK 状态保持原 `ESP_LOGE`。

5. **`ESP_GAP_BLE_AUTH_CMPL_EVT`**（329-336 行）：在 `auth_cmpl.success==true` 且 `cccd_auth_pending==true` 时，补写 CCCD：
   - `esp_ble_gattc_write_char_descr(gattc_if, conn_id, pending_cccd_handle, sizeof(pending_notify_en), pending_notify_en, ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NO_MITM)`；
   - 清 `cccd_auth_pending`；打印诊断。

6. **诊断标记**：保留上一轮加的两条打印（BUILD MARKER / SEC PARAM SET），另加三条流程打印：`CCCD write -> 0x05, trigger on-demand pairing` / `on-demand AUTH success, re-write CCCD` / `CCCD write OK`。

### 3.2 保持不变

- `auth_req=SC_MITM_BOND`、`iocap=ESP_IO_CAP_IO`、`set_encryption` 的 MITM 强度——配对协商已验证成功，不动。
- `NC_REQ_EVT` 自动 confirm(true)——数字比对已通过，不动。
- Data Source 分片重组、通知解析、自动拒接来电——与本次问题无关，不动。
- 广播配置（HID UUID 0x1812 + appearance）——服务发现已成功，不动。

### 3.3 关键约束与风险

| 风险 | 规避 |
|---|---|
| 写 CCCD 若 iOS 不返回 0x05 而是直接成功 | 说明链路已加密，订阅本就完成，属正常路径；诊断打印能区分 |
| AUTH_CMPL 时 GATT conn_id 尚未就绪 | 用 `gl_profile_tab[PROFILE_A_APP_ID].conn_id`（OPEN_EVT 已存），打印实际值便于核对 |
| CCCD 句柄取错（取到 characteristic 而非 descriptor） | 用 `descr_elem_result[i].handle`（`ESP_GATT_UUID_CHAR_CLIENT_CONFIG` 的 descriptor），不是 char_handle |
| 补写 CCCD 失败 | 保留 `ESP_LOGE`，打印 status；不播失败配对流程 |
| 与上一轮 BUILD MARKER 冲突 | 标记串更新为 `20261210-PASSIVE`，便于区分新旧固件 |

## 4. 实施步骤

1. 写方案文档（本文件）→ 用户已确认（11:38 选 A）。
2. 改 `ble_ancs_demo.c` 六处（§3.1）。
3. 静态自检：枚举存在、变量前向声明、BUILD MARKER 更新、无残留主动加密调用。
4. 用户本地重编烧录、重配对验证（§2 五条验收）。
5. 验收通过后更新 TASKS.md（T-082 视情况转「方案确认→实施中」或继续验证）与流水日志。

## 5. 回滚

- 改动全部在官方 demo 单文件，git diff 可逐段回退；CarDashboard 工程零改动。
- 若方案 A 仍失败，下一步候选：抓 SMP 段 `PAIRING_FAILED` 的具体 reason（0x05 触发是否真的发生），或试 Passkey Entry（IO_CAP_OUT + 静态 passkey）。

## 6. 实施期偏离记录（2026-12-10）

- **CCCD 句柄从单值改为数组**：方案 §3.1 原写"pending_cccd_handle 单值"。实施自检发现 NS/DS 两个 CCCD 都会写、都会返回 0x05，单值会重复触发 `esp_ble_set_encryption`（`repeated attempt`）且只补写一个 CCCD。已改为 `pending_cccd_handles[2]` + `pending_cccd_count`，WRITE_DESCR 去重收集、配对只触发一次，AUTH_CMPL 遍历补写全部。
- 固件标记串更新为 `20261210-PASSIVE`（与上一轮 `20261210-MITMNC` 区分）。
- 参数回显 expect 从错误的 `0x03` 修正为 `0x01=IO`（`ESP_IO_CAP_IO`=0x01；`ESP_IO_CAP_NONE` 才是 0x03，上一轮记混）。
- 静态自检：`ESP_GATT_INSUF_AUTHENTICATION`=0x05 在 esp_gatt_defs.h:282 确认；`param->write.handle` 在 esp_gattc_api.h:151 确认；`esp_ble_set_encryption` 全文件仅剩按需触发一处；无 `pending_cccd_handle` 单数残留；case 块已加花括号避免 jump-crosses-initialization；未编译（助手铁律）。

## 7. 用户确认记录

2026-12-10 11:38：用户在「A 规范被动配对 / B 仅延迟时机 / C 换 Passkey」中选择 **A**。
