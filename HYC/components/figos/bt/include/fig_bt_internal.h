#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "host/ble_gap.h"
#include "host/ble_gatt.h"

// PLAN-020 1a: slots 48->16. s_rxq is a fixed .bss array of sizeof(fig_bt_rx_msg_t)=~528B each, in internal
// DRAM (accessed under a portMUX critical section, so it cannot live in PSRAM). 48 was 24.7 KiB static; 16 is
// 8.3 KiB (saves ~16.5 KiB). fig_bt_rx_pump drains the whole queue once per frame, so what matters is the
// burst a frame interval can hold, not the total. HYC's inbound BLE is only #z cruise snapshots and #TIME
// (few, small); at ~150 KB/s BLE throughput that's ~5 msg/frame, so 16 leaves ~3x headroom. On overflow the
// queue drops the OLDEST and keeps the newest, so the latest state always wins.
#define FIG_BT_RXQ_SLOTS 16
#define FIG_BT_RXQ_MAX 512

typedef struct {
    uint16_t len;
    uint8_t data[FIG_BT_RXQ_MAX];
    uint32_t received_at;
    uint32_t epoch;
    bool authenticated;
} fig_bt_rx_msg_t;

extern volatile bool fig_bt_connected;
extern volatile bool fig_bt_authenticated;
extern volatile uint16_t fig_bt_conn_handle;
extern volatile uint32_t fig_bt_epoch;
extern volatile uint32_t fig_bt_last_rx_ms;
extern volatile uint32_t fig_bt_app_rx_ms;   // last write actually received from the phone App (0 = none on this link)
extern uint8_t fig_bt_own_addr_type;

void fig_bt_gatt_init(void);
void fig_bt_gatt_cache_handles(void);
void fig_bt_gatt_register_cb(struct ble_gatt_register_ctxt *ctxt, void *arg);
void fig_bt_set_tx_subscribe(bool on);
bool fig_bt_tx_subscribed(void);
int fig_bt_tx_notify(const uint8_t *data, uint16_t len);

void fig_bt_rx_push(const uint8_t *data, uint16_t len);
void fig_bt_rx_pump(void);
void fig_bt_handle_message(const uint8_t *data, uint16_t len);

void fig_bt_adv_init(void);
void fig_bt_adv_start(void);
void fig_bt_adv_restart_async(void);

int fig_bt_gap_event(struct ble_gap_event *event, void *arg);

/// 断链 / 解绑：清空手机推送的巡航与导航快照，并主动退出当前前景的对应应用。
void fig__bt_drop_link_apps(void);

/// "#VER,<tag>"：记录手机 App 的编译时间版本号（供 ble 控制台与日志核对协议版本）。
void fig__bt_set_app_ver(const char *s);
const char *fig_bt_app_ver(void);

/// PLAN-026: ANCS GATT Client (callbacks on NimBLE host task, parsing on the frame loop).
void fig_bt_ancs_start(uint16_t conn);
void fig_bt_ancs_reset(void);
void fig_bt_ancs_mtu(uint16_t mtu);
void fig_bt_ancs_notify_rx(const struct ble_gap_event *event);
void fig_bt_ancs_pump(void);
/// PLAN-029: send ANCS PerformNotificationAction for an IncomingCall (0 answer, 1 decline).
void fig_bt_ancs_perform_action(uint32_t uid, int action);
void fig_bt_ancs_diag(void);
