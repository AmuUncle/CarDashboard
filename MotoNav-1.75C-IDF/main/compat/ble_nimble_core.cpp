// MotoNav-1.75C-IDF — P2 BLE 原生内核（ble_nimble_core.cpp）
// 职责：用 IDF 5.5.6 原生 NimBLE host 重建 Arduino BLE 封装的外设侧（NUS + HID + DIS + BAS + 安全）。
// 骨架照抄 CircleBase/firmware/main/comm/ble_server.c 与官方 bleprph 示例，UUID 字节来自源工程
// src/core/DeviceContext.h:97-99，report map 由业务 HidMediaKeys.h 提供（本文件不复制字节）。
//
// 线程纪律（ble_server.c:1-12 + :669-679 血案）：所有 NimBLE 回调只在 host 任务；
// callout/event 必须在 nimble_port_freertos_init 之前 init；ble_gap_* 只在 host 任务调用。
//
// ===== 2026-12-01 配对失败根因修复（对照 arduino-esp32 3.3.12 原版取证）=====
// 取证源：D:/esp556_build/ref/{BLEServer.cpp,BLESecurity.cpp,BLEDevice.cpp}（官方 3.3.12 tag）
//   · BLEServer.cpp:813-814  连接建立时若 m_securityEnabled && m_forceSecurity 就
//                            BLESecurity::startSecurity(conn_handle)
//   · BLESecurity.cpp:67     m_forceSecurity = true（默认：连上立即发起认证）
//   · BLESecurity.cpp:437-450 NimBLE 版 startSecurity() → ble_gap_security_initiate(connHandle)
//   · BLEServer.cpp:989-1016 ENC_CHANGE 调 onAuthenticationComplete(&desc, status)
//   · BLEServer.cpp:1019-1033 BLE_GAP_EVENT_PARING_COMPLETE 记录 SMP 失败原因
//   · BLEServer.cpp:1035-1127 PASSKEY_ACTION 全分支注入 ble_sm_inject_io
//   · BLEServer.cpp:864-888  SUBSCRIBE 时若未加密再兜底发起一次 security
// 旧版垫片缺 ble_gap_security_initiate()，iOS 连上后不会自发配对 → 无 PASSKEY（屏不显码）、
// 无 ENC_CHANGE（bleAuthed 永远 false → no link）、App 收不到 U,1/CAP,*（一直提示配对）、
// iOS 侧无 bonded 记录（蓝牙列表无「忘记」按钮）。四条现象全部由这一处解释。
//
// 另：IDF 5.5.6 的 ble_hs.c:855 在 ble_hs_start() 内部已自动调用 ble_gatts_start()，
// 之后才 ble_hs_sync() → on_sync；已跑通的 CircleBase 也只做 count_cfg/add_svcs。
// 因此这里**不**重复调用 ble_gatts_start()（重复调用只会返回 BLE_HS_EBUSY）。
// arduino-esp32 的 BLEServer::start() 之所以要调，是因为它的 host 不自动调。

#include "BLEDevice.h"
#include "BLEServer.h"
#include "BLESecurity.h"
#include "BLEHIDDevice.h"
#include "BLE2902.h"
#include "BLEUtils.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "nvs_flash.h"
#include "esp_heap_caps.h"       // T-120 广播诊断：set_fields 前后内部 RAM 水位打点
#include "esp_rom_sys.h"         // T-120 ROM 直写诊断（reboot 前必刷出，与项目诊断铁律一致）
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gatt.h"
#include "host/ble_att.h"       // ble_att_set_preferred_mtu：BLEDevice::setMTU(517) 的真实落点
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "store/config/ble_store_config.h"
#include "esp_nimble_hci.h"

static const char *TAG = "mn_ble";

// 这两个符号在 IDF 5.5.6 NimBLE 里未导出到公开头，但链接器可见——
// 照抄 CircleBase/firmware/main/comm/ble_server.c:43-44 的前置声明做法
extern "C" {
void ble_store_config_init(void);
int ble_hs_util_ensure_addr(int prefer_family);
}

// ---- 统一「窗口日志」：UART0 console(ESP_LOG*) + USJ 裸串口(Serial.printf) 同时输出 ----
// 业务 Serial.printf 走 USJ，ESP_LOGI 走 UART0。
// 级别门控：接入业务全局日志级别 logLevel（Log.h，app TU 定义，外部链接可见）——
// E/W 始终打印；I 级（开机连接过程的刷屏大头）只在 $LOG,2/$LOG,3 时输出，默认静默。
extern uint8_t logLevel;                       // Log.h: enum {ERROR=0,WARN=1,INFO=2,DEBUG=3}
static void ble_log(const char *lvl, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (lvl[0] == 'E')      ESP_LOGE(TAG, "%s", buf);
    else if (lvl[0] == 'W') ESP_LOGW(TAG, "%s", buf);
    else                    ESP_LOGI(TAG, "%s", buf);
    if (lvl[0] == 'I' && logLevel < 2) return;   // I 级：低于 INFO 级别不进 USJ 串口
    Serial.printf("[BLE%s] %s\n", lvl, buf);
}

// T-120 广播失败诊断：把 NimBLE rc 解码成可读串，避免再被写死的 "(EMSGSIZE=too many bytes)" 误导。
// rc=4 (BLE_HS_EMSGSIZE) 才是 host 侧字段编码 >31B；
// rc=519 (0x207) = BLE_HS_ERR_HCI_BASE(0x200) + HCI 0x07，即 controller 侧 BLE_ERR_MEM_CAPACITY。
static const char *ble_hs_err_name(int rc) {
    switch (rc) {
        case 0:                  return "OK";
        case BLE_HS_EINVAL:      return "EINVAL(3)";
        case BLE_HS_EMSGSIZE:    return "EMSGSIZE(4,host encode >31B)";
        case BLE_HS_ENOMEM:      return "ENOMEM(6)";
        case BLE_HS_EBUSY:       return "EBUSY(15)";
        case BLE_HS_EDISABLED:   return "EDISABLED(30)";
        default: break;
    }
    if (rc >= BLE_HS_ERR_HCI_BASE) {
        switch (rc - BLE_HS_ERR_HCI_BASE) {
            case 0x07: return "HCI0x07 MEM_CAPACITY(controller RAM不足)";
            case 0x0C: return "HCI0x0C CMD_NOT_ALLOWED";
            case 0x12: return "HCI0x12 INVALID_PARAMS";
            default:   break;
        }
    }
    return "UNKNOWN";
}

// T-120 内部 RAM 水位打点：ESP_LOGI 在本工程 app 阶段被吞，这里走 ROM 直写 + Serial 双出，
// 保证 set_fields 前后的 internal free/largest 一定能在 monitor 上看到。
static void ble_mem_probe(const char *tag) {
    char buf[320];   // 10 个 10 位数字 + 标签 + 分隔符，192 会在最坏情况截断
    snprintf(buf, sizeof(buf),
             "[BLEMEM] %s int8=%u/%u largest=%u min=%u intDMA=%u largest=%u int32=%u rtc=%u psram=%u/%u\n",
             tag,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_32BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_RTCRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    esp_rom_printf("%s", buf);
    Serial.printf("%s", buf);
}

// ---- UUID（BLE_UUID128_INIT 小端字节序 = 源工程 UUID 字符串逆序；照抄 ble_server.c:56-65）----
// 6e400001-b5a3-f393-e0a9-e50e24dcca9e → 逆序字节：9e ca dc 24 e5 0e a9 e0 93 f3 a3 b5 01 00 40 6e
#define MOTO_UUID128_BYTES(last) \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, (last), 0x00, 0x40, 0x6e
static const ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(MOTO_UUID128_BYTES(0x01));
static const ble_uuid128_t s_rx_uuid  = BLE_UUID128_INIT(MOTO_UUID128_BYTES(0x02));
static const ble_uuid128_t s_tx_uuid  = BLE_UUID128_INIT(MOTO_UUID128_BYTES(0x03));

// ---- 预定义特征（业务 createCharacteristic 按 UUID 匹配返回对应 wrapper）----
static BLECharacteristic g_rx_chr, g_tx_chr;                 // NUS
static BLECharacteristic g_hid_info_chr, g_hid_map_chr, g_hid_input_chr;
static BLECharacteristic g_hid_ctrl_chr, g_hid_proto_chr;     // HID 0x1812
static BLECharacteristic g_mfr_chr, g_pnp_chr, g_batt_chr;    // DIS 0x180A / BAS 0x180F

static BLEServer g_server;
static BLEService g_nus_svc, g_dis_svc, g_hid_svc, g_bas_svc;
static BLESecurityCallbacks *s_sec_cb = nullptr;
// 多槽 GAP handler 分发：槽 0 = setCustomGapHandler（AMS 兼容别名），槽 1..3 = registerGapHandler（ANCS 等）
#define GAP_HANDLER_SLOTS 4
static BLECustomGapHandler s_gap_handlers[GAP_HANDLER_SLOTS] = {nullptr, nullptr, nullptr, nullptr};
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint8_t s_own_addr_type = 0;
static bool s_host_started = false;
static char s_dev_name[32] = "MotoNav";
static uint16_t s_appearance = GENERIC_HID;
static bool s_adv_uuid_hid = true;
static bool s_scan_rsp_enabled = true;
static uint16_t s_pref_mtu = 517;

// ---- 对齐 arduino-esp32 3.3.12 BLESecurity 静态状态 ----
static bool s_adv_requested = false;        // 业务 BLEDevice::startAdvertising() 是否已请求
static bool s_security_forced = true;       // m_forceSecurity = true（默认）
static bool s_security_enabled = true;      // setAuthenticationMode(true,true,true) → m_authReq != 0
static bool s_security_started = false;     // m_securityStarted
static bool s_static_passkey = false;       // setPassKey(false) → 随机码
static bool s_regen_on_connect = true;      // regenPassKeyOnConnect(true)
static uint32_t s_passkey = 0;

// ---- GATT access：写分发到业务 RxCB / HidControlCB / HidProtocolCB（照抄 ble_server.c:340-360）----
static BLECharacteristic *all_chrs[] = { &g_rx_chr, &g_tx_chr, &g_hid_info_chr, &g_hid_map_chr,
    &g_hid_input_chr, &g_hid_ctrl_chr, &g_hid_proto_chr, &g_mfr_chr, &g_pnp_chr, &g_batt_chr };

static BLECharacteristic *find_chr_by_handle(uint16_t handle) {
    for (auto *c : all_chrs) if (c->handle() && c->handle() == handle) return c;
    return nullptr;
}
// BLE_GAP_EVENT_SUBSCRIBE 的 attr_handle 可能是 CCCD 描述符句柄（NimBLE 常见），
// 也可能是特征值句柄；两种都兼容。
static BLECharacteristic *find_chr_by_cccd_handle(uint16_t handle) {
    for (auto *c : all_chrs) if (c->cccdHandle() && c->cccdHandle() == handle) return c;
    return find_chr_by_handle(handle);
}

static int chr_access(uint16_t conn_handle, uint16_t attr_handle,
                      struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle; (void)arg;
    BLECharacteristic *chr = find_chr_by_handle(attr_handle);
    if (!chr) {
        ble_log("W", "chr_access: UNMAPPED attr=%u op=%u", attr_handle, ctxt->op);
        return BLE_ATT_ERR_UNLIKELY;
    }

    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        static uint8_t rxbuf[520];
        uint16_t total = OS_MBUF_PKTLEN(ctxt->om);
        if (total > sizeof(rxbuf)) total = sizeof(rxbuf);
        uint16_t copied = 0;
        if (ble_hs_mbuf_to_flat(ctxt->om, rxbuf, total, &copied) == 0) {
            chr->setValue(rxbuf, copied);
            // 业务回调在 host 任务执行（Bluetooth.h:152-179 的临界区入队语义）
            if (chr->getCallbacks()) {
                chr->getCallbacks()->onWrite(chr);
                //ble_log("I", "chr WRITE attr=%u len=%u cb=ok", attr_handle, copied);
            } else {
                ble_log("E", "chr WRITE attr=%u len=%u but NO RxCB registered", attr_handle, copied);
            }
        }
        return 0;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        // hidInfo 特征由业务 setValue，手机读时回读 wrapper buffer
        int rc = os_mbuf_append(ctxt->om, chr->getData(), chr->getLength());
        ble_log("I", "chr READ attr=%u len=%u rc=%d", attr_handle, (unsigned)chr->getLength(), rc);
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

// ---- 16-bit UUID 静态常量（C++ 下 BLE_UUID16_DECLARE 的复合字面量取址非法，必须用具名变量）----
static ble_uuid16_t U(uint16_t v) { ble_uuid16_t u = BLE_UUID16_INIT(v); return u; }
static ble_uuid16_t s_uuid_180A = U(0x180A), s_uuid_1812 = U(0x1812), s_uuid_180F = U(0x180F);
static ble_uuid16_t s_uuid_2A29 = U(0x2A29), s_uuid_2A50 = U(0x2A50), s_uuid_2A4A = U(0x2A4A);
static ble_uuid16_t s_uuid_2A4B = U(0x2A4B), s_uuid_2A4C = U(0x2A4C), s_uuid_2A4D = U(0x2A4D);
static ble_uuid16_t s_uuid_2A4E = U(0x2A4E), s_uuid_2A19 = U(0x2A19);

// ---- 静态 GATT 表：NUS + DIS + HID + BAS（一次性 ble_gatts_add_svcs，照 bleprph gatt_svr.c:55-95）----
static const struct ble_gatt_chr_def s_nus_chrs[] = {
    { .uuid = &s_rx_uuid.u, .access_cb = chr_access,
      .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP |
               BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN,
      .val_handle = nullptr },   // handle 由 register_cb 回填
    { .uuid = &s_tx_uuid.u, .access_cb = chr_access,
      .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = nullptr },
    { 0 }
};
static const struct ble_gatt_chr_def s_dis_chrs[] = {
    { .uuid = &s_uuid_2A29.u, .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ }, // Manufacturer
    { .uuid = &s_uuid_2A50.u, .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ }, // PnP ID
    { 0 }
};
static const struct ble_gatt_chr_def s_hid_chrs[] = {
    { .uuid = &s_uuid_2A4A.u, .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ }, // HID Info
    { .uuid = &s_uuid_2A4B.u, .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ }, // Report Map
    { .uuid = &s_uuid_2A4C.u, .access_cb = chr_access, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP }, // HID Control
    { .uuid = &s_uuid_2A4D.u, .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY }, // Input Report
    { .uuid = &s_uuid_2A4E.u, .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE }, // Protocol Mode
    { 0 }
};
static const struct ble_gatt_chr_def s_bas_chrs[] = {
    { .uuid = &s_uuid_2A19.u, .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY },
    { 0 }
};
static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    { .type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &s_svc_uuid.u,  .characteristics = s_nus_chrs },
    { .type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &s_uuid_180A.u, .characteristics = s_dis_chrs },
    { .type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &s_uuid_1812.u, .characteristics = s_hid_chrs },
    { .type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &s_uuid_180F.u, .characteristics = s_bas_chrs },
    { 0 }
};

// register_cb：把 ATT handle 回填到 wrapper（SUBSCRIBE 按 attr_handle 找特征）
static int match_chr(const ble_uuid_t *u, BLECharacteristic **out) {
    if (!u) return -1;
    if (ble_uuid_cmp(u, &s_rx_uuid.u) == 0) { *out = &g_rx_chr; return 0; }
    if (ble_uuid_cmp(u, &s_tx_uuid.u) == 0) { *out = &g_tx_chr; return 0; }
    uint16_t v = ble_uuid_u16(u);   // 128 位 UUID 返回 0（已在上面对 128 位 NUS 单独比较）
    if (v != 0) {
        switch (v) {
            case 0x2A29: *out = &g_mfr_chr; return 0;
            case 0x2A50: *out = &g_pnp_chr; return 0;
            case 0x2A4A: *out = &g_hid_info_chr; return 0;
            case 0x2A4B: *out = &g_hid_map_chr; return 0;
            case 0x2A4C: *out = &g_hid_ctrl_chr; return 0;
            case 0x2A4D: *out = &g_hid_input_chr; return 0;
            case 0x2A4E: *out = &g_hid_proto_chr; return 0;
            case 0x2A19: *out = &g_batt_chr; return 0;
        }
    }
    return -1;
}
static void gatts_register_cb(struct ble_gatt_register_ctxt *ctxt, void *arg) {
    (void)arg;
    if (ctxt->op == BLE_GATT_REGISTER_OP_CHR) {
        BLECharacteristic *chr = nullptr;
        if (match_chr(ctxt->chr.chr_def->uuid, &chr) == 0) {
            chr->setHandle(ctxt->chr.val_handle);
            ble_log("I", "gatt register CHR uuid16=%u val_handle=%u",
                    ble_uuid_u16(ctxt->chr.chr_def->uuid), ctxt->chr.val_handle);
        }
    } else if (ctxt->op == BLE_GATT_REGISTER_OP_DSC) {
        // 自动生成的 CCCD 也会走注册回调；订阅事件里的 attr_handle 可能是这个句柄。
        BLECharacteristic *chr = nullptr;
        if (ctxt->dsc.chr_def && match_chr(ctxt->dsc.chr_def->uuid, &chr) == 0) {
            chr->setCccdHandle(ctxt->dsc.handle);
            ble_log("I", "gatt register DSC cccd_handle=%u", ctxt->dsc.handle);
        }
    }
}

// 按 UUID 再查一次句柄：注册回调在某些 NimBLE 配置下不会送到 host 应用，
// 句柄为 0 会让 notify() 静默丢包（App 收不到 U,1 / CAP,*）。
static void cache_gatt_handles(void) {
    static ble_uuid16_t cccd_uuid = BLE_UUID16_INIT(0x2902);
    auto cache_one = [&](const ble_uuid_t *svc, const ble_uuid_t *chr_uuid,
                         BLECharacteristic *c, bool notify) {
        uint16_t h = 0;
        if (ble_gatts_find_chr(svc, chr_uuid, nullptr, &h) == 0 && h) c->setHandle(h);
        if (notify) {
            uint16_t d = 0;
            if (ble_gatts_find_dsc(svc, chr_uuid, &cccd_uuid.u, &d) == 0 && d) c->setCccdHandle(d);
        }
    };
    cache_one(&s_svc_uuid.u, &s_rx_uuid.u, &g_rx_chr, false);
    cache_one(&s_svc_uuid.u, &s_tx_uuid.u, &g_tx_chr, true);
    cache_one(&s_uuid_180A.u, &s_uuid_2A29.u, &g_mfr_chr, false);
    cache_one(&s_uuid_180A.u, &s_uuid_2A50.u, &g_pnp_chr, false);
    cache_one(&s_uuid_1812.u, &s_uuid_2A4A.u, &g_hid_info_chr, false);
    cache_one(&s_uuid_1812.u, &s_uuid_2A4B.u, &g_hid_map_chr, false);
    cache_one(&s_uuid_1812.u, &s_uuid_2A4C.u, &g_hid_ctrl_chr, false);
    cache_one(&s_uuid_1812.u, &s_uuid_2A4D.u, &g_hid_input_chr, true);
    cache_one(&s_uuid_1812.u, &s_uuid_2A4E.u, &g_hid_proto_chr, false);
    cache_one(&s_uuid_180F.u, &s_uuid_2A19.u, &g_batt_chr, true);
    ble_log("I", "handles rx=%u tx=%u tx_cccd=%u hid_in=%u hid_cccd=%u bat=%u bat_cccd=%u",
            g_rx_chr.handle(), g_tx_chr.handle(), g_tx_chr.cccdHandle(),
            g_hid_input_chr.handle(), g_hid_input_chr.cccdHandle(),
            g_batt_chr.handle(), g_batt_chr.cccdHandle());
    if (!g_tx_chr.handle() || !g_tx_chr.cccdHandle())
        ble_log("E", "TX/CCCD handle is ZERO -> U,1 and CAP,* will be dropped");
}

// 对齐 arduino-esp32 BLEServer::start() 的后半段：ble_gatts_start() 之后重设 GAP 设备名
// （ble_svc_gap_init() 会把它重置成 sdkconfig 默认的 "nimble"）。IDF 5.5.6 已由
// ble_hs_start() 自动 ble_gatts_start()，这里只做后半段，不重复调用（会返回 BLE_HS_EBUSY）。
static void ble_service_start_finalize(void) {
    int rc = ble_svc_gap_device_name_set(s_dev_name);
    ble_log("I", "svc.start(): GAP name re-set='%s' rc=%d", s_dev_name, rc);
    cache_gatt_handles();
    int bonds = 0;
    ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &bonds);
    ble_log("I", "svc.start(): stored bonds=%d (bondCount() drives pairingAllowed)", bonds);
}

// ---- 统一 GAP 事件分发（照 ble_server.c:480-566 + arduino-esp32 BLEServer.cpp:790-1127）----
static void start_advertising(void);
static void adv_restart_schedule(void);   // T-121：callout 定义在后面，前向声明供 gap_event 调用

static int gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT: {
        ble_log("I", "connect status=%d handle=%u",
                event->connect.status, event->connect.conn_handle);
        if (event->connect.status != 0) {
            if (s_adv_requested) adv_restart_schedule();   // T-121 异步，禁在回调栈发 HCI 命令
            return 0;
        }
        int frc = ble_gap_conn_find(event->connect.conn_handle, &desc);
        if (frc != 0) {
            ble_log("E", "connect: ble_gap_conn_find rc=%d", frc);
            return 0;
        }
        s_conn_handle = event->connect.conn_handle;
        s_security_started = false;
        if (s_regen_on_connect) s_passkey = 0;   // 每次连接重新随机配对码
        ble_log("I", "peer=%02X:%02X:%02X:%02X:%02X:%02X type=%d",
                desc.peer_id_addr.val[5], desc.peer_id_addr.val[4], desc.peer_id_addr.val[3],
                desc.peer_id_addr.val[2], desc.peer_id_addr.val[1], desc.peer_id_addr.val[0],
                desc.peer_id_addr.type);
        if (g_server.getCallbacks()) {
            g_server.getCallbacks()->onConnect(&g_server);
            g_server.getCallbacks()->onConnect(&g_server, &desc);
            ble_log("I", "onConnect dispatched -> bleConnected=true, bleAuthed=false");
        } else {
            ble_log("E", "onConnect LOST: server callbacks NOT registered yet");
        }
        ble_log("I", "sec_cb=%d adv_requested=%d", s_sec_cb ? 1 : 0, s_adv_requested);

        // ===== 根因修复：对齐 arduino-esp32 3.3.12 BLEServer.cpp:813-814 =====
        // m_forceSecurity=true + setAuthenticationMode(true,true,true) → m_securityEnabled=true
        // 连接建立即主动发起配对；否则 iOS 连上后不会自发 Security Request，
        // PASSKEY / ENC_CHANGE 都不来，屏不显码、bleAuthed 永远 false、App 永远等认证。
        if (s_security_enabled && s_security_forced) {
            int rc = ble_gap_security_initiate(event->connect.conn_handle);
            s_security_started = (rc == 0 || rc == BLE_HS_EALREADY);
            ble_log("I", "security_initiate rc=%d started=%d (force=1)", rc, s_security_started);
            if (rc != 0 && rc != BLE_HS_EALREADY)
                ble_log("E", "security_initiate FAILED rc=%d -> pairing will NOT start", rc);
        } else {
            ble_log("W", "security NOT initiated: enabled=%d forced=%d",
                    s_security_enabled, s_security_forced);
        }
        return 0;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
        ble_log("I", "disconnect handle=%u reason=0x%02X",
                event->disconnect.conn.conn_handle, event->disconnect.reason);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_security_started = false;
        s_passkey = 0;
        if (g_server.getCallbacks()) {
            g_server.getCallbacks()->onDisconnect(&g_server);
            ble_log("I", "onDisconnect dispatched -> bleConnected=false");
        } else {
            ble_log("E", "onDisconnect LOST: server callbacks NOT registered");
        }
        // T-121：onDisconnect 回调（业务侧）里若再同步 startAdvertising 会锁重入崩溃，
        // 已改为 Bluetooth.h 只置标志；这里用 callout 异步重启广播。
        if (s_adv_requested) adv_restart_schedule();
        return 0;
    }
    case BLE_GAP_EVENT_ENC_CHANGE: {
        int frc = ble_gap_conn_find(event->enc_change.conn_handle, &desc);
        int st = event->enc_change.status;
        if (frc == 0) {
            ble_log("I", "enc_change handle=%u status=%d enc=%d auth=%d bonded=%d",
                    event->enc_change.conn_handle, st,
                    desc.sec_state.encrypted, desc.sec_state.authenticated,
                    desc.sec_state.bonded);
            // 对齐原版 BLEServer.cpp:1001-1004：peer 丢了 LTK → 删旧 bond。
            // 否则固件侧 bondCount()>0 会让 pairingAllowed()=false、圆屏显示 LOCKED 而非配对码。
            if (st != 0 && !desc.sec_state.encrypted) {
                ble_store_util_delete_peer(&desc.peer_id_addr);
                ble_log("W", "enc failed -> stale bond deleted so next pair can show a code");
            }
            // 原版调两参数 onAuthenticationComplete(&desc, status)，默认实现只在
            // status==0 时转发给业务的一参数 override（BLESecurity.cpp:472-481）。
            if (s_sec_cb) {
                s_sec_cb->onAuthenticationComplete(&desc, st);
                ble_log("I", "onAuthenticationComplete dispatched status=%d (0->SecCB)", st);
            } else {
                ble_log("E", "onAuthenticationComplete LOST: sec_cb NOT registered");
            }
        } else {
            ble_log("E", "enc_change status=%d conn_find rc=%d", st, frc);
        }
        return 0;
    }
    case BLE_GAP_EVENT_PARING_COMPLETE:   // NimBLE 里就是这个拼写（ble_gap.h:156）
        ble_log("I", "pairing_complete handle=%u smp_status=%u (0=ok)",
                event->pairing_complete.conn_handle, event->pairing_complete.status);
        if (event->pairing_complete.status != 0)
            ble_log("W", "pairing FAILED smp_status=%u -> check IO cap / passkey on phone",
                    event->pairing_complete.status);
        return 0;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        struct ble_sm_io io = {};
        io.action = event->passkey.params.action;
        int action = io.action;
        int rc = 0;
        // 对齐原版 BLEServer.cpp:1035-1127：每个 action 分支都必须 ble_sm_inject_io()，
        // 否则 SMP 状态机停在等 IO，配对永远不完成（旧垫片只处理 DISP，其余只打日志）。
        switch (action) {
        case BLE_SM_IOACT_DISP:
            if (!s_passkey || (s_regen_on_connect && !s_static_passkey))
                s_passkey = esp_random() % 1000000U;
            io.passkey = s_passkey;
            ble_log("I", "PASSKEY DISP code=%06u (show on round screen)", (unsigned)io.passkey);
            if (s_sec_cb) {
                s_sec_cb->onPassKeyNotify(io.passkey);
                ble_log("I", "onPassKeyNotify dispatched -> pairReq=true");
            } else {
                ble_log("E", "onPassKeyNotify LOST: sec_cb NOT registered");
            }
            rc = ble_sm_inject_io(event->passkey.conn_handle, &io);
            break;
        case BLE_SM_IOACT_NUMCMP:
            io.numcmp_accept = (s_sec_cb && s_sec_cb->onConfirmPIN(event->passkey.params.numcmp)) ? 1 : 0;
            ble_log("W", "PASSKEY NUMCMP num=%06u accept=%d",
                    (unsigned)event->passkey.params.numcmp, io.numcmp_accept);
            rc = ble_sm_inject_io(event->passkey.conn_handle, &io);
            break;
        case BLE_SM_IOACT_INPUT:
            io.passkey = s_sec_cb ? s_sec_cb->onPassKeyRequest() : 123456U;
            ble_log("W", "PASSKEY INPUT code=%06u", (unsigned)io.passkey);
            rc = ble_sm_inject_io(event->passkey.conn_handle, &io);
            break;
        case BLE_SM_IOACT_OOB:
            ble_log("W", "PASSKEY OOB -> inject zero oob (not used by this device)");
            rc = ble_sm_inject_io(event->passkey.conn_handle, &io);
            break;
        case BLE_SM_IOACT_NONE:
            ble_log("I", "PASSKEY NONE: no IO required");
            break;
        default:
            ble_log("W", "PASSKEY action=%d unhandled -> inject default", action);
            rc = ble_sm_inject_io(event->passkey.conn_handle, &io);
            break;
        }
        if (rc) ble_log("E", "ble_sm_inject_io rc=%d action=%d", rc, action);
        return 0;
    }
    case BLE_GAP_EVENT_SUBSCRIBE: {
        uint16_t ah = event->subscribe.attr_handle;
        BLECharacteristic *chr = find_chr_by_cccd_handle(ah);
        ble_log("I", "subscribe conn=%u attr=%u notify=%d indicate=%d chr=%s handle=%u cccd=%u",
                event->subscribe.conn_handle, ah,
                event->subscribe.cur_notify, event->subscribe.cur_indicate,
                chr ? "MATCH" : "none", chr ? chr->handle() : 0, chr ? chr->cccdHandle() : 0);
        int frc = ble_gap_conn_find(event->subscribe.conn_handle, &desc);
        // 对齐原版 BLEServer.cpp:877-879：订阅时若链路还没加密，兜底再发起一次配对。
        if (frc == 0 && !desc.sec_state.encrypted && s_security_enabled && !s_security_started) {
            int rc = ble_gap_security_initiate(event->subscribe.conn_handle);
            s_security_started = (rc == 0 || rc == BLE_HS_EALREADY);
            ble_log("I", "subscribe -> security_initiate rc=%d", rc);
        }
        if (chr && chr->getCallbacks())
            chr->getCallbacks()->onSubscribe(chr, frc == 0 ? &desc : nullptr,
                                             event->subscribe.cur_notify);
        return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX:
        // 多槽转发：AMS（槽 0）与 ANCS（槽 1+）按各自 ATT 句柄过滤，互不干扰。
        // 任一 handler 返回非 0 即短路（对齐旧单槽语义）。
        ble_log("I", "notify_rx dispatch len=%u", OS_MBUF_PKTLEN(event->notify_rx.om));
        for (int i = 0; i < GAP_HANDLER_SLOTS; ++i) {
            if (s_gap_handlers[i]) {
                int rc = s_gap_handlers[i](event, arg);
                if (rc) return rc;
            }
        }
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        ble_log("W", "repeat_pairing -> delete stale peer and retry");
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0)
            ble_store_util_delete_peer(&desc.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_MTU:
        ble_log("I", "mtu conn=%u value=%d (pref=%u)", s_conn_handle, event->mtu.value, s_pref_mtu);
        return 0;
    default:
        ble_log("I", "gap event type=%u (unhandled)", event->type);
        return 0;
    }
}

// rc 解码：NimBLE 把控制器 HCI 状态码包进 0x200 段（BLE_HS_HCI_ERR），
// 例如 rc=519=0x207 → HCI 0x07 = Memory Capacity Exceeded（控制器缓冲/内存不足），
// 与 ble_hs_adv_set_hdr() 的 BLE_HS_EMSGSIZE(=4，AD 结构超 31 字节) 完全是两回事。
static void adv_log_rc(const char *what, int rc) {
    ble_log("E", "%s rc=%d (0x%03X) -> %s", what, rc, (unsigned)rc, ble_hs_err_name(rc));
    esp_rom_printf("[BLEE] %s rc=%d -> %s\n", what, rc, ble_hs_err_name(rc));
}

static void start_advertising(void) {
    if (!s_host_started) { ble_log("W", "adv: host not started yet"); return; }
    if (ble_gap_adv_active()) { ble_log("I", "adv: already active, skip"); return; }
    ble_mem_probe("adv.enter");
    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.appearance = s_appearance;
    fields.appearance_is_present = 1;
    fields.uuids128 = &s_svc_uuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    // 设备名不能塞进广播包：flags(3) + appearance(3) + 128-bit NUS UUID(18) = 24 字节，
    // 再加 "MotoNav-XXXX" 的 AD 结构(2+12=14) 就是 38 > 31，名字只能放扫描应答。
    // 源工程 MotoNav.ino:117 注释写得很清楚：名字放不进广播包时库会自动放到扫描应答里。
    //
    // 字段设置失败**不能** return：真机上控制器会以 HCI 状态码（如 0x07 Memory Capacity
    // Exceeded，与包长无关）拒绝 LE Set Advertising Data；一旦 return，下面的扫描应答和
    // ble_gap_adv_start() 全被跳过，设备彻底不广播、手机完全搜不到。
    // 因此改为「完整 → 去 128-bit UUID → 只留 flags」三级降级，任何一级失败都不中断流程。
    ble_mem_probe("adv.L1.pre");
    int rc = ble_gap_adv_set_fields(&fields);
    ble_mem_probe("adv.L1.post");
    if (rc == 0) {
        ble_log("I", "adv fields ok: flags+appearance+128bit NUS UUID");
    } else {
        adv_log_rc("adv set fields L1(full) FAIL", rc);
        // L2：丢掉 128-bit 服务 UUID，只留 flags + appearance
        fields.uuids128 = nullptr;
        fields.num_uuids128 = 0;
        fields.uuids128_is_complete = 0;
        rc = ble_gap_adv_set_fields(&fields);
        if (rc == 0) {
            ble_log("W", "adv fields degraded L2: flags+appearance (no NUS 128bit uuid)");
        } else {
            adv_log_rc("adv set fields L2(no-uuid) FAIL", rc);
            // L3：最小集合，只留 flags —— 至少保证能被扫到
            fields.appearance = 0;
            fields.appearance_is_present = 0;
            rc = ble_gap_adv_set_fields(&fields);
            if (rc == 0) ble_log("W", "adv fields degraded L3: flags only");
            else adv_log_rc("adv set fields L3(flags-only) FAIL", rc);
        }
    }

    // 扫描应答：完整设备名 + HID 服务 UUID（MotoNav.ino:150-153）。
    if (s_scan_rsp_enabled) {
        struct ble_hs_adv_fields rsp;
        memset(&rsp, 0, sizeof(rsp));
        rsp.name = (uint8_t *)s_dev_name;
        rsp.name_len = strlen(s_dev_name);
        rsp.name_is_complete = 1;
        if (s_adv_uuid_hid) {
            static ble_uuid16_t s_hid_uuid16 = BLE_UUID16_INIT(0x1812);  // 静态变量避开 rvalue 取址
            rsp.uuids16 = &s_hid_uuid16;
            rsp.num_uuids16 = 1;
            rsp.uuids16_is_complete = 1;
        }
        rc = ble_gap_adv_rsp_set_fields(&rsp);
        if (rc) ble_log("E", "adv rsp rc=%d", rc);
        else ble_log("I", "adv scan-rsp set: name='%s' len=%u hid_uuid=%d",
                     s_dev_name, (unsigned)rsp.name_len, s_adv_uuid_hid);
    } else {
        ble_log("W", "adv scan-rsp DISABLED (setScanResponse(false))");
    }
    struct ble_gap_adv_params params;
    memset(&params, 0, sizeof(params));
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    ble_mem_probe("adv.start.pre");
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    ble_mem_probe("adv.start.post");
    if (rc) {
        // 只记录失败、不在此处 vTaskDelay 重试：本函数被 gap_event（NimBLE host 任务）、
        // on_sync（同为 host 任务）和业务任务共同调用，在 host 任务里 sleep 1 s 会卡住
        // 整个主机事件循环（含下一次断连/重连事件），代价大于收益。
        // 重试由调用方兜底：断连 / 连接失败时 gap_event 会再次调用 start_advertising()。
        adv_log_rc("adv start FAIL", rc);
    } else {
        ble_log("I", "ADVERTISING STARTED name='%s'", s_dev_name);
    }
}

// ===== T-121 断连重广播异步化（修 spinlock 崩溃）=====
// 血案复盘：gap_event(DISCONNECT)/CONNECT_FAIL 直接调 start_advertising() →
// ble_gap_adv_set_fields → ble_hs_hci_cmd_tx → ble_hs_hci_lock。这些调用发生在
// NimBLE host 任务**处理 HCI 事件的回调栈**内，此时 host 已持有 hci mutex，
// 再拿锁触发 xPortEnterCritical → spinlock_acquire 断言 lock->count==0 → 崩溃。
// 正确做法（对齐 esp-idf blecsc 示例）：用 callout 把动作投递到 host 的默认
// eventq，回调在 nimble_port_run 的事件循环里执行（不持 HCI 锁），再发广播命令。
static struct ble_npl_callout s_adv_restart_co;
static bool s_adv_restart_co_ready = false;

static void adv_restart_cb(struct ble_npl_event *ev) {
    (void)ev;
    if (!s_adv_requested) return;              // 业务没要求广播就不重启
    ble_log("I", "adv restart callout fired (host event loop, no HCI lock)");
    start_advertising();
}

// 供回调栈调用：只投递事件、不在此处发任何 HCI 命令。ticks=2 让出当前事件处理。
static void adv_restart_schedule(void) {
    if (!s_adv_restart_co_ready) {
        ble_log("W", "adv restart callout NOT ready (host not init yet)");
        return;
    }
    ble_npl_callout_reset(&s_adv_restart_co, 2);
}

static void on_sync(void) {
    ble_log("I", "on_sync: host synced (IDF ble_hs_start already called ble_gatts_start)");
    if (ble_hs_util_ensure_addr(0) != 0) { ble_log("E", "no BLE addr"); return; }
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    ble_log("I", "own_addr_type=%d", s_own_addr_type);
    int rc = ble_svc_gap_device_name_set(s_dev_name);
    ble_log("I", "on_sync: GAP name='%s' rc=%d", s_dev_name, rc);
    cache_gatt_handles();
    // 对齐 arduino-esp32 原版：BLEDevice::init() **不**启动广播。
    // 广播只由业务 MotoNav.ino:154 的 BLEDevice::startAdvertising() 显式启动，
    // 这样能保证 setSecurityCallbacks / server->setCallbacks / rx->setCallbacks 都注册完毕
    // 之后才允许手机连入，避免连接/认证事件落空（旧版在 on_sync 里抢跑的竞态）。
    ble_log("I", "on_sync: adv_requested=%d (init does NOT advertise)", s_adv_requested);
    if (s_adv_requested) start_advertising();   // 业务先调过、host 后 sync 时补启动
}

static void host_task(void *param) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// ---- 内核启动（BLEDevice::init 调用）----
static void ble_init_internal(const char *name) {
    if (s_host_started) { ble_log("W", "init called twice, ignored"); return; }
    if (name && *name) snprintf(s_dev_name, sizeof(s_dev_name), "%s", name);
    ble_log("I", "init begin: name='%s' pref_mtu=%u", s_dev_name, s_pref_mtu);
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase(); nvs_flash_init();
    }
    nimble_port_init();

    // T-121：callout 绑定到 host 默认 eventq，回调在 nimble_port_run 里跑，无 HCI 锁。
    ble_npl_callout_init(&s_adv_restart_co, nimble_port_get_dflt_eventq(), adv_restart_cb, NULL);
    s_adv_restart_co_ready = true;
    ble_log("I", "adv restart callout bound to host eventq");

    // 安全模型（照 ble_server.c:652-658 + MotoNav.ino:127-131）：
    // ESP_IO_CAP_OUT → DisplayOnly；bond + MITM + LE SC；密钥分发 ENC|ID
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.gatts_register_cb = gatts_register_cb;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_log("I", "sm cfg: io_cap=%u(DisplayOnly) bond=%u mitm=%u sc=%u keydist=ENC|ID",
            ble_hs_cfg.sm_io_cap, ble_hs_cfg.sm_bonding, ble_hs_cfg.sm_mitm, ble_hs_cfg.sm_sc);

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    ble_log("I", "gatt count_cfg rc=%d", rc);
    if (rc == 0) rc = ble_gatts_add_svcs(s_gatt_svcs);
    ble_log("I", "gatt add_svcs rc=%d (NUS+DIS+HID+BAS)", rc);
    ble_store_config_init();

    s_host_started = true;
    nimble_port_freertos_init(host_task);
    ble_log("I", "NimBLE host task started, waiting for on_sync (no adv yet)");
}

// ===== BLEDevice 垫片实现 =====
void BLEDevice::init(const char *name) { ble_init_internal(name); }
void BLEDevice::init(const String &name) { ble_init_internal(name.c_str()); }
void BLEDevice::setMTU(uint16_t mtu) {
    // 源工程 MotoNav.ino:118 在 init() 之后调用；IDF 的等价落点是 NimBLE ATT 首选 MTU。
    // 只存变量不改 host 会让 517 变成空操作，大帧仍走 23 字节分包（可见速度骤降）。
    s_pref_mtu = mtu;
    int rc = ble_att_set_preferred_mtu(mtu);
    ble_log("I", "setMTU(%u) rc=%d", mtu, rc);
}
BLEServer *BLEDevice::createServer() {
    ble_log("I", "createServer (callbacks must be set by business after this)");
    return &g_server;
}
void BLEDevice::setSecurityCallbacks(BLESecurityCallbacks *cb) {
    s_sec_cb = cb;
    ble_log("I", "setSecurityCallbacks cb=%s", cb ? "SecCB" : "NULL");
}
void BLEDevice::setCustomGapHandler(BLECustomGapHandler h) { s_gap_handlers[0] = h; }
bool BLEDevice::registerGapHandler(BLECustomGapHandler h) {
    for (int i = 1; i < GAP_HANDLER_SLOTS; ++i) {
        if (!s_gap_handlers[i]) { s_gap_handlers[i] = h; return true; }
    }
    ble_log("W", "registerGapHandler: no free slot");
    return false;
}
BLEAdvertising *BLEDevice::getAdvertising() { static BLEAdvertising adv; return &adv; }
void BLEDevice::startAdvertising() {
    // 唯一真正的广播启动点（对齐 arduino-esp32：init 不广播，业务末尾显式启动）。
    s_adv_requested = true;
    ble_log("I", "BLEDevice::startAdvertising() [business explicit]");
    start_advertising();
}
void BLEDevice::startAdvertisingAsync() {
    // T-121：业务回调栈（ServerCB::onDisconnect）调用入口——标记 + 投递，绝不同步发 HCI 命令。
    s_adv_requested = true;
    ble_log("I", "BLEDevice::startAdvertisingAsync() [deferred to host eventq]");
    adv_restart_schedule();
}
void BLEDevice::stopAdvertising() {
    if (ble_gap_adv_active()) { ble_gap_adv_stop(); ble_log("I", "advertising stopped"); }
}

void BLEAdvertising::addServiceUUID(const BLEUUID &uuid) {
    // 源工程 MotoNav.ino:150 先加 128-bit NUS、再加 16-bit HID。NUS 已在广播 fields
    // 里固定给出，128-bit 调用不应把随后设置的 HID 标志清掉（原来会误清一次）。
    if (uuid.is16() && uuid.value16() == 0x1812) s_adv_uuid_hid = true;
    ble_log("I", "adv addServiceUUID(is16=%d v=%u) hid_flag=%d",
            uuid.is16() ? 1 : 0, uuid.is16() ? uuid.value16() : 0, s_adv_uuid_hid);
}
void BLEAdvertising::addServiceUUID(uint16_t uuid16) { s_adv_uuid_hid = (uuid16 == 0x1812); }
void BLEAdvertising::setAppearance(uint16_t a) { s_appearance = a; ble_log("I", "adv appearance=0x%04X", a); }
void BLEAdvertising::setScanResponse(bool enabled) {
    s_scan_rsp_enabled = enabled;   // 语义：是否启用扫描应答（不是 HID UUID 标志）
    ble_log("I", "adv setScanResponse=%d", enabled);
}
void BLEAdvertising::setDeviceName(const char *name) {
    snprintf(s_dev_name, sizeof(s_dev_name), "%s", name);
    ble_log("I", "adv setDeviceName='%s'", s_dev_name);
}

// ===== BLEServer / BLEService 垫片实现 =====
BLEService *BLEServer::createService(const BLEUUID &uuid) {
    ble_log("I", "createService -> NUS wrapper");
    // 源工程只 createService(SERVICE_UUID)；其余服务静态注册，返回占位 wrapper
    return &g_nus_svc;
}
uint16_t BLEServer::getConnHandle() const { return s_conn_handle; }

BLECharacteristic *BLEService::createCharacteristic(const BLEUUID &uuid, uint32_t properties) {
    (void)properties;
    // 字符串 UUID 按值比较（源工程 RX_UUID/TX_UUID 常量，DeviceContext.h:98-99）
    if (strcmp(uuid.str(), "6e400002-b5a3-f393-e0a9-e50e24dcca9e") == 0) return &g_rx_chr;
    if (strcmp(uuid.str(), "6e400003-b5a3-f393-e0a9-e50e24dcca9e") == 0) return &g_tx_chr;
    return &g_rx_chr; // 兜底：业务只创建 RX/TX 两个特征
}
BLECharacteristic *BLEService::getCharacteristic(const BLEUUID &uuid) {
    if (uuid.is16() && uuid.value16() == 0x2A50) return &g_pnp_chr;
    return &g_mfr_chr;
}
void BLEService::start() {
    started_ = true;
    // 对齐 arduino-esp32 BLEServer::start()：GATT server 起来后重设设备名 + 缓存句柄。
    // IDF 5.5.6 已由 ble_hs_start() 自动 ble_gatts_start()（ble_hs.c:855），
    // 不重复调用；详见 ble_service_start_finalize() 注释。
    ble_service_start_finalize();
}

// ===== BLECharacteristic::notify（同步 onStatus，满足 Bluetooth.h:59-65 返回值语义）====
void BLECharacteristic::notify() {
    if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE || !handle_) {
        // 句柄为 0 时 notify 静默丢包，App 会一直卡在“请按圆屏提示完成配对”。
        ble_log("E", "notify DROPPED conn=%u handle=%u len=%u",
                s_conn_handle, handle_, (unsigned)value_len_);
        return;
    }
    struct os_mbuf *om = ble_hs_mbuf_from_flat(value_, value_len_);
    if (!om) { ble_log("E", "notify mbuf alloc failed len=%u", (unsigned)value_len_); return; }
    int rc = ble_gatts_notify_custom(s_conn_handle, handle_, om);
    if (rc != 0) {
        os_mbuf_free_chain(om);
        ble_log("W", "notify FAILED rc=%d conn=%u handle=%u len=%u",
                rc, s_conn_handle, handle_, (unsigned)value_len_);
        if (callbacks_) callbacks_->onStatus(this, BLECharacteristicCallbacks::Status::ERROR_NOTIFY, 0);
        return;
    }
    ble_log("I", "notify OK conn=%u handle=%u len=%u first=0x%02X",
            s_conn_handle, handle_, (unsigned)value_len_, value_len_ ? value_[0] : 0);
    if (callbacks_) callbacks_->onStatus(this, BLECharacteristicCallbacks::Status::SUCCESS_NOTIFY, 0);
}

// ===== BLESecurity 垫片实现：真正落到 ble_hs_cfg（对齐 BLESecurity.cpp 的 NimBLE 分支）====
BLESecurity::BLESecurity() {}
void BLESecurity::setCapability(uint32_t capability) {
    ble_hs_cfg.sm_io_cap = (uint8_t)capability;   // BLESecurity.cpp:setCapability
    ble_log("I", "setCapability iocap=%u (0=DisplayOnly)", (unsigned)capability);
}
void BLESecurity::setAuthenticationMode(bool a, bool m, bool s) {
    ble_hs_cfg.sm_bonding = a ? 1 : 0;
    ble_hs_cfg.sm_mitm = m ? 1 : 0;
    ble_hs_cfg.sm_sc = s ? 1 : 0;
    s_security_enabled = (a || m || s);           // 原版 m_securityEnabled = (m_authReq != 0)
    ble_log("I", "setAuthenticationMode bonding=%d mitm=%d sc=%d -> enabled=%d",
            a, m, s, s_security_enabled);
}
void BLESecurity::setPassKey(bool set) {
    s_static_passkey = set;
    s_passkey = set ? 123456U : 0;                // false → 每次随机（业务 MotoNav.ino:130）
    ble_log("I", "setPassKey static=%d -> %s", set, set ? "123456" : "random");
}
void BLESecurity::regenPassKeyOnConnect(bool enable) {
    s_regen_on_connect = enable;
    ble_log("I", "regenPassKeyOnConnect=%d", enable);
}

// ===== BLEHIDDevice 垫片实现（映射到预定义 wrapper）====
BLECharacteristic *BLEHIDDevice::manufacturer() { return &g_mfr_chr; }
BLEService *BLEHIDDevice::deviceInfo() { return &g_dis_svc; }
void BLEHIDDevice::hidInfo(uint8_t vendor, uint8_t flags) {
    uint8_t info[4] = { 0x01, 0x01, vendor, flags }; // bcdHID=0x0101, country=vendor, flags
    g_hid_info_chr.setValue(info, sizeof(info));
}
void BLEHIDDevice::reportMap(const uint8_t *map, size_t len) { g_hid_map_chr.setValue(map, len); }
BLECharacteristic *BLEHIDDevice::inputReport(uint8_t reportId) { (void)reportId; return &g_hid_input_chr; }
BLECharacteristic *BLEHIDDevice::hidControl() { return &g_hid_ctrl_chr; }
BLECharacteristic *BLEHIDDevice::protocolMode() { return &g_hid_proto_chr; }
void BLEHIDDevice::setBatteryLevel(uint8_t level) { g_batt_chr.setValue(&level, 1); }
void BLEHIDDevice::startServices() { /* 静态注册已含 HID/DIS/BAS，无需操作 */ }
