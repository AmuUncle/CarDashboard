// PLAN-025（导航指引 HUD · 阶段 A）：由 MotoNav 手机端经 BLE 推送的导航快照，纯 RAM，
// 与 fig_cruise 同构：无网络请求、无图片槽、无 PSRAM。手机（iOS 高德）负责导航计算，
// 本模块只保存圆形屏幕 HUD 需要的数据，本身不做绘制。BLE 解析器写入，apps/navigate 读取。
// 共享遥测（车速、电子眼限速、道路名、警示）不在这里重复保存——HUD 直接从 fig_cruise 读取，
// 同一批 #v/#k/#CN/#CW 帧已经填充了这些字段。这里只放导航专属数据：转向动作
//（方向码 + 到下一路口距离 + 路口转角）、全程行程（剩余距离/时间/红绿灯）以及下一红灯距离、
// 导航会话是否在进行中。
//
// （命名为 fig_guidance 而不是 fig_nav：components/figos/include/fig_nav.h 与 sys/nav.h
// 是 figOS 自己的页面导航栈——Wear 风格的 push/pop，与地图导航无关。）
//
// 转向方向码（NaviBridge.iconToDir / 参考固件 VectorDrawing.dirAngle）：
//   S 直行，L 左转，R 右转，SL 左前小转，SR 右前小转，U 掉头，A 到达。
// 裸 BLE 帧 "<dir>,<dist>[,<angle>]" 携带这些码；angle（角度，左负右正）为可选项，
// 仅在手机算出路口转角时随 L/R/SL/SR 一起发送。
//
// PLAN-025（阶段 B，1:1 移植 MotoNav 大箭头页 NavigationPage.drawNavFrame）：
// 快照还承载箭头周围要画的内容——车道线（#j）、提示横幅（#y 重新规划 / #h 更快路线 /
// #x 弱 GPS）以及全程路线总里程（#NA 第 5 段，来自高德 AMapNaviRoute.routeLength）。
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/// 全程路况桶数（PLAN-038）：与 iOS NaviBridge.jamBuckets 一致（帧 "#U" 恰好这么多字符）。
#define FIG_GUIDANCE_JAM_N 96

typedef struct {
    char  dir[4];         // 转向码：S/L/R/SL/SR/U/A；收到首个有效帧前为空
    int   dist;           // 到下一转向动作的距离，米（#<dir>,<dist>）
    float angle;          // 路口转角，度（左负右正）；手机未提供时为 NAN
    int   remain_m;       // 全程剩余距离，米（#NA）
    int   remain_s;       // 全程剩余时间，秒（#NA）
    int   lights;         // 剩余红绿灯数量（#NA）
    int   light_dist;     // 到下一个红绿灯的距离，米；无红灯时为 -1（#g）
    int   lights_to_turn; // 到本次转向前会经过的红绿灯个数，不含转向路口本身的灯；未知为 -1（#G）
    bool  in_nav;         // 导航会话进行中：收到转向帧置位，到达 "A" 或重置时清除
    double rx_at;         // 最近一帧导航数据的 fig_now() 时刻（用于判定数据超时）
    // 车道（#j）：最多 8 条车道，每条是一对高德方向码（底图可行驶 / 推荐）。
    // lane_n 为 0 表示不显示车道；推荐码 0xF 表示该车道不高亮（MotoNav laneBg/laneFr）。
    uint8_t lane_n;
    uint8_t lane_bg[8];
    uint8_t lane_fr[8];
    // 提示信息（MotoNav drawNavHints）：重新规划横幅（事件后最多显示 20 s，#y,1）、
    // 更快路线横幅（30 s，#h,<min>；裸 #h 清除）、弱 GPS 标记（#x,1）。
    // *_at 保存事件发生的 fig_now() 时刻，0 表示没有。
    bool   rerouting;
    double reroute_at;
    int    faster_min;
    double faster_at;
    bool   gps_weak;
    // 全程进度（#NA 第 5 段，高德路线总里程，米；-1 = 手机未提供，不显示进度）。
    int    total_m;
    // 全程路况桶（PLAN-038，帧 "#U,<hex>"）：整条路线按里程等分 FIG_GUIDANCE_JAM_N 桶，每桶
    // 0 畅通 / 1 缓行 / 2 拥堵 / 3 严重拥堵。jam_n = 0 表示无路况（进度条保持纯绿底）；
    // 路线总长变化（新路线）、到达或复位时清空，等手机重新下发。三套 HUD 样式按桶给进度条上色。
    uint8_t jam_n;
    uint8_t jam[FIG_GUIDANCE_JAM_N];
} fig_guidance_t;

/// 是否至少收到过一帧导航数据（快照已填充）。
bool fig_guidance_ready(void);
const fig_guidance_t *fig_guidance_now(void);
/// 会话进行中且最近一帧数据仍新鲜：HUD 据此在指引画面与占位画面之间选择。
bool fig_guidance_active(void);
/// 每次导航状态变化时递增，供页面更新帧哈希。
uint32_t fig_guidance_version(void);
/// 最近一帧导航数据超过 FIG_GUIDANCE_STALE_S 秒（用于显示数据中断占位）。
#define FIG_GUIDANCE_STALE_S 6.0
bool fig_guidance_stale(void);
/// 全程进度：(总里程 - 剩余里程) / 总里程，范围 0…1；手机未提供总里程或路线不足 300 m 时为 -1。
/// 总里程来自高德 routeLength，设备端不做本地累加；平滑插值由 HUD 负责。
float fig_guidance_trip_frac(void);
/// 全程比例 frac（0…1）处的路况桶值：0 畅通 / 1 缓行 / 2 拥堵 / 3 严重拥堵；无路况数据返回 -1。
int fig_guidance_jam_at(float frac);
/// 预计到达时间 "HH:MM"（系统时间 + 剩余秒数）；任一不可用时返回 false。
bool fig_guidance_arrival(char *out, size_t n);
/// 到达 "A" 后的结束提示状态：收到到达帧后置真，新导航帧 / 复位时清除。
/// 为真期间引导页显示「导航结束」提示与倒计时，默认 10 s 后自动退出导航界面（由 navigate.c 驱动）。
bool fig_guidance_arrived(void);
/// 结束提示剩余秒数（向上取整；1..等待秒数）；已到点返回 0，未处于结束提示返回 -1。
int fig_guidance_arrive_left(void);

// 系统内部写入接口。生产环境中唯一的调用方是 BLE 解析器。
void fig__guidance_init(void);
/// 裸转向帧 "<dir>,<dist>[,<angle>]"：置 in_nav 为真（到达 "A" 结束会话并置结束提示状态），对 dist 做限幅。
/// 返回 dir 是否为已识别的方向码（供解析器区分裸帧与未知帧）。
bool fig__guidance_set_maneuver(const char *dir, int dist, float angle);
/// "#NA,<remainM>,<remainS>,<lights>[,<totalM>]"：全程剩余距离（米）、剩余时间（秒）、红绿灯数、
/// 高德路线总里程（米；缺省或 <= 0 表示未知）。
void fig__guidance_set_trip(int remain_m, int remain_s, int lights, int total_m);
/// "#U,<hex>"：全程路况桶，恰好 FIG_GUIDANCE_JAM_N 个 '0'..'3' 字符（每个一桶，按里程顺序）；
/// NULL / 空串清除路况。长度不符或字符非法时整帧丢弃（保留旧桶）。
void fig__guidance_set_jam(const char *hex);
/// "#g,<dist>"：到下一红绿灯的距离；传入负值表示清除（前方无红灯）。
void fig__guidance_set_light(int dist);
/// "#G,<count>"：到本次转向前会经过的红绿灯个数（不含转向路口灯）；负值表示清除/未知。
void fig__guidance_set_lights_to_turn(int count);
/// "#j,<hex pairs>"：n 条车道（≤ 8），每条为 (底图, 推荐) 一对高德码；n 为 0 表示清除（裸 "#j"）。
void fig__guidance_set_lanes(const uint8_t *bg, const uint8_t *fr, int n);
/// "#y,0/1"：重新规划横幅；为 1 时记录事件时刻（HUD 最多显示 20 s）并清除更快路线横幅。
void fig__guidance_set_reroute(bool on);
/// "#h,<min>"：更快路线横幅及节省分钟数；负数表示清除（裸 "#h"）。
void fig__guidance_set_faster(int minutes);
/// "#x,0/1"：弱 GPS 标记。
void fig__guidance_set_gps(bool weak);
/// 完全重置（BLE 断连 / UNPAIR / 手机 "C" / 结束提示收尾）：清空快照并结束会话（含结束提示状态）。
void fig__guidance_reset(void);
/// 导航 HUD 样式：0 = MotoNav 大箭头页，1 = 极简新版（默认，apps/navigate/navigate_minimal.c），2 = 透视车道页。
/// 由导航页点击循环 / `navstyle 0|1|2` / `guidance style 0|1|2` 控制台命令设置，navigate.c 读取；
/// 选择写入 settings 键 `nav.style`，开机由 fig__guidance_init 读回沿用。
int fig__guidance_style(void);
/// 设置并持久化导航 HUD 样式（仅接受 0/1/2，返回是否接受）；写 NVS（settings），下次开机沿用。
/// `guidance demo [0|1|2]` / `guidance lanetest` 的预览式切换不走这里，只改 RAM，不覆盖用户选择。
bool fig__guidance_set_style(int style);
/// `guidance lanetest` 车道走查进行中时返回当前用例标注（"序号/总数 用例名"），否则 NULL。
/// style 2 在车道带下方画一行小字；正常导航恒为 NULL，不影响画面。
const char *fig__guidance_lanetest_name(void);
