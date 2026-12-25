// PLAN-026: Apple Notification Center Service (ANCS) GATT Client over the existing authenticated NUS link.
// The device is GATT Server (NUS) and GATT Client (ANCS) on the same connection; iOS is the Notification Provider.
// NimBLE callbacks only enqueue raw notification bytes; parsing and fig_notify() run on the frame loop.
#include "fig_bt_internal.h"
#include "figos.h"                            // fig_notify

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs_mbuf.h"
#include "os/os_mbuf.h"

static const char *TAG = "fig_bt_ancs";

// ANCS Service 7905F431-B5CE-4E99-A40F-4B1E122D00D0
static const ble_uuid128_t ANCS_UUID = BLE_UUID128_INIT(
    0xD0, 0x00, 0x2D, 0x12, 0x1E, 0x4B, 0x0F, 0xA4, 0x99, 0x4E, 0xCE, 0xB5, 0x31, 0xF4, 0x05, 0x79);
// Notification Source 9FBF120D-6301-42D9-8C58-25E699A21DBD
static const ble_uuid128_t NS_UUID = BLE_UUID128_INIT(
    0xbd, 0x1d, 0xa2, 0x99, 0xe6, 0x25, 0x58, 0x8c, 0xd9, 0x42, 0x01, 0x63, 0x0d, 0x12, 0xbf, 0x9f);
// Control Point 69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9
static const ble_uuid128_t CP_UUID = BLE_UUID128_INIT(
    0xd9, 0xd9, 0xaa, 0xfd, 0xbd, 0x9b, 0x21, 0x98, 0xa8, 0x49, 0xe1, 0x45, 0xf3, 0xd8, 0xd1, 0x69);
// Data Source 22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB
static const ble_uuid128_t DS_UUID = BLE_UUID128_INIT(
    0xfb, 0x7b, 0x7c, 0xce, 0x6a, 0xb3, 0x44, 0xbe, 0xb5, 0x4b, 0xd6, 0x24, 0xe9, 0xc6, 0xea, 0x22);

enum {
    ANCS_EVT_ADDED    = 0,
    ANCS_EVT_MODIFIED = 1,
    ANCS_EVT_REMOVED  = 2,
};
enum {
    ANCS_FLAG_SILENT    = 1 << 0,
    ANCS_FLAG_IMPORTANT = 1 << 1,
    ANCS_FLAG_PREEXIST  = 1 << 2,
};
enum {
    ANCS_CMD_GET_ATTRS = 0,
};
enum {
    ANCS_ATTR_APP_ID = 0,
    ANCS_ATTR_TITLE  = 1,
    ANCS_ATTR_MSG    = 3,
};

#define ANCS_Q_SLOTS 8
#define ANCS_Q_MAX   256
#define ANCS_DS_MAX  768
#define ANCS_DS_IDLE_S 0.20

typedef struct {
    uint16_t handle;
    uint16_t len;
    uint8_t data[ANCS_Q_MAX];
} ancs_pkt_t;

static ancs_pkt_t s_q[ANCS_Q_SLOTS];      // ~2 KiB internal DRAM, under a portMux (like fig_bt_rxq)
static volatile int s_q_head, s_q_tail;
static portMUX_TYPE s_q_mux = portMUX_INITIALIZER_UNLOCKED;

static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_ns, s_ds, s_cp, s_svc_end;
static int s_subscribed;
static bool s_available, s_discovering;
static uint32_t s_events, s_last_uid, s_ds_packets, s_notifies;

// Data Source reassembly (PSRAM, allocated on demand)
static uint8_t *s_ds_buf;
static int s_ds_len;
static uint32_t s_ds_uid;
static double s_ds_at;
static uint8_t s_ds_seen;
static char s_title[48], s_text[120], s_app[32];

static void ds_flush(void);
static int chr_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg);
static int dsc_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg);
static int sub_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg);

static int svc_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    (void)arg;
    if (!svc) {
        // NimBLE calls the discovery callback once more with svc==NULL to end the procedure.
        if (err->status != 0) ESP_LOGW(TAG, "ANCS service discovery ended status=%d", err->status);
        return 0;
    }
    if (err->status != 0) {
        ESP_LOGW(TAG, "ANCS service discovery status=%d", err->status);
        s_discovering = false;
        return 0;
    }
    s_svc_end = svc->end_handle;
    s_available = true;
    ESP_LOGI(TAG, "ANCS service found handles=%u..%u", svc->start_handle, svc->end_handle);
    return ble_gattc_disc_all_chrs(conn, svc->start_handle, svc->end_handle, chr_cb, NULL);
}

static int chr_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg)
{
    (void)arg;
    if (err->status != 0) {
        s_discovering = false;
        return err->status;
    }
    if (ble_uuid_cmp(&chr->uuid.u, &NS_UUID.u) == 0 && (chr->properties & BLE_GATT_CHR_PROP_NOTIFY)) {
        s_ns = chr->val_handle;
        return ble_gattc_disc_all_dscs(conn, chr->val_handle, s_svc_end, dsc_cb, NULL);
    }
    if (ble_uuid_cmp(&chr->uuid.u, &DS_UUID.u) == 0 && (chr->properties & BLE_GATT_CHR_PROP_NOTIFY)) {
        s_ds = chr->val_handle;
        return ble_gattc_disc_all_dscs(conn, chr->val_handle, s_svc_end, dsc_cb, NULL);
    }
    if (ble_uuid_cmp(&chr->uuid.u, &CP_UUID.u) == 0 && (chr->properties & BLE_GATT_CHR_PROP_WRITE)) {
        s_cp = chr->val_handle;
    }
    ESP_LOGI(TAG, "ANCS chars NS=%u DS=%u CP=%u", s_ns, s_ds, s_cp);
    return 0;
}

static int cp_write_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    ESP_LOGI(TAG, "CP write status=%d", err->status);
    return 0;
}

static int dsc_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)chr_val_handle; (void)arg;
    if (err->status != 0) return err->status;
    if (ble_uuid_cmp(&dsc->uuid.u, BLE_UUID16_DECLARE(BLE_GATT_DSC_CLT_CFG_UUID16)) == 0) {
        static const uint8_t enable[2] = { 0x01, 0x00 };
        return ble_gattc_write_flat(conn, dsc->handle, enable, sizeof enable, sub_cb, NULL);
    }
    return 0;
}

static int sub_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (err->status == 0) {
        s_subscribed++;
        ESP_LOGI(TAG, "ANCS CCCD subscribed (%d/2)", s_subscribed);
    } else {
        ESP_LOGW(TAG, "ANCS CCCD subscribe failed status=%d", err->status);
    }
    return 0;
}

void fig_bt_ancs_start(uint16_t conn)
{
    if (conn == BLE_HS_CONN_HANDLE_NONE || s_discovering || s_subscribed >= 2) return;
    s_conn = conn;
    s_discovering = true;
    s_ns = s_ds = s_cp = 0;
    s_subscribed = 0;
    int rc = ble_gattc_disc_svc_by_uuid(conn, &ANCS_UUID.u, svc_cb, NULL);
    if (rc != 0) {
        s_discovering = false;
        ESP_LOGW(TAG, "ANCS discover start rc=%d", rc);
    }
}

void fig_bt_ancs_reset(void)
{
    portENTER_CRITICAL(&s_q_mux);
    s_q_head = s_q_tail = 0;
    portEXIT_CRITICAL(&s_q_mux);
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    s_ns = s_ds = s_cp = s_svc_end = 0;
    s_subscribed = 0;
    s_available = s_discovering = false;
    s_ds_len = 0; s_ds_seen = 0;
    s_title[0] = s_text[0] = s_app[0] = 0;
    if (s_ds_buf) { heap_caps_free(s_ds_buf); s_ds_buf = NULL; }
}

void fig_bt_ancs_notify_rx(const struct ble_gap_event *event)
{
    if (event->notify_rx.conn_handle != s_conn || !event->notify_rx.om) return;
    uint16_t h = event->notify_rx.attr_handle;
    if (h != s_ns && h != s_ds) return;
    uint16_t len = OS_MBUF_PKTLEN(event->notify_rx.om);
    if (!len || len > ANCS_Q_MAX) return;
    ancs_pkt_t p;
    p.handle = h; p.len = len;
    uint16_t copied = 0;
    if (ble_hs_mbuf_to_flat(event->notify_rx.om, p.data, len, &copied) != 0 || !copied) return;
    p.len = copied;
    ESP_LOGI(TAG, "rx %s len=%u", h == s_ns ? "NS" : "DS", copied);
    portENTER_CRITICAL(&s_q_mux);
    int next = (s_q_head + 1) % ANCS_Q_SLOTS;
    if (next == s_q_tail) s_q_tail = (s_q_tail + 1) % ANCS_Q_SLOTS;   // drop oldest
    s_q[s_q_head] = p;
    s_q_head = next;
    portEXIT_CRITICAL(&s_q_mux);
}

// Copy at most cap-1 bytes, never splitting a UTF-8 sequence.
static void utf8_copy(char *dst, size_t cap, const uint8_t *src, int len)
{
    if (len > (int)cap - 1) len = (int)cap - 1;
    int n = 0;
    while (n < len) {
        uint8_t c = src[n];
        int seq = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 :
                  (c & 0xF8) == 0xF0 ? 4 : 1;
        if (n + seq > len) break;
        memcpy(dst + n, src + n, seq);
        n += seq;
    }
    dst[n] = 0;
}

static const char *category_name(uint8_t cat)
{
    switch (cat) {
    case 1: return "来电";
    case 2: return "未接来电";
    case 3: return "语音留言";
    case 4: return "社交消息";
    case 5: return "日程提醒";
    case 6: return "邮件";
    case 7: return "新闻";
    case 8: return "健康健身";
    case 9: return "财经";
    case 10: return "位置";
    case 11: return "娱乐";
    default: return "通知";
    }
}

static const char *app_name(const char *id)
{
    if (!id || !*id) return NULL;
    if (strstr(id, "WeChat") || strstr(id, "wechat") || strstr(id, "tencent.xin")) return "微信";
    if (strstr(id, "MobileSMS")) return "短信";
    if (strstr(id, "mobilephone")) return "电话";
    if (strstr(id, "Mail")) return "邮件";
    if (strstr(id, "Calendar")) return "日历";
    return NULL;
}

static void request_attrs(uint32_t uid)
{
    if (!s_cp || s_conn == BLE_HS_CONN_HANDLE_NONE) return;
    // GetNotificationAttributes: cmd(1) + UID(4) + AppIdentifier(0) + Title(1, max 40)
    // A/B: minimal attribute set first; iOS silently rejects the whole response if any attribute is invalid.
    uint8_t cmd[9] = {
        ANCS_CMD_GET_ATTRS,
        (uint8_t)uid, (uint8_t)(uid >> 8), (uint8_t)(uid >> 16), (uint8_t)(uid >> 24),
        ANCS_ATTR_APP_ID,
        ANCS_ATTR_TITLE,  40, 0,
    };
    int rc = ble_gattc_write_flat(s_conn, s_cp, cmd, sizeof cmd, cp_write_cb, NULL);
    ESP_LOGI(TAG, "CP GetNotificationAttributes uid=%lu handle=%u rc=%d", (unsigned long)uid, s_cp, rc);
}

static void ds_flush(void)
{
    if (s_ds_len > 0 && (s_title[0] || s_text[0] || s_app[0])) {
        const char *src = app_name(s_app);
        if (!src) src = s_title[0] ? s_title : category_name(s_ds_seen);
        char title[48];
        snprintf(title, sizeof title, "%s", src);
        s_notifies++;
        ESP_LOGI(TAG, "notify title='%s' text='%s'", title, s_text[0] ? s_text : s_title);
        fig_notify(NULL, title, s_text[0] ? s_text : s_title, NULL, NULL);
    }
    s_ds_len = 0; s_ds_seen = 0;
    s_title[0] = s_text[0] = s_app[0] = 0;
}

// Parse complete [AttrID(1) + Len(2 LE) + Value] records; keep any partial tail for the next chunk.
static void ds_parse(uint32_t uid)
{
    if (!s_ds_buf) return;
    int off = 0;
    while (off + 3 <= s_ds_len) {
        uint8_t id = s_ds_buf[off];
        int len = s_ds_buf[off + 1] | (s_ds_buf[off + 2] << 8);
        if (off + 3 + len > s_ds_len) break;             // incomplete attribute: wait for next chunk
        const uint8_t *v = s_ds_buf + off + 3;
        if (id == ANCS_ATTR_APP_ID) utf8_copy(s_app, sizeof s_app, v, len);
        else if (id == ANCS_ATTR_TITLE) utf8_copy(s_title, sizeof s_title, v, len);
        else if (id == ANCS_ATTR_MSG) utf8_copy(s_text, sizeof s_text, v, len);
        off += 3 + len;
    }
    if (off) {
        s_ds_len -= off;
        if (s_ds_len) memmove(s_ds_buf, s_ds_buf + off, s_ds_len);
    }
    if (uid == s_ds_uid && s_ds_len == 0 && (s_title[0] || s_text[0] || s_app[0])) ds_flush();
}

void fig_bt_ancs_pump(void)
{
    double now = (double)esp_timer_get_time() / 1e6;
    if (s_ds_len && now - s_ds_at > ANCS_DS_IDLE_S) ds_flush();

    for (int i = 0; i < ANCS_Q_SLOTS; i++) {
        ancs_pkt_t p;
        bool got = false;
        portENTER_CRITICAL(&s_q_mux);
        if (s_q_tail != s_q_head) {
            p = s_q[s_q_tail];
            s_q_tail = (s_q_tail + 1) % ANCS_Q_SLOTS;
            got = true;
        }
        portEXIT_CRITICAL(&s_q_mux);
        if (!got) break;

        if (p.handle == s_ns && p.len >= 8) {
            uint8_t evt = p.data[0], flags = p.data[1], cat = p.data[2];
            uint32_t uid = (uint32_t)p.data[4] | ((uint32_t)p.data[5] << 8) |
                           ((uint32_t)p.data[6] << 16) | ((uint32_t)p.data[7] << 24);
            s_events++; s_last_uid = uid;
            ESP_LOGI(TAG, "NS evt=%u flags=0x%02x cat=%u uid=%lu", evt, flags, cat, (unsigned long)uid);
            if (evt == ANCS_EVT_ADDED && !(flags & ANCS_FLAG_PREEXIST) && !(flags & ANCS_FLAG_SILENT)) {
                s_ds_seen = cat;
                request_attrs(uid);
            }
        } else if (p.handle == s_ds && p.len >= 5 && p.data[0] == ANCS_CMD_GET_ATTRS) {
            uint32_t uid = (uint32_t)p.data[1] | ((uint32_t)p.data[2] << 8) |
                           ((uint32_t)p.data[3] << 16) | ((uint32_t)p.data[4] << 24);
            if (!s_ds_buf) s_ds_buf = heap_caps_malloc(ANCS_DS_MAX, MALLOC_CAP_SPIRAM);
            if (!s_ds_buf) continue;
            if (uid != s_ds_uid || s_ds_len == 0) {
                ds_flush();
                s_ds_uid = uid;
            }
            int n = p.len - 5;
            if (s_ds_len + n > ANCS_DS_MAX) n = ANCS_DS_MAX - s_ds_len;
            if (n > 0) {
                s_ds_packets++;
                ESP_LOGI(TAG, "DS uid=%lu n=%d total=%d", (unsigned long)uid, n, s_ds_len + n);
                memcpy(s_ds_buf + s_ds_len, p.data + 5, n);
                s_ds_len += n;
                s_ds_at = now;
                ds_parse(uid);
            }
        }
    }
}

void fig_bt_ancs_diag(void)
{
    printf("ancs enabled=1 available=%d subscribed=%d events=%lu ds_packets=%lu notifies=%lu last_uid=%lu\n",
           (int)s_available, s_subscribed, (unsigned long)s_events, (unsigned long)s_ds_packets,
           (unsigned long)s_notifies, (unsigned long)s_last_uid);
}
