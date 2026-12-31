// figOS on the Waveshare ESP32-S3-Touch-AMOLED-1.75C and the Elecrow CrowPanel 1.28 with its reference apps (apps/: Timer, Lamp
// and Orbit (the CrowPanel's), Pomodoro, 2048, Level, Weather, Tilt Maze, and Sample UI, every component
// in use: 9 of the 32 an OS holds, built-in and installed).
// A product built on figOS has a main of its own that registers its apps as well.
#include "figos.h"
#include "hyc_diag.h"
#include "tiltmaze.h"
#include "weather.h"
#include "cruise.h"
#include "navigate.h"
#include "level.h"
#include "tiles.h"
#include "pomodoro.h"
#include "timer.h"
#include "playground.h"
#include "lamp.h"
#include "orbit.h"
#include "robot.h"
#include "game24.h"
#include "cup.h"
#include "magicfish.h"
#include "parkingcoach.h"

void app_main(void)
{
    fig_app_register(&TIMER_APP);
    fig_app_register(&LAMP_APP);          // (only on a board with LEDs: its .needs)
    fig_app_register(&ORBIT_APP);
    fig_app_register(&POMODORO_APP);
    fig_app_register(&TILES_APP);
    fig_app_register(&LEVEL_APP);
    fig_app_register(&WEATHER_APP);
    fig_app_register(&CRUISE_APP);
    fig_app_register(&NAVIGATE_APP);     // the turn-by-turn HUD the phone opens on a live maneuver (PLAN-025)
    fig_app_register(&TILTMAZE_APP);
    fig_app_register(&PLAYGROUND_APP);
    fig_app_register(&ROBOT_APP);        // the robot_face dial moved out of the face picker into its own app
    fig_app_register(&GAME24_APP);       // PLAN-032: 24点扑克牌小游戏
    fig_app_register(&CUP_APP);          // PLAN-033: 水杯（FluidBox IMU 力模型 + 混合液体）
    fig_app_register(&MAGICFISH_APP);    // PLAN-039: 小鱼（MagicFish 圆屏移植）
    fig_app_register(&PARKINGCOACH_APP); // PLAN-041: 倒车教练（五屏全自绘倒车入库动画）
    hyc_diag_init();
    fig_run();
}
