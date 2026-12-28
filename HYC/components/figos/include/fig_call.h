// PLAN-029: full-screen incoming-call overlay (Apple Watch style), driven by ANCS IncomingCall events.
#pragma once
#include <stdbool.h>
#include <stdint.h>

/// Show the incoming-call screen; name and subtitle are copied. uid is the ANCS notification UID.
void fig_call_incoming(uint32_t uid, const char *name, const char *subtitle, bool can_answer, bool can_decline);
/// The call ended on the iPhone (ANCS REMOVED) or BLE disconnected.
void fig_call_end(void);
/// Local mute/dismiss (swipe right or Back): hides the screen without sending an ANCS action.
void fig_call_dismiss(void);
/// Whether the incoming-call screen is up.
bool fig_call_up(void);
/// A finger on the glass is forgotten (the screen locked): no tap fires.
void fig_call_touch_cancel(void);
/// Installed by the ANCS client; called with (uid, 0 = answer/positive, 1 = decline/negative).
void fig_call_set_action_cb(void (*cb)(uint32_t uid, int action));

// for the OS's frame loop
void fig_call_step(float dt);
void fig_call_draw(void);
bool fig_call_touch(bool on, float x, float y);
