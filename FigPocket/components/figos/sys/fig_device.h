// The device's own settings the system UI changes: volume (0…10) and brightness (1…8), kept in settings ("vol",
// "bright") and applied at boot.
#pragma once
#include <stdbool.h>

void fig_device_apply(void);
int fig_volume(void);
void fig_volume_set(int v);
/// The same without storing it (a slider being dragged: it stores on release).
void fig_volume_preview(int v);
void fig_mute_toggle(void);
int fig_brightness(void);
void fig_brightness_set(int v);
void fig_brightness_preview(int v);
/// The screen-off timer (Settings › Display › Screen off after): seconds with no touch or press before the screen
/// locks (10, 15, 30, 60, 300; 15 by default, as Wear; 0: never, the harness's scenarios unless they set "scr.off").
int fig_screen_off_after(void);
void fig_screen_off_after_set(int s);
/// The robot screensaver timer (Settings › Display › Screensaver after): seconds of idle on the watch face before
/// the robot app opens (60, 300, 600, 1800, 3600; 300 by default; 0: never).
int fig_robot_saver_after(void);
void fig_robot_saver_after_set(int s);
/// Quick settings' one-tap keep-on (RAM only, off at every boot): suppresses auto off and dimming on USB or battery.
bool fig__always_awake(void);
void fig__always_awake_set(bool on);

// the power menu (power.c) and the lock (os.c), for the OS's own code
bool fig_power_menu_up(void);
void fig_power_menu_close(void);
void fig_power_step(void);
