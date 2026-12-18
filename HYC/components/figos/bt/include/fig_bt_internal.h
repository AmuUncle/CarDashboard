#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "host/ble_gap.h"
#include "host/ble_gatt.h"

#define FIG_BT_RXQ_SLOTS 48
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
