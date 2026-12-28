#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Start the NimBLE host/controller. Call once. It wants a contiguous internal-DMA block, so init it while
/// such a block is free. HYC boots it after voiceInit (PLAN-020 2c), not before the audio user: the voice
/// model-load peak is a transient that has settled by here, and the block is still free — verified the
/// controller comes up on device.
void fig_bt_init(void);

/// The advertised name ("HYC-XXXX", from the last two bytes of the BT MAC).
const char *fig_bt_name(void);

/// Consume up to 30 queued RX messages on the main loop (MotoNav's pumpRx discipline).
void fig_bt_pump(void);

/// Pairing UI / 60 s auth timeout. Call from the main loop, never from a BLE callback.
void fig_bt_tick(void);

/// Forget every bonded phone except the one currently connected (#UNPAIR).
void fig_bt_unpair_other(void);

/// Send a notification on TX; silently drops when not connected, authenticated and subscribed.
int fig_bt_notify(const uint8_t *data, uint16_t len);

bool fig_bt_is_connected(void);
bool fig_bt_is_authenticated(void);
uint32_t fig_bt_last_rx(void);
/// App is live: link authenticated, TX subscribed, and the phone wrote within the heartbeat window
/// (iOS sends P every 2 s in foreground, 25 s in background; 40 s covers the slow tick).
bool fig_bt_app_online(void);

/// Print the BLE link state as one `@OK ble ...` line (the `ble` console command and the `$DIAG` aggregate share it).
void fig_bt_diag(void);

#ifdef __cplusplus
}
#endif
