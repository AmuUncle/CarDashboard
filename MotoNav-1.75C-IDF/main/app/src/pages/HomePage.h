#pragma once
#include <math.h>
// 首页汽车拟物表盘和等待画面。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
// ================= 整屏画面 =================

#define WAIT_READY  0
#define WAIT_NOLINK 1
#define WAIT_LOST   2

// 466x466 圆屏中心（CX 已在 DeviceContext.h 中定义为 233；这里补一个本地 y，避免依赖其他页面的宏）
static const int CY = 233;

// ================= v4.6 首页像素骑手（代替 v3.6 的猫猫） =================
// 原创的像素女骑手 + 小摩托：连上手机时围巾和马尾随风飘、偶尔眨眼、每隔几秒挥挥手；
// 没连上时摩托车灯熄灭、她闭眼打瞌睡，头上飘 z
// v4.6 首页像素骑手（原创角色）：40×26，每格放大 RIDER_S 倍；由 rider2.py 生成
#include "../../resources/RiderSprites.h"
#include "../../resources/BrandMark.h"
#include "../../HomeClock.h"
HomeClock homeClock;
char homeClockTime[6]={};
char homeClockDate[11]={};
// 表盘模块会引用 homeClockDate / speedKmh 等，必须在这些全局变量之后包含。
#include "dials/DialCommon.h"
#include "dials/DialClassic.h"
#include "dials/DialDigital.h"
#include "dials/DialSport.h"
#include "dials/DialSpeed.h"
#include "dials/DialGradientSpeed.h"
#include "../core/DogAnim.h"
#include "dials/DialDog.h"
// 怀表风三款：共用一个参数化模板（DialPocket），必须先于三款具体表盘。
#include "dials/DialPocket.h"
#include "dials/DialRoman.h"
#include "dials/DialArabic.h"
#include "dials/DialBlack.h"
// 独立绘制三款（极简黑盘/橙扇大数字/绿大数字）：各自自包含，只依赖 DialCommon/DialClassic 工具。
#include "dials/DialMinimal.h"
uint16_t riderColor(char ch) {
  switch (ch) {
    case 'K': return 0x18C6;
    case 'H': return 0x2E57;
    case 'h': return 0xAFBD;
    case 'V': return 0x29ED;
    case 'v': return 0x7D1C;
    case 'S': return 0xFEB5;
    case 'E': return 0x18C6;
    case 'B': return 0xFCB2;
    case 'R': return 0x9225;
    case 'J': return 0xFC65;
    case 'j': return 0xD2E2;
    case 'F': return 0xFF07;
    case 'G': return 0x39E8;
    case 'P': return 0x3A91;
    case 'p': return 0x29AC;
    case 'b': return 0x6A25;
    case 'W': return 0xFFFF;
    case 'M': return 0xE187;
    case 'm': return 0xA0E5;
    case 'C': return 0xCE7A;
    case 'c': return 0x8432;
    case 'T': return 0x2966;
    case 't': return 0x94B4;
    case 'L': return 0xFF8F;
    case 'l': return 0x6B6C;
    case 's': return 0x4185;
    default: return 0;
  }
}

#define RIDER_S  5
#define RIDER_X0 (CX - RIDER_W * RIDER_S / 2)
#define RIDER_Y0 60
bool onWaitScreen = false;
bool sliding = false;                       // v5.5 正在拖动/滑动换页：别的画面先别画
int waitSt = 0;
int riderPrevF = -1, riderPrevZ = -2;
bool catForce = false;                      // 首页刚重画：马上画一次

// f = 第几帧；zph = 睡觉时 z 的动画帧（-1 = 不睡）
void drawRider(int f, int zph) {
  gfx->fillRect(RIDER_X0 - 4, RIDER_Y0 - 40, RIDER_W * RIDER_S + 8, RIDER_H * RIDER_S + 42, C_BLACK);
  drawStatus();                             // v7.2 上面擦黑的那块盖住了蓝牙点和电量：马上补画（z 字母画在它上面）
  for (int y = 0; y < RIDER_H; y++) {
    const char *row = RIDER[f][y];
    for (int x = 0; row[x] && x < RIDER_W; x++) {
      uint16_t c = riderColor(row[x]);
      if (c || row[x] == 'K') gfx->fillRect(RIDER_X0 + x * RIDER_S, RIDER_Y0 + y * RIDER_S, RIDER_S, RIDER_S, c ? c : 0x18C6);
    }
  }
  if (zph >= 0) {                           // 三个 z 从她头顶往右上方飘
    for (int k = 0; k <= zph; k++)
      printCentered("z", CX + 4 + k * 13, RIDER_Y0 + 2 - k * 13, 2 + (k > 0 ? 1 : 0), k == zph ? C_CYAN : C_GREY);
  }
}

// 汽车待机表盘取代了像素骑手；保留函数以兼容现有调用点，不再绘制。
void animateCat() {
#if 0  // 旧骑手动画，汽车表盘不再使用
  if (!onWaitScreen || sliding) return;
  static unsigned long last = 0;
  unsigned long now = millis();
  if (!catForce && now - last < 100) return;
  catForce = false;
  last = now;
  int f, zph = -1;
  int t = (int)((now / 400) % 2);           // 围巾、马尾飘动
  if (waitSt == WAIT_NOLINK) {
    f = 6;                                  // 睡觉
    zph = (int)((now / 700) % 3);
  } else if (waitSt == WAIT_READY && (now % 5000) < 1500) {
    f = 4 + (int)((now / 250) % 2);         // 挥手
  } else if ((now % 3600) < 160) {
    f = 2 + t;                              // 眨眼
  } else {
    f = t;
  }
  if (f == riderPrevF && zph == riderPrevZ) return;
  riderPrevF = f; riderPrevZ = zph;
  drawRider(f, zph);
  needFlush = true;
#endif
}

#include "../../FixedPageLayout.h"
// 固定位置：音乐在左、导航居中、天气在右；降雨在天气上方、预警在下方。
void drawGInstrument();
int page = 0;                               // 0 = 导航 / 首页，1 = 天气，2 = 音乐，3 = 本地 G 仪表
int wxDetail = 0;                           // 天气列：0 = 天气，1 = 上方降雨，2 = 下方预警
unsigned long pageAt = 0;

// 页面顺序对应滑动位置：音乐在左，主页居中，天气在右；导航主页不显示。
// 具体画法在 FixedPageLayout::drawPageDots（G 仪表页复用同一份逻辑）。
void drawPageDots() { FixedPageLayout::drawPageDots(page, wxDetail, inNav); }

// ===== 表盘样式切换：状态保存、循环（设置页已移除，入口=主页点按 + BLE #DIAL）=====
void drawHomeClock(bool force);          // 定义在下方，dialStyleSet 要先看到声明
void dialDogRelease() { DogAnim::releaseBuffers(); }
void dialStyleSave() {
  Preferences pr;
  if (pr.begin("motonav", false)) { pr.putInt("dialstyle", dialStyle); pr.putInt("dialrev", 1); pr.end(); }
}
void dialStyleSet(int id) {
  if (id < 0 || id >= DIAL_COUNT) return;
  if (dialStyle == DIAL_DOG && id != DIAL_DOG) dialDogRelease();
  if (dialStyle != DIAL_DOG && id == DIAL_DOG) DialDog::enter(millis());
  dialStyle = id;
  dialStyleSave();
  if (onWaitScreen && page == 0 && !inNav) drawHomeClock(true);
}
void dialCycle() { dialStyleSet((dialStyle + 1) % DIAL_COUNT); }

void drawHomeClock(bool force=false) {
  if(deviceControls.asleep) { if (dialStyle == DIAL_DOG) dialDogRelease(); return; }
  if (dialStyle == DIAL_DOG && (!onWaitScreen || sliding || page != 0 || inNav)) dialDogRelease();
  if(!onWaitScreen||sliding||page!=0||inNav)return;
  const uint32_t now=millis();
  if (dialStyle == DIAL_GRADIENT_SPEED) {
    const bool hasSpeed = speedKmh >= 0 && (uint32_t)(now - speedAt) < 5000;
    static int lastSpeed = -2;
    static bool lastSpeedValid = false;
    const int currentSpeed = hasSpeed ? speedKmh : -1;
    if (!force && currentSpeed == lastSpeed && hasSpeed == lastSpeedValid) return;
    lastSpeed = currentSpeed;
    lastSpeedValid = hasSpeed;
    DialGradientSpeed::draw();
    drawStatus();
    needFlush = true;
    return;
  }
  if (dialStyle == DIAL_DOG) {
    static int lastDogFrame = -1;
    static bool dogErrorShown = false;
    if (force) { DialDog::enter(now); lastDogFrame = -1; dogErrorShown = false; }
    if (!DogAnim::ensureBuffers()) {
      if (!dogErrorShown) {
        DialDog::drawUnavailable(); drawStatus(); needFlush = true; dogErrorShown = true;
      }
      return;
    }
    dogErrorShown = false;
    const int frame = DialDog::frameAt(now);
    if (!force && frame == lastDogFrame) return;
    lastDogFrame = frame;
    if (!DialDog::draw(now)) {
      DialDog::drawUnavailable(); dogErrorShown = true;
    }
    drawStatus();
    needFlush = true;
    return;
  }
  static uint32_t lastDraw=0;
  if(!force&&(uint32_t)(now-lastDraw)<16)return;   // ~60fps 扫秒
  lastDraw=now;

  homeClock.format(now,homeClockTime,homeClockDate);   // CLOCK 同步日志仍用这两个字符串
  HomeClock::Reading t;
  const bool valid=homeClock.read(now,t);
  const int hour=valid?t.hour:12, minute=valid?t.minute:0;
  const float second=valid?(t.second+t.millisecond/1000.f):0.f;

  switch (dialStyle) {
    case DIAL_DIGITAL: DialDigital::draw(valid,hour,minute,second); break;
    case DIAL_SPORT:   DialSport::draw(valid,hour,minute,second);   break;
    case DIAL_SPEED:   DialSpeed::draw(valid,hour,minute,second);   break;
    case DIAL_GRADIENT_SPEED: DialGradientSpeed::draw(); break;
    case DIAL_ROMAN:   DialRoman::draw(valid,hour,minute,second);   break;
    case DIAL_ARABIC:  DialArabic::draw(valid,hour,minute,second);  break;
    case DIAL_BLACK:   DialBlack::draw(valid,hour,minute,second);   break;
    case DIAL_MINIMAL: DialMinimal::draw(valid,hour,minute,second); break;
    default:           DialClassic::draw(valid,hour,minute,second); break;
  }
  // 连接状态已合并到顶部 drawStatus()：连上不显示，未连显示断开图标。
  drawStatus();
  needFlush=true;
}

void drawWaiting(int st) {
  waitSt = st;
  if (dialStyle == DIAL_DOG && (page != 0 || inNav)) dialDogRelease();
  if(deviceControls.asleep)return;
  if (sliding) return;                                                 // v5.5 正在滑动：滑完再画
  if (page == 3) { onWaitScreen = false; return; }
  if (page == 2) { onWaitScreen = false; musicDirty = true; return; }
  if (page == 1) { onWaitScreen = false; wxDirty = true; return; }   // v5.3 正在看天气：先不画首页，滑回来时再画
  gfx->fillScreen(C_BLACK);
  onWaitScreen = true; waitSt = st;          // 汽车拟物表盘；连接状态由 drawHomeClock 绘制
  drawHomeClock(true);
  needFlush = true;
}
