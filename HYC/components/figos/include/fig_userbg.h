// PLAN-015: the user-uploaded cruise background. The phone sends a bulk 'M' frame (type=5) in 15-byte-head chunks;
// this module reassembles them, converts the RGB565 payload the app uploads into RGB888 (the frame-buffer layout, so
// an identity draw is a row-wise memcpy like the built-in backgrounds) and streams it row by row into the figstore
// partition with a 32-byte header. The board then draws the stored image in place through a runtime flash map (XIP,
// PLAN-020 §10.9): no big PSRAM buffer stays resident (a PSRAM copy only stands in when the map fails), and commit
// frees the staging before anything else, so uploads never need two big buffers at once. All work happens on the
// frame loop (never in a BLE callback).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FIG_USERBG_W 466
#define FIG_USERBG_H 466
// The app uploads RGB565; the board stores and draws RGB888 (converted once at commit time).
#define FIG_USERBG_WIRE_BPP  2                                              // MotoNav app payload: RGB565
#define FIG_USERBG_STORE_BPP 3                                             // stored / drawn: RGB888 (matches gfx_rgb fb)
#define FIG_USERBG_WIRE_BYTES  (FIG_USERBG_W * FIG_USERBG_H * FIG_USERBG_WIRE_BPP)    // 434312: BLE total, staging buffer (transient: freed at commit)
#define FIG_USERBG_STORE_BYTES (FIG_USERBG_W * FIG_USERBG_H * FIG_USERBG_STORE_BPP)   // 651468: flash image, drawn in place via the XIP map
#define FIG_USERBG_HEADER 32

/// Feed one raw bulk frame (data[0]=='M', data[1]==5, RGB565 payload). Returns true when this frame was a type-5 frame
/// (handled); other types are left to the caller. On completion the payload is expanded to RGB888 and committed to
/// figstore. The ACK (`BG,2,3` / `BGERR,…` and `K,5,<id>`) is sent via fig_bt_notify.
bool fig__userbg_feed(const uint8_t *data, uint16_t len);
/// The RGB888 pixels for drawing (the XIP map on the board, a PSRAM copy where mapping failed), or NULL when no
/// valid image has been committed.
const uint8_t *fig_userbg_pixels(void);
/// Check the committed RGB888 image in figstore at boot (magic, size, bpp and CRC32) and set up the draw source
/// (the XIP map, or a PSRAM copy where mapping is unavailable). Call from the frame loop.
void fig__userbg_init(void);
