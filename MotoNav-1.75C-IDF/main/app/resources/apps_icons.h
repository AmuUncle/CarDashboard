// 自动生成，勿手改 —— 由 tools/apps_pack.py 生成。
#pragma once
#include <stdint.h>

// APPI v1 header（小端）
#define APPI_VERSION        1
#define APPI_ICON_COUNT     9
#define APPI_ICON_SIZE      64
#define APPI_HEADER_BYTES   16
#define APPI_INDEX_BYTES    8
#define APPI_ALPHA_CUT      8

// 完整 bin：header + index table + 各图标 RLE
extern const uint8_t appsIconsBin[];

// 解码辅助（用户在页面里直接内联即可，声明在此便于统一）：
//   const uint8_t *hdr = appsIconsBin;
//   count    = rd16(hdr + 6)   // = APPI_ICON_COUNT
//   size     = rd16(hdr + 8)   // = APPI_ICON_SIZE
//   iconOff  = rd32(hdr + 16 + i*8)
//   iconLen  = rd32(hdr + 16 + i*8 + 4)
//   run loop: hb=*p++; len=(hb&0x7f)+1;
//     if(hb&0x80) { c=p[0]|p[1]<<8; a=p[2]; p+=3;
//                   dogBlend(dst, c, a) 逐像素 }
//     else        { dst += len }   // 透明，跳过
//   run 不跨行：x 累计到 size 后换行。
