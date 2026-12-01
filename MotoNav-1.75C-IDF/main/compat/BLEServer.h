#pragma once
// Arduino BLEServer.h 垫片（P2-A）——业务零改动的核心接口面
// 签名逐条对齐源工程 src/connectivity/Bluetooth.h 的真实调用：
//   BLEServerCallbacks::onConnect(BLEServer*) / onConnect(BLEServer*, ble_gap_conn_desc*) / onDisconnect(BLEServer*)
//   BLECharacteristicCallbacks::onWrite/onSubscribe(BLECharacteristic*, ble_gap_conn_desc*, uint16_t)/onStatus(..., Status, uint32_t)
// 原生类型 ble_gap_conn_desc / ble_gap_event 来自 IDF NimBLE host（P0 已验证可 include）。
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "ArduinoCompat.h"
#include "BLEUtils.h"
#include "host/ble_gap.h"

class BLEServer;
class BLEService;
class BLECharacteristic;
class BLE2902;

// ---- BLECharacteristic 回调（Bluetooth.h:29-52、152-179 的基类）----
class BLECharacteristicCallbacks {
public:
    enum Status {
        SUCCESS_NOTIFY = 0,   // 业务只判断 status == SUCCESS_NOTIFY（Bluetooth.h:38）
        ERROR_NOTIFY = 1
    };
    virtual ~BLECharacteristicCallbacks() {}
    virtual void onWrite(BLECharacteristic *pCharacteristic) {}
    virtual void onRead(BLECharacteristic *pCharacteristic) {}
    // NimBLE 专属重载：HidInputCB::onSubscribe 用（Bluetooth.h:32-35）
    virtual void onSubscribe(BLECharacteristic *pCharacteristic, ble_gap_conn_desc *desc, uint16_t value) { (void)pCharacteristic; (void)desc; (void)value; }
    // HidInputCB::onStatus 用（Bluetooth.h:37-39）
    virtual void onStatus(BLECharacteristic *pCharacteristic, Status status, uint32_t code) { (void)pCharacteristic; (void)status; (void)code; }
};

// ---- BLEServer 回调（Bluetooth.h:122-140 的基类）----
class BLEServerCallbacks {
public:
    virtual ~BLEServerCallbacks() {}
    virtual void onConnect(BLEServer *pServer) {}
    virtual void onConnect(BLEServer *pServer, ble_gap_conn_desc *desc) { (void)pServer; (void)desc; }
    virtual void onDisconnect(BLEServer *pServer) {}
};

// ---- BLECharacteristic（MotoNav.ino:137-145 + Bluetooth.h + Notifications.h）----
class BLECharacteristic {
public:
    // MotoNav.ino:138-144 用到的权限位；语义值对齐 arduino-esp32 NimBLE 版本
    static const uint32_t PROPERTY_READ         = 0x01;
    static const uint32_t PROPERTY_WRITE        = 0x02;
    static const uint32_t PROPERTY_WRITE_NR     = 0x04;
    static const uint32_t PROPERTY_NOTIFY       = 0x08;
    static const uint32_t PROPERTY_INDICATE     = 0x10;
    static const uint32_t PROPERTY_WRITE_ENC    = 0x20;   // NimBLE 专属（CONFIG_NIMBLE_ENABLED）
    static const uint32_t PROPERTY_WRITE_AUTHEN = 0x40;

    BLECharacteristic() : callbacks_(nullptr), value_len_(0), handle_(0) {}
    void setCallbacks(BLECharacteristicCallbacks *cb) { callbacks_ = cb; }
    BLECharacteristicCallbacks *getCallbacks() const { return callbacks_; }

    // Notifications.h / Bluetooth.h 的多种 setValue 重载
    void setValue(const uint8_t *data, size_t len) {
        if (!data) { value_len_ = 0; return; }
        if (len > sizeof(value_)) len = sizeof(value_);
        memcpy(value_, data, len); value_len_ = len;
    }
    void setValue(const char *s) { setValue((const uint8_t *)s, s ? strlen(s) : 0); }
    void setValue(const String &s) { setValue((const uint8_t *)s.c_str(), s.length()); }
    void setValue(uint8_t v) { setValue(&v, 1); }

    uint8_t *getData() { return value_; }
    const uint8_t *getData() const { return value_; }
    size_t getLength() const { return value_len_; }

    void addDescriptor(BLE2902 *pDescriptor) { (void)pDescriptor; }  // CCCD 在内核里按特征属性自动挂

    // 由 ble_nimble_core.cpp 实现：host 任务安全 notify + 同步 onStatus(SUCCESS_NOTIFY)
    void notify();

    // 内核使用（业务不碰）
    uint16_t handle() const { return handle_; }
    void setHandle(uint16_t h) { handle_ = h; }
    uint16_t cccdHandle() const { return cccd_handle_; }
    void setCccdHandle(uint16_t h) { cccd_handle_ = h; }
private:
    BLECharacteristicCallbacks *callbacks_;
    uint8_t value_[520];        // MTU 517 → ATT 上限 514；留余量（照抄 ble_server.c 的 rxbuf[520]）
    size_t value_len_;
    uint16_t handle_;
    uint16_t cccd_handle_ = 0;  // 订阅事件给的是 CCCD 句柄，不是特征值句柄
};

// BLE2902 定义在 BLE2902.h（单独头，源工程 MotoNav.ino:145 include）
class BLE2902;

// ---- BLEService（MotoNav.ino:136-146 的 createCharacteristic / start）----
class BLEService {
public:
    BLEService() : started_(false) {}
    BLECharacteristic *createCharacteristic(const BLEUUID &uuid, uint32_t properties);
    BLECharacteristic *createCharacteristic(const char *uuid, uint32_t properties) { return createCharacteristic(BLEUUID(uuid), properties); }
    // initMediaHid: deviceInfo()->getCharacteristic(BLEUUID((uint16_t)0x2A50))
    BLECharacteristic *getCharacteristic(const BLEUUID &uuid);
    void start();
    bool started() const { return started_; }
private:
    BLEUUID uuid_;
    bool started_;
    friend class BLEServer;
    friend class BLEHIDDevice;
};

// ---- BLEServer（MotoNav.ino:134-147）----
class BLEServer {
public:
    BLEServer() : callbacks_(nullptr) {}
    void setCallbacks(BLEServerCallbacks *cb) { callbacks_ = cb; }
    BLEServerCallbacks *getCallbacks() const { return callbacks_; }
    BLEService *createService(const BLEUUID &uuid);
    BLEService *createService(const char *uuid) { return createService(BLEUUID(uuid)); }
    uint16_t getConnHandle() const;
private:
    BLEServerCallbacks *callbacks_;
};
