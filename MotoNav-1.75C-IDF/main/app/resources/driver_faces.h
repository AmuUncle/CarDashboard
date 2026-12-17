// 自动生成，勿手改 —— 由 tools/driver_pack.py 生成。
#pragma once
#include <stdint.h>

// DRVF v1 header（小端）
#define DRVF_VERSION        1
#define DRVF_FACE_COUNT     3
#define DRVF_FACE_SIZE      300
#define DRVF_HEADER_BYTES   16
#define DRVF_INDEX_BYTES    8

// 三态索引：0=calm(平静) 1=frown(皱眉) 2=shout(咬牙)
#define DRVF_CALM  0
#define DRVF_FROWN 1
#define DRVF_SHOUT 2

// 完整 bin：header + index table + 各 face RLE
extern const uint8_t driverFacesBin[];
