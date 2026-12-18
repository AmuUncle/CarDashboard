// PLAN-013 stage 3: advertising fields and the asynchronous restart callout.
// MotoNav's T-121 rule: never call ble_gap_adv_set_fields() from inside a GAP callback (HCI lock held).
// gap_event only schedules a callout on NimBLE's default eventq; the callout runs without that lock.

#include "fig_bt.h"
#include "fig_bt_internal.h"

#include <string.h>

#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "host/ble_gap.h"
#include "host/ble_hs_adv.h"

#define FIG_BT_GENERIC_HID 0x0040

static const char *TAG = "fig_bt_adv";
static struct ble_npl_callout s_restart_co;
static bool s_co_ready;

static void restart_cb(struct ble_npl_event *ev)
{
    (void)ev;
    fig_bt_adv_start();
}

void fig_bt_adv_init(void)
{
    ble_npl_callout_init(&s_restart_co, nimble_port_get_dflt_eventq(), restart_cb, NULL);
    s_co_ready = true;
}

void fig_bt_adv_restart_async(void)
{
    if (!s_co_ready) return;
    ble_npl_callout_reset(&s_restart_co, 2);
}

void fig_bt_adv_start(void)
{
    if (ble_gap_adv_active()) return;

    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof fields);
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.appearance = FIG_BT_GENERIC_HID;
    fields.appearance_is_present = 1;
    static const ble_uuid128_t nus_uuid = BLE_UUID128_INIT(
        0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
    fields.uuids128 = &nus_uuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;

    // Device name does not fit next to a 128-bit UUID in a 31-byte AD packet; MotoNav puts it in ScanRsp.
    // Degrade exactly like MotoNav: if the controller rejects the fields, drop UUID then appearance
    // instead of returning early and leaving the device unfindable.
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "adv fields full rc=%d, degrading", rc);
        fields.uuids128 = NULL;
        fields.num_uuids128 = 0;
        fields.uuids128_is_complete = 0;
        rc = ble_gap_adv_set_fields(&fields);
    }
    if (rc != 0) {
        fields.appearance_is_present = 0;
        rc = ble_gap_adv_set_fields(&fields);
    }
    if (rc != 0) ESP_LOGE(TAG, "adv fields flags-only rc=%d", rc);

    const char *name = fig_bt_name();
    struct ble_hs_adv_fields rsp;
    memset(&rsp, 0, sizeof rsp);
    rsp.name = (uint8_t *)name;
    rsp.name_len = strlen(name);
    rsp.name_is_complete = 1;
    static ble_uuid16_t hid_uuid = BLE_UUID16_INIT(0x1812);
    rsp.uuids16 = &hid_uuid;
    rsp.num_uuids16 = 1;
    rsp.uuids16_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) ESP_LOGE(TAG, "adv scan rsp rc=%d", rc);

    struct ble_gap_adv_params params;
    memset(&params, 0, sizeof params);
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(fig_bt_own_addr_type, NULL, BLE_HS_FOREVER, &params, fig_bt_gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv start rc=%d (0x%03X)", rc, (unsigned)rc);
    } else {
        ESP_LOGI(TAG, "advertising: '%s' NUS+0x1812", name);
    }
}
