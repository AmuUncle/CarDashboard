#pragma once
// 触摸初始化与来电页面。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
// ================= v5.1 来电显示 =================
// 手机来电时整屏显示：上面 “INCOMING CALL”，中间绿色电话图标带往外扩散的波纹，下面是名字（手机渲染好的
// 文字图片，图片栏 2）和号码；接听或挂断后回到原来的画面（地图 / 大箭头 / 首页）
bool callOn = false;
String callNum = "";
unsigned long callAt = 0, callSeenAt = 0;

// v5.2 触屏接电话：按住任意位置 HOLD_MS 毫秒 → 发 "T,A" 给手机（v6.9 800 → 200）
#define HOLD_MS 200
TouchDrvCST92xx touch;
bool touchOK = false;
unsigned long touchHoldAt = 0, touchLastSeen = 0;
float touchHold = 0;                 // 0~1 按住的进度
bool callAnswerSent = false;
unsigned long callAnswerAt = 0;
String pendingProf = "";             // v5.8 分步用时
String pendingEvt = "";              // 待发给手机的触摸事件

// v5.3 触摸芯片一有动静就拉低中断脚；平时只看这个标记，不用一直读 I2C
volatile bool touchIrq = false;
void IRAM_ATTR onTouchIrq() { touchIrq = true; }

void touchInit() {
  touch.setPins(TP_RESET, TP_INT);
  touchOK = touch.begin(Wire, 0x5A, IIC_SDA, IIC_SCL);
  // 1.75C 官方 BSP: swap_xy=0, mirror_x=1, mirror_y=1（CST9217 圆屏安装方向）
  if (touchOK) touch.setMirrorXY(true, true);
  if (touchOK) LOGI("touch ok"); else LOGE("touch not found");
  if (touchOK) attachInterrupt(TP_INT, onTouchIrq, FALLING);   // v5.3
}

bool touchDown = false;
int16_t touchX0 = 0, touchY0 = 0, touchX1 = 0, touchY1 = 0;
void dragMove(int dx, int dy, unsigned long now);   // v5.5 跟手换页
void dragTouchBegin();
extern bool dragging;   // 定义在 PageNavigation.h（本文件之后才被包含）
int musicButtonAt(int x, int y);
void musicTap(int x, int y);
void gInstrumentTap(int x,int y);
void dragEnd();
void dragAbort();
void touchVectorToCanvas(float &dx, float &dy);
namespace AppCenter {
  inline void tap(int x, int y);
  inline void setSelected(int x, int y);
  inline void clearSelection();
}  // 完整定义在 AppCenter.h
namespace TripComputer { inline void tap(int x, int y); }  // 完整定义在 TripComputer.h（清零区点按）
namespace AnswerBook { inline void tap(int x, int y); }    // 完整定义在 AnswerBook.h（轻触翻页）
namespace Calendar { inline void tap(int x, int y); }      // 完整定义在 Calendar.h（翻月/选日）

// 读触摸：按下 → 报坐标；来电时按住够久 → 接听；拖动 → 跟手换页（v5.5）
// 手指离开超过 0.15 秒才算松开（防止读数偶尔丢一下）
void touchPoll() {
  static unsigned long lastPoll = 0;
  static bool pickerOpenedThisTouch = false;
  static bool pickerSwipeHandled = false;
  unsigned long now = millis();
  if (!touchOK) return;
  if (!touchIrq && !touchDown && !callOn && !deviceControls.touchBlocked) return;
  if (now - lastPoll < 12) return;
  lastPoll = now;
  touchIrq = false;
  if (callAnswerSent && now - callAnswerAt > 4000) callAnswerSent = false;   // 4 秒还在响：允许再按一次
  int16_t x[5] = {0}, y[5] = {0};
  uint8_t n = touch.getPoint(x, y, 1);
  if (!controlTouchGate(n > 0, now)) return;
  if (n > 0) {
    if (!touchDown) {
      touchDown = true;
      pickerOpenedThisTouch = false;
      pickerSwipeHandled = false;
      touchHoldAt = now;
      touchX0 = touchX1 = x[0]; touchY0 = touchY1 = y[0];
      dragTouchBegin();
      pendingEvt = "T,P," + String(x[0]) + "," + String(y[0]);
      if (page == 2 && !callOn && !pairOn) { musicPressed = musicButtonAt(x[0], y[0]); musicDirty = true; }
      if (page == 4 && !callOn && !pairOn) AppCenter::setSelected(x[0], y[0]);  // 应用中心：按住缩小图标
      if (fxOn && !callOn) { stopArriveFx(); touchEat = true; }          // v7.1 点一下结束到达特效
    }
    touchX1 = x[0]; touchY1 = y[0];
    touchLastSeen = now;
    if (!dialPickerActive && !sysMenuOn && page == 0 && !inNav && !callOn && !pairOn && !touchEat && !fxOn &&
        !sliding && uint32_t(now - touchHoldAt) >= 650 &&
        abs(touchX1 - touchX0) < 12 && abs(touchY1 - touchY0) < 12) {
      dialPickerOpen();
      pickerOpenedThisTouch = dialPickerActive;
      if (pickerOpenedThisTouch) dragAbort();
    }
    if (dialPickerActive) {
      if (!pickerOpenedThisTouch && !pickerSwipeHandled) {
        float dx = touchX1 - touchX0, dy = touchY1 - touchY0;
        touchVectorToCanvas(dx, dy);
        if (fabsf(dx) >= 44 && fabsf(dx) > fabsf(dy)) {
          dialPickerStep(dx < 0 ? 1 : -1);
          pickerSwipeHandled = true;
        }
      }
    } else if (callOn || pairOn || touchEat || fxOn || cruiseExitConfirm || sysMenuOn) dragAbort();
    else {
      // 应用中心：手指在图标间移动时跟随更新缩小项（滑动换页时由 setSelected 内部忽略）
      if (page == 4 && !dragging) AppCenter::setSelected(touchX1, touchY1);
      dragMove(touchX1 - touchX0, touchY1 - touchY0, now);
    }
  } else if (touchDown && now - touchLastSeen > 80) {
    // 触摸诊断（$LOG,2 可见）：hold=按下到松开，gap=最后一次读到触点到松开的间隔。
    // 若按住很久 gap 也很大，说明手指还在屏上却读不到点。
    LOGD("TOUCH up p=%d a=(%d,%d) b=(%d,%d) hold=%lu gap=%lu",
         page, touchX0, touchY0, touchX1, touchY1,
         (unsigned long)(now - touchHoldAt), (unsigned long)(now - touchLastSeen));
    touchDown = false;
    touchHoldAt = 0;
    if (page == 4) AppCenter::clearSelection();            // 应用中心：松手还原图标
    // PLAN-076/T-099：电源键长按系统菜单的触摸命中（松手时判定，优先级高于其它弹层）。
    if (sysMenuOn) {
      const bool still = abs(touchX1 - touchX0) < 36 && abs(touchY1 - touchY0) < 36;
      if (still) {
        // 屏幕 X/Y 双向翻转 + 可选旋转：原始触摸坐标 → 画布坐标（同 cruiseExitConfirm/musicButtonAt）。
        int hx = touchX0, hy = touchY0;
        antiBurnTouchCompensate(hx, hy);
        float cdx = hx - CX, cdy = hy - CX;
        touchVectorToCanvas(cdx, cdy);
        hx = lroundf(CX + cdx); hy = lroundf(CX + cdy);
        sysMenuTap(hx, hy);
      }
      dragAbort();                                      // 菜单期间禁止换页
    } else if (cruiseExitConfirm) {
      const bool still = abs(touchX1 - touchX0) < 36 && abs(touchY1 - touchY0) < 36;
      if (still) {
        // T-093 修复：触摸芯片原始坐标 → 画布坐标。屏幕 X/Y 双向翻转(TOUCH_FLIP_X/Y=1)
        // + 可选旋转，必须与 musicButtonAt/gInstrumentTap 用同一转换；否则原始 y 与画布 y
        // 相反，点确认按钮永远落不进命中区（点了没反应）。
        // 命中区用 DeviceContext.h 的 CE_BTN_*/CE_CARD_* 宏，与绘制共用同一组坐标。
        int hx = touchX0, hy = touchY0;
        antiBurnTouchCompensate(hx, hy);
        float cdx = hx - CX, cdy = hy - CX;
        touchVectorToCanvas(cdx, cdy);
        hx = lroundf(CX + cdx); hy = lroundf(CX + cdy);
        const bool inConf = hx >= CE_BTN_X0 && hx <= CE_BTN_X0 + CE_BTN_W &&
                            hy >= CE_BTN_Y0 && hy <= CE_BTN_Y0 + CE_BTN_H;
        const bool inCard = hx >= CE_CARD_X0 && hx <= CE_CARD_X0 + CE_CARD_W &&
                            hy >= CE_CARD_Y0 && hy <= CE_CARD_Y0 + CE_CARD_H;
        if (inConf) {
          cruiseExitConfirm = false;
          cruiseExit();                                   // 唯一确认按钮：完整退出 + T,CE 同步
        } else if (!inCard) {
          cruiseExitConfirm = false;                      // 点卡片外遮罩区域 → 取消
          needFlush = true;
        }
        // 点卡片内非按钮区（标题/说明/图标）不响应，防误关
      }
      dragAbort();                                        // 弹层期间禁止换页
    } else if (dialPickerActive) {
      if (!pickerOpenedThisTouch && !pickerSwipeHandled &&
          abs(touchX1 - touchX0) < 36 && abs(touchY1 - touchY0) < 36) {
        dialPickerClose(true);
      }
      dragAbort();
    } else if (callOn || pairOn || touchEat || fxOn) dragAbort();
    else {
      // 用松手瞬间的 page 快照分发：AppCenter::tap 会在同一次事件里切到 app 页，
      // 若继续按新 page 判断，进答案之书的同一点击会被二次分发成"翻页"（一进去就翻页中）。
      const int tapPage = page;
      const bool tapStill = abs(touchX1 - touchX0) < 36 && abs(touchY1 - touchY0) < 36;
      if (tapPage == 2 && tapStill) musicTap(touchX0, touchY0);
      else if (tapPage == 3 && tapStill) gInstrumentTap(touchX0, touchY0);
      else if (tapPage == 1 && tapStill) weatherTap();
      else if (tapPage == 4 && tapStill) AppCenter::tap(touchX0, touchY0);
      else if (tapPage == 6 && tapStill) TripComputer::tap(touchX0, touchY0);
      else if (tapPage == 8 && tapStill) AnswerBook::tap(touchX0, touchY0);
      else if (tapPage == 9 && tapStill) Calendar::tap(touchX0, touchY0);
      dragEnd();
    }
    pickerOpenedThisTouch = false;
    pickerSwipeHandled = false;
    touchEat = false;
    if (musicPressed >= 0) { musicPressed = -1; musicDirty = true; }
  }
  // 来电：按住不动才算（滑动不算）
  bool still = abs(touchX1 - touchX0) < 60 && abs(touchY1 - touchY0) < 60;
  touchHold = (callOn && touchDown && still) ? min(1.0f, (now - touchHoldAt) / (float)HOLD_MS) : 0;
  if (touchHold >= 1 && !callAnswerSent) {
    callAnswerSent = true;
    callAnswerAt = now;
    touchHold = 0;
    pendingEvt = "T,A";
  }
}

// 电话听筒：一段拱形的圆点串当手柄，两头各一个大点当听筒和话筒，整体斜过来（常见的电话图标）
void drawHandset(float cx, float cy, float r, uint16_t c) {
  const float ROT = -35 * PI / 180, cr = cosf(ROT), sr = sinf(ROT);
  auto dot = [&](float x, float y, float rr) {
    aaDisc(cx + x * cr - y * sr, cy + x * sr + y * cr, rr, c);
  };
  for (int a = 25; a <= 155; a += 5) {
    float rad = a * PI / 180;
    dot(cosf(rad) * r, -sinf(rad) * r * 0.55f + r * 0.25f, r * 0.22f);
  }
  for (int k = 0; k < 2; k++) {
    float rad = (k ? 155 : 25) * PI / 180;
    dot(cosf(rad) * r + (k ? -1 : 1) * r * 0.04f, -sinf(rad) * r * 0.55f + r * 0.25f + r * 0.21f, r * 0.32f);
  }
}

void drawCallScreen() {
  onWaitScreen = false;
  frameIsMap = false;
  gfx->fillScreen(C_BLACK);
  unsigned long t = millis() - callAt;
  const float icy = 168;
  // 往外扩散的两圈波纹
  for (int k = 0; k < 2; k++) {
    float ph = fmodf(t / 1400.0f + k * 0.5f, 1.0f);
    float r = 52 + ph * 110;
    uint16_t c = blend565(C_GREEN, C_BLACK, (int)(ph * 255));
    for (int w = 0; w < 3; w++) gfx->drawCircle(CX, (int)icy, (int)r + w, c);
  }
  aaDisc(CX, icy, 50, 0x2DC6);
  aaDisc(CX, icy, 46, C_GREEN);
  // 听筒轻轻左右晃
  float wob = ((t / 120) % 4 < 2) ? -2.5f : 2.5f;
  drawHandset(CX + wob, icy, 26, C_WHITE);
  printCentered("INCOMING CALL", CX, 58, 2, C_GREEN);
  bool hasName = imgs[2].show && imgs[2].showW > 0;
  if (hasName) {
    drawTextImg(2, 252, 0xFF);
    if (callNum.length()) printCentered(callNum, CX, 318, 2, C_GREY);
  } else if (callNum.length()) {
    printCentered(callNum, CX, 262, callNum.length() > 12 ? 3 : 4, C_WHITE);
  } else {
    printCentered("UNKNOWN", CX, 262, 4, C_WHITE);
  }
  // v5.2 触屏接听提示；按住时绿圈外面一圈白点从正上方顺时针走满
  // PLAN-054：ANCS 来源的来电隐藏接听提示（iOS 不允许第三方配件代接），只做提醒。
  if (touchOK && !callFromAncs) {
    if (callAnswerSent) printCentered("ANSWERING...", CX, 392, 2, C_GREEN);
    else printCentered("TAP & HOLD", CX, 392, 2, C_GREY);      // v6.9
    if (touchHold > 0 && !callAnswerSent) {
      int steps = (int)(touchHold * 72);
      for (int k = 0; k <= steps; k++) {
        float a = k * 5 * PI / 180;
        aaDisc(CX + sinf(a) * 64, icy - cosf(a) * 64, 4, C_WHITE);
      }
    }
  } else if (callFromAncs) {
    printCentered("INCOMING CALL", CX, 392, 2, C_GREY);        // 仅提醒，不可接听
  }
  needFlush = true;
}
