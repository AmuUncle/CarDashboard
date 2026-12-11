#ifndef MOTONAV_IDLE_POWER_OFF_H
#define MOTONAV_IDLE_POWER_OFF_H

#include <stdint.h>
#include <stdbool.h>

/* PLAN-068: the auto-off limit is App-controlled (0 = never).
   Same timer is compiled into the firmware and the native C regression test. */

typedef struct {
  uint32_t since;
  bool armed;
} IdlePowerOffTimer;

typedef struct {
  uint32_t checkedAt;
  bool sampled;
  bool batteryOnly;
  bool valid;
} IdlePowerSupply;

static inline void idlePowerSupplyUpdate(IdlePowerSupply *supply, uint32_t now,
                                         int axpStatus1) {
  supply->checkedAt = now;
  supply->sampled = true;
  supply->valid = axpStatus1 >= 0 && axpStatus1 <= 255;
  /* STATUS1 bit 5: VBUS-good. Full batteries still have this bit set on USB. */
  supply->batteryOnly = axpStatus1 >= 0 && axpStatus1 <= 255 &&
                        (axpStatus1 & 0x20) == 0;
}

static inline bool idlePowerSupplyAllowsOff(const IdlePowerSupply *supply,
                                           uint32_t now) {
  return supply->sampled && supply->batteryOnly &&
         (uint32_t)(now - supply->checkedAt) <= 1500;
}

static inline void idlePowerOffReset(IdlePowerOffTimer *timer, uint32_t now) {
  timer->since = now;
  timer->armed = true;
}

static inline bool idlePowerOffNavigationActive(bool connected, bool inNav,
                                                bool cruise, bool arrived) {
  return connected && (cruise || (inNav && !arrived));
}

static inline bool idlePowerOffDue(IdlePowerOffTimer *timer, uint32_t now,
                                   bool navigating, bool interacting,
                                   uint32_t limitMs) {
  if (!timer->armed || navigating || interacting) {
    idlePowerOffReset(timer, now);
    return false;
  }
  /* PLAN-068: 0 means never; do not reset `since` here, or screen sleep and
     the screensaver would lose their "last human activity" reference. */
  if (!limitMs) return false;
  /* Unsigned subtraction also handles the approximately 49-day millis wrap. */
  return (uint32_t)(now - timer->since) >= limitMs;
}

static inline bool idlePowerOffDueOnBattery(IdlePowerOffTimer *timer, uint32_t now,
                                           bool navigating, bool interacting,
                                           uint32_t limitMs,
                                           const IdlePowerSupply *supply) {
  return idlePowerOffDue(timer, now, navigating,
                        interacting || !idlePowerSupplyAllowsOff(supply, now),
                        limitMs);
}

#endif
