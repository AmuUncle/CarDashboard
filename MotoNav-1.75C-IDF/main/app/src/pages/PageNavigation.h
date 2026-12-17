#pragma once
// 音乐页面、手势换页和数据中断提示。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
#include "../../GInstrumentMath.h"
#include "../../GInstrumentRuntime.h"
#include "../../FixedPageLayout.h"
extern GInstrument::Estimator gEstimator;
extern GInstrument::Output gOutput;
extern int gState;
namespace AppCenter { inline void draw(); inline void resetOnLeave(); }  // 完整定义在 AppCenter.h（本文件之后包含）
namespace ResourceMonitor { inline void draw(); inline void onEnter(); }  // 完整定义在 ResourceMonitor.h（经 AppCenter.h 间接包含，在本文件之后）
namespace TripComputer   { inline void draw(); inline void tick(uint32_t); inline void tap(int, int); }  // TripComputer.h
namespace DrivingDynamics{ inline void draw(); inline void tick(uint32_t); }                              // DrivingDynamics.h
namespace AnswerBook    { inline void draw(); inline void onEnter(); inline void tick(uint32_t); }        // AnswerBook.h
namespace Calendar      { inline void draw(); inline void onEnter(); inline void tick(uint32_t); }        // Calendar.h（经 AppCenter.h 间接包含）
unsigned gScaleIndex=1;
float gDisplayScale(){return gScaleIndex==0?0.5f:gScaleIndex==1?1.0f:2.0f;}
void drawGInstrument() {
  gfx->fillScreen(C_BLACK);onWaitScreen=false;frameIsMap=false;
  printCentered("G ESTIMATE",CX,42,3,C_CYAN);
  const int cy=222,radius=110;const float scale=gDisplayScale();
  gfx->drawCircle(CX,cy,radius,0x630c);gfx->drawCircle(CX,cy,radius/2,0x4208);
  gfx->drawFastHLine(CX-radius,cy,2*radius+1,0x4208);
  gfx->drawFastVLine(CX,cy-radius,2*radius+1,0x4208);
  auto point=[&](float x,float y,int &px,int &py){
    float length=sqrtf(x*x+y*y);float k=length>scale?scale/length:1;
    px=lroundf(CX+x*k*(radius-6)/scale);py=lroundf(cy-y*k*(radius-6)/scale);
  };
  bool previous=false;int oldX=0,oldY=0;const uint32_t now=millis();
  for(unsigned i=0;i<gOutput.count;i++) {
    const auto &v=gOutput.trail[(gOutput.head+100-gOutput.count+i)%100];
    if(!v.valid||uint32_t(now-v.at)>=5000){previous=false;continue;}
    int x,y;point(v.lateral,v.longitudinal,x,y);
    uint16_t white=blend565(C_WHITE,C_BLACK,int(uint32_t(now-v.at)*180/5000));
    if(previous)gfx->drawLine(oldX,oldY,x,y,white);
    oldX=x;oldY=y;previous=true;
  }
  char label[40];
  snprintf(label,sizeof(label),"ACCEL %.2fg",gOutput.accel);printCentered(label,CX,82,2,C_WHITE);
  snprintf(label,sizeof(label),"BRAKE %.2fg",gOutput.brake);printCentered(label,CX,346,2,C_WHITE);
  snprintf(label,sizeof(label),"L %.2f",gOutput.left);printCentered(label,63,216,2,C_WHITE);
  // v7.12.10-pages.175c.9：右侧峰值文字右边界收在 x=431，给右侧纵向分页点(x≥435)让位。
  snprintf(label,sizeof(label),"R %.2f",gOutput.right);
  { const int w=(int)strlen(label)*6*2; printCentered(label,431-w/2,216,2,C_WHITE); }
  snprintf(label,sizeof(label),"SCALE %.1fg       CLEAR",scale);printCentered(label,CX,376,2,C_GREY);
  if(gOutput.valid) {
    int x,y;point(gOutput.lateral,gOutput.longitudinal,x,y);aaDisc(x,y,7,C_YELLOW);
    snprintf(label,sizeof(label),"LAT %+.2f LONG %+.2fg",gOutput.lateral,gOutput.longitudinal);
    printCentered(label,CX,405,2,C_WHITE);
  }else {
    const char *label=gState==0?"CALIBRATE IN APP":gState==3?"KEEP STILL - CALIBRATING":
      gState==1?"WAITING FOR STATIONARY":gState==4?"CALIBRATION REJECTED":"G DATA UNAVAILABLE";
    printCentered(label,CX,405,2,C_GREY);
  }
  // v7.12.10-pages.175c.9：G 页每次整屏重绘（含 100ms 刷新）都补画右侧纵向分页点，
  // 下点高亮表示“下方还有一页（G 仪表在首页下方）”；不画底部横向点。
  FixedPageLayout::drawPageDots(page,wxDetail,inNav);
  needFlush=true;
}
void gInstrumentPageTick() {
  static uint32_t last=0;
  if(page!=3||callOn||pairOn||sliding||millis()-last<100)return;
  last=millis();drawGInstrument();
}

// ---- v5.5 跟手换页 ----
// 触摸坐标和画面方向相反时改成 1（拖动时画面往手指反方向走就是反了）
#define TOUCH_FLIP_X 1      // v5.5.1 实测左右是反的
#define TOUCH_FLIP_Y 1      // 实机坐标确认：上下也反向；点按和手势使用同一校正
#define DRAG_START  16        // 手指移动超过这么多像素才开始拖
uint16_t *slideOld = nullptr, *slideNew = nullptr;
uint16_t *slideOutBorrowed = nullptr;  // display pipeline owned; borrowed only for frame composition
static const uint32_t SLIDE_FRAME_INTERVAL_MS = 16;
struct SlidePerfStats {
  uint32_t prepWaitUs, prepCopyUs, prepBufferUs, prepRenderUs;
  uint32_t composeUsTotal, composeUsMax;
  uint32_t frameGapUsTotal, frameGapUsMax;
  uint32_t lastComposeUs;
  uint8_t targetPage, transitionStyle;
  bool targetMap, outputBuffer;
  uint16_t frames;
  bool active;
};
SlidePerfStats slidePerf = {};
bool slideAnimActive = false, slideFinalQueued = false, slideAnimCommit = false;
float slideAnimFrom = 0, slideAnimTo = 0;
uint32_t slideAnimStartAt = 0, slideAnimDurationMs = 0, slideLastFrameAt = 0;
// 三缓冲合成输出（T-022）：434 KB，滑动期间临时占用，结束即释放。
// 分配失败时退回「原地合成」——功能仍可用，但重叠区域可能有轻微残影。
int16_t chordHalf[LCD_HEIGHT];   // 每一行在圆里的半宽（圆外不用算）
bool chordReady = false;
void drawNavFrame();

// v7.8 音乐页：歌名/歌手图片栏 5/6；#Z,有会话,播放中,按钮位掩码。
void drawMusic() {
  gfx->fillScreen(C_BLACK);
  onWaitScreen = false;
  frameIsMap = false;
  printCentered("MUSIC", CX, 65, 4, C_CYAN);
  bool linked = bleConnected && bleAuthed;
  if (hidMusicMode && linked && !appleMedia.available) {
    printCentered("PHONE MEDIA KEYS", CX, 158, 2, C_WHITE);
    printCentered("OPEN MUSIC APP ON PHONE", CX, 210, 2, C_GREY);
  } else if (linked) {
    drawTextImg(5, 158, 0xFF);
    drawTextImg(6, 210, 0xBB);
  } else printCentered("PHONE OFFLINE", CX, 170, 3, C_GREY);
  bool showLyrics = linked && hidMusicMode && musicLyrics && appleMedia.available && imgs[12].showW > 0;
  if (showLyrics) drawTextImg(12, 242, 0xDD);
  const char *feedback[] = {"", "SENT", "PHONE RECEIVED", "DONE", "NO RESPONSE", "NO PLAYER", "HID SENT", "HID NOT READY", "HID SEND FAILED", "AMS SENT", "AMS SEND FAILED", "AMS QUEUED"};
  String state = linked && musicHave ? (musicPlaying ? "PLAYING" : "PAUSED") : "NO PLAYER";
  if (hidMusicMode) {
    state = !hidMediaReady() ? (appleMedia.controlMask() ? "AMS MEDIA READY" : "PAIR HID IN PHONE SETTINGS") : !appleMedia.available ? "HID READY / AMS UNAVAILABLE"
      : !appleMedia.playback.known ? "STATE UNKNOWN" : appleMedia.playback.state == 1 ? "PLAYING" : appleMedia.playback.state == 0 ? "PAUSED" : "SEEKING";
  }
  if (musicAck > 0 && musicAck <= 11) state = feedback[musicAck];
  printCentered(state, CX, showLyrics ? 272 : 257, 2, musicAck == 4 ? C_ORANGE : C_GREY);
  for (int i = 0; i < 3; i++) {
    int x = CX + (i - 1) * 100, y = 335;
    bool enabled = hidMusicMode ? (hidMediaReady() || appleMedia.controlReady(i)) : linked && musicHave;
    uint16_t c = enabled ? C_WHITE : C_GREY;
    aaDisc(x, y, 43, enabled && musicPressed == i ? 0x0470 : enabled ? 0x19A7 : 0x1082);
    if (i == 1) {
      if (hidMusicMode && !appleMedia.playback.known) {
        gfx->fillTriangle(x - 19, y - 15, x - 19, y + 15, x + 1, y, c);
        gfx->fillRect(x + 7, y - 15, 5, 30, c); gfx->fillRect(x + 16, y - 15, 5, 30, c);
      } else if (musicPlaying) {
        gfx->fillRect(x - 13, y - 15, 8, 30, c);
        gfx->fillRect(x + 5, y - 15, 8, 30, c);
      } else gfx->fillTriangle(x - 10, y - 17, x - 10, y + 17, x + 17, y, c);
    } else {
      int sign = i == 0 ? -1 : 1;
      gfx->fillTriangle(x - sign * 12, y - 15, x - sign * 12, y + 15, x + sign * 10, y, c);
      gfx->fillRect(x + sign * 15 - 3, y - 15, 6, 30, c);
    }
  }
  if (hidMusicMode && appleMedia.available) {
    double duration = AppleMediaData::duration(appleMedia.values[3].text.c_str());
    if (duration > 0 && appleMedia.playback.known) {
      double elapsed = appleMedia.playback.elapsed + appleMedia.playback.rate * (millis() - appleMedia.playbackAt) / 1000.0;
      int sec = (int)constrain(elapsed, 0.0, duration), total = (int)duration;
      char time[32]; snprintf(time, sizeof(time), "%d:%02d / %d:%02d", sec/60, sec%60, total/60, total%60);
      printCentered(time, CX, 392, 2, C_GREY);
    }
  } else printCentered("SWIPE LEFT TO RETURN", CX, 402, 2, C_GREY);
  drawPageDots();
  needFlush = true;
}

// 拖动状态
bool dragging = false;
int dragTarget = 0, dragSign = 1;
int dragWeatherDetail = 0;
bool dragHoriz = true;
int activePageTransitionStyle = 0;           // 每次手势开始时锁定样式，避免中途切设置改变当前合成
float dragP = 0, dragV = 0;                 // 新页面已经进来多少像素；速度（像素/毫秒）
unsigned long dragT = 0;
static bool dragSampleValid = false;
static int dragSampleX = 0, dragSampleY = 0;
static unsigned long dragSampleAt = 0;

void dragTouchBegin() {
  dragSampleValid = false;
  dragSampleX = dragSampleY = 0;
  dragSampleAt = 0;
}

uint16_t *shownFrame() {
  if (displayOutputOverride()) return displayOutputOverride();   // 滑动中：屏幕上是合成输出块
  if (fbBuf[1] && flushSrc) return flushSrc;
  return gfx->getFramebuffer();
}

// 滑动时旧页面的大量像素都要变暗。将 RGB565 通道缩放预计算到内部 RAM，
// 减少热循环中逐像素重复的乘法和移位。
static uint8_t slideDimR[33][32], slideDimG[33][64], slideDimB[33][32];
static bool slideDimReady = false;
static void slideDimInit() {
  if (slideDimReady) return;
  for (int k = 0; k <= 32; k++) {
    for (int c = 0; c < 32; c++) {
      slideDimR[k][c] = (uint8_t)((c * k) >> 5);
      slideDimB[k][c] = (uint8_t)((c * k) >> 5);
    }
    for (int c = 0; c < 64; c++) slideDimG[k][c] = (uint8_t)((c * k) >> 5);
  }
  slideDimReady = true;
}
static inline uint16_t dim565(uint16_t c, uint32_t k) {   // k: 0~32，32 = 原样
  return (uint16_t)((slideDimR[k][(c >> 11) & 31] << 11) |
                    (slideDimG[k][(c >> 5) & 63] << 5) | slideDimB[k][c & 31]);
}

// 画一个页面到画布（不改当前页）
void renderPage(int p, int detail) {
  namespace AC = AppCenter;  // AppCenter.h 在本文件之后包含，此处仅前向引用 draw()
  int keep = page;
  int keepDetail = wxDetail;
  bool ks = sliding;
  page = p; sliding = false;
  if (p == 5) ResourceMonitor::draw();
  else if (p == 6) TripComputer::draw();
  else if (p == 7) DrivingDynamics::draw();
  else if (p == 8) AnswerBook::draw();
  else if (p == 9) Calendar::draw();
  else if (p == 4) AC::draw();
  else if (p == 3) drawGInstrument();
  else if (p == 2) drawMusic();
  else if (p == 1) { wxDetail = detail; drawWeather(); }
  else if (inNav) drawNavFrame();
  else drawWaiting(bleConnected ? WAIT_READY : WAIT_NOLINK);
  page = keep; wxDetail = keepDetail; sliding = ks;
}

// 准备滑动：保存旧画面，新页留在画布，合成结果写入独立输出块。
// 早期版本为省内存做过"同块原地合成"，会被自身写入污染、逐帧累积成拖影，已废弃。
bool slidePrepare(int target, int detail) {
  const size_t BYTES = (size_t)LCD_WIDTH * LCD_HEIGHT * 2;
  if (!fbBuf[1]) return false;                    // 没有第二块缓冲：不支持跟手，退回直切
  activePageTransitionStyle = pageTransitionStyle;
  slideDimInit();
  if (!chordReady) {
    for (int y = 0; y < LCD_HEIGHT; y++) {
      float d = y + 0.5f - LCD_HEIGHT / 2.0f, r = LCD_WIDTH / 2.0f + 1;
      chordHalf[y] = d * d < r * r ? (int16_t)ceilf(sqrtf(r * r - d * d)) : 0;
    }
    chordReady = true;
  }
  uint32_t prepT0 = micros();
  flushWait();                                    // 等正在推的那帧推完，才能安全改动缓冲
  const uint32_t prepWaitUs = micros() - prepT0;
  xSemaphoreGive(flushDone);                      // 归还"空闲"，供随后的 flushAsync 消费
  memset(&slidePerf, 0, sizeof(slidePerf));
  slidePerf.active = true;
  slidePerf.prepWaitUs = prepWaitUs;
  displayResetSlideMetrics();
  // 当前画布上就是屏幕最新画面；把另一块空出来当旧画面备份。
  // 不强制 fbCur=0：fbBuf[0]/[1] 是轮换的，强制切块会拿到上一帧的陈旧内容。
  slideNew = gfx->getFramebuffer();
  slideOld = (slideNew == fbBuf[0]) ? fbBuf[1] : fbBuf[0];
  uint32_t t0 = micros();
  memcpy(slideOld, slideNew, BYTES);
  slidePerf.prepCopyUs = micros() - t0;
  // 使用独立合成输出，避免覆盖新页源画面；分配失败时退回原地合成路径。
  t0 = micros();
  slideOutBorrowed = displayBeginSlide(BYTES);
  slidePerf.prepBufferUs = micros() - t0;
  slidePerf.targetPage = (uint8_t)target;
  slidePerf.transitionStyle = (uint8_t)activePageTransitionStyle;
  slidePerf.targetMap = target == 0 && inNav && mapModeActive();
  slidePerf.outputBuffer = slideOutBorrowed != nullptr;
  resourceMarkStage(RESOURCE_STAGE_SLIDE, slideOutBorrowed ? "slide-buffer" : "slide-fallback");
  t0 = micros();
  renderPage(target, detail);                     // 目标页画在当前画布（= slideNew）
  slidePerf.prepRenderUs = micros() - t0;
  slideLastFrameAt = millis() - SLIDE_FRAME_INTERVAL_MS;
  sliding = true;
  needFlush = false; frameIsMap = false;
  return true;
}

// 合成一帧：样式 0 为新页覆盖旧页；样式 1 为新旧页面同速平移（iOS 桌面页切换）。
void slideCompose(int p) {
  const uint32_t composeT0 = micros();
  const int W = LCD_WIDTH, H = LCD_HEIGHT;
  if (p < 0) p = 0;
  if (p > (dragHoriz ? W : H)) p = dragHoriz ? W : H;
  // 调用方只在 flushDone 空闲令牌可立即取得时进入；动画帧不会阻塞主循环等传屏。
  // 原地合成（无独立输出块）时 fb 与 slideNew 同块，必须每帧重建防止跨帧累积；
  // 三缓冲模式读源与写目标已分离，只在 slidePrepare 画一次即可。
  if (!slideOutBorrowed) renderPage(dragTarget, dragWeatherDetail);
  uint16_t *fb = slideOutBorrowed ? slideOutBorrowed : gfx->getFramebuffer();
  int full = dragHoriz ? W : H;
  const bool iosDesktopTransition = activePageTransitionStyle == 1;
  int q = iosDesktopTransition ? p : p * 3 / 10;         // iOS 样式中新旧页同速，旧样式退 30%
  uint32_t k0 = iosDesktopTransition ? 32 : 32 - (uint32_t)(p * 13 / full);
  const int SH = 22;                                    // 阴影宽度
  if (dragHoriz) {
    static uint8_t colK[LCD_WIDTH];
    for (int x = 0; x < W; x++) {
      int dist = dragSign > 0 ? x - p : (W - p - 1) - x;   // 离交界多远（旧页面这一侧）
      uint32_t k = k0;
      if (!iosDesktopTransition && p > 0 && dist < SH) k = k * (14 + dist * 18 / SH) / 32;
      colK[x] = (uint8_t)k;
    }
    for (int y = 0; y < H; y++) {
      int h = chordHalf[y];
      if (!h) continue;
      int xa = max(0, W / 2 - h), xb = min(W, W / 2 + h);
      uint16_t *row = fb + (size_t)y * W;
      const uint16_t *o = slideOld + (size_t)y * W, *n = slideNew + (size_t)y * W;
      if (iosDesktopTransition) {
        // In desktop mode both pages are copied at full brightness. Copy each
        // visible span in bulk instead of running per-pixel shift/brightness math.
        if (dragSign > 0) {
          const int newA = xa, newB = min(p, xb);
          if (newB > newA) memmove(row + newA, n + (W - p) + newA, (newB - newA) * 2);
          const int oldA = max(p, xa);
          if (xb > oldA) memcpy(row + oldA, o + oldA - p, (xb - oldA) * 2);
        } else {
          const int newA = max(W - p, xa), newB = xb;
          if (newB > newA) memmove(row + newA, n + newA - (W - p), (newB - newA) * 2);
          const int oldB = min(W - p, xb);
          if (oldB > xa) memcpy(row + xa, o + xa + p, (oldB - xa) * 2);
        }
        continue;
      }
      if (dragSign > 0) {                               // 新页面从左边进来
        int a = xa, b = min(p, xb);
        if (b > a) memmove(row + a, n + (W - p) + a, (b - a) * 2);   // 原地合成，源目标同块可能重叠
        for (int x = max(p, xa); x < xb; x++) row[x] = colK[x] >= 32 ? o[x - q] : dim565(o[x - q], colK[x]);
      } else {                                          // 新页面从右边进来
        int a = max(W - p, xa), b = xb;
        if (b > a) memmove(row + a, n + (a - (W - p)), (b - a) * 2);
        for (int x = xa; x < min(W - p, xb); x++) row[x] = colK[x] >= 32 ? o[x + q] : dim565(o[x + q], colK[x]);
      }
      // 新页面前沿一道细亮边，看得出是一张“卡片”盖过来
      if (!iosDesktopTransition && p > 1 && p < W - 1) {
        int ex = dragSign > 0 ? p - 1 : W - p;
        if (ex >= xa && ex < xb) row[ex] = 0x4A69;
        int ex2 = ex + (dragSign > 0 ? -1 : 1);
        if (ex2 >= xa && ex2 < xb) row[ex2] = 0x2945;
      }
    }
  } else {
    // 纵向分两遍扫描：先把新页整块一次搬到位，再逐行画旧页。
    // 一遍扫描时新/旧交织逐行写，而逐行 memmove 无法感知跨行重叠：
    // dragSign<0 且 p>H/2 时，第 y 行要读 y-(H-p) 行，那行已被前面的迭代写过 → 残影。
    if (p > 0) {
      if (dragSign > 0) memmove(fb, slideNew + (size_t)(H - p) * W, (size_t)p * W * 2);
      else              memmove(fb + (size_t)(H - p) * W, slideNew, (size_t)p * W * 2);
    }
    // 旧页剩余区：dragSign>0 是 [p,H)，dragSign<0 是 [0,H-p)。p=H 时为空区间。
    const int y0 = dragSign > 0 ? p : 0;
    const int y1 = dragSign > 0 ? H : H - p;
    for (int y = y0; y < y1; y++) {
      int h = chordHalf[y];
      if (!h) continue;
      int xa = max(0, W / 2 - h), xb = min(W, W / 2 + h);
      uint16_t *row = fb + (size_t)y * W;
      int sy = dragSign > 0 ? y - q : y + q;
      if (iosDesktopTransition) {
        memcpy(row + xa, slideOld + (size_t)sy * W + xa, (xb - xa) * 2);
        continue;
      }
      int dist = dragSign > 0 ? y - p : (H - p - 1) - y;
      uint32_t k = k0;
      if (!iosDesktopTransition && p > 0 && dist < SH) k = k * (14 + dist * 18 / SH) / 32;
      const uint16_t *o = slideOld + (size_t)sy * W;
      for (int x = xa; x < xb; x++) row[x] = k >= 32 ? o[x] : dim565(o[x], k);
    }
    // 新页前沿一道细亮边，压在它与旧页的交界上
    if (!iosDesktopTransition && p > 1 && p < H - 1) {
      int edge = dragSign > 0 ? p - 1 : H - p;
      for (int t = 0; t < 2; t++) {
        int y = edge + (dragSign > 0 ? -t : t);
        if (y < 0 || y >= H) continue;
        int h = chordHalf[y];
        if (!h) continue;
        int xa = max(0, W / 2 - h), xb = min(W, W / 2 + h);
        uint16_t *row = fb + (size_t)y * W;
        uint16_t ec = t == 0 ? 0x4A69 : 0x2945;
        for (int x = xa; x < xb; x++) row[x] = ec;
      }
    }
  }
  flushAsync();                                         // 交给刷屏任务输出
  needFlush = false; frameIsMap = false;
  const uint32_t nowUs = micros();
  const uint32_t composeUs = nowUs - composeT0;
  slidePerf.composeUsTotal += composeUs;
  if (composeUs > slidePerf.composeUsMax) slidePerf.composeUsMax = composeUs;
  if (slidePerf.lastComposeUs) {
    const uint32_t gapUs = nowUs - slidePerf.lastComposeUs;
    slidePerf.frameGapUsTotal += gapUs;
    if (gapUs > slidePerf.frameGapUsMax) slidePerf.frameGapUsMax = gapUs;
  }
  slidePerf.lastComposeUs = nowUs;
  if (slidePerf.frames < UINT16_MAX) slidePerf.frames++;
}

// Non-blocking readiness probe: restore the token immediately if the prior frame finished.
bool slideFrameReady() {
  if (!flushDone || xSemaphoreTake(flushDone, 0) != pdTRUE) return false;
  xSemaphoreGive(flushDone);
  return true;
}

// 结束滑动：等最后一帧推完 → 交还合成输出块 → 解锁画布。
// flushDone 必须 take 后立刻 give（与 slideCompose 开头一致），否则空闲令牌被吃掉，
// 后续 flushAsync 会等到 3 秒超时并触发 saveAndRestart。
// flushSrc 也要改回有效块，避免指向已释放的 slideOut。
void slideTeardown() {
  flushWait();
  xSemaphoreGive(flushDone);
  displayEndSlide();
  slideOutBorrowed = nullptr;
  slideAnimActive = false;
  slideFinalQueued = false;
  if (slidePerf.active) {
    const uint32_t composeAvg = slidePerf.frames ? slidePerf.composeUsTotal / slidePerf.frames : 0;
    const uint32_t gapAvg = slidePerf.frames > 1 ? slidePerf.frameGapUsTotal / (slidePerf.frames - 1) : 0;
    const uint32_t flushAvg = slideFlushTaskCount ? slideFlushTaskUsTotal / slideFlushTaskCount : 0;
    LOGI("SLIDE PERF target=%u map=%u style=%u out=%u prepWait=%luus prepCopy=%luus prepBuf=%luus prepDraw=%luus frames=%u composeAvg=%luus composeMax=%luus gapAvg=%luus gapMax=%luus flushAvg=%luus flushMax=%luus flushN=%lu",
         (unsigned)slidePerf.targetPage, (unsigned)slidePerf.targetMap,
         (unsigned)slidePerf.transitionStyle, (unsigned)slidePerf.outputBuffer,
         (unsigned long)slidePerf.prepWaitUs, (unsigned long)slidePerf.prepCopyUs,
         (unsigned long)slidePerf.prepBufferUs, (unsigned long)slidePerf.prepRenderUs,
         (unsigned)slidePerf.frames, (unsigned long)composeAvg, (unsigned long)slidePerf.composeUsMax,
         (unsigned long)gapAvg, (unsigned long)slidePerf.frameGapUsMax,
         (unsigned long)flushAvg, (unsigned long)slideFlushTaskUsMax, (unsigned long)slideFlushTaskCount);
    slidePerf.active = false;
  }
}

// 换页完成
void slideCommit() {
  slideTeardown();                                            // 先交还输出块、解锁画布
  sliding = false; dragging = false;
  page = dragTarget;
  if (page == 1) wxDetail = dragWeatherDetail;
  pageAt = millis();
  // 合成到终点时画布上已经是完整的新页面，不需要再拷贝
  needFlush = true; frameIsMap = false;
  if (page == 4) {
    onWaitScreen = false;                                   // 应用中心：静态页，合成即完成
    AppCenter::resetOnLeave();                              // 清残留选中态
  } else if (page == 5) {
    onWaitScreen = false;                                   // 资源监控：静态页，合成即完成
  } else if (page == 6 || page == 7) {
    onWaitScreen = false;                                   // 行车电脑/驾驶动态：静态应用页
  } else if (page == 8) {
    onWaitScreen = false;                                   // 答案之书：静态应用页
    AnswerBook::onEnter();                                  // 从右滑进入时重置为主界面
  } else if (page == 9) {
    onWaitScreen = false;                                   // 万年历：静态应用页
    Calendar::onEnter();                                    // 右滑进入时回到今天
  } else if (page == 3) {
    onWaitScreen = false;
  } else if (page == 2) {
    onWaitScreen = false; musicDirty = true; pendingEvt = "T,M,Q";
  } else if (page == 1) {
    onWaitScreen = false;
    wxDirty = false;
    if (!wxHave || millis() - wxAt > 15UL * 60 * 1000) { pendingEvt = "T,W"; wxAskAt = millis(); }
  } else {
    if (inNav) navDirty = true;
    else { riderPrevF = -1; riderPrevZ = -2; catForce = true; }
  }
}

// 没换成：回到原页面
void slideCancel() {
  slideTeardown();                                            // 交还输出块、解锁画布
  sliding = false; dragging = false;
  renderPage(page, wxDetail);
  if (page == 3) onWaitScreen = false;
  else if (page == 2) musicDirty = true;
  else if (page == 1) wxDirty = false;
  else if (inNav) navDirty = true;
  else { onWaitScreen = true; catForce = true; }
  needFlush = true;
}

// Progress drag and release frames from the main loop; never spin/wait for a frame here.
void slideAnimationTick() {
  if (!sliding) return;
  const uint32_t now = millis();
  if (slideAnimActive) {
    if (slideFinalQueued) {
      if (!slideFrameReady()) return;
      if (slideAnimCommit) slideCommit(); else slideCancel();
      return;
    }
    if (now - slideLastFrameAt < SLIDE_FRAME_INTERVAL_MS || !slideFrameReady()) return;
    float t = slideAnimDurationMs ? (now - slideAnimStartAt) / (float)slideAnimDurationMs : 1.0f;
    if (t > 1.0f) t = 1.0f;
    float e;
    if (activePageTransitionStyle == 1 && slideAnimCommit) {
      // Desktop transition: carry release velocity into a short acceleration,
      // then ease to a complete stop at the destination page.
      const float distance = fabsf(slideAnimTo - slideAnimFrom);
      float v0 = distance > 0.0f
          ? dragV * slideAnimDurationMs / distance
          : 0.25f;
      if (v0 < 0.25f) v0 = 0.25f;
      if (v0 > 0.65f) v0 = 0.65f;
      e = (v0 - 2.0f) * t * t * t + (3.0f - 2.0f * v0) * t * t + v0 * t;
      if (e < 0.0f) e = 0.0f;
      if (e > 1.0f) e = 1.0f;
    } else {
      e = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); // existing ease-out
    }
    slideCompose((int)(slideAnimFrom + (slideAnimTo - slideAnimFrom) * e));
    slideLastFrameAt = now;
    if (t >= 1.0f) slideFinalQueued = true;
    return;
  }
  if (dragging && now - slideLastFrameAt >= SLIDE_FRAME_INTERVAL_MS && slideFrameReady()) {
    slideCompose((int)dragP); // touchPoll coalesces naturally: use the newest sampled position
    slideLastFrameAt = now;
  }
}

// 触摸向量统一换算：先修正芯片坐标的镜像，再按刷屏的逆旋转映射到画布。
// 位移和相对屏幕中心的点都使用这一个函数，避免旋转后点按与手势方向不一致。
void touchVectorToCanvas(float &dx, float &dy) {
  if (TOUCH_FLIP_X) dx = -dx;
  if (TOUCH_FLIP_Y) dy = -dy;
  float ox = dx, oy = dy;
  if (rotFree) { dx = ox * rotCosF + oy * rotSinF; dy = -ox * rotSinF + oy * rotCosF; }
  else if (screenRot == 1) { dx = oy; dy = -ox; }
  else if (screenRot == 2) { dx = -ox; dy = -oy; }
  else if (screenRot == 3) { dx = -oy; dy = ox; }
}

// 手指在拖：(dx, dy) = 从按下到现在的位移
void dragMove(int dx, int dy, unsigned long now) {
  float vx = dx, vy = dy;
  touchVectorToCanvas(vx, vy);
  dx = (int)lroundf(vx); dy = (int)lroundf(vy);
  const bool havePrevious = dragSampleValid;
  const int previousX = dragSampleX, previousY = dragSampleY;
  const float sampleDt = havePrevious ? (float)(now - dragSampleAt) : 0.0f;
  dragSampleX = dx; dragSampleY = dy; dragSampleAt = now; dragSampleValid = true;
  bool justStarted = false;
  if (!dragging) {
    int threshold = page == 2 ? 36 : DRAG_START;
    if (abs(dx) < threshold && abs(dy) < threshold) return;
    dragHoriz = abs(dx) >= abs(dy);
    int d = dragHoriz ? dx : dy;
    dragSign = d > 0 ? 1 : -1;
    const auto next = FixedPageLayout::move(page, wxDetail, dragHoriz, dragSign);
    if (!next.allowed) {
      static unsigned long denyLogAt = 0;
      if (now - denyLogAt > 800) { denyLogAt = now; LOGI("DRAG deny p=%d h=%d dx=%d dy=%d", page, (int)dragHoriz, dx, dy); }
      return;
    }
    dragTarget = next.page; dragWeatherDetail = next.detail;
    if (!slidePrepare(dragTarget, dragWeatherDetail)) {
      LOGE("DRAG prep fail p=%d->%d fbBuf1=%d", page, dragTarget, (int)(fbBuf[1] != nullptr));
      return;
    }
    dragging = true;
    dragP = 0; dragV = 0; dragT = now;
    justStarted = true;
    slideLastFrameAt = now - SLIDE_FRAME_INTERVAL_MS;
  }
  float p = (dragHoriz ? dx : dy) * dragSign;
  if (p < 0) p = 0;
  const int full = dragHoriz ? LCD_WIDTH : LCD_HEIGHT;
  if (p > full) p = full;
  float dt = now - dragT;
  if (justStarted) {
    // Include the sample that crossed the drag threshold; slidePrepare may block for tens of ms,
    // and the old initialization discarded this first (often fastest) movement sample.
    const int previousAxis = dragHoriz ? previousX : previousY;
    const float previousP = havePrevious ? max(0.0f, (float)previousAxis * dragSign) : 0.0f;
    dragV = sampleDt > 0 ? (p - previousP) / sampleDt : 0.0f;
  } else if (dt > 0) {
    dragV = dragV * 0.5f + ((p - dragP) / dt) * 0.5f;
  }
  dragP = p; dragT = now;
}

// 松手：拖过 30% 或者往前甩出去 → 顺势滑完；否则弹回
void dragEnd() {
  if (!dragging) return;
  int full = dragHoriz ? LCD_WIDTH : LCD_HEIGHT;
  bool go = dragP > full * 0.3f || (dragV > 0.35f && dragP > 24);
  if (dragV < -0.35f) go = false;                       // 往回甩：取消
  LOGD("DRAG settle from=%d to=%d axis=%c sign=%d p=%.1f v=%.3f commit=%d",
       page, dragTarget, dragHoriz ? 'H' : 'V', dragSign, dragP, dragV, (int)go);
  float target = go ? full : 0;
  float left = fabsf(target - dragP);
  int ms = 140 + (int)(260 * left / full);
  if (go && dragV > 0.5f) ms = max(140, (int)(ms * 0.75f));   // 甩得快就滑得快
  slideAnimFrom = dragP;
  slideAnimTo = target;
  slideAnimStartAt = millis();
  slideAnimDurationMs = (uint32_t)ms;
  slideAnimCommit = go;
  slideAnimActive = true;
  slideFinalQueued = false;
  dragging = false;
  slideLastFrameAt = slideAnimStartAt - SLIDE_FRAME_INTERVAL_MS;
}

// 来电等情况：直接放弃拖动
void dragAbort() {
  if (!dragging && !sliding) {                // 非滑动路径：只保证不留锁
    displayUnlockCanvas();
    return;
  }
  slideTeardown();                            // 等推完、还输出块、解锁画布
  sliding = false; dragging = false;
  if (page == 3) onWaitScreen = false;
  else if (page == 2) musicDirty = true; else if (page == 1) wxDirty = true; else if (inNav) navDirty = true;
}

// 将触摸点换算到画布坐标，按钮使用较大的点按范围。
void gInstrumentTap(int x,int y) {
  antiBurnTouchCompensate(x,y);
  float dx=x-CX,dy=y-CX;touchVectorToCanvas(dx,dy);x=lroundf(CX+dx);y=lroundf(CX+dy);
  if(y<360||y>414)return;
  if(x<CX)gScaleIndex=(gScaleIndex+1)%3;else gOutput.clear();
  drawGInstrument();
}

int musicButtonAt(int x, int y) {
  antiBurnTouchCompensate(x,y);
  float dx = x - CX, dy = y - CX;
  touchVectorToCanvas(dx, dy);
  x = lroundf(CX + dx); y = lroundf(CX + dy);
  for (int i = 0; i < 3; i++) {
    int bx = CX + (i - 1) * 100;
    if ((x - bx) * (x - bx) + (y - 335) * (y - 335) <= 49 * 49) return i;
  }
  return -1;
}

void musicTap(int x, int y) {
  if (dragging || page != 2 || callOn || pairOn || !bleConnected || !bleAuthed) return;
  int button = musicButtonAt(x, y);
  if (hidMusicMode) {
    if (button < 0) return;
    bool hidReady = hidMediaReady();
    if (!hidReady && !appleMedia.controlReady(button)) { musicAck = 7; musicAckUntil = millis() + 2500; musicDirty = true; return; }
    if (hidTapAt && millis() - hidTapAt < 120) return;
    hidTapAt = millis();
    if (!hidReady) {
      musicAck = appleMedia.control(button) ? 11 : 10; musicAckUntil = millis() + 2500; musicDirty = true; return;
    }
    if (!hidPulses.enqueue(button)) { musicAck = 8; musicAckUntil = millis() + 2500; musicDirty = true; }
    return; // no T,M,P/T/N: do not also control Apple Music through the App
  }
  if (button < 0 || !musicHave) {
    pendingEvt = String("T,M,H,") + x + "," + y + "," + button;
    return;
  }
  pendingEvt = String("T,M,") + (button == 0 ? "P" : button == 1 ? "T" : "N") + "," + x + "," + y + "," + button;
  musicAck = 1; musicAckUntil = millis() + 2500; musicDirty = true;
}

// 固定页面不因导航距离自动跳转；音乐回执照常刷新。
void musicTick() {
  if (musicAckUntil && (long)(millis() - musicAckUntil) >= 0) {
    if (musicAck == 1) { musicAck = 4; musicAckUntil = millis() + 2500; }
    else { musicAck = 0; musicAckUntil = 0; }
    musicDirty = true;
  }
  if (page != 2 || callOn || pairOn || sliding) return;
  if (musicDirty) { musicDirty = false; drawMusic(); }
}

// 天气列共享请求和数据；保持用户手动选中的页面。
void weatherTick() {
  if (page != 1 || callOn || pairOn || sliding) return;
  // PLAN-074/T-097：天气请求全部改由 App 侧主动推送，固件不再轮询 T,W；此处只保留数据到达后的绘制。
  // 用户主动滑到天气页的即时请求在 slideFinish 处保留（见 PLAN-074 §5）。
  if (wxDirty) { wxDirty = false; drawWeather(); }
}

void drawStaleOverlay() {
  drawRedRing();
  printCentered("NO DATA", CX, 412, 3, C_RED);
  needFlush = true;
}
