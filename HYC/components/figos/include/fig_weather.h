// PLAN-014: the weather snapshot pushed by the MotoNav app over BLE. RAM only: a restart clears it and the next
// authenticated push fills it again. The Weather app and its tile read this; the BLE command parser writes it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FIG_WEATHER_HOURLY_MAX 6
#define FIG_WEATHER_RAIN_MAX 24

typedef struct {
    uint8_t hour;                     // hour of day, 0…23
    uint8_t icon;                     // MotoNav wxIcon, 0…11
    int16_t temp;                     // °C
    uint8_t pop;                      // precipitation probability, 0…100
} fig_weather_hour_t;

typedef struct {
    uint8_t icon;                     // MotoNav wxIcon, 0…11
    int16_t temp;                     // °C
    char time[6];                     // "HH:mm" plus NUL
    bool hourly;                      // true for the current iOS 'H' frames
    uint8_t count;                    // number of valid hours, 0…6
    fig_weather_hour_t hours[FIG_WEATHER_HOURLY_MAX];
} fig_weather_now_t;

typedef struct {
    int16_t aqi;                      // -1: unavailable
    int16_t alerts;                   // -1: not confirmed, 0: none
    uint8_t level;                    // 0…4, highest alert severity
    uint8_t rain_n;                   // 0…24
    int16_t rain[FIG_WEATHER_RAIN_MAX]; // -1: unavailable, else 0…9999
    uint32_t tag;                     // alert-title hash from the phone
} fig_weather_extra_t;

/// Whether a valid #W frame has arrived since boot.
bool fig_weather_ready(void);
const fig_weather_now_t *fig_weather_now(void);
/// Whether a valid #WX frame has arrived since boot (or since #WXRESET).
bool fig_weather_extra_ready(void);
const fig_weather_extra_t *fig_weather_extra(void);
/// Bumps whenever any weather state changes.
uint32_t fig_weather_version(void);
/// Map a MotoNav wxIcon (0…11) to a FIG_ICON_*; FIG_ICON_NONE when invalid.
int fig_weather_icon(int wx_icon);

// OS-internal writers. The BLE parser is the only production caller.
void fig__weather_init(void);
void fig__weather_set_now(const fig_weather_now_t *now);
void fig__weather_set_extra(const fig_weather_extra_t *extra);
void fig__weather_reset_extra(void);
