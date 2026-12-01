#pragma once
// Arduino BLE2902.h 垫片（P2-A）——CCCD descriptor 占位
// 源工程 MotoNav.ino:145 txChar->addDescriptor(new BLE2902())；
// 在 NimBLE 里 NOTIFY 特征自动挂 CCCD（ble_server.c:370-383 注释），本类只提供构造签名。
#include <stdint.h>
class BLE2902 {
public:
    BLE2902() {}
};
