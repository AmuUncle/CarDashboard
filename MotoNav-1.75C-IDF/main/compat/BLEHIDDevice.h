#pragma once
// Arduino BLEHIDDevice.h 垫片（P2-A）——签名对齐 src/connectivity/Bluetooth.h:105-120
//   manufacturer()/deviceInfo()/hidInfo()/reportMap()/inputReport()/hidControl()/protocolMode()/
//   setBatteryLevel()/startServices()
// 内核用静态 GATT 表实现 DIS(0x180A) + HID(0x1812) + BAS(0x180F)，本类只是把业务调用
// 映射到预定义特征 wrapper（源工程 report map 22 字节原样在 HidMediaKeys.h，不重写）。
#include "BLEServer.h"
#include "BLEUtils.h"

class BLEHIDDevice {
public:
    BLEHIDDevice(BLEServer *server) : server_(server) {}
    BLECharacteristic *manufacturer();
    BLEService *deviceInfo();
    void hidInfo(uint8_t vendor, uint8_t flags);
    void reportMap(const uint8_t *map, size_t len);
    BLECharacteristic *inputReport(uint8_t reportId);
    BLECharacteristic *hidControl();
    BLECharacteristic *protocolMode();
    void setBatteryLevel(uint8_t level);
    void startServices();
private:
    BLEServer *server_;
};
