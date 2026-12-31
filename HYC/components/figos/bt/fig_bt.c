// PLAN-013 stage 2/3: NimBLE stack bring-up, following MotoNav-1.75C-IDF's native core
// (main/compat/ble_nimble_core.cpp). The host task starts here; NUS GATT and advertising are
// registered before the host runs, and advertising starts from on_sync (all callbacks are ready).
//
// Threading: every NimBLE callback runs on the host task. gap_event never issues HCI commands that
// restart advertising; it only schedules a callout on NimBLE's default eventq (MotoNav's T-121 fix).
// nimble_port_init() calls esp_nimble_hci_init() internally, so the controller is initialised once.

#include "fig_bt.h"
#include "fig_bt_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"

#include "board.h"                        // board_battery / board_battery_mv / board_caps
#include "fig_console.h"
#include "fig_dialog.h"
#include "fig_icons.h"
#include "fig_text.h"
#include "fig_weather.h"                     // fig_weather_ready (PLAN-045 缺天气兜底请求)
#include "figos.h"                           // fig__cruise_reset / fig__guidance_reset / fig__app_request_close
#include "logring.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nimble/ble.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "services/gap/ble_svc_gap.h"
#include "store/config/ble_store_config.h"

// IDF 5.5.6 does not export these two through the public headers; MotoNav declares them too.
extern void ble_store_config_init(void);
extern int ble_hs_util_ensure_addr(int prefer_family);

#define FIG_BT_PAIR_WINDOW_MS  120000U
#define FIG_BT_AUTH_TIMEOUT_MS 60000U

static const char *TAG = "fig_bt";
static char s_dev_name[32] = "HYC";
static bool s_started;
static uint32_t s_pair_code;
static volatile bool s_pair_req;
static volatile bool s_pair_locked;
static volatile uint32_t s_auth_start_ms;
static uint32_t s_auth_at_ms;
static int s_auth_notifies;
static volatile bool s_pair_alert_open;
static int s_pair_alert_ctx;
static volatile bool s_drop_link_apps;     // 断链回调只置标志，实际清数据与退页面放到帧循环
static char s_app_ver[64];                 // 手机 App 上报的编译时间版本号（#VER）

volatile bool fig_bt_connected;
volatile bool fig_bt_authenticated;
volatile uint16_t fig_bt_conn_handle = BLE_HS_CONN_HANDLE_NONE;
volatile uint32_t fig_bt_epoch;
volatile uint32_t fig_bt_last_rx_ms;
volatile uint32_t fig_bt_app_rx_ms;
uint8_t fig_bt_own_addr_type;

// All timers here are short (< 2 min) millisecond deltas. 32-bit values avoid torn reads between
// the NimBLE host task and the frame loop on this 32-bit target; subtraction handles wraparound.
static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static int bond_count(void)
{
    int n = 0;
    ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &n);
    return n;
}

static bool pairing_allowed(void)
{
    return now_ms() < FIG_BT_PAIR_WINDOW_MS || bond_count() == 0;
}

static void clear_pairing_state(void)
{
    // Never touch the UI here: this runs on the NimBLE host task. fig_bt_tick() closes the alert.
    s_pair_req = false;
    s_pair_locked = false;
    s_pair_code = 0;
    s_auth_start_ms = 0;
    s_auth_at_ms = 0;
    s_auth_notifies = 0;
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// 断链 / 解绑：清掉手机推送的巡航与导航快照，并主动退出当前前景的对应应用。
// fig__app_request_close 只有一个待处理槽位，且只关前景应用，因此按前景选一个即可。
void fig__bt_drop_link_apps(void)
{
    fig__cruise_reset();
    fig__guidance_reset();
    const fig_app_t *fg = fig_app_foreground();
    if (fg && (!strcmp(fg->id, "cruise") || !strcmp(fg->id, "navigate")))
        fig__app_request_close(fg->id);
}

int fig_bt_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            fig_bt_adv_restart_async();
            return 0;
        }
        fig_bt_conn_handle = event->connect.conn_handle;
        fig_bt_connected = true;
        fig_bt_authenticated = false;
        fig_bt_epoch++;
        fig_bt_last_rx_ms = now_ms();
        fig_bt_app_rx_ms = 0;
        s_pair_req = false;
        s_pair_code = 0;                       // every pairing gets a fresh 6-digit code
        s_pair_locked = !pairing_allowed();
        s_auth_start_ms = now_ms();
        s_auth_at_ms = 0;
        s_auth_notifies = 0;
        if (ble_gap_conn_find(event->connect.conn_handle, &desc) == 0) {
            ESP_LOGI(TAG, "connected handle=%u peer=%02X:%02X:%02X:%02X:%02X:%02X",
                     fig_bt_conn_handle, desc.peer_id_addr.val[5], desc.peer_id_addr.val[4],
                     desc.peer_id_addr.val[3], desc.peer_id_addr.val[2],
                     desc.peer_id_addr.val[1], desc.peer_id_addr.val[0]);
            if (desc.sec_state.encrypted && desc.sec_state.authenticated) fig_bt_authenticated = true;
        }
        // MotoNav's root-cause fix: iOS does not start pairing by itself on this GATT table.
        int rc = ble_gap_security_initiate(event->connect.conn_handle);
        ESP_LOGI(TAG, "security initiate rc=%d pair_locked=%d bonds=%d", rc, (int)s_pair_locked, bond_count());
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected handle=%u reason=0x%02X",
                 event->disconnect.conn.conn_handle, event->disconnect.reason);
        fig_bt_connected = false;
        fig_bt_authenticated = false;
        fig_bt_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        fig_bt_app_rx_ms = 0;
        fig_bt_set_tx_subscribe(false);
        fig_bt_ancs_reset();              // PLAN-026: drop ANCS subscriptions, queue and reassembly
        logring_ble_disable();            // PLAN-024: stop the remote log stream on disconnect
        clear_pairing_state();
        s_drop_link_apps = true;          // 帧循环里清巡航/导航快照并主动退出对应页面
        fig_bt_adv_restart_async();       // async: never HCI commands from the callback stack
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE: {
        int frc = ble_gap_conn_find(event->enc_change.conn_handle, &desc);
        if (event->enc_change.status == 0 && frc == 0 &&
            desc.sec_state.encrypted && desc.sec_state.authenticated) {
            fig_bt_authenticated = true;
            s_pair_req = false;
            s_auth_start_ms = 0;
            s_auth_at_ms = now_ms();
            s_auth_notifies = 0;
            ESP_LOGI(TAG, "authenticated handle=%u", event->enc_change.conn_handle);
            fig_bt_ancs_start(event->enc_change.conn_handle);   // PLAN-026: discover ANCS on the authenticated link
        } else {
            // MotoNav's BLESecurity 2-arg callback only forwards status==0 to the business
            // onAuthenticationComplete(). A failed re-key on an already authenticated link
            // must not demote it: s_auth_start_ms was cleared on the first success, so that
            // would leave the link connected-but-unauthenticated forever (all RX/TX dropped).
            bool was_authenticated = fig_bt_authenticated;
            if (!was_authenticated) {
                fig_bt_authenticated = false;
                if (!s_auth_start_ms) s_auth_start_ms = now_ms();
            }
            ESP_LOGW(TAG, "encryption change status=%d find=%d handle=%u enc=%d auth=%d bonded=%d keep_authed=%d",
                     event->enc_change.status, frc, event->enc_change.conn_handle,
                     frc == 0 ? (int)desc.sec_state.encrypted : -1,
                     frc == 0 ? (int)desc.sec_state.authenticated : -1,
                     frc == 0 ? (int)desc.sec_state.bonded : -1,
                     (int)was_authenticated);
            // MotoNav: a peer that lost its LTK leaves a stale bond that would block the next pairing window.
            if (frc == 0 && event->enc_change.status != 0 && !desc.sec_state.encrypted) {
                ble_store_util_delete_peer(&desc.peer_id_addr);
                ESP_LOGW(TAG, "stale bond removed");
            }
        }
        return 0;
    }
    case BLE_GAP_EVENT_PARING_COMPLETE:
        ESP_LOGI(TAG, "pairing complete status=%u", event->pairing_complete.status);
        return 0;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        struct ble_sm_io io = {0};
        io.action = event->passkey.params.action;
        int rc = 0;
        switch (io.action) {
        case BLE_SM_IOACT_DISP:
            if (!s_pair_code) s_pair_code = esp_random() % 1000000U;
            io.passkey = s_pair_code;
            s_pair_locked = !pairing_allowed();
            s_pair_req = true;                 // main loop opens the Chinese pairing alert
            break;
        case BLE_SM_IOACT_NUMCMP:
            io.numcmp_accept = 0;              // display-only device: never confirm a number
            break;
        case BLE_SM_IOACT_INPUT:
            io.passkey = 123456U;              // not expected with DISPLAY_ONLY
            break;
        case BLE_SM_IOACT_OOB:
            break;
        case BLE_SM_IOACT_NONE:
            return 0;
        default:
            break;
        }
        rc = ble_sm_inject_io(event->passkey.conn_handle, &io);
        if (rc != 0) ESP_LOGE(TAG, "ble_sm_inject_io action=%d rc=%d", io.action, rc);
        return 0;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0)
            ble_store_util_delete_peer(&desc.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_SUBSCRIBE:
        // NUS has only one CCCD (TX); any subscribe here belongs to that notification.
        fig_bt_set_tx_subscribe(event->subscribe.cur_notify != 0);
        ESP_LOGI(TAG, "tx subscribe=%d", (int)event->subscribe.cur_notify);
        return 0;
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU=%d", event->mtu.value);
        fig_bt_ancs_mtu(event->mtu.value);   // PLAN-027: short-fragment detection for DS reassembly
        return 0;
    case BLE_GAP_EVENT_NOTIFY_RX:
        fig_bt_ancs_notify_rx(event);     // PLAN-026: NS/DS packets -> frame-loop queue
        return 0;
    default:
        return 0;
    }
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "no BLE address (%d)", rc);
        return;
    }
    rc = ble_hs_id_infer_auto(0, &fig_bt_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "cannot infer BLE address type (%d)", rc);
        return;
    }
    // ble_svc_gap_init() resets the name to the sdkconfig default; MotoNav re-applies it in on_sync.
    rc = ble_svc_gap_device_name_set(s_dev_name);
    fig_bt_gatt_cache_handles();

    // Same link settings as MotoNav.ino:1M+2M PHY and 251-byte data length.
    ble_gap_set_prefered_default_le_phy(BLE_GAP_LE_PHY_1M_MASK | BLE_GAP_LE_PHY_2M_MASK,
                                        BLE_GAP_LE_PHY_1M_MASK | BLE_GAP_LE_PHY_2M_MASK);
    ble_gap_write_sugg_def_data_len(251, 2120);

    ESP_LOGI(TAG, "host synced: name='%s' addr_type=%d name_rc=%d", s_dev_name, fig_bt_own_addr_type, rc);
    fig_bt_adv_start();
}

static void make_name(void)
{
    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_BT) == ESP_OK) {
        snprintf(s_dev_name, sizeof s_dev_name, "HYC-%02X%02X", mac[4], mac[5]);
    }
}

void fig__bt_set_app_ver(const char *s)
{
    if (!s) return;
    size_t n = 0;
    for (; *s && n < sizeof s_app_ver - 1; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c > 0x7e) break;                 // 只保留可打印 ASCII
        s_app_ver[n++] = (char)c;
    }
    s_app_ver[n] = 0;
    ESP_LOGI(TAG, "app build: %s", s_app_ver);
}

const char *fig_bt_app_ver(void) { return s_app_ver; }

void fig_bt_diag(void)
{
    printf("@OK ble name=%s connected=%d authenticated=%d subscribed=%d app_online=%d bonds=%d last_rx_ms=%" PRIu32 " app_ver=%s\n",
           fig_bt_name(), (int)fig_bt_connected, (int)fig_bt_authenticated,
           (int)fig_bt_tx_subscribed(), (int)fig_bt_app_online(), bond_count(), fig_bt_last_rx(), s_app_ver);
}

static void cmd_ble(const char *a, const char *b)
{
    (void)a; (void)b;
    fig_bt_diag();
}
static void cmd_ancs(const char *a, const char *b)
{
    (void)a; (void)b;
    fig_bt_ancs_diag();
}

void fig_bt_init(void)
{
    if (s_started) {
        ESP_LOGW(TAG, "init called twice, ignored");
        return;
    }

    // settings_init() has already opened NVS in fig_run(); bonding/CCCD persistence uses that partition.
    make_name();
    ESP_LOGI(TAG, "init: name='%s', MTU=%d", s_dev_name, CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU);

    nimble_port_init();

    // Same security model as MotoNav: display-only passkey, bonding, MITM, LE Secure Connections.
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.gatts_register_cb = fig_bt_gatt_register_cb;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    fig_bt_gatt_init();
    ble_store_config_init();
    fig_bt_adv_init();                    // callout must be bound before the host task starts

    s_started = true;
    fig_console_add("ble", cmd_ble);
    fig_console_add("ancs", cmd_ancs);
    nimble_port_freertos_init(host_task);
    ESP_LOGI(TAG, "NimBLE host task started");
}

const char *fig_bt_name(void)
{
    return s_dev_name;
}

bool fig_bt_is_connected(void)
{
    return fig_bt_connected;
}

bool fig_bt_is_authenticated(void)
{
    return fig_bt_authenticated;
}

uint32_t fig_bt_last_rx(void)
{
    return (uint32_t)fig_bt_last_rx_ms;
}

bool fig_bt_app_online(void)
{
    if (!fig_bt_connected || !fig_bt_authenticated || !fig_bt_tx_subscribed()) return false;
    uint32_t at = fig_bt_app_rx_ms;
    return at != 0 && (uint32_t)(now_ms() - at) < 40000U;
}

void fig_bt_pump(void)
{
    fig_bt_rx_pump();
    fig_bt_ancs_pump();                   // PLAN-026: parse queued NS/DS frames, call fig_notify()
    logring_ble_pump();                   // PLAN-024: at most one throttled "#LG," packet per frame
}

// PLAN-013: battery report to the App, same wire format as MotoNav's BatteryPolling.h:
//   "V,<pct>,<charging>,<usb>,<mv>"   (pct -1 = no battery: the App drops its battery badge)
// Polled every 5 s on the frame loop; sent when pct/charging/usb changes or every 60 s as a keepalive.
// AXP2101 occasionally returns no-battery for one read: keep the last valid pct for two misses, as MotoNav
// v7.2 does. Batched per authenticated link: a new link starts with s_bat_tx=false so it sends at once.
static bool s_bat_polled;
static uint32_t s_bat_poll_ms;
static int s_bat_pct = -1;
static int s_bat_miss;
static bool s_bat_usb, s_bat_chg;
static uint16_t s_bat_mv;
static bool s_bat_tx;
static int s_bat_tx_pct = -1;
static bool s_bat_tx_usb, s_bat_tx_chg;
static uint32_t s_bat_tx_ms;

static void battery_report(uint32_t now)
{
    if (!(board_caps() & BOARD_CAP_BATTERY)) return;
    if (!fig_bt_connected || !fig_bt_authenticated || !fig_bt_tx_subscribed()) {
        s_bat_tx = false;
        s_bat_polled = false;
        s_bat_miss = 0;
        return;
    }
    if (s_bat_polled && now - s_bat_poll_ms < 5000U) return;
    s_bat_polled = true;
    s_bat_poll_ms = now;

    bool usb = false, chg = false;
    int pct = board_battery(&usb, &chg);
    int mv = board_battery_mv();
    if (pct < 0) {
        if (s_bat_pct >= 0 && ++s_bat_miss < 3) pct = s_bat_pct;
        else s_bat_miss = 0;                          // really no battery: report -1
    } else {
        s_bat_miss = 0;
    }
    s_bat_pct = pct;
    s_bat_usb = usb;
    s_bat_chg = chg;
    if (mv > 0) s_bat_mv = (uint16_t)mv;

    bool changed = !s_bat_tx || pct != s_bat_tx_pct || chg != s_bat_tx_chg || usb != s_bat_tx_usb;
    if (!changed && now - s_bat_tx_ms < 60000U) return;

    char msg[40];
    int n = snprintf(msg, sizeof msg, "V,%d,%d,%d,%u", pct, s_bat_chg ? 1 : 0, s_bat_usb ? 1 : 0, (unsigned)s_bat_mv);
    if (n <= 0 || n >= (int)sizeof msg) return;
    if (fig_bt_notify((const uint8_t *)msg, (uint16_t)n) == 0) {
        s_bat_tx = true;
        s_bat_tx_pct = pct;
        s_bat_tx_usb = usb;
        s_bat_tx_chg = chg;
        s_bat_tx_ms = now;
    }
}

// PLAN-045: the board has no weather snapshot (RAM-only, cleared on every reboot) -> ask the App for one
// every 10 s while the authenticated link is live and the App is actually online. "T,WR" is a text-only
// weather request: the App replays its cached #W/#WX or fetches the API, without the seven B image slots
// (HYC parses neither B frames nor the MotoNav weather page's "T,W" image replay).
static uint32_t s_wx_ask_ms;
static void weather_ask_pump(uint32_t now)
{
    if (fig_weather_ready() || !fig_bt_connected || !fig_bt_authenticated ||
        !fig_bt_tx_subscribed() || !fig_bt_app_online()) {
        s_wx_ask_ms = 0;                    // link lost / snapshot arrived: next chance asks immediately
        return;
    }
    if (s_wx_ask_ms && now - s_wx_ask_ms < 10000U) return;
    if (fig_bt_notify((const uint8_t *)"T,WR", 4) == 0) s_wx_ask_ms = now;   // failed notify retries next frame
}

void fig_bt_tick(void)
{
    uint32_t now = now_ms();

    if (s_drop_link_apps) {
        s_drop_link_apps = false;
        fig__bt_drop_link_apps();
    }

    if (fig_bt_connected && !fig_bt_authenticated && s_auth_start_ms &&
        now - s_auth_start_ms > FIG_BT_AUTH_TIMEOUT_MS) {
        ESP_LOGW(TAG, "auth timeout, disconnecting handle=%u", fig_bt_conn_handle);
        ble_gap_terminate(fig_bt_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        s_auth_start_ms = 0;
    }

    // MotoNav's handshake: U,1 at 0.3 / 1.5 / 4 s after encryption. The three fixed repeats cover a
    // phone that subscribes slightly after encryption. No CAP,* at all — sending those would trigger
    // the phone's out-of-scope #AMS?, music-sync and G-feature flows.
    if (fig_bt_connected && fig_bt_authenticated && s_auth_at_ms && s_auth_notifies < 3) {
        static const uint32_t due[3] = { 300, 1500, 4000 };
        uint32_t elapsed = now - s_auth_at_ms;
        while (s_auth_notifies < 3 && elapsed >= due[s_auth_notifies]) {
            fig_bt_notify((const uint8_t *)"U,1", 3);
            s_auth_notifies++;
        }
    }

    battery_report(now);
    weather_ask_pump(now);                // PLAN-045: 10 s weather ask while the snapshot is missing

    if (s_pair_alert_open && !fig_alert_up()) {
        s_pair_alert_open = false;                // the user dismissed it; a later passkey can open a new one
    } else if (s_pair_alert_open && (!fig_bt_connected || fig_bt_authenticated)) {
        if (fig_alert_ctx() == &s_pair_alert_ctx) fig_alert_put_away();
        s_pair_alert_open = false;
    }

    if (!s_pair_req || s_pair_alert_open || fig_alert_up() || fig_confirm_up()) return;
    s_pair_req = false;                        // one alert per passkey event

    char text[128];
    if (s_pair_locked) {
        snprintf(text, sizeof text, "配对窗口已关闭。请重启设备，然后在 2 分钟内配对。");
    } else {
        snprintf(text, sizeof text, "在手机上输入配对码：\n%06u\n设备：%s",
                 (unsigned)s_pair_code, fig_bt_name());
    }
    fig_alert_open(&(fig_alert_t){
        .icon = s_pair_locked ? FIG_ICON_LOCK : FIG_ICON_DEVICES,
        .title = "蓝牙配对",
        .text = text,
        .title_style = &FIG_TYPE_CN_TITLE_MEDIUM,
        .text_style = &FIG_TYPE_CN_BODY_MEDIUM,
        .dismiss_only = true,
        .ctx = &s_pair_alert_ctx });
    s_pair_alert_open = true;
}

void fig_bt_unpair_other(void)
{
    ble_addr_t keep;
    bool have_keep = false;
    struct ble_gap_conn_desc d;
    if (fig_bt_conn_handle != BLE_HS_CONN_HANDLE_NONE &&
        ble_gap_conn_find(fig_bt_conn_handle, &d) == 0) {
        keep = d.peer_id_addr;
        have_keep = true;
    }
    ble_addr_t peers[8];
    int n = 0;
    if (ble_store_util_bonded_peers(peers, &n, 8) == 0) {
        for (int i = 0; i < n; i++) {
            if (have_keep && ble_addr_cmp(&peers[i], &keep) == 0) continue;
            ble_gap_unpair(&peers[i]);
        }
    }
}
