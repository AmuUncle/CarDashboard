// PLAN-015: the user-uploaded cruise background. The phone sends a bulk 'M' frame (type=5) in 15-byte-head chunks;
// this module reassembles them, converts the RGB565 payload the app uploads into RGB888 (the frame-buffer layout, so
// an identity draw is a row-wise memcpy like the built-in backgrounds) and streams it row by row into the figstore
// partition with a 32-byte header. The board then draws the stored image in place through a runtime flash map (XIP,
// PLAN-020 §10.9): no big PSRAM buffer stays resident (a PSRAM copy only stands in when the map fails), and commit
// frees the staging before anything else, so uploads never need two big buffers at once. All work happens on the
// frame loop (never in a BLE callback).
// PLAN-023A: the same receiver takes a boot splash as bulk type=7 (6 is the album cover). It shares the staging and
// the state machine and commits to a second slot in figstore (FIG_USERSPLASH_OFF, header magic HYCS). The splash
// is not drawn live and never mapped: os.c's show_boot_splash reads the slot once at the next boot
// (fig__usersplash_load).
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
// PLAN-023A: the boot splash slot. figstore is 2 MiB: the background takes 0…683,500 and the splash starts at
// 1 MiB (4 KB-aligned for the erase) and ends 1,710,316 — 380 KB of margin before the partition's end.
#define FIG_USERSPLASH_OFF  (1024 * 1024)

/// Feed one raw bulk frame (data[0]=='M', data[1]==5 cruise background or 6 boot splash, RGB565 payload). Returns
/// true when this frame was a type-5/6 frame (handled); other types are left to the caller. On completion the payload
/// is expanded to RGB888 and committed to the slot's figstore offset. The ACK (`BG,2,3` / `SP,2,3` / `BGERR,…` and
/// `K,<type>,<id>`) is sent via fig_bt_notify.
bool fig__userbg_feed(const uint8_t *data, uint16_t len);
/// The RGB888 pixels for drawing (the XIP map on the board, a PSRAM copy where mapping failed), or NULL when no
/// valid image has been committed.
const uint8_t *fig_userbg_pixels(void);
/// Check the committed RGB888 image in figstore at boot (magic, size, bpp and CRC32) and set up the draw source
/// (the XIP map, or a PSRAM copy where mapping is unavailable). Call from the frame loop.
void fig__userbg_init(void);
/// PLAN-023A: read and validate the committed splash (the FIG_USERSPLASH_OFF slot) straight into dst
/// (FIG_USERBG_STORE_BYTES of RGB888, the frame-buffer layout): header first, then the pixels, then the CRC over
/// what was read. False: no valid splash (dst is not to be trusted; the caller draws its own image). Called once
/// per boot from show_boot_splash before the frame loop; no map, no resident buffer.
