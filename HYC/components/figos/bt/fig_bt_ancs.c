// PLAN-026 / PLAN-027: Apple Notification Center Service (ANCS) GATT Client over the existing
// authenticated NUS link. The device is GATT Server (NUS) and GATT Client (ANCS) on the same
// connection; iOS is the Notification Provider.
//
// Compatibility red line (PLAN-027): advertising fields, NUS GATT server, pairing parameters
// (BLE_HS_IO_DISPLAY_ONLY + sm_mitm=1 + active security_initiate) and sdkconfig are untouched,
// so the existing iOS App BLE flow keeps working byte-for-byte.
//
// Threading model:
//   - All ble_gattc_* calls run on the NimBLE host task only (serial GATT state machine +
//     Control Point request queue, scheduled via a NimBLE NPL event/callout).
//   - GAP/NimBLE callbacks only enqueue raw notification bytes into an internal-DRAM ring;
//     DS reassembly, attribute parsing and fig_notify() run on the frame loop (fig_bt_pump).
//   - GATT operations are strictly serialized: one procedure at a time, subscribe Data Source
//     first then Notification Source (NS subscription makes iOS replay existing notifications),
//     and one Control Point request in flight with a timeout.
#include "fig_bt_internal.h"
#include "figos.h"                            // fig_notify

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "nimble/nimble_port.h"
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
    ANCS_FLAG_SILENT     = 1 << 0,
    ANCS_FLAG_IMPORTANT  = 1 << 1,
    ANCS_FLAG_PREEXIST   = 1 << 2,
    ANCS_FLAG_POS_ACTION = 1 << 3,
    ANCS_FLAG_NEG_ACTION = 1 << 4,
};
enum {
    ANCS_CMD_GET_NOTIF_ATTRS = 0,
    ANCS_CMD_GET_APP_ATTRS   = 1,
    ANCS_CMD_PERFORM_ACTION  = 2,
};
enum {
    ANCS_ATTR_APP_ID     = 0,
    ANCS_ATTR_TITLE      = 1,  // needs 2-byte max length
    ANCS_ATTR_SUBTITLE   = 2,  // needs 2-byte max length
    ANCS_ATTR_MESSAGE    = 3,  // needs 2-byte max length
    ANCS_ATTR_MSG_SIZE   = 4,
    ANCS_ATTR_DATE       = 5,
    ANCS_ATTR_POS_ACTION = 6,
    ANCS_ATTR_NEG_ACTION = 7,
};
enum {
    ANCS_APP_ATTR_DISPLAY_NAME = 0,
};

#define ANCS_Q_SLOTS       6
#define ANCS_Q_MAX         512                 // ATT_PREFERRED_MTU=517 -> DS payload can exceed 256
#define ANCS_DS_MAX        2048                // PSRAM reassembly buffer (Title128+Subtitle128+Message512+Date+actions)
#define ANCS_REQ_SLOTS     8                   // Control Point request queue
#define ANCS_APP_CACHE     16                  // cached app display names (PSRAM)
#define ANCS_UID_SEEN      64                  // de-duplicate reported UIDs
#define ANCS_RETRY_MS      5000
#define ANCS_MAX_RETRIES   12                  // 60 s total, then stop until reconnect
#define ANCS_CP_TIMEOUT_MS 5000
#define ANCS_DS_IDLE_S     0.30

typedef struct {
    uint16_t handle;
    uint16_t len;
    uint8_t data[ANCS_Q_MAX];
} ancs_pkt_t;

typedef enum {
    ST_IDLE = 0,
    ST_DISC_SVC,
    ST_DISC_CHRS,
    ST_DISC_DSC_DS,
    ST_SUB_DS,
    ST_DISC_DSC_NS,
    ST_SUB_NS,
    ST_READY,
    ST_RETRY_WAIT,
} ancs_state_t;

typedef enum {
    REQ_NONE = 0,
    REQ_NOTIF_ATTRS,
    REQ_APP_ATTRS,
    REQ_PERFORM_ACTION,                  // PLAN-029: IncomingCall only; cat carries the action (0/1)
} ancs_req_type_t;

typedef struct {
    uint8_t type;
    uint8_t flags;
    uint8_t cat;
    uint32_t uid;
    char app_id[48];
} ancs_req_t;

typedef struct {
    char id[40];
    char name[32];
} ancs_app_entry_t;

// Raw NS/DS packets: internal DRAM, written by the NimBLE host task, drained on the frame loop.
static ancs_pkt_t s_q[ANCS_Q_SLOTS];
static volatile int s_q_head, s_q_tail;
static portMUX_TYPE s_q_mux = portMUX_INITIALIZER_UNLOCKED;

// Serial GATT state machine: exclusively touched from the NimBLE host task.
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_ns, s_ds, s_cp, s_ns_cccd, s_ds_cccd;
static uint16_t s_svc_start, s_svc_end, s_cur_dsc_val;
static uint16_t s_def_handles[16];
static int s_chr_count;
static int s_subscribed;
static bool s_available;
static int s_retries;
static ancs_state_t s_state = ST_IDLE;
static uint32_t s_events, s_last_uid, s_ds_packets, s_notifies;
static struct ble_npl_callout s_retry_co;
static struct ble_npl_event s_cp_ev;
static bool s_npl_ready;

// Control Point queue: host task owns dequeue/write; frame loop enqueues under s_cp_mux.
static ancs_req_t s_cp_q[ANCS_REQ_SLOTS];
static volatile int s_cp_head, s_cp_tail;
static ancs_req_t s_cp_active;
static bool s_cp_pending;
static bool s_cp_ev_queued;
static uint32_t s_cp_sent_ms;
static portMUX_TYPE s_cp_mux = portMUX_INITIALIZER_UNLOCKED;

// DS reassembly and pending notification: frame loop only (PSRAM buffer allocated on demand).
static uint8_t *s_ds_buf;
static int s_ds_len;
static uint32_t s_ds_uid;
static double s_ds_at;
static char s_app_query[48];                  // app_id of the in-flight GetAppAttributes request
static uint32_t s_seen_uid[ANCS_UID_SEEN];
static int s_seen_head;
static ancs_app_entry_t *s_app_cache;         // PSRAM, kept across reconnections

static struct {
    bool ready;
    uint32_t uid;
    uint8_t flags, cat;
    char app_id[48];
    char title[128], subtitle[128], text[512], date[32];
    uint16_t msg_size;
} s_note;

static void start_discovery(void);
static void schedule_retry(void);
static void process_cp(void);
static void enqueue_cp(uint8_t type, uint32_t uid, uint8_t flags, uint8_t cat, const char *app_id);
static void cp_signal(void);
static void cp_finish(void);
static void emit_note(void);
static const char *app_cache_get(const char *id);
static void app_cache_put(const char *id, const char *name);
static bool uid_seen_add(uint32_t uid);
static int svc_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg);
static int chr_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg);
static int dsc_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg);
static int sub_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg);
static int cp_write_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg);
static void retry_cb(struct ble_npl_event *ev);
static void cp_ev_cb(struct ble_npl_event *ev);
static void ds_parse(void);
static void ds_flush(void);

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Copy at most cap-1 bytes, never splitting a UTF-8 sequence; returns bytes written.
static int utf8_copy(char *dst, size_t cap, const uint8_t *src, int len)
{
    if (cap == 0) return 0;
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
    return n;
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

// Fallback mapping when the app display name has not been fetched yet.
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

static const char *app_cache_get(const char *id)
{
    if (!s_app_cache || !id || !*id) return NULL;
    for (int i = 0; i < ANCS_APP_CACHE; i++) {
        if (s_app_cache[i].id[0] && !strcmp(s_app_cache[i].id, id)) return s_app_cache[i].name;
    }
    return NULL;
}

static void app_cache_put(const char *id, const char *name)
{
    if (!id || !*id || !name || !*name) return;
    if (!s_app_cache) {
        s_app_cache = heap_caps_calloc(ANCS_APP_CACHE, sizeof(*s_app_cache), MALLOC_CAP_SPIRAM);
        if (!s_app_cache) return;
    }
    for (int i = 0; i < ANCS_APP_CACHE; i++) {
        if (s_app_cache[i].id[0] && !strcmp(s_app_cache[i].id, id)) {
            utf8_copy(s_app_cache[i].name, sizeof s_app_cache[i].name, (const uint8_t *)name, strlen(name));
            return;
        }
    }
    int slot = 0;
    for (int i = 0; i < ANCS_APP_CACHE; i++) {
        if (!s_app_cache[i].id[0]) { slot = i; break; }
        if (i == ANCS_APP_CACHE - 1) slot = i;    // overwrite the last entry when full
    }
    utf8_copy(s_app_cache[slot].id, sizeof s_app_cache[slot].id, (const uint8_t *)id, strlen(id));
    utf8_copy(s_app_cache[slot].name, sizeof s_app_cache[slot].name, (const uint8_t *)name, strlen(name));
}

static bool uid_seen_add(uint32_t uid)
{
    for (int i = 0; i < ANCS_UID_SEEN; i++) {
        if (s_seen_uid[i] == uid) return true;
    }
    s_seen_uid[s_seen_head] = uid;
    s_seen_head = (s_seen_head + 1) % ANCS_UID_SEEN;
    return false;
}

// ----- NimBLE host task: serial discovery / subscription state machine -----

static void ancs_npl_init(void)
{
    if (s_npl_ready) return;
    ble_npl_callout_init(&s_retry_co, nimble_port_get_dflt_eventq(), retry_cb, NULL);
    ble_npl_event_init(&s_cp_ev, cp_ev_cb, NULL);
    s_npl_ready = true;
}

static void schedule_retry(void)
{
    ble_npl_callout_stop(&s_retry_co);
    s_state = ST_RETRY_WAIT;
    if (s_retries >= ANCS_MAX_RETRIES) {
        ESP_LOGW(TAG, "ANCS discovery stopped after %d retries (enable Share System Notifications)", s_retries);
        return;
    }
    ble_npl_callout_reset(&s_retry_co, ble_npl_time_ms_to_ticks32(ANCS_RETRY_MS));
}

static void retry_cb(struct ble_npl_event *ev)
{
    (void)ev;
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || s_state != ST_RETRY_WAIT) return;
    s_retries++;
    start_discovery();
}

static void start_discovery(void)
{
    if (s_conn == BLE_HS_CONN_HANDLE_NONE) return;
    s_state = ST_DISC_SVC;
    s_ns = s_ds = s_cp = s_ns_cccd = s_ds_cccd = 0;
    s_svc_start = s_svc_end = s_cur_dsc_val = 0;
    s_chr_count = 0;
    s_subscribed = 0;
    int rc = ble_gattc_disc_svc_by_uuid(s_conn, &ANCS_UUID.u, svc_cb, NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "ANCS discover start rc=%d", rc);
        schedule_retry();
    }
}

static int svc_cb(uint16_t conn, const struct ble_gatt_error *err,
                  const struct ble_gatt_svc *svc, void *arg)
{
    (void)arg;
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || conn != s_conn) return 0;
    if (err->status == 0 && svc) {
        s_svc_start = svc->start_handle;
        s_svc_end = svc->end_handle;
        s_available = true;
        ESP_LOGI(TAG, "ANCS service found handles=%u..%u", s_svc_start, s_svc_end);
        return 0;
    }
    // NimBLE calls back once more with svc==NULL / BLE_HS_EDONE to end the procedure.
    if (err->status != BLE_HS_EDONE) {
        ESP_LOGW(TAG, "ANCS service discovery status=%d", err->status);
        schedule_retry();
        return 0;
    }
    if (!s_svc_start) {
        ESP_LOGW(TAG, "ANCS service not found (enable Share System Notifications), retry in %d ms", ANCS_RETRY_MS);
        schedule_retry();
        return 0;
    }
    s_state = ST_DISC_CHRS;
    int rc = ble_gattc_disc_all_chrs(conn, s_svc_start, s_svc_end, chr_cb, NULL);
    if (rc != 0) { ESP_LOGW(TAG, "ANCS char discovery rc=%d", rc); schedule_retry(); }
    return 0;
}

static uint16_t chr_end_handle(uint16_t val_handle)
{
    uint16_t end = s_svc_end;
    for (int i = 0; i < s_chr_count; i++) {
        if (s_def_handles[i] > val_handle && s_def_handles[i] - 1 < end) end = s_def_handles[i] - 1;
    }
    return end;
}

static void discover_descriptors(uint16_t val_handle)
{
    s_cur_dsc_val = val_handle;
    s_state = (val_handle == s_ds) ? ST_DISC_DSC_DS : ST_DISC_DSC_NS;
    int rc = ble_gattc_disc_all_dscs(s_conn, val_handle, chr_end_handle(val_handle), dsc_cb, NULL);
    if (rc != 0) { ESP_LOGW(TAG, "ANCS dsc discovery rc=%d", rc); schedule_retry(); }
}

static int chr_cb(uint16_t conn, const struct ble_gatt_error *err,
                  const struct ble_gatt_chr *chr, void *arg)
{
    (void)arg;
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || conn != s_conn) return 0;
    if (err->status == 0 && chr) {
        if (s_chr_count < (int)(sizeof s_def_handles / sizeof s_def_handles[0])) {
            s_def_handles[s_chr_count++] = chr->def_handle;
        }
        if (ble_uuid_cmp(&chr->uuid.u, &NS_UUID.u) == 0 && (chr->properties & BLE_GATT_CHR_PROP_NOTIFY))
            s_ns = chr->val_handle;
        else if (ble_uuid_cmp(&chr->uuid.u, &DS_UUID.u) == 0 && (chr->properties & BLE_GATT_CHR_PROP_NOTIFY))
            s_ds = chr->val_handle;
        else if (ble_uuid_cmp(&chr->uuid.u, &CP_UUID.u) == 0 && (chr->properties & BLE_GATT_CHR_PROP_WRITE))
            s_cp = chr->val_handle;
        return 0;
    }
    if (err->status != BLE_HS_EDONE) {
        ESP_LOGW(TAG, "ANCS char discovery failed status=%d", err->status);
        schedule_retry();
        return 0;
    }
    ESP_LOGI(TAG, "ANCS chars NS=%u DS=%u CP=%u", s_ns, s_ds, s_cp);
    if (!s_ns || !s_ds || !s_cp) { schedule_retry(); return 0; }
    // Data Source must be subscribed before Notification Source (NS subscription replays history).
    discover_descriptors(s_ds);
    return 0;
}

static int dsc_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)arg;
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || conn != s_conn) return 0;
    if (err->status == 0 && dsc) {
        if (ble_uuid_cmp(&dsc->uuid.u, BLE_UUID16_DECLARE(BLE_GATT_DSC_CLT_CFG_UUID16)) == 0) {
            if (chr_val_handle == s_ds) s_ds_cccd = dsc->handle;
            else if (chr_val_handle == s_ns) s_ns_cccd = dsc->handle;
        }
        return 0;
    }
    if (err->status != BLE_HS_EDONE) {
        ESP_LOGW(TAG, "ANCS dsc discovery failed status=%d", err->status);
        schedule_retry();
        return 0;
    }
    if (s_cur_dsc_val == s_ds) {
        if (!s_ds_cccd) { schedule_retry(); return 0; }
        discover_descriptors(s_ns);
    } else {
        if (!s_ns_cccd) { schedule_retry(); return 0; }
        static const uint8_t enable[2] = { 0x01, 0x00 };
        s_state = ST_SUB_DS;
        int rc = ble_gattc_write_flat(conn, s_ds_cccd, enable, sizeof enable, sub_cb, (void *)1);
        if (rc != 0) { ESP_LOGW(TAG, "ANCS DS CCCD write rc=%d", rc); schedule_retry(); }
    }
    return 0;
}

static int sub_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn; (void)attr;
    if (s_conn == BLE_HS_CONN_HANDLE_NONE) return 0;
    if (err->status != 0) {
        ESP_LOGW(TAG, "ANCS CCCD subscribe failed status=%d", err->status);
        schedule_retry();
        return 0;
    }
    s_subscribed++;
    if (arg == (void *)1) {
        static const uint8_t enable[2] = { 0x01, 0x00 };
        s_state = ST_SUB_NS;
        int rc = ble_gattc_write_flat(conn, s_ns_cccd, enable, sizeof enable, sub_cb, NULL);
        if (rc != 0) { ESP_LOGW(TAG, "ANCS NS CCCD write rc=%d", rc); schedule_retry(); }
    } else {
        s_state = ST_READY;
        s_retries = 0;
        ESP_LOGI(TAG, "ANCS ready (DS+NS subscribed)");
        process_cp();
    }
    return 0;
}

// ----- NimBLE host task: Control Point request queue -----

static void enqueue_cp(uint8_t type, uint32_t uid, uint8_t flags, uint8_t cat, const char *app_id)
{
    portENTER_CRITICAL(&s_cp_mux);
    int next = (s_cp_head + 1) % ANCS_REQ_SLOTS;
    if (next == s_cp_tail) s_cp_tail = (s_cp_tail + 1) % ANCS_REQ_SLOTS;   // drop oldest
    ancs_req_t *r = &s_cp_q[s_cp_head];
    memset(r, 0, sizeof *r);
    r->type = type;
    r->uid = uid;
    r->flags = flags;
    r->cat = cat;
    if (app_id) utf8_copy(r->app_id, sizeof r->app_id, (const uint8_t *)app_id, strlen(app_id));
    s_cp_head = next;
    portEXIT_CRITICAL(&s_cp_mux);
    cp_signal();
}

// Wake the NimBLE host task to drain the CP queue; guard against double-enqueueing the same event.
static void cp_signal(void)
{
    if (!s_npl_ready || s_state != ST_READY) return;
    portENTER_CRITICAL(&s_cp_mux);
    if (s_cp_ev_queued) { portEXIT_CRITICAL(&s_cp_mux); return; }
    s_cp_ev_queued = true;
    portEXIT_CRITICAL(&s_cp_mux);
    ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_cp_ev);
}

static void cp_ev_cb(struct ble_npl_event *ev)
{
    (void)ev;
    portENTER_CRITICAL(&s_cp_mux);
    s_cp_ev_queued = false;
    portEXIT_CRITICAL(&s_cp_mux);
    process_cp();
}

// Called when the current CP request has completed (DS parsed, timed out, or write failed).
static void cp_finish(void)
{
    portENTER_CRITICAL(&s_cp_mux);
    s_cp_active.type = REQ_NONE;
    portEXIT_CRITICAL(&s_cp_mux);
    cp_signal();
}

static int cp_write_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    portENTER_CRITICAL(&s_cp_mux);
    s_cp_pending = false;
    bool failed = (err->status != 0);
    portEXIT_CRITICAL(&s_cp_mux);
    bool perform = (s_cp_active.type == REQ_PERFORM_ACTION);
    if (failed) {
        ESP_LOGW(TAG, "ANCS CP write status=%d", err->status);
        cp_finish();
    } else if (perform) {
        cp_finish();                       // PerformAction has no Data Source response
    }
    return 0;
}

static void process_cp(void)
{
    if (s_state != ST_READY || !s_cp || s_conn == BLE_HS_CONN_HANDLE_NONE) return;
    ancs_req_t req;
    portENTER_CRITICAL(&s_cp_mux);
    if (s_cp_pending || s_cp_active.type || s_cp_tail == s_cp_head) {
        portEXIT_CRITICAL(&s_cp_mux);
        return;
    }
    req = s_cp_q[s_cp_tail];
    s_cp_tail = (s_cp_tail + 1) % ANCS_REQ_SLOTS;
    portEXIT_CRITICAL(&s_cp_mux);

    uint8_t cmd[64];
    int len = 0;
    if (req.type == REQ_NOTIF_ATTRS) {
        // GetNotificationAttributes: cmd(1) + UID(4 LE) + attribute IDs (Title/Subtitle/Message
        // carry a 2-byte max length). Action labels are requested only when iOS advertised them,
        // otherwise iOS silently rejects the whole response.
        cmd[len++] = ANCS_CMD_GET_NOTIF_ATTRS;
        cmd[len++] = (uint8_t)req.uid;
        cmd[len++] = (uint8_t)(req.uid >> 8);
        cmd[len++] = (uint8_t)(req.uid >> 16);
        cmd[len++] = (uint8_t)(req.uid >> 24);
        cmd[len++] = ANCS_ATTR_APP_ID;
        cmd[len++] = ANCS_ATTR_TITLE;    cmd[len++] = 128; cmd[len++] = 0;
        cmd[len++] = ANCS_ATTR_SUBTITLE; cmd[len++] = 128; cmd[len++] = 0;
        cmd[len++] = ANCS_ATTR_MESSAGE;  cmd[len++] = 0;   cmd[len++] = 2;  // 512 LE, as in ANCS-ESP32-main
        cmd[len++] = ANCS_ATTR_MSG_SIZE;
        cmd[len++] = ANCS_ATTR_DATE;
        if (req.flags & ANCS_FLAG_POS_ACTION) cmd[len++] = ANCS_ATTR_POS_ACTION;
        if (req.flags & ANCS_FLAG_NEG_ACTION) cmd[len++] = ANCS_ATTR_NEG_ACTION;
    } else if (req.type == REQ_APP_ATTRS) {
        // GetAppAttributes: cmd(1) + AppIdentifier(NUL-terminated) + DisplayName(0)
        cmd[len++] = ANCS_CMD_GET_APP_ATTRS;
        int n = utf8_copy((char *)cmd + len, sizeof cmd - len - 2,
                          (const uint8_t *)req.app_id, strlen(req.app_id));
        len += n + 1;                              // include terminating NUL
        cmd[len++] = ANCS_APP_ATTR_DISPLAY_NAME;
    } else if (req.type == REQ_PERFORM_ACTION) {
        // PerformNotificationAction: cmd(1) + UID(4 LE) + action(0 positive / 1 negative).
        cmd[len++] = ANCS_CMD_PERFORM_ACTION;
        cmd[len++] = (uint8_t)req.uid;
        cmd[len++] = (uint8_t)(req.uid >> 8);
        cmd[len++] = (uint8_t)(req.uid >> 16);
        cmd[len++] = (uint8_t)(req.uid >> 24);
        cmd[len++] = req.cat;
    } else {
        return;
    }

    int rc = ble_gattc_write_flat(s_conn, s_cp, cmd, len, cp_write_cb, NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "ANCS CP write rc=%d", rc);
        return;                                    // request dropped; next NS will drive the queue
    }
    portENTER_CRITICAL(&s_cp_mux);
    s_cp_active = req;
    s_cp_pending = true;
    s_cp_sent_ms = now_ms();
    portEXIT_CRITICAL(&s_cp_mux);
}

// ----- Frame loop: DS reassembly, attribute parsing, notification emission -----

// Append "label value" as one line, UTF-8 safe; used for the scrollable detail dialog (PLAN-028).
static void append_line(char *dst, size_t cap, int *n, const char *label, const char *value)
{
    if (!value || !*value || *n >= (int)cap - 1) return;
    if (*n > 0) { memcpy(dst + *n, "\n", 1); (*n)++; }
    *n += utf8_copy(dst + *n, cap - *n, (const uint8_t *)label, (int)strlen(label));
    *n += utf8_copy(dst + *n, cap - *n, (const uint8_t *)value, (int)strlen(value));
}

static void emit_note(void)
{
    if (!s_note.ready) return;
    s_note.ready = false;
    if (uid_seen_add(s_note.uid)) return;          // already reported for this connection

    const char *src = app_cache_get(s_note.app_id);
    if (!src) src = app_name(s_note.app_id);
    char title[48];
    if (src && *src) utf8_copy(title, sizeof title, (const uint8_t *)src, strlen(src));
    else if (s_note.title[0]) utf8_copy(title, sizeof title, (const uint8_t *)s_note.title, strlen(s_note.title));
    else utf8_copy(title, sizeof title, (const uint8_t *)category_name(s_note.cat), strlen(category_name(s_note.cat)));

    // Card title = App display name, card text = "Title：Message" (UTF-8 safe, no split Hanzi).
    char body[120];
    int n = 0;
    if (s_note.title[0] && s_note.text[0] && strcmp(s_note.title, s_note.text)) {
        n += utf8_copy(body + n, sizeof body - n, (const uint8_t *)s_note.title, strlen(s_note.title));
        if (body[n - 1] != 0 && sizeof body - n > 4) {
            memcpy(body + n, "：", 3); n += 3; body[n] = 0;
        }
    }
    if (s_note.text[0]) {
        n += utf8_copy(body + n, sizeof body - n, (const uint8_t *)s_note.text, strlen(s_note.text));
    } else if (!body[0] && s_note.title[0]) {
        n = utf8_copy(body, sizeof body, (const uint8_t *)s_note.title, strlen(s_note.title));
    }
    if (s_note.msg_size > strlen(s_note.text) && s_note.text[0] && n < (int)sizeof body - 4) {
        memcpy(body + n, "…", 3); n += 3; body[n] = 0;
    }
    // Full detail for the tap-to-open dialog: every non-empty ANCS field, in original order.
    // 448 B matches rec_t.detail / s_detail and stays within fig_text_layer's 16-line cap.
    char detail[448];
    int dn = 0;
    detail[0] = 0;
    append_line(detail, sizeof detail, &dn, "应用：", title);
    append_line(detail, sizeof detail, &dn, "标题：", s_note.title);
    append_line(detail, sizeof detail, &dn, "副标题：", s_note.subtitle);
    append_line(detail, sizeof detail, &dn, "内容：", s_note.text);
    if (s_note.msg_size > strlen(s_note.text) && s_note.text[0] && dn < (int)sizeof detail - 4) {
        memcpy(detail + dn, "…", 3); dn += 3;
    }
    append_line(detail, sizeof detail, &dn, "时间：", s_note.date);
    detail[dn] = 0;
    s_notifies++;
    ESP_LOGI(TAG, "notify uid=%lu app='%s' title=%d sub=%d msg=%u/%u date='%s'",
             (unsigned long)s_note.uid, title, (int)strlen(s_note.title),
             (int)strlen(s_note.subtitle), (unsigned)strlen(s_note.text),
             (unsigned)s_note.msg_size, s_note.date);
    if (s_note.cat == 1) {                         // IncomingCall: full-screen overlay (PLAN-029)
        fig_call_incoming(s_note.uid, s_note.title[0] ? s_note.title : title, s_note.subtitle,
                          !!(s_note.flags & ANCS_FLAG_POS_ACTION),
                          !!(s_note.flags & ANCS_FLAG_NEG_ACTION));
    } else {
        fig_notify_detail(NULL, title, body, detail, NULL, NULL, 0);
    }
}

static void ds_flush(void)
{
    // Partial responses are discarded instead of emitting half a UTF-8 string.
    s_ds_len = 0;
    cp_finish();
}

static void ds_parse(void)
{
    if (!s_ds_buf || s_ds_len < 5) return;
    uint8_t *p = s_ds_buf;
    uint8_t rtype;
    uint32_t ruid;
    uint8_t rflags, rcat;
    portENTER_CRITICAL(&s_cp_mux);
    rtype = s_cp_active.type;
    ruid = s_cp_active.uid;
    rflags = s_cp_active.flags;
    rcat = s_cp_active.cat;
    portEXIT_CRITICAL(&s_cp_mux);

    if (rtype == REQ_NOTIF_ATTRS) {
        if (p[0] != ANCS_CMD_GET_NOTIF_ATTRS || le32(p + 1) != ruid) { s_ds_len = 0; cp_finish(); return; }
        int expected = 6 + ((rflags & ANCS_FLAG_POS_ACTION) ? 1 : 0) +
                           ((rflags & ANCS_FLAG_NEG_ACTION) ? 1 : 0);
        // Keep the whole response buffered until complete (ANCS-ESP32-main TryParse pattern):
        // consuming parsed attributes here would shift away the 5-byte header on multi-packet
        // responses, and the next chunk would then be rejected as a mismatched response.
        int off = 5, got = 0;
        while (off + 3 <= s_ds_len) {
            uint8_t id = p[off];
            int len = le16(p + off + 1);
            if (off + 3 + len > s_ds_len) return;     // incomplete attribute: wait for next chunk
            const uint8_t *v = p + off + 3;
            switch (id) {
            case ANCS_ATTR_APP_ID:   utf8_copy(s_note.app_id, sizeof s_note.app_id, v, len); break;
            case ANCS_ATTR_TITLE:    utf8_copy(s_note.title, sizeof s_note.title, v, len); break;
            case ANCS_ATTR_SUBTITLE: utf8_copy(s_note.subtitle, sizeof s_note.subtitle, v, len); break;
            case ANCS_ATTR_MESSAGE:  utf8_copy(s_note.text, sizeof s_note.text, v, len); break;
            case ANCS_ATTR_MSG_SIZE: {
                uint16_t ms = 0;
                for (int i = 0; i < len && i < 6; i++) {
                    if (v[i] >= '0' && v[i] <= '9') ms = (uint16_t)(ms * 10 + (v[i] - '0'));
                }
                s_note.msg_size = ms;
                break;
            }
            case ANCS_ATTR_DATE:     utf8_copy(s_note.date, sizeof s_note.date, v, len); break;
            default: break;                           // action labels: read-only, not displayed
            }
            got++;
            off += 3 + len;
        }
        if (!got || (got < expected && off < s_ds_len)) return;  // header/attribute still incomplete
        s_ds_len = 0;
        s_note.ready = true;
        s_note.uid = ruid;
        s_note.flags = rflags;
        s_note.cat = rcat;
        // Emit immediately (never block a notification on an App name lookup); on the first
        // message from an unknown app, queue a GetAppAttributes request to warm the cache
        // so subsequent messages from that app show its localized Chinese display name.
        emit_note();
        if (s_note.app_id[0] && !app_cache_get(s_note.app_id)) {
            utf8_copy(s_app_query, sizeof s_app_query,
                      (const uint8_t *)s_note.app_id, strlen(s_note.app_id));
            enqueue_cp(REQ_APP_ATTRS, 0, 0, 0, s_note.app_id);
        }
        cp_finish();
    } else if (rtype == REQ_APP_ATTRS) {
        if (p[0] != ANCS_CMD_GET_APP_ATTRS) { s_ds_len = 0; cp_finish(); return; }
        int term = -1;
        for (int i = 1; i < s_ds_len; i++) {
            if (p[i] == 0) { term = i; break; }
        }
        if (term < 0) return;                         // wait for next chunk
        int off = term + 1;
        if (off + 3 > s_ds_len) return;
        int len = le16(p + off + 1);
        if (off + 3 + len > s_ds_len) return;
        char name[32];
        utf8_copy(name, sizeof name, p + off + 3, len);
        app_cache_put(s_app_query, name);
        s_ds_len = 0;
        cp_finish();
    }
}

void fig_bt_ancs_perform_action(uint32_t uid, int action)
{
    if (s_state != ST_READY || s_conn == BLE_HS_CONN_HANDLE_NONE) return;
    // cat carries the action for REQ_PERFORM_ACTION: 0 positive (answer), 1 negative (decline).
    enqueue_cp(REQ_PERFORM_ACTION, uid, 0, (uint8_t)(action ? 1 : 0), NULL);
}

void fig_bt_ancs_start(uint16_t conn)
{
    if (conn == BLE_HS_CONN_HANDLE_NONE) return;
    ancs_npl_init();
    fig_call_set_action_cb(fig_bt_ancs_perform_action);
    if (s_conn == conn && s_state == ST_READY) return;
    if (s_conn != conn) {
        portENTER_CRITICAL(&s_cp_mux);
        s_cp_head = s_cp_tail = 0;
        s_cp_active.type = REQ_NONE;
        s_cp_pending = false;
        s_cp_ev_queued = false;
        portEXIT_CRITICAL(&s_cp_mux);
    }
    portENTER_CRITICAL(&s_q_mux);
    s_q_head = s_q_tail = 0;
    portEXIT_CRITICAL(&s_q_mux);
    s_ds_len = 0;
    s_app_query[0] = 0;
    memset(&s_note, 0, sizeof s_note);
    s_conn = conn;
    s_retries = 0;
    s_available = false;
    ble_npl_callout_stop(&s_retry_co);
    start_discovery();
}

void fig_bt_ancs_reset(void)
{
    fig_call_end();
    if (s_npl_ready) ble_npl_callout_stop(&s_retry_co);
    portENTER_CRITICAL(&s_cp_mux);
    s_cp_head = s_cp_tail = 0;
    s_cp_active.type = REQ_NONE;
    s_cp_pending = false;
    s_cp_ev_queued = false;
    portEXIT_CRITICAL(&s_cp_mux);
    portENTER_CRITICAL(&s_q_mux);
    s_q_head = s_q_tail = 0;
    portEXIT_CRITICAL(&s_q_mux);
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    s_ns = s_ds = s_cp = s_ns_cccd = s_ds_cccd = 0;
    s_svc_start = s_svc_end = s_cur_dsc_val = 0;
    s_chr_count = 0;
    s_subscribed = 0;
    s_available = false;
    s_retries = 0;
    s_state = ST_IDLE;
    s_ds_len = 0;
    s_app_query[0] = 0;
    memset(&s_note, 0, sizeof s_note);
    memset(s_seen_uid, 0, sizeof s_seen_uid);
    if (s_ds_buf) { heap_caps_free(s_ds_buf); s_ds_buf = NULL; }
    // s_app_cache is intentionally kept across reconnections.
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
    portENTER_CRITICAL(&s_q_mux);
    int next = (s_q_head + 1) % ANCS_Q_SLOTS;
    if (next == s_q_tail) s_q_tail = (s_q_tail + 1) % ANCS_Q_SLOTS;   // drop oldest
    s_q[s_q_head] = p;
    s_q_head = next;
    portEXIT_CRITICAL(&s_q_mux);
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
            uint32_t uid = le32(p.data + 4);
            s_events++; s_last_uid = uid;
            if (evt == ANCS_EVT_REMOVED) {
                fig_call_end();                    // the iPhone ended the call
            } else if (evt == ANCS_EVT_ADDED && !(flags & ANCS_FLAG_PREEXIST) && !(flags & ANCS_FLAG_SILENT)) {
                memset(&s_note, 0, sizeof s_note);
                enqueue_cp(REQ_NOTIF_ATTRS, uid, flags, cat, NULL);
            }
        } else if (p.handle == s_ds && p.len >= 1 &&
                   (p.data[0] == ANCS_CMD_GET_NOTIF_ATTRS || p.data[0] == ANCS_CMD_GET_APP_ATTRS)) {
            if (!s_ds_buf) s_ds_buf = heap_caps_malloc(ANCS_DS_MAX, MALLOC_CAP_SPIRAM);
            if (!s_ds_buf) continue;
            if (p.data[0] == ANCS_CMD_GET_NOTIF_ATTRS && p.len >= 5) {
                uint32_t uid = le32(p.data + 1);
                if (uid != s_ds_uid || s_ds_len == 0) { s_ds_len = 0; s_ds_uid = uid; }
            }
            int n = p.len;
            if (s_ds_len + n > ANCS_DS_MAX) n = ANCS_DS_MAX - s_ds_len;
            if (n > 0) {
                s_ds_packets++;
                memcpy(s_ds_buf + s_ds_len, p.data, n);
                s_ds_len += n;
                s_ds_at = now;
                ds_parse();
            }
        }
    }
    // CP timeout: unblock the queue if the iPhone never answered; still emit a fully parsed note
    // that was only waiting for an App display name.
    if (s_state == ST_READY) {
        bool timed_out = false;
        portENTER_CRITICAL(&s_cp_mux);
        if (s_cp_active.type && !s_cp_pending && (now_ms() - s_cp_sent_ms > ANCS_CP_TIMEOUT_MS)) {
            s_cp_active.type = REQ_NONE;
            timed_out = true;
        }
        portEXIT_CRITICAL(&s_cp_mux);
        if (timed_out) {
            s_ds_len = 0;
            s_note.ready = false;
            cp_finish();
        }
    }
}

void fig_bt_ancs_diag(void)
{
    printf("ancs enabled=1 state=%d available=%d subscribed=%d events=%lu ds_packets=%lu "
           "notifies=%lu last_uid=%u retries=%d\n",
           (int)s_state, (int)s_available, s_subscribed, (unsigned long)s_events,
           (unsigned long)s_ds_packets, (unsigned long)s_notifies,
           (unsigned)s_last_uid, s_retries);
}
