// PLAN-013 stage 3: the only GATT service is NUS. RX is write-only with ENC/AUTHEN flags, so an
// unauthenticated phone cannot write at the attribute layer. TX is notify-only with an auto CCCD.
// UUID byte order follows MotoNav's BLE_UUID128_INIT (little-endian) exactly.

#include "fig_bt.h"
#include "figos.h"                                      // fig__app_request_open (deferred app open from #z,1)
#include "fig_features.h"                               // FIG_FEATURE_DEBUG_BT_RX
#include "fig_bt_internal.h"
#include "fig_clock.h"
#include "fig_weather.h"
#include "fig_cruise.h"
#include "fig_guidance.h"
#include "fig_cross.h"
#include "fig_userbg.h"
#include "logring.h"

#include <errno.h>
#include <math.h>                                     // NAN: the maneuver angle sentinel
#include <stdlib.h>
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

// PLAN-046 锁屏时序诊断：只输出命令类别、毫秒时间戳、排队等待与处理耗时（不含坐标/图片/密钥），
// 经 ESP_LOGI 进入 logring，打开 #LOG,1 后可由 iOS「远程日志」页面直接查看。
static const char *bt_diag_cls(const uint8_t *data, uint16_t len)
{
    if (!data || !len) return "empty";
    if (data[0] == 'M' && len >= 2) {
        if (data[1] == FIG_CROSS_BULK_COARSE_TYPE) return "M-cross9";
        if (data[1] == FIG_CROSS_BULK_TYPE) return "M-cross8";
        if (data[1] == 3) return "M-map3";
        if (data[1] == 5) return "M-bg5";
        if (data[1] == 7) return "M-splash7";
        return "M-other";
    }
    if (len == 1 && data[0] == 'P') return "P";
    if (len == 1 && data[0] == 'C') return "C";
    if (len == 3 && memcmp(data, "#XH", 3) == 0) return "#XH";
    if (len >= 2 && data[0] == '#') {
        switch (data[1]) {
        case 'p': return "#p";
        case 'v': return "#v";
        case 'j': case 'J': return "#lane";
        case 'U': case 'u': return "#traffic";
        case 'z': return "#z";
        case 'L': return "#lights";
        default: break;
        }
    }
    return "text";
}

void fig_bt_rx_push(const uint8_t *data, uint16_t len)
{
    if (!data || !len) return;
    if (len > FIG_BT_RXQ_MAX) len = FIG_BT_RXQ_MAX;
    fig_bt_last_rx_ms = esp_timer_get_time() / 1000;
    fig_bt_app_rx_ms = fig_bt_last_rx_ms;
    bool overflow = false;
    portENTER_CRITICAL(&s_rx_mux);
    int next = (s_rx_head + 1) % FIG_BT_RXQ_SLOTS;
    if (next == s_rx_tail) { s_rx_tail = (s_rx_tail + 1) % FIG_BT_RXQ_SLOTS; overflow = true; }
    fig_bt_rx_msg_t *m = &s_rxq[s_rx_head];
    m->len = len;
    m->received_at = (uint32_t)fig_bt_last_rx_ms;
    m->epoch = fig_bt_epoch;
    m->authenticated = fig_bt_authenticated;
    memcpy(m->data, data, len);
    s_rx_head = next;
    portEXIT_CRITICAL(&s_rx_mux);
    if (overflow) ESP_LOGW(TAG, "BT DIAG rxq overflow t=%u cls=%s",
                           (unsigned)fig_bt_last_rx_ms, bt_diag_cls(data, len));
}

static uint32_t s_diag_map3_ms;

void fig_bt_rx_pump(void)
{
    for (int i = 0; i < FIG_BT_RXQ_SLOTS; i++) {   // drain the whole queue each frame, so it never builds up (PLAN-020 1a: 16 slots)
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
        if (m.epoch != fig_bt_epoch) {           // queued before a reconnect: never apply it to the new link
#if FIG_FEATURE_DEBUG_BT_RX
            ESP_LOGW(TAG, "BT RX drop epoch=%u now=%u", (unsigned)m.epoch, (unsigned)fig_bt_epoch);
#endif
            continue;
        }
        int64_t t0 = esp_timer_get_time();
        uint32_t now_ms = (uint32_t)(t0 / 1000);
        uint32_t wait_ms = now_ms > m.received_at ? now_ms - (uint32_t)m.received_at : 0;
        fig_bt_handle_message(m.data, m.len);
        uint32_t cost_us = (uint32_t)(esp_timer_get_time() - t0);
        const char *cls = bt_diag_cls(m.data, m.len);
        bool key = !strcmp(cls, "M-cross8") || !strcmp(cls, "M-cross9") ||
                   !strcmp(cls, "#XH") || !strcmp(cls, "C") || !strcmp(cls, "#p");
        bool map3_due = !s_diag_map3_ms || (int32_t)(now_ms - s_diag_map3_ms) >= 1000;
        if (key || cost_us > 2000 || wait_ms > 50 || (!strcmp(cls, "M-map3") && map3_due)) {
            if (!strcmp(cls, "M-map3")) s_diag_map3_ms = now_ms;
            ESP_LOGI(TAG, "BT DIAG t=%u cls=%s len=%u wait=%u cost=%u",
                     (unsigned)now_ms, cls, (unsigned)m.len, (unsigned)wait_ms, (unsigned)(cost_us / 1000));
        }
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

static bool bt_parse_int(const char *s, int *out, int lo, int hi)
{
    if (!s || !*s) return false;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || !end || *end) return false;
    if (v < lo || v > hi) return false;
    *out = (int)v;
    return true;
}

// MotoNav PLAN-074: "#W,<icon>,<tempC>,<HH:mm>,H,<count>,<hour>,<icon>,<temp>,<pop>...". The phone currently sends H
// frames only; D is discarded rather than half-parsed. Any bad field discards the whole frame.
static bool parse_weather_w(const char *p, fig_weather_now_t *out)
{
    if (strncmp(p, "#W,", 3) != 0) return false;
    char *tok[32];
    int n = 0;
    char *save = NULL;
    strtok_r((char *)p, ",", &save);                    // "#W"
    while (n < 32) {
        char *t = strtok_r(NULL, ",", &save);
        if (!t) break;
        tok[n++] = t;
    }
    if (n < 5) return false;

    int icon, temp, count;
    if (!bt_parse_int(tok[0], &icon, 0, 11)) return false;
    if (!bt_parse_int(tok[1], &temp, -100, 70)) return false;
    const char *hm = tok[2];
    if (strlen(hm) != 5 || hm[2] != ':' ||
        hm[0] < '0' || hm[0] > '9' || hm[1] < '0' || hm[1] > '9' ||
        hm[3] < '0' || hm[3] > '9' || hm[4] < '0' || hm[4] > '9') return false;
    if (((hm[0] - '0') * 10 + hm[1] - '0') > 23 ||
        ((hm[3] - '0') * 10 + hm[4] - '0') > 59) return false;
    if (strcmp(tok[3], "H") != 0) return false;         // D (legacy by-day) is out of scope
    if (!bt_parse_int(tok[4], &count, 0, FIG_WEATHER_HOURLY_MAX)) return false;
    if (n < 5 + count * 4) return false;

    memset(out, 0, sizeof *out);
    out->icon = (uint8_t)icon;
    out->temp = (int16_t)temp;
    memcpy(out->time, hm, 6);
    out->hourly = true;
    out->count = (uint8_t)count;
    for (int i = 0; i < count; i++) {
        int h, hi, ht, hp, b = 5 + i * 4;
        if (!bt_parse_int(tok[b], &h, 0, 23)) return false;
        if (!bt_parse_int(tok[b + 1], &hi, 0, 11)) return false;
        if (!bt_parse_int(tok[b + 2], &ht, -100, 70)) return false;
        if (!bt_parse_int(tok[b + 3], &hp, 0, 100)) return false;
        out->hours[i].hour = (uint8_t)h;
        out->hours[i].icon = (uint8_t)hi;
        out->hours[i].temp = (int16_t)ht;
        out->hours[i].pop = (uint8_t)hp;
    }
    return true;
}

// "#WX,<aqi>,<alertCount| -1>,<level>,<rainN>,<hash>,<rain0>...". Up to 24 minute-rain bars.
static bool parse_weather_wx(const char *p, fig_weather_extra_t *out)
{
    if (strncmp(p, "#WX,", 4) != 0) return false;
    char *tok[32];
    int n = 0;
    char *save = NULL;
    strtok_r((char *)p, ",", &save);                    // "#WX"
    while (n < 32) {
        char *t = strtok_r(NULL, ",", &save);
        if (!t) break;
        tok[n++] = t;
    }
    if (n < 5) return false;

    int aqi, alerts, level, rain_n, tag;
    if (!bt_parse_int(tok[0], &aqi, -1, 999)) return false;
    if (!bt_parse_int(tok[1], &alerts, -1, 999)) return false;
    if (!bt_parse_int(tok[2], &level, 0, 4)) return false;
    if (!bt_parse_int(tok[3], &rain_n, 0, FIG_WEATHER_RAIN_MAX)) return false;
    if (!bt_parse_int(tok[4], &tag, 0, 0x7fffffff)) return false;
    if (n < 5 + rain_n) return false;

    memset(out, 0, sizeof *out);
    out->aqi = (int16_t)aqi;
    out->alerts = (int16_t)alerts;
    out->level = (uint8_t)level;
    out->rain_n = (uint8_t)rain_n;
    out->tag = (uint32_t)tag;
    for (int i = 0; i < rain_n; i++) {
        int v;
        if (!bt_parse_int(tok[5 + i], &v, -1, 9999)) return false;
        out->rain[i] = (int16_t)v;
    }
    return true;
}

// PLAN-015: cruise commands. #z sets cruiseOn; #v speed; #k camera; #JL journey; #LAYOUT/#BG with ACK; #CN/#CW
// carry UTF-8 text that may itself contain commas, so they take the whole remainder rather than strtok fields.
static void send_text(const char *s)
{
    fig_bt_notify((const uint8_t *)s, (uint16_t)strlen(s));
}

static void parse_cruise_z(const char *p)
{
    // "#z,1" enters; "#z,0" only clears cruiseOn (MotoNav: cruiseExit is a separate, fuller transition).
    // Always log the raw command and the action taken: the open/close of cruise is what a battery audit needs to see.
    int on;
    if (!bt_parse_int(p + 3, &on, 0, 1)) {
        ESP_LOGW(TAG, "cruise cmd rejected: %s", p);
        return;
    }
    ESP_LOGI(TAG, "cruise cmd: %s -> %s", p, on ? "开启巡航" : "关闭巡航");
    if (on) {
        fig__cruise_enter();
        fig__app_request_open("cruise");                 // deferred to the frame loop, never in a BLE callback
    } else {
        fig__cruise_exit();
        fig__app_request_close("cruise");                // phone ended the session: leave the cruise screen too
    }
}

static void parse_cruise_v(const char *p)
{
    int v;
    if (!bt_parse_int(p + 3, &v, -1, 999)) return;
    fig__cruise_set_speed(v);
}

// PLAN-025 (阶段A): navigation guidance commands. #NA = whole-route trip, #g = next traffic light, and the bare
// "<dir>,<dist>[,<angle>]" maneuver frame (no '#'). The HUD auto-opens on a live maneuver and closes on arrive
// ("A"), using the same deferred app open/close as cruise (#z) so nothing blocks in the BLE callback.
static void parse_guidance_na(const char *p)
{
    // "#NA,<remainM>,<remainS>,<lights>[,<totalM>]" — totalM 是高德 routeLength，供 HUD 直接算全程进度。
    char *e1, *e2, *e3;
    errno = 0;
    long m = strtol(p + 4, &e1, 10);
    if (errno || e1 == p + 4 || *e1 != ',') return;
    errno = 0;
    long s = strtol(e1 + 1, &e2, 10);
    if (errno || e2 == e1 + 1 || *e2 != ',') return;
    errno = 0;
    long l = strtol(e2 + 1, &e3, 10);
    if (errno || e3 == e2 + 1 || (*e3 && *e3 != ',')) return;
    int total = -1;
    if (*e3 == ',') {
        char *e4;
        errno = 0;
        long t = strtol(e3 + 1, &e4, 10);
        if (errno || e4 == e3 + 1 || *e4) return;
        total = (int)t;
    }
    fig__guidance_set_trip((int)m, (int)s, (int)l, total);
}

static void parse_guidance_g(const char *p)
{
    // "#g,<dist>" shows the next light at dist metres; a bare "#g" clears it.
    p += 2;
    if (*p != ',') { fig__guidance_set_light(-1); return; }
    int d;
    if (!bt_parse_int(p + 1, &d, 0, 99999)) { fig__guidance_set_light(-1); return; }
    fig__guidance_set_light(d);
}

static void parse_guidance_G(const char *p)
{
    // "#G,<count>" is how many traffic lights will be passed before this turn (excluding the turn's own light);
    // a bare "#G" clears it (-1 = unknown). Not gated by #g's 300 m display threshold.
    p += 2;
    int n = -1;
    if (*p == ',') {
        if (!bt_parse_int(p + 1, &n, 0, 99)) n = -1;
    }
    fig__guidance_set_lights_to_turn(n);
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void parse_guidance_j(const char *p)
{
    // "#j,<hexpairs>" is the lane board: two hex chars per lane (background, foreground code), 8 lanes max.
    // A bare "#j" clears it. A malformed pair drops the whole frame (MotoNav CommandReceiver).
    p += 2;
    if (*p != ',') { fig__guidance_set_lanes(NULL, NULL, 0); return; }
    p++;
    uint8_t bg[8], fr[8];
    int n = 0;
    while (p[0] && p[1] && n < 8) {
        int a = hexv(p[0]), b = hexv(p[1]);
        if (a < 0 || b < 0) { fig__guidance_set_lanes(NULL, NULL, 0); return; }
        bg[n] = (uint8_t)a; fr[n] = (uint8_t)b; n++;
        p += 2;
    }
    if (*p || n == 0) { fig__guidance_set_lanes(NULL, NULL, 0); return; }
    fig__guidance_set_lanes(bg, fr, n);
}

static void parse_guidance_J(const char *p)
{
    // "#J,<bbff>..." is the wide lane board: two hex chars per field (background byte, foreground byte),
    // 8 lanes max, so Amap codes 16..23 and 255 survive (legacy "#j" only has one hex digit per field).
    // A bare "#J" clears it. A malformed pair drops the whole frame.
    p += 2;
    if (*p != ',') { fig__guidance_set_lanes(NULL, NULL, 0); return; }
    p++;
    uint8_t bg[8], fr[8];
    int n = 0;
    while (p[0] && p[1] && p[2] && p[3] && n < 8) {
        int b0 = hexv(p[0]), b1 = hexv(p[1]), f0 = hexv(p[2]), f1 = hexv(p[3]);
        if (b0 < 0 || b1 < 0 || f0 < 0 || f1 < 0) { fig__guidance_set_lanes(NULL, NULL, 0); return; }
        bg[n] = (uint8_t)((b0 << 4) | b1); fr[n] = (uint8_t)((f0 << 4) | f1); n++;
        p += 4;
    }
    if (*p || n == 0) { fig__guidance_set_lanes(NULL, NULL, 0); return; }
    fig__guidance_set_lanes(bg, fr, n);
}

static void parse_guidance_h(const char *p)
{
    // "#h,<min>" shows "FASTER ROUTE -Xmin"; a bare "#h" clears it.
    p += 2;
    if (*p != ',') { fig__guidance_set_faster(-1); return; }
    int min;
    if (!bt_parse_int(p + 1, &min, 0, 999)) return;
    fig__guidance_set_faster(min);
}

static void parse_guidance_U(const char *p)
{
    // PLAN-038 "#U,<hex>"：全程路况桶，恰好 FIG_GUIDANCE_JAM_N 个字符，每个 '0'..'3'（畅通/缓行/拥堵/严重拥堵）；
    // 裸 "#U" 清除。长度或字符不合法由 fig__guidance_set_jam 整帧丢弃（保留旧桶）。
    p += 2;
    if (*p != ',') { fig__guidance_set_jam(NULL); return; }
    fig__guidance_set_jam(p + 1);
}

static bool parse_guidance_maneuver(const char *text)
{
    // A bare maneuver frame starts with a direction code, so it is the only thing that can reach here without a
    // '#'. sscanf reads the code up to the first comma; an unrecognised code (or a time frame) falls through.
    char dir[4] = { 0 };
    int dist = 0;
    float angle = NAN;
    int got = sscanf(text, "%3[^,],%d,%f", dir, &dist, &angle);
    if (got < 2) return false;                          // need at least <dir>,<dist>
    bool was = fig_guidance_active();
    if (!fig__guidance_set_maneuver(dir, dist, angle)) return false;   // not a known code: not ours
    const fig_guidance_t *g = fig_guidance_now();
    if (g && g->in_nav) { if (!was) fig__app_request_open("navigate"); }
    // 到达 "A"（in_nav=false）：不再立即退出导航页；设备端保持到达画面并显示「导航结束」提示，
    // 默认 10 s 后由导航页倒计时自动退出（fig_guidance_arrived / navigate.c）。新导航帧会清除该状态。
    return true;
}

// PLAN-016: #DIAL,n keeps MotoNav's original 0..13 numbering. The Speed (3) and Gradient (8) faces
// were removed from the product, so their numbers are deliberately rejected; the iOS app is unchanged.
static void parse_dial(const char *p)
{
    int n;
    if (!bt_parse_int(p + 6, &n, 0, 13)) return;
    if (n == 3 || n == 8) return;
    char code[8];
    snprintf(code, sizeof code, "mn%d", n);
    fig__face_set(code);
    char ack[16];
    snprintf(ack, sizeof ack, "DIAL,%d", n);
    send_text(ack);
}

static void parse_cruise_k(const char *p)
{
    // "#k" (no comma) hides the camera; "#k,<limit>,<dist>" shows it. limit>0 and dist>limit per MotoNav.
    p += 2;
    if (*p != ',') { fig__cruise_set_cam(false, 0, 0); return; }
    char *comma, *end;
    errno = 0;
    long limit = strtol(p + 1, &comma, 10);
    if (errno || comma == p + 1 || *comma != ',') return; // malformed: whole frame dropped
    errno = 0;
    long dist = strtol(comma + 1, &end, 10);
    if (errno || end == comma + 1 || *end) return;
    if (limit <= 0 || dist <= limit) return;
    if (limit > 32767 || dist > 32767) return;
    fig__cruise_set_cam(true, (int)limit, (int)dist);
}

static void parse_cruise_jl(const char *p)
{
    long m, s;
    char *end = NULL;
    errno = 0;
    m = strtol(p + 4, &end, 10);
    if (errno || end == p + 4 || *end != ',') return;
    errno = 0;
    s = strtol(end + 1, &end, 10);
    if (errno || *end) return;
    if (m < 0 || s < 0) return;
    fig__cruise_set_journey((uint32_t)m, (uint32_t)s);
}

static void parse_cruise_layout(const char *p)
{
    if (strcmp(p, "#LAYOUT?") == 0) {
        const fig_cruise_now_t *n = fig_cruise_now();
        char b[16];
        snprintf(b, sizeof b, "LAYOUT,%u", (unsigned)(n ? n->layout : 1));
        send_text(b);
        return;
    }
    int n;
    if (!bt_parse_int(p + 8, &n, 0, 1)) return;           // CRUISE_LAYOUT_MAX=2 -> 0/1 only
    fig__cruise_set_layout((uint8_t)n);
    char b[16];
    snprintf(b, sizeof b, "LAYOUT,%u", (unsigned)n);
    send_text(b);
}

static void parse_cruise_bg(const char *p)
{
    if (strcmp(p, "#BG?") == 0) {
        const fig_cruise_now_t *n = fig_cruise_now();
        char b[16];
        snprintf(b, sizeof b, "BG,%u,%u", (unsigned)(n ? n->bg : 0), (unsigned)FIG_CRUISE_BG_COUNT);
        send_text(b);
        return;
    }
    int n;
    if (!bt_parse_int(p + 4, &n, 0, FIG_CRUISE_BG_COUNT - 1)) return;
    if (n == FIG_CRUISE_BG_USER && !fig_cruise_user_bg_ready()) {
        send_text("BGERR,user");                          // no uploaded image yet
        return;
    }
    fig__cruise_set_bg((uint8_t)n);
    char b[16];
    snprintf(b, sizeof b, "BG,%u", (unsigned)n);
    send_text(b);
}

void fig_bt_handle_message(const uint8_t *data, uint16_t len)
{
#if FIG_FEATURE_DEBUG_BT_RX
    if (!fig_bt_connected || !fig_bt_authenticated || !data || !len) {
        char head[40];
        int n = data && len ? (len < sizeof head - 1 ? (int)len : (int)sizeof head - 1) : 0;
        if (n > 0) memcpy(head, data, (size_t)n);
        head[n] = 0;
        ESP_LOGW(TAG, "BT RX drop auth c=%d a=%d len=%u head=%s",
                 (int)fig_bt_connected, (int)fig_bt_authenticated, (unsigned)len, head);
        return;
    }
#else
    if (!fig_bt_connected || !fig_bt_authenticated || !data || !len) return;
#endif

#if FIG_FEATURE_DEBUG_BT_RX
    if (data[0] == 'M' && len >= 15) {
        // Bulk frames are binary: never print them with %s (the terminal decoder sees invalid UTF-8).
        ESP_LOGI(TAG, "BT RX bulk len=%u type=%u id=%u parts=%u seq=%u total=%u off=%u",
                 (unsigned)len, (unsigned)data[1], (unsigned)data[2],
                 (unsigned)((uint32_t)data[3] | ((uint32_t)data[4] << 8)),
                 (unsigned)((uint32_t)data[5] | ((uint32_t)data[6] << 8)),
                 (unsigned)((uint32_t)data[7] | ((uint32_t)data[8] << 8) |
                            ((uint32_t)data[9] << 16) | ((uint32_t)data[10] << 24)),
                 (unsigned)((uint32_t)data[11] | ((uint32_t)data[12] << 8) |
                            ((uint32_t)data[13] << 16) | ((uint32_t)data[14] << 24)));
    } else {
        char head[40];
        int n = len < sizeof head - 1 ? (int)len : (int)sizeof head - 1;
        memcpy(head, data, n); head[n] = 0;
        ESP_LOGI(TAG, "BT RX len=%u head=%s", (unsigned)len, head);
    }
#endif

    // PLAN-015: binary bulk frames ('M') are not text; hand them to the user-background receiver before the
    // string commands below (they contain NUL bytes and must never go through strtok/strncmp).
    // PLAN-040: bulk type=8 (fine 300×192) / type=9 (coarse 100×64) are the navigation cross image (fig_cross.c);
    // every other type stays with userbg.
    if (data[0] == 'M') {
        if (len >= 2 && (data[1] == FIG_CROSS_BULK_TYPE || data[1] == FIG_CROSS_BULK_COARSE_TYPE))
            fig__cross_feed(data, len);
        else fig__userbg_feed(data, len);
        return;
    }

    char text[FIG_BT_RXQ_MAX + 1];
    memcpy(text, data, len);
    text[len] = 0;

#if FIG_FEATURE_DEBUG_BT_RX
    if (!strncmp(text, "#z,", 3) || !strncmp(text, "#v,", 3) || !strncmp(text, "#k", 2) ||
        !strncmp(text, "#JL,", 4) || !strncmp(text, "#LAYOUT", 7) || !strncmp(text, "#BG", 3) ||
        !strncmp(text, "#CN,", 4) || !strncmp(text, "#CW,", 4) || !strncmp(text, "#DIAL,", 6))
        ESP_LOGI(TAG, "cruise frame %s", text);
#endif

    if (len == 1 && data[0] == 'P') return;             // heartbeat: last_rx was updated on enqueue

    if (len == 1 && data[0] == 'C') {                   // PLAN-025: phone cleared the screen / ended navigation
        // 到达 "A" 后手机约 4 s 主动补发清屏 "C"（NaviBridge.finish）：此时设备端「导航结束」提示及其倒计时
        // 仍在进行，忽略该帧，保留到达画面直到设备端自动退出/主动退出时复位，避免 10 s 提示被提前关掉。
        if (fig_guidance_arrived()) return;
        fig__guidance_reset();
        fig__app_request_close("navigate");             // manual end sends only "C", never "A,0"
        return;
    }

    // PLAN-040: 手机高德收起路口放大图（mnCrossHide）→ 立刻撤下 style 2 的放大图卡片。
    if (len == 3 && memcmp(text, "#XH", 3) == 0) {
        fig__cross_clear();
        return;
    }

    if (len == 7 && memcmp(text, "#UNPAIR", 7) == 0) {
        fig_bt_unpair_other();
        fig__bt_drop_link_apps();                        // 清快照并退出前景巡航/导航
        return;
    }

    // 手机 App 链路就绪后主动上报编译时间版本号，便于核对固件/App 协议是否匹配。
    // 补发一次 U,1：若 App 被强退后重启固件，iOS 系统层 bond 仍在（fig_bt_authenticated 已为真、
    // ANCS 也能收通知），但固件 0.3/1.5/4s 的那三次 U,1 发出时 App 进程已死，iOS 不会缓存 notify；
    // App 重开后只发 #VER，若不再补发就会一直停在「请按原屏上提示完成配对」。
    // 本分支已过 fig_bt_authenticated 守卫，且 App 侧对 U,1 有 !verified 幂等保护。
    if (strncmp(text, "#VER,", 5) == 0) {
        fig__bt_set_app_ver(text + 5);
        fig_bt_notify((const uint8_t *)"U,1", 3);
        return;
    }

    if (len == 8 && memcmp(text, "#WXRESET", 8) == 0) {
        fig__weather_reset_extra();
        return;
    }
    if (strncmp(text, "#W,", 3) == 0) {
        fig_weather_now_t now;
        if (parse_weather_w(text, &now)) fig__weather_set_now(&now);
        return;                                          // recognized frame: invalid data is silently dropped
    }
    if (strncmp(text, "#WX,", 4) == 0) {
        fig_weather_extra_t extra;
        if (parse_weather_wx(text, &extra)) fig__weather_set_extra(&extra);
        return;
    }

    // PLAN-015: cruise commands. Each returns here so an unknown/malformed frame is silently dropped.
    if (strncmp(text, "#z,", 3) == 0) { parse_cruise_z(text); return; }
    if (strncmp(text, "#v,", 3) == 0) { parse_cruise_v(text); return; }
    if (strncmp(text, "#k", 2) == 0)  { parse_cruise_k(text); return; }
    if (strncmp(text, "#JL,", 4) == 0){ parse_cruise_jl(text); return; }
    if (strncmp(text, "#LAYOUT", 7) == 0) { parse_cruise_layout(text); return; }
    if (strncmp(text, "#BG", 3) == 0) { parse_cruise_bg(text); return; }
    if (strncmp(text, "#CN,", 4) == 0) { fig__cruise_set_road(text + 4); return; }
    if (strncmp(text, "#CW,", 4) == 0) { fig__cruise_set_warn(text + 4); return; }
    // PLAN-025: navigation guidance (whole-route trip and next traffic light); the maneuver frame has no '#' and is
    // handled in the fallthrough below.
    if (strncmp(text, "#NA,", 4) == 0) { parse_guidance_na(text); return; }
    // PLAN-038：进度条路况桶（大小写敏感，精确 "#U" / "#U,"；不能误吞 "#UNPAIR" 等以 #U 开头的命令）。
    if (strncmp(text, "#U", 2) == 0 && (text[2] == '\0' || text[2] == ',')) { parse_guidance_U(text); return; }
    if (strncmp(text, "#g", 2) == 0) { parse_guidance_g(text); return; }
    // PLAN-031: only exact "#G" / "#G,<count>" frames. A bare "#G" prefix match would swallow
    // iOS telemetry "#GPS,...", "#GM,..." and IMU commands "#GQ"/"#GC"/"#GS" and clear the count.
    if (strncmp(text, "#G", 2) == 0 && (text[2] == '\0' || text[2] == ',')) { parse_guidance_G(text); return; }
    if (strncmp(text, "#j", 2) == 0) { parse_guidance_j(text); return; }
    if (strncmp(text, "#J", 2) == 0 && (text[2] == '\0' || text[2] == ',')) { parse_guidance_J(text); return; }
    if (strncmp(text, "#y,", 3) == 0) { fig__guidance_set_reroute(text[3] != '0'); return; }
    if (strncmp(text, "#h", 2) == 0) { parse_guidance_h(text); return; }
    if (strncmp(text, "#x,", 3) == 0) { fig__guidance_set_gps(text[3] != '0'); return; }
    if (strncmp(text, "#DIAL,", 6) == 0) { parse_dial(text); return; }
    // PLAN-024: opt-in remote log stream (redacted ring lines only, throttled by logring_ble_pump).
    if (strncmp(text, "#LOG,", 5) == 0) {
        int on;
        if (bt_parse_int(text + 5, &on, 0, 1)) {
            if (on) logring_ble_enable(); else logring_ble_disable();
            char ack[12];
            snprintf(ack, sizeof ack, "LOG,%d", on);
            send_text(ack);
        }
        return;
    }

    // PLAN-025: a bare "<dir>,<dist>[,<angle>]" navigation maneuver frame (dir ∈ S/L/R/SL/SR/U/A, no '#'). Anything
    // that is not a recognised maneuver falls through to the fixed-time parse below.
    if (text[0] != '#' && parse_guidance_maneuver(text)) return;

    uint64_t utc = 0;
    int offset = 0;
    if (parse_fixed_time(text, &utc, &offset)) fig__clock_set_fixed(utc, offset);
    // Every other command is silently discarded: no ACK, no UI, no state change.
}
