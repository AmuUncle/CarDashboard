// PLAN-013 stage 3 / PLAN-026: advertising fields and the asynchronous restart callout.
// MotoNav's T-121 rule: never call ble_gap_adv_set_fields() from inside a GAP callback (HCI lock held).
// gap_event only schedules a callout on NimBLE's default eventq; the callout runs without that lock.
//
// PLAN-026: AD must carry ANCS Service Solicitation (0x15) + HID 0x1812 so iOS shows
// "显示通知" and publishes the ANCS service. NUS moves to ScanRsp (CoreBluetooth still finds it).
//   AD  = flags(3) + HID 0x1812(4) + sol_uuids128(18) = 25 B <= 31
//   RSP = NUS 128-bit(18) + "HYC-XXXX"(10)            = 28 B <= 31

#include "fig_bt.h"
#include "fig_bt_internal.h"

#include <string.h>

#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "host/ble_gap.h"
#include "host/ble_hs_adv.h"

static const char *TAG = "fig_bt_adv";

// Apple Notification Center Service: 7905F431-B5CE-4E99-A40F-4B1E122D00D0 (little-endian wire order)
static const ble_uuid128_t s_ancs_sol = BLE_UUID128_INIT(
    0xD0, 0x00, 0x2D, 0x12, 0x1E, 0x4B, 0x0F, 0xA4, 0x99, 0x4E, 0xCE, 0xB5, 0x31, 0xF4, 0x05, 0x79);
static const ble_uuid16_t s_hid_uuid = BLE_UUID16_INIT(0x1812);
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
    fields.uuids16 = &s_hid_uuid;
    fields.num_uuids16 = 1;
    fields.uuids16_is_complete = 1;
    fields.sol_uuids128 = &s_ancs_sol;
    fields.sol_num_uuids128 = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        // Never silently drop the solicitation: without it iOS won't offer "显示通知".
        ESP_LOGE(TAG, "adv fields rc=%d (ANCS solicitation lost)", rc);
        return;
    }

    const char *name = fig_bt_name();
    struct ble_hs_adv_fields rsp;
    memset(&rsp, 0, sizeof rsp);
    static const ble_uuid128_t nus_uuid = BLE_UUID128_INIT(
        0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
    rsp.uuids128 = &nus_uuid;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;
    rsp.name = (uint8_t *)name;
    rsp.name_len = strlen(name);
    rsp.name_is_complete = 1;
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
        ESP_LOGI(TAG, "advertising: '%s' AD=0x1812+ANCS-solicitation RSP=NUS", name);
    }
}
