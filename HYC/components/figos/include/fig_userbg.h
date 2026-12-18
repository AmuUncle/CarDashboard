// PLAN-015: the user-uploaded cruise background. The phone sends a bulk 'M' frame (type=5) in 15-byte-head chunks;
// this module reassembles them, writes the 466x466 RGB565 image into the assets_0 partition with a 32-byte header,
// and keeps a PSRAM copy for drawing. All work happens on the frame loop (never in a BLE callback).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FIG_USERBG_W 466
#define FIG_USERBG_H 466
#define FIG_USERBG_IMG_BYTES (FIG_USERBG_W * FIG_USERBG_H * 2)   // 434312
#define FIG_USERBG_HEADER 32

/// Feed one raw bulk frame (data[0]=='M', data[1]==5). Returns true when this frame was a type-5 frame (handled);
/// other types are left to the caller. The ACK (`BG,2,3` / `BGERR,…` and `K,5,<id>`) is sent via fig_bt_notify.
bool fig__userbg_feed(const uint8_t *data, uint16_t len);
/// The PSRAM pixel buffer for drawing, or NULL when no valid image has been committed.
const uint8_t *fig_userbg_pixels(void);
/// Load the committed image from assets_0 at boot (checks magic, size and CRC32). Call from the frame loop.
void fig__userbg_init(void);
