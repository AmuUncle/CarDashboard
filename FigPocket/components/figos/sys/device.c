// The device's own settings: volume (0…10) and brightness (1…8), kept in settings ("vol", "bright") and applied at
// boot (fig_device.h). The Settings app is not part of FigPocket: apps and the console set them through this API.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "fig_device.h"
#include "fig_os.h"

static int volume = 0, volumeBefore = 7, brightness = 8;   // boot silent (default 0); volumeBefore stays 7 so unmute restores an audible level

void fig_device_apply(void)
{
    char b[8];
    if (settings_get("vol", b, sizeof b)) volume = atoi(b);
    if (settings_get("bright", b, sizeof b)) brightness = atoi(b);
    if (volume < 0 || volume > 10) volume = 7;
    if (brightness < 1 || brightness > 8) brightness = 8;
    audio_volume(volume * 10);
    board_brightness(brightness * 100 / 8);
}
int fig_volume(void) { return volume; }
void fig_volume_set(int v)
{
    char b[8];
    volume = v < 0 ? 0 : v > 10 ? 10 : v;
    audio_volume(volume * 10);
    snprintf(b, sizeof b, "%d", volume);
    settings_set("vol", b);
}
void fig_mute_toggle(void)
{
    if (volume) { volumeBefore = volume; fig_volume_set(0); }
    else fig_volume_set(volumeBefore ? volumeBefore : 7);
}
void fig_volume_preview(int v) { volume = v < 0 ? 0 : v > 10 ? 10 : v; audio_volume(volume * 10); }
int fig_brightness(void) { return brightness; }
void fig_brightness_preview(int v) { brightness = v < 1 ? 1 : v > 8 ? 8 : v; board_brightness(brightness * 100 / 8); }
void fig_brightness_set(int v)
{
    char b[8];
    brightness = v < 1 ? 1 : v > 8 ? 8 : v;
    board_brightness(brightness * 100 / 8);
    snprintf(b, sizeof b, "%d", brightness);
    settings_set("bright", b);
}
