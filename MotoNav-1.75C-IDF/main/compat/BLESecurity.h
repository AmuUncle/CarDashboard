#pragma once
// Arduino BLESecurity.h 垫片（P2-A）——SecurityCallbacks 签名对齐 Bluetooth.h:12-27
// 注意 onAuthenticationComplete(ble_gap_conn_desc*) 是 NimBLE 专属重载，必须原生提供。
#include "host/ble_gap.h"
#include "BLEDevice.h"

class BLESecurityCallbacks {
public:
    virtual ~BLESecurityCallbacks() {}
    virtual uint32_t onPassKeyRequest() { return 0; }
    virtual void onPassKeyNotify(uint32_t passKey) { (void)passKey; }
    virtual bool onSecurityRequest() { return true; }
    virtual bool onConfirmPIN(uint32_t pin) { (void)pin; return false; }
    virtual bool onAuthorizationRequest(uint16_t connHandle, uint16_t attrHandle, bool isRead) {
        (void)connHandle; (void)attrHandle; (void)isRead; return true;
    }
    virtual void onAuthenticationComplete(ble_gap_conn_desc *desc) { (void)desc; }
    // arduino-esp32 3.3.12 BLESecurity.h / BLESecurity.cpp:472-481 还有这个两参数重载：
    // ENC_CHANGE 事件调它，默认实现只在 status==0 时转发给上面的一参数版本，
    // 业务 SecCB 只需 override 一参数版本即可保持「仅成功才置 bleAuthed」的语义。
    // 上面的调用是虚调用，会正确分派到 SecCB::onAuthenticationComplete(desc)。
    virtual void onAuthenticationComplete(ble_gap_conn_desc *desc, int status) {
        if (status != 0) return;
        onAuthenticationComplete(desc);
    }
};

// MotoNav.ino:127-131 的 BLESecurity 配置载体；真正安全参数在内核 nimble_port_init 时落地
class BLESecurity {
public:
    BLESecurity();
    void setCapability(uint32_t capability);
    void setAuthenticationMode(bool authReq, bool mitmReq, bool secureConn);
    void setPassKey(bool set);
    void regenPassKeyOnConnect(bool enable);
};
