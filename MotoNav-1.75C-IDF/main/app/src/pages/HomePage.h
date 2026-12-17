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
// T-139：驾驶员表盘（白底指针 + 中央三态插画 + 底部圆形子仪表），从 esp32-car-dashboard-main 移植。
#include "dials/DialDriver.h"
// PLAN-081 / T-128：Halo 光环速度表盘（底板预烘焙 + retained 精简版，相机固定）。
#include "dials/DialHalo.h"
// PLAN-082 / T-130：夏日圆盘（Summer R5）精简版：材质光环 + 立体浮动数字 + 双核整帧重画。
#include "dials/DialSummer.h"
// PLAN-086 / T-136：DOG2 多组解码器（静态财神 + 图片序列），替代旧 DogAnim 单帧动画。
#include "../core/DogPack.h"
#include "dials/DialDog.h"
// 怀表风三款：共用一个参数化模板（DialPocket），必须先于三款具体表盘。
#include "dials/DialPocket.h"
#include "dials/DialRoman.h"
#include "dials/DialArabic.h"
#include "dials/DialBlack.h"
// 独立绘制三款（极简黑盘/橙扇大数字/绿大数字）：各自自包含，只依赖 DialCommon/DialClassic 工具。
#include "dials/DialMinimal.h"
// PLAN-062：robot-face v0.3.1 表情表盘（纯 C 库，公开头自带 extern "C"）
#include "robot_face.h"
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
bool dialPickerActive = false;
bool dialPickerFullFlushPending = true;
int dialPickerPreviewStyle = DIAL_CLASSIC;
void dialDogRelease();
static const int DIAL_PICKER_THUMB_SIZE = 260;
static const int DIAL_PICKER_PITCH     = 270;   // 两卡中心距，>266（位图260+圆环描边）保证动画全程不重叠
uint16_t *dialPickerThumbs[2] = {nullptr, nullptr};
int dialPickerThumbStyles[2] = {-1, -1};
uint8_t dialPickerCurrentThumb = 0, dialPickerTargetThumb = 1;
int dialPickerTargetStyle = DIAL_CLASSIC;
bool dialPickerAnimating = false;
int8_t dialPickerAnimSign = 0;
uint32_t dialPickerAnimAt = 0, dialPickerAnimDrawAt = 0;

// ===== PLAN-062 robot-face 表情表盘状态（静态、无堆、无 PSRAM）=====
static face_t roboFaceMain;                            // 主表情状态（调用方持有）
static face_t roboFaceThumb;                           // 缩略图专用实例（固定表情，不污染主状态）
static uint8_t roboFaceFb[FACE_FB_SIZE];               // 1024B SSD1306 页格式帧缓冲
static uint8_t roboFaceShuffleSeq[FACE_EMO_COUNT - 1];  // 洗牌序列：只装 1..22（非 neutral）
static int roboFaceShuffleIdx = FACE_EMO_COUNT - 1;     // ==22 表示需要重新洗牌
static bool roboFaceInserting = false;                  // false=neutral 待机 / true=表情插播中
static uint32_t roboFaceWaitMs = 10000;                 // 本次 neutral 待机时长（10~60s 随机）
static uint32_t roboFaceSwitchAt = 0;                   // 当前阶段起点时间戳
static uint32_t roboFaceDrawAt = 0;                     // 限帧时间戳
static bool roboFaceReady = false;                      // 是否已进入初始化（切表盘时重置）
static const uint16_t ROBO_FACE_COLOR = 0xF7FF;         // 偏青白，观感柔和
static const uint32_t ROBO_WAIT_MIN_MS = 10000;         // 待机下限 10s
static const uint32_t ROBO_WAIT_SPAN_MS = 50001;        // 随机跨度 10s+[0,50000] = 10~60s（含端点）
static const uint32_t ROBO_INSERT_MS = 8000;            // 插播固定 8s

const char *dialStyleName(int id) {
  static const char *names[DIAL_COUNT] = {
    "Classic", "Digital", "Sport", "Speed", "Roman", "Arabic", "Black", "Minimal",
    "Gradient", "Lucky Dog", "Robot Face", "Halo", "Summer", "Driver"
  };
  return (id >= 0 && id < DIAL_COUNT) ? names[id] : "Watch Face";
}

// ===== PLAN-062 robot-face 表情表盘核心函数 =====
// Fisher-Yates 洗牌：22 种非 neutral 表情不重复轮播，播完一轮重洗
void roboFaceShuffle() {
  const int n = FACE_EMO_COUNT - 1;  // 22 种非 neutral
  for (int i = 0; i < n; ++i) roboFaceShuffleSeq[i] = (uint8_t)(i + 1);  // 1..22，跳过 neutral=0
  for (int i = n - 1; i > 0; --i) {
    const int j = esp_random() % (i + 1);
    const uint8_t t = roboFaceShuffleSeq[i];
    roboFaceShuffleSeq[i] = roboFaceShuffleSeq[j];
    roboFaceShuffleSeq[j] = t;
  }
  roboFaceShuffleIdx = 0;
}

// 抽本次 neutral 待机时长：10~60s（含端点）
static uint32_t roboFaceRandomWait() {
  return ROBO_WAIT_MIN_MS + (esp_random() % ROBO_WAIT_SPAN_MS);
}

// 进入表情表盘：初始化状态 + 洗牌 + 默认 neutral 待机（不立即设表情）
void roboFaceEnter(uint32_t now) {
  face_init(&roboFaceMain, esp_random());
  roboFaceShuffle();
  face_set_emotion(&roboFaceMain, FACE_EMO_NEUTRAL);
  roboFaceInserting = false;
  roboFaceWaitMs = roboFaceRandomWait();
  roboFaceSwitchAt = now;
  roboFaceDrawAt = 0;
}

// 把 1bpp 页格式 fb 解包成 3× 放大 RGB565 画到当前帧缓冲（背景已 fillScreen 清黑）
// fb[(y >> 3) * FACE_W + x] 的 bit (y & 7) = 该像素亮/灭
void roboFaceBlit3x(const uint8_t *fb) {
  const int x0 = CX - (FACE_W * 3) / 2;   // 233 - 192 = 41
  const int y0 = CY - (FACE_H * 3) / 2;   // 233 - 96 = 137
  for (int py = 0; py < FACE_H; ++py) {
    const uint8_t rowBit = 1u << (py & 7);
    const int rowBase = (py >> 3) * FACE_W;
    const int dy = y0 + py * 3;
    for (int px = 0; px < FACE_W; ++px) {
      if (!(fb[rowBase + px] & rowBit)) continue;   // 灭：跳过（背景已清黑）
      gfx->fillRect(x0 + px * 3, dy, 3, 3, ROBO_FACE_COLOR);
    }
  }
}

// 主表情每帧推进（内部限帧 30fps）：neutral 待机/插播两态切换 + 渲染上屏
void roboFaceTick(uint32_t now) {
  if (uint32_t(now - roboFaceDrawAt) < 33) return;
  roboFaceDrawAt = now;
  face_tick(&roboFaceMain, 1.f / FACE_FPS);
  const uint32_t elapsed = (uint32_t)(now - roboFaceSwitchAt);
  if (!roboFaceInserting) {
    // 待机：等够随机时长 → 插播一个非 neutral 表情
    if (elapsed >= roboFaceWaitMs) {
      if (roboFaceShuffleIdx >= FACE_EMO_COUNT - 1) roboFaceShuffle();
      face_set_emotion(&roboFaceMain, (face_emotion_t)roboFaceShuffleSeq[roboFaceShuffleIdx++]);
      roboFaceInserting = true;
      roboFaceSwitchAt = now;
    }
  } else {
    // 插播：8s 后回 neutral，重抽等待时长开新一轮
    if (elapsed >= ROBO_INSERT_MS) {
      face_set_emotion(&roboFaceMain, FACE_EMO_NEUTRAL);
      roboFaceInserting = false;
      roboFaceWaitMs = roboFaceRandomWait();
      roboFaceSwitchAt = now;
    }
  }
  face_render(&roboFaceMain, roboFaceFb);
  gfx->fillScreen(C_BLACK);
  roboFaceBlit3x(roboFaceFb);
  drawStatus();
  needFlush = true;
}

void drawDialMini(int id, int cx, int cy, float r) {
  gfx->fillCircle(cx, cy, r, C_BLACK);
  switch (id) {
    case DIAL_CLASSIC: DialClassic::mini(cx, cy, r); break;
    case DIAL_DIGITAL: DialDigital::mini(cx, cy, r); break;
    case DIAL_SPORT: DialSport::mini(cx, cy, r); break;
    case DIAL_SPEED: DialSpeed::mini(cx, cy, r); break;
    case DIAL_ROMAN: DialRoman::mini(cx, cy, r); break;
    case DIAL_ARABIC: DialArabic::mini(cx, cy, r); break;
    case DIAL_BLACK: DialBlack::mini(cx, cy, r); break;
    case DIAL_MINIMAL: DialMinimal::mini(cx, cy, r); break;
    case DIAL_GRADIENT_SPEED:
      gfx->drawCircle(cx, cy, r, 0x2187);
      DialCommon::miniArc(cx, cy, r - 3, 135, 405, 0x0842);
      DialCommon::miniArc(cx, cy, r - 3, 135, 300, DialGradientSpeed::SPEED_BLUE);
      printCentered("75", cx, cy - 4, 1, C_WHITE);
      printCentered("KMH", cx, cy + 9, 1, C_GREY);
      break;
    case DIAL_DOG:
      gfx->drawCircle(cx, cy, r, 0xFEA0);
      gfx->fillCircle(cx - r * .28f, cy - r * .18f, r * .13f, 0xFEA0);
      gfx->fillCircle(cx + r * .28f, cy - r * .18f, r * .13f, 0xFEA0);
      gfx->fillCircle(cx - r * .22f, cy - r * .03f, r * .055f, C_BLACK);
      gfx->fillCircle(cx + r * .22f, cy - r * .03f, r * .055f, C_BLACK);
      gfx->fillCircle(cx, cy + r * .18f, r * .22f, 0xFBE0);
      gfx->fillCircle(cx, cy + r * .10f, r * .055f, C_BLACK);
      printCentered("DOG", cx, cy + r * .55f, 1, 0xFEA0);
      break;
    case DIAL_ROBO_FACE:               // 静态卡通眼缩略图（缩略图确定性，不跑 face_render）
      gfx->drawCircle(cx, cy, r, 0x07FF);
      gfx->fillRoundRect(cx - r * .68f, cy - r * .30f, r * .50f, r * .48f, r * .12f, 0x07FF);
      gfx->fillRoundRect(cx + r * .18f, cy - r * .30f, r * .50f, r * .48f, r * .12f, 0x07FF);
      gfx->fillCircle(cx - r * .43f, cy - r * .06f, r * .10f, C_BLACK);
      gfx->fillCircle(cx + r * .43f, cy - r * .06f, r * .10f, C_BLACK);
      printCentered("^_^", cx, cy + r * .38f, 1, 0x07FF);
      break;
    case DIAL_HALO:                    // 光环缩略图：暗底 + 半圈粉紫导光带 + 中心数字
      gfx->drawCircle(cx, cy, r, 0x1083);
      DialCommon::miniArc(cx, cy, r - 2, 135, 405, 0x0842);
      DialCommon::miniArc(cx, cy, r - 2, 135, 275, 0xF03F);
      printCentered("120", cx, cy - 4, 1, C_WHITE);
      printCentered("KMH", cx, cy + 9, 1, 0xAD55);
      break;
    case DIAL_SUMMER:                  // 夏日圆盘缩略图：暗底 + 下半圈彩色光带 + 立体数字
      DialSummer::mini(cx, cy, r);
      break;
    case DIAL_DRIVER:                  // 驾驶员表盘缩略图：白底 + 渐变刻度 + 橙针
      DialDriver::mini(cx, cy, r);
      break;
    default: DialClassic::mini(cx, cy, r); break;
  }
}

bool dialPickerCapture(int id, uint16_t *thumb) {
  if (!thumb) return false;
  const uint32_t now = millis();
  homeClock.format(now, homeClockTime, homeClockDate);
  HomeClock::Reading reading;
  const bool valid = homeClock.read(now, reading);
  const int hour = valid ? reading.hour : 12;
  const int minute = valid ? reading.minute : 0;
  const float second = valid ? reading.second + reading.millisecond / 1000.f : 0.f;
  gfx->fillScreen(C_BLACK);
  switch (id) {
    case DIAL_DIGITAL: DialDigital::draw(valid, hour, minute, second); break;
    case DIAL_SPORT: DialSport::draw(valid, hour, minute, second); break;
    case DIAL_SPEED: DialSpeed::draw(valid, hour, minute, second); break;
    case DIAL_GRADIENT_SPEED: DialGradientSpeed::draw(); break;
    case DIAL_ROMAN: DialRoman::draw(valid, hour, minute, second); break;
    case DIAL_ARABIC: DialArabic::draw(valid, hour, minute, second); break;
    case DIAL_BLACK: DialBlack::draw(valid, hour, minute, second); break;
    case DIAL_MINIMAL: DialMinimal::draw(valid, hour, minute, second); break;
    case DIAL_DOG:
      if (DialDog::draw(now)) break;
      DialDog::drawUnavailable();
      break;
    case DIAL_ROBO_FACE: {              // 独立静态表情实例，固定 HAPPY，避免污染正在播放的主表情
      face_init(&roboFaceThumb, 0x5EEDu);
      face_set_emotion(&roboFaceThumb, FACE_EMO_HAPPY);
      face_render(&roboFaceThumb, roboFaceFb);
      roboFaceBlit3x(roboFaceFb);
      break;
    }
    case DIAL_HALO: DialHalo::draw(120); break;  // 固定 120 km/h 展示半圈光带
    case DIAL_SUMMER: DialSummer::draw(120); break;  // 固定 120 km/h 展示材质光环 + 立体数字
    case DIAL_DRIVER: DialDriver::draw(120, true); break;  // 固定 120 km/h 展示驾驶员表盘（咬牙态 + 红针）
    default: DialClassic::draw(valid, hour, minute, second); break;
  }
  const uint16_t *frame = gfx->getFramebuffer();
  if (!frame) {
    if (id == DIAL_DOG) dialDogRelease();
    return false;
  }
  for (int y = 0; y < DIAL_PICKER_THUMB_SIZE; ++y) {
    const int sy = y * LCD_HEIGHT / DIAL_PICKER_THUMB_SIZE;
    const int sy1 = min(sy + 1, LCD_HEIGHT - 1);
    for (int x = 0; x < DIAL_PICKER_THUMB_SIZE; ++x) {
      const int dx2 = 2 * x - (DIAL_PICKER_THUMB_SIZE - 1);
      const int dy2 = 2 * y - (DIAL_PICKER_THUMB_SIZE - 1);
      if (dx2 * dx2 + dy2 * dy2 > (DIAL_PICKER_THUMB_SIZE - 1) * (DIAL_PICKER_THUMB_SIZE - 1)) {
        thumb[y * DIAL_PICKER_THUMB_SIZE + x] = C_BLACK;
        continue;
      }
      const int sx = x * LCD_WIDTH / DIAL_PICKER_THUMB_SIZE;
      const int sx1 = min(sx + 1, LCD_WIDTH - 1);
      const uint16_t a = frame[sy * LCD_WIDTH + sx], b = frame[sy * LCD_WIDTH + sx1];
      const uint16_t c = frame[sy1 * LCD_WIDTH + sx], d = frame[sy1 * LCD_WIDTH + sx1];
      const uint16_t avg = (uint16_t)(((((a >> 11) & 31) + ((b >> 11) & 31) + ((c >> 11) & 31) + ((d >> 11) & 31)) >> 2) << 11 |
                                      ((((a >> 5) & 63) + ((b >> 5) & 63) + ((c >> 5) & 63) + ((d >> 5) & 63)) >> 2) << 5 |
                                      (((a & 31) + (b & 31) + (c & 31) + (d & 31)) >> 2));
      thumb[y * DIAL_PICKER_THUMB_SIZE + x] = avg;
    }
  }
  if (id == DIAL_DOG) dialDogRelease();
  dialPickerThumbStyles[thumb == dialPickerThumbs[0] ? 0 : 1] = id;
  return true;
}

void dialPickerReleaseThumbs() {
  for (int i = 0; i < 2; ++i) {
    if (dialPickerThumbs[i]) free(dialPickerThumbs[i]);
    dialPickerThumbs[i] = nullptr;
    dialPickerThumbStyles[i] = -1;
  }
  dialPickerAnimating = false;
}

void dialPickerEnsureThumbs() {
  const size_t bytes = (size_t)DIAL_PICKER_THUMB_SIZE * DIAL_PICKER_THUMB_SIZE * sizeof(uint16_t);
  for (int i = 0; i < 2; ++i) {
    if (!dialPickerThumbs[i]) dialPickerThumbs[i] = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  }
  if (!dialPickerThumbs[0] || !dialPickerThumbs[1]) dialPickerReleaseThumbs();
}

void drawDialPicker() {
  if (!dialPickerActive || deviceControls.asleep) return;
  gfx->fillScreen(C_BLACK);
  cnTextVisualCenter(cn24, "选择表盘", CX, 42, 0xAD55, 0.9f);
  const int cardY = 218;
  auto drawCard = [&](int style, int thumbIndex, int offset) {
    const int cx = CX + offset;
    const int left = cx - DIAL_PICKER_THUMB_SIZE / 2;
    const int top = cardY - DIAL_PICKER_THUMB_SIZE / 2;
    if (dialPickerThumbs[thumbIndex] && dialPickerThumbStyles[thumbIndex] == style)
      gfx->draw16bitRGBBitmap(left, top, dialPickerThumbs[thumbIndex], DIAL_PICKER_THUMB_SIZE, DIAL_PICKER_THUMB_SIZE);
    else
      drawDialMini(style, cx, cardY, DIAL_PICKER_THUMB_SIZE * .47f);
    gfx->drawCircle(cx, cardY, DIAL_PICKER_THUMB_SIZE / 2 + 3, 0x39C7);
    printCentered(dialStyleName(style), cx, 365, 3, C_WHITE);
  };
  if (dialPickerAnimating) {
    const uint32_t elapsed = millis() - dialPickerAnimAt;
    const float t = fminf(1.f, elapsed / 220.f);
    const float eased = 1.f - (1.f - t) * (1.f - t) * (1.f - t);
    const int travel = (int)(eased * DIAL_PICKER_PITCH);
    drawCard(dialPickerPreviewStyle, dialPickerCurrentThumb, dialPickerAnimSign * travel);
    drawCard(dialPickerTargetStyle, dialPickerTargetThumb, -dialPickerAnimSign * (DIAL_PICKER_PITCH - travel));
  } else {
    drawCard(dialPickerPreviewStyle, dialPickerCurrentThumb, 0);
  }
  for (int i = 0; i < DIAL_COUNT; ++i) {
    const int x = CX + (2 * i - (DIAL_COUNT - 1)) * 6;
    if (i == dialPickerPreviewStyle) gfx->fillCircle(x, 412, 3, C_CYAN);
    else gfx->fillCircle(x, 412, 2, 0x39C7);
  }
  needFlush = true;
  frameIsMap = false;
}

void dialPickerOpen() {
  if (dialPickerActive || page != 0 || inNav || !onWaitScreen) return;
  dialPickerActive = true;
  dialPickerFullFlushPending = true;
  dialPickerPreviewStyle = dialStyle;
  dialPickerCurrentThumb = 0;
  dialPickerTargetThumb = 1;
  dialPickerTargetStyle = dialStyle;
  dialPickerEnsureThumbs();
  if (dialPickerThumbs[0]) dialPickerCapture(dialStyle, dialPickerThumbs[0]);
  drawDialPicker();
}

void dialPickerStep(int direction) {
  if (!dialPickerActive || !direction) return;
  if (dialPickerAnimating) {
    dialPickerPreviewStyle = dialPickerTargetStyle;
    dialPickerCurrentThumb = dialPickerTargetThumb;
    dialPickerAnimating = false;
  }
  dialPickerTargetStyle = (dialPickerPreviewStyle + direction + DIAL_COUNT) % DIAL_COUNT;
  dialPickerTargetThumb = 1 - dialPickerCurrentThumb;
  if (dialPickerThumbs[dialPickerTargetThumb]) dialPickerCapture(dialPickerTargetStyle, dialPickerThumbs[dialPickerTargetThumb]);
  dialPickerAnimSign = direction > 0 ? -1 : 1;
  dialPickerAnimating = true;
  dialPickerAnimAt = dialPickerAnimDrawAt = millis();
  drawDialPicker();
}

void dialPickerTick() {
  if (!dialPickerActive || !dialPickerAnimating) return;
  const uint32_t now = millis();
  if (uint32_t(now - dialPickerAnimAt) >= 220) {
    dialPickerPreviewStyle = dialPickerTargetStyle;
    dialPickerCurrentThumb = dialPickerTargetThumb;
    dialPickerAnimating = false;
    drawDialPicker();
  } else if (uint32_t(now - dialPickerAnimDrawAt) >= 28) {
    dialPickerAnimDrawAt = now;
    drawDialPicker();
  }
}

void drawHomeClock(bool force);          // 定义在下方，dialStyleSet 要先看到声明
void dialDogRelease() { DogPack::releaseBuffers(); }
void dialStyleSave() {
  Preferences pr;
  if (pr.begin("motonav", false)) { pr.putInt("dialstyle", dialStyle); pr.putInt("dialrev", 2); pr.end(); }
}
void dialStyleSet(int id) {
  screenSaverKick();  // PLAN-066：改表盘（板端选择器 / app #DIAL）算作人为操作，立即退出屏保
  if (id < 0 || id >= DIAL_COUNT) return;
  dialPickerReleaseThumbs();
  dialPickerActive = false;
  if (dialStyle == DIAL_DOG && id != DIAL_DOG) dialDogRelease();
  if (dialStyle != DIAL_DOG && id == DIAL_DOG) DialDog::enter(millis());
  if (id == DIAL_ROBO_FACE) roboFaceReady = false;   // PLAN-062：切入表情表盘时重新洗牌初始化
  dialStyle = id;
  dialStyleSave();
  if (onWaitScreen && page == 0 && !inNav) drawHomeClock(true);
}
void dialCycle() { dialStyleSet((dialStyle + 1) % DIAL_COUNT); }
void dialPickerClose(bool apply) {
  if (dialPickerAnimating) {
    dialPickerPreviewStyle = dialPickerTargetStyle;
    dialPickerCurrentThumb = dialPickerTargetThumb;
  }
  const int selected = dialPickerPreviewStyle;
  dialPickerActive = false;
  dialPickerReleaseThumbs();
  if (apply) dialStyleSet(selected);
  else drawHomeClock(true);
}

void drawHomeClock(bool force=false) {
  if (dialPickerActive) return;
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
  if (dialStyle == DIAL_DRIVER) {        // T-139：驾驶员表盘，车速/有效性变化时才重绘（插画解码较重，避免 60fps 空转）
    const bool hasSpeed = speedKmh >= 0 && (uint32_t)(now - speedAt) < 5000;
    static int lastDriverSpeed = -2;
    static bool lastDriverValid = false;
    const int shownSpeed = hasSpeed ? speedKmh : 0;
    if (!force && shownSpeed == lastDriverSpeed && hasSpeed == lastDriverValid) return;
    lastDriverSpeed = shownSpeed;
    lastDriverValid = hasSpeed;
    DialDriver::draw(shownSpeed, hasSpeed);
    drawStatus();
    needFlush = true;
    return;
  }
  if (dialStyle == DIAL_HALO) {          // PLAN-081 / T-128：光环速度表盘，车速或时间跳分钟时重绘
    const bool hasSpeed = speedKmh >= 0 && (uint32_t)(now - speedAt) < 5000;
    static int lastHaloSpeed = -2;
    static bool lastHaloValid = false;
    static int64_t lastClockKey = -2;    // 校时到达/跳分钟都触发重绘：-2 保证首帧必画
    // minuteKey 内部 tick() 推进本地时间，未校时返回 -1；这是 Halo 唯一的时间推进来源。
    const int64_t clockKey = homeClock.minuteKey(now);
    const int shownSpeed = hasSpeed ? speedKmh : 0;
    if (!force && shownSpeed == lastHaloSpeed && hasSpeed == lastHaloValid && clockKey == lastClockKey) return;
    lastHaloSpeed = shownSpeed;
    lastHaloValid = hasSpeed;
    lastClockKey = clockKey;
    // 本分支在通用路径之前 return，必须自己 format 才能刷新 homeClockTime 供 DialHalo 读取。
    homeClock.format(now, homeClockTime, homeClockDate);
    DialHalo::draw(shownSpeed);
    drawStatus();
    needFlush = true;
    return;
  }
  if (dialStyle == DIAL_SUMMER) {        // PLAN-082 / T-130：夏日圆盘，V1 虚拟重力持续动画 ~30fps
    static uint32_t lastSummerDraw = 0;
    if (!force && (uint32_t)(now - lastSummerDraw) < 33) return;
    lastSummerDraw = now;
    const bool hasSpeed = speedKmh >= 0 && (uint32_t)(now - speedAt) < 5000;
    DialSummer::draw(hasSpeed ? speedKmh : 0);
    drawStatus();
    needFlush = true;
    return;
  }
  if (dialStyle == DIAL_ROBO_FACE) {     // PLAN-064：neutral 待机 + 随机 10~60s 插播表情 8s
    if (!roboFaceReady || force) { roboFaceEnter(now); roboFaceReady = true; }
    roboFaceTick(now);                    // 内部限帧 30fps，并置 needFlush
    return;
  }
  if (dialStyle == DIAL_DOG) {
    // PLAN-086：财神静止，无动画帧；只在分钟/天气状态变化或 force 时重绘。
    static int64_t lastDogKey = -1;
    static bool dogErrorShown = false;
    if (force) { lastDogKey = -1; dogErrorShown = false; }
    const int64_t key = DialDog::stateKey(now);
    if (!force && key == lastDogKey && !dogErrorShown) return;
    if (!DialDog::draw(now)) {
      if (!dogErrorShown) { DialDog::drawUnavailable(); dogErrorShown = true; }
      needFlush = true;
      return;
    }
    dogErrorShown = false;
    lastDogKey = key;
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
    case DIAL_DRIVER: { const bool hv = speedKmh >= 0 && (uint32_t)(now - speedAt) < 5000;
                        DialDriver::draw(hv ? speedKmh : 0, hv); break; }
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
  if (dialPickerActive) { drawDialPicker(); return; }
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
