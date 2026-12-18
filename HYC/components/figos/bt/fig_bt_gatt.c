// PLAN-013 stage 3: the only GATT service is NUS. RX is write-only with ENC/AUTHEN flags, so an
// unauthenticated phone cannot write at the attribute layer. TX is notify-only with an auto CCCD.
// UUID byte order follows MotoNav's BLE_UUID128_INIT (little-endian) exactly.

#include "fig_bt.h"
#include "fig_bt_internal.h"
#include "fig_clock.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "host/ble_hs.h"
#include "host/ble_att.h"
#include "host/ble_hs_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "os/os_mbuf.h"

#define MOTO_UUID128_BYTES(last) \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, (last), 0x00, 0x40, 0x6e

static const char *TAG = "fig_bt_gatt";
static const ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(MOTO_UUID128_BYTES(0x01));
static const ble_uuid128_t s_rx_uuid  = BLE_UUID128_INIT(MOTO_UUID128_BYTES(0x02));
static const ble_uuid128_t s_tx_uuid  = BLE_UUID128_INIT(MOTO_UUID128_BYTES(0x03));
static uint16_t s_rx_handle;
static uint16_t s_tx_handle;
static uint16_t s_tx_cccd_handle;
static volatile bool s_tx_subscribed;

static fig_bt_rx_msg_t s_rxq[FIG_BT_RXQ_SLOTS];
static volatile int s_rx_head;
static volatile int s_rx_tail;
static portMUX_TYPE s_rx_mux = portMUX_INITIALIZER_UNLOCKED;

static int chr_access(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)arg;
    if (attr_handle == s_rx_handle && ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
        if (!len || len > FIG_BT_RXQ_MAX) return 0;   // silent discard, like every unsupported command
        uint8_t buf[FIG_BT_RXQ_MAX];
        uint16_t copied = 0;
        if (ble_hs_mbuf_to_flat(ctxt->om, buf, len, &copied) == 0 && copied) {
            fig_bt_rx_push(buf, copied);
        }
        return 0;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR && attr_handle == s_tx_handle) {
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_chr_def s_nus_chrs[] = {
    { .uuid = &s_rx_uuid.u,
      .access_cb = chr_access,
      .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP |
               BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN,
      .val_handle = &s_rx_handle },
    { .uuid = &s_tx_uuid.u,
      .access_cb = chr_access,
      .flags = BLE_GATT_CHR_F_NOTIFY,
      .val_handle = &s_tx_handle },
    { 0 }
};

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    { .type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &s_svc_uuid.u, .characteristics = s_nus_chrs },
    { 0 }
};

void fig_bt_gatt_register_cb(struct ble_gatt_register_ctxt *ctxt, void *arg)
{
    (void)arg;
    if (ctxt->op == BLE_GATT_REGISTER_OP_CHR) {
        if (ble_uuid_cmp(ctxt->chr.chr_def->uuid, &s_rx_uuid.u) == 0) {
            s_rx_handle = ctxt->chr.val_handle;
        } else if (ble_uuid_cmp(ctxt->chr.chr_def->uuid, &s_tx_uuid.u) == 0) {
            s_tx_handle = ctxt->chr.val_handle;
        }
    } else if (ctxt->op == BLE_GATT_REGISTER_OP_DSC && ctxt->dsc.chr_def) {
        if (ble_uuid_cmp(ctxt->dsc.chr_def->uuid, &s_tx_uuid.u) == 0) {
            s_tx_cccd_handle = ctxt->dsc.handle;
        }
    }
}

void fig_bt_gatt_cache_handles(void)
{
    static const ble_uuid16_t cccd_uuid = BLE_UUID16_INIT(0x2902);
    uint16_t h = 0;
    if (ble_gatts_find_chr(&s_svc_uuid.u, &s_rx_uuid.u, NULL, &h) == 0 && h) s_rx_handle = h;
    h = 0;
    if (ble_gatts_find_chr(&s_svc_uuid.u, &s_tx_uuid.u, NULL, &h) == 0 && h) s_tx_handle = h;
    h = 0;
    if (ble_gatts_find_dsc(&s_svc_uuid.u, &s_tx_uuid.u, &cccd_uuid.u, &h) == 0 && h) s_tx_cccd_handle = h;
    ESP_LOGI(TAG, "NUS handles rx=%u tx=%u cccd=%u", s_rx_handle, s_tx_handle, s_tx_cccd_handle);
}

void fig_bt_gatt_init(void)
{
    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc == 0) rc = ble_gatts_add_svcs(s_gatt_svcs);
    ESP_LOGI(TAG, "NUS service registered rc=%d", rc);
}

void fig_bt_set_tx_subscribe(bool on)
{
    s_tx_subscribed = on;
}

bool fig_bt_tx_subscribed(void)
{
    return s_tx_subscribed;
}

int fig_bt_tx_notify(const uint8_t *data, uint16_t len)
{
    if (!fig_bt_connected || !fig_bt_authenticated || !s_tx_subscribed || !s_tx_handle) {
        return BLE_HS_EDISABLED;
    }
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
    if (!om) return BLE_HS_ENOMEM;
    int rc = ble_gatts_notify_custom(fig_bt_conn_handle, s_tx_handle, om);
    if (rc != 0) os_mbuf_free_chain(om);
    return rc;
}

int fig_bt_notify(const uint8_t *data, uint16_t len)
{
    return fig_bt_tx_notify(data, len);
}

void fig_bt_rx_push(const uint8_t *data, uint16_t len)
{
    if (!data || !len) return;
    if (len > FIG_BT_RXQ_MAX) len = FIG_BT_RXQ_MAX;
    fig_bt_last_rx_ms = esp_timer_get_time() / 1000;
    portENTER_CRITICAL(&s_rx_mux);
    int next = (s_rx_head + 1) % FIG_BT_RXQ_SLOTS;
    if (next == s_rx_tail) s_rx_tail = (s_rx_tail + 1) % FIG_BT_RXQ_SLOTS;
    fig_bt_rx_msg_t *m = &s_rxq[s_rx_head];
    m->len = len;
    m->received_at = (uint32_t)fig_bt_last_rx_ms;
    m->epoch = fig_bt_epoch;
    m->authenticated = fig_bt_authenticated;
    memcpy(m->data, data, len);
    s_rx_head = next;
    portEXIT_CRITICAL(&s_rx_mux);
}

void fig_bt_rx_pump(void)
{
    for (int i = 0; i < 30; i++) {
        fig_bt_rx_msg_t m;
        bool got = false;
        portENTER_CRITICAL(&s_rx_mux);
        if (s_rx_tail != s_rx_head) {
            memcpy(&m, &s_rxq[s_rx_tail], sizeof m);
            s_rx_tail = (s_rx_tail + 1) % FIG_BT_RXQ_SLOTS;
            got = true;
        }
        portEXIT_CRITICAL(&s_rx_mux);
        if (!got) break;
        if (m.epoch != fig_bt_epoch) continue;   // queued before a reconnect: never apply it to the new link
        fig_bt_handle_message(m.data, m.len);
    }
}

// MotoNav's HomeClock.h:22-41 parser, byte for byte in spirit. The whole frame is discarded on any
// bad digit/range; no partial clock change.
static bool parse_fixed_time(const char *p, uint64_t *seconds, int *offset)
{
    if (strncmp(p, "#TIME,", 6) != 0) return false;
    p += 6;
    uint64_t sec = 0;
    unsigned digits = 0;
    while (*p >= '0' && *p <= '9') {
        if (++digits > 10) return false;
        sec = sec * 10 + (uint64_t)(*p++ - '0');
    }
    if (!digits || *p++ != ',' || sec < 1577836800ULL || sec >= 4102444800ULL) return false;
    bool negative = (*p == '-');
    if (negative) p++;
    int off = 0;
    digits = 0;
    while (*p >= '0' && *p <= '9') {
        if (++digits > 5) return false;
        off = off * 10 + (*p++ - '0');
    }
    if (!digits || *p || off > 14 * 3600) return false;
    if (negative) off = -off;
    *seconds = sec;
    *offset = off;
    return true;
}

void fig_bt_handle_message(const uint8_t *data, uint16_t len)
{
    if (!fig_bt_connected || !fig_bt_authenticated || !data || !len) return;
    char text[FIG_BT_RXQ_MAX + 1];
    memcpy(text, data, len);
    text[len] = 0;

    if (len == 1 && text[0] == 'P') return;             // heartbeat: last_rx was updated on enqueue

    if (len == 7 && memcmp(text, "#UNPAIR", 7) == 0) {
        fig_bt_unpair_other();
        return;
    }

    uint64_t utc = 0;
    int offset = 0;
    if (parse_fixed_time(text, &utc, &offset)) fig__clock_set_fixed(utc, offset);
    // Every other command is silently discarded: no ACK, no UI, no state change.
}
