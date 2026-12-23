// PLAN-015: the user-uploaded cruise background. The phone sends a bulk 'M' frame (type=5) in 15-byte-head chunks;
// this module reassembles them, converts the RGB565 payload the app uploads into RGB888 (the frame-buffer layout, so
// an identity draw is a row-wise memcpy like the built-in backgrounds), writes the 466x466 RGB888 image into the
// figstore partition with a 32-byte header, and keeps a PSRAM copy for drawing. All work happens on the frame loop
// (never in a BLE callback).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FIG_USERBG_W 466
#define FIG_USERBG_H 466
// The app uploads RGB565; the board stores and draws RGB888 (converted once at commit time).
#define FIG_USERBG_WIRE_BPP  2                                              // MotoNav app payload: RGB565
#define FIG_USERBG_STORE_BPP 3                                             // stored / drawn: RGB888 (matches gfx_rgb fb)
#define FIG_USERBG_WIRE_BYTES  (FIG_USERBG_W * FIG_USERBG_H * FIG_USERBG_WIRE_BPP)    // 434312: BLE total, staging buffer
#define FIG_USERBG_STORE_BYTES (FIG_USERBG_W * FIG_USERBG_H * FIG_USERBG_STORE_BPP)   // 651468: flash image + PSRAM copy
#define FIG_USERBG_HEADER 32

/// Feed one raw bulk frame (data[0]=='M', data[1]==5, RGB565 payload). Returns true when this frame was a type-5 frame
/// (handled); other types are left to the caller. On completion the payload is expanded to RGB888 and committed to
/// figstore. The ACK (`BG,2,3` / `BGERR,…` and `K,5,<id>`) is sent via fig_bt_notify.
bool fig__userbg_feed(const uint8_t *data, uint16_t len);
/// The PSRAM RGB888 pixel buffer for drawing, or NULL when no valid image has been committed.
const uint8_t *fig_userbg_pixels(void);
/// Load the committed RGB888 image from figstore at boot (checks magic, size, bpp and CRC32). Call from the frame loop.
void fig__userbg_init(void);
