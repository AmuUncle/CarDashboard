#pragma once
// MotoNav-1.75C-IDF — Arduino BLEDevice.h 垫片（P2-A）
// 业务代码 include <BLEDevice.h> 后调用的静态方法，内部转发给 ble_nimble_core.cpp。
// 目标：业务代码零改动；UUID/帧字节由 DeviceContext.h 定义，本垫片不碰。
// 原生类型来源：IDF 5.5.6 components/bt/host/nimble/nimble/nimble/host/include/host/ble_gap.h
#include <stdint.h>
#include <stddef.h>
#include "ArduinoCompat.h"          // String / millis
#include "host/ble_gap.h"           // ble_gap_conn_desc / ble_gap_event

// Arduino 常量（照抄 arduino-esp32 3.3.12 BLESecurity.h 原版定义）
// 取证：官方 3.3.12 tag 里是 `#define ESP_IO_CAP_OUT BLE_HS_IO_DISPLAY_ONLY`，
// 而 NimBLE 的 BLE_HS_IO_DISPLAY_ONLY = 0x00（IDF host/ble_hs.h:219）。
// 旧垫片误写成 0x03，那是 BLE_HS_IO_NO_INPUT_OUTPUT（Just Works，不会产生配对码）。
// 虽然 setCapability() 过去是空载没暴露问题，但语义必须对齐原版，否则 DisplayOnly
// 会退化成 Just Works：无 PASSKEY、sec_state.authenticated=false、bleAuthed 永远为假。
#define ESP_IO_CAP_OUT          0x00    // = BLE_HS_IO_DISPLAY_ONLY（arduino-esp32 3.3.12 原版值）
#define GENERIC_HID             (0x03C0) // GAP Appearance: HID Generic

// 回调类前置声明（定义在 BLEServer.h / BLESecurity.h，业务 include 顺序会带上）
class BLESecurityCallbacks;
class BLEServer;
class BLEServerCallbacks;
class BLECharacteristic;
class BLECharacteristicCallbacks;
class BLEService;
class BLEUUID;
class BLE2902;
class BLEAdvertising;
class BLEHIDDevice;

// 自定义 GAP handler 类型：AppleMediaClient.h:22 / AppleAncsClient 共用同一条链路
// 多槽分发：setCustomGapHandler 保留为第 0 槽别名，registerGapHandler 追加新消费者。
typedef int (*BLECustomGapHandler)(ble_gap_event *event, void *arg);

class BLEDevice {
public:
    // MotoNav.ino:117 BLEDevice::init(bleName)  String / const char* 两种重载都提供
    static void init(const String &deviceName);
    static void init(const char *deviceName);
    // MotoNav.ino:118 setMTU(517)——IDF 用 sdkconfig ATT_PREFERRED_MTU=517，运行时设的是期望值
    static void setMTU(uint16_t mtu);
    static BLEServer *createServer();
    static void setSecurityCallbacks(BLESecurityCallbacks *callbacks);
    // AppleMediaClient.h:22 ——兼容别名：注册到第 0 槽，行为与旧单槽一致
    static void setCustomGapHandler(BLECustomGapHandler handler);
    // 追加 GAP handler（ANCS 等第二个 GATT Client）：槽满返回 false
    static bool registerGapHandler(BLECustomGapHandler handler);
    static BLEAdvertising *getAdvertising();
    static void startAdvertising();
    // T-121：从 BLE 回调栈（如 onDisconnect）安全请求重启广播——只投递到 host eventq，
    // 不在持 HCI 锁的上下文发命令。与 startAdvertising() 的区别是异步、可重入。
    static void startAdvertisingAsync();
    static void stopAdvertising();
};

// BLEAdvertising：MotoNav.ino:149-153 的封装，内部写广播字段
class BLEAdvertising {
public:
    void addServiceUUID(const BLEUUID &uuid);
    void addServiceUUID(uint16_t uuid16);
    void setAppearance(uint16_t appearance);
    void setScanResponse(bool enabled);
    void setDeviceName(const char *name);
};
