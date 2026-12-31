// FigPocket — a pocket game console: a figOS-based product firmware for the Waveshare ESP32-S3-Touch-AMOLED-1.75C.
// The launcher (the app panel) is the root screen: the device boots straight into it. Seven apps: Pomodoro, 24点,
// 2048, Tilt Maze, Cup, MagicFish and Robot. No voice, no Bluetooth, no turn-by-turn, no watch face, no settings app.
#include "figos.h"
#include "tiltmaze.h"
#include "tiles.h"
#include "pomodoro.h"
#include "robot.h"
#include "game24.h"
#include "cup.h"
#include "magicfish.h"

void app_main(void)
{
    fig_app_register(&POMODORO_APP);
    fig_app_register(&TILES_APP);        // 2048
    fig_app_register(&TILTMAZE_APP);     // 迷宫
    fig_app_register(&CUP_APP);          // 水杯
    fig_app_register(&GAME24_APP);       // 24点
    fig_app_register(&MAGICFISH_APP);    // 小鱼
    fig_app_register(&ROBOT_APP);        // 机器人
    fig_run();
}
