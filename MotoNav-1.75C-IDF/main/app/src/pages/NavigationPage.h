#pragma once
// 进度环动画和导航页面。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
#include "../../TurnRingMotion.h"
#include "../ui/Painter.h"
TurnRingMotion turnRingMotion;
uint32_t ringAnimationDrawAt = 0;
void updateRingTarget() {
  bool hasRing = (navDir != "S") && navDist <= STAGE_FAR_M;
  float target = hasRing ? (float)(STAGE_FAR_M - navDist) / STAGE_FAR_M : 0;
  const uint32_t now = millis();
  turnRingMotion.update(ringShown, target, navDir != ringDir || !ringActive || !hasRing, now);
  ringShown = turnRingMotion.value(now);
  ringTarget = target;
  ringActive = hasRing;
  ringDir = navDir;
}

void animateRing() {
  if (!inNav || !ringActive || staleShown || rerouteAt) return;
  const uint32_t now = millis();
  if (now - ringAnimationDrawAt < 33) return;
  ringAnimationDrawAt = now;
  const float next = turnRingMotion.value(now);
  if (next == ringShown) return;
  ringShown = next;
  navDirty = true;
}

// T-047：预警/路名共用胶囊，绘制层记录当前显示源；源切换时复位滚动，避免沿用上一条的 offset/loopW。
static bool cruiseShownWarn = false;

// PLAN-041：新路名到达后从头显示并停留；滚动状态由绘制层按实际像素宽决定。
void cruiseRoadResetScroll() {
  cruiseRoadOffset = 0;
  cruiseRoadScrolling = false;
  cruiseRoadHoldUntil = millis() + 1000;
  cruiseRoadScrollAt = 0;
}
void cruiseRoadTick() {
  if (!cruiseOn || page != 0 || deviceControls.asleep || !cruiseRoadScrolling) return;
  const uint32_t now = millis();
  if (now < cruiseRoadHoldUntil || now - cruiseRoadScrollAt < 100) return;
  cruiseRoadScrollAt = now;
  cruiseRoadOffset += 2;                                  // 20px/s
  navDirty = true;
}

// PLAN-042 共用：在指定胶囊内画一行文本（固定 0.72 字号，超宽则胶囊内跑马灯）。
// x/y/w/h 为传入的胶囊上限矩形，中心锚点固定；T-054：短文本时胶囊按实际字宽收紧（左右各留 10px），
// 超宽滚动时维持传入尺寸。两布局共用滚动状态（同一时刻只画一个，不冲突）；text 应已 cnTextCap 截取。
static void drawCruisePillText(const char *text, uint16_t color, uint16_t fill,
                               int pillX, int pillY, int pillW, int pillH, const float scale = 0.72f) {
  const int rawW = text[0] ? cnTextWidth(cn24, text) : 0;
  const int tw = (int)(rawW * scale + 0.5f);
  const int avail = pillW - 20;                        // 传入尺寸的内区可用宽（左右各留 10px）
  const bool scroll = tw > avail;                      // 超出上限才滚动

  // 短文本：胶囊收紧到 tw+20，中心与传入矩形一致；滚动或空文本维持传入尺寸。
  int bx = pillX, bw = pillW;
  if (text[0] && !scroll) {
    bw = tw + 20;
    if (bw > pillW) bw = pillW;                        // 安全钳制（理论上不会触发）
    bx = pillX + (pillW - bw) / 2;
  }
  const int rad = min(12, min(bw, pillH) / 2);         // 窄胶囊时圆角不超过半宽，避免异常
  gfx->fillRoundRect(bx, pillY, bw, pillH, rad, fill);
  gfx->drawRoundRect(bx, pillY, bw, pillH, rad, 0x1470);
  if (!text[0]) return;

  const int lineH = (int)(cn24.line * scale + 0.5f);
  const int ty = pillY + (pillH - lineH) / 2 + 1;      // 纵向居中
  if (!scroll) {
    cruiseRoadScrolling = false;
    cnText(cn24, text, bx + bw / 2, ty, color, 1, scale);
  } else {
    cruiseRoadScrolling = true;
    const int clipX0 = bx + 6, clipX1 = bx + bw - 6;   // 胶囊内区，避开圆角
    const int clipY0 = pillY + 4, clipY1 = pillY + pillH - 4;
    const int loopW = tw + 16;                         // 尾部留白，避免首尾粘在一起
    if (cruiseRoadOffset > loopW) {
      cruiseRoadOffset = 0;
      cruiseRoadHoldUntil = millis() + 600;
    }
    const int drawX = clipX0 - cruiseRoadOffset;
    // T-050：必须显式传 align=0 / scale=0.72，否则走 cnTextWindow 默认 scale=1.0，字放大且偏下。
    cnTextWindow(cn24, text, drawX, ty, color, clipX0, clipY0, clipX1, clipY1, 0, scale);
    cnTextWindow(cn24, text, drawX + loopW, ty, color, clipX0, clipY0, clipX1, clipY1, 0, scale);
  }
}

// T-053 layout 1 专用：灵动岛风格顶部预警面板（不复用 drawCruisePillText 的黄底胶囊）。
// 近黑悬浮胶囊 + 左侧红色警示三角（含白色感叹号）+ 白色文字；过长时在胶囊内跑马灯。
// 沿用全局滚动状态（cruiseRoadOffset 等）：同一时刻只画一个面板，不冲突；showWarn 切换处已复位。
static void drawCruiseWarnIsland(const char *text) {
  const int ix = CX - 120, iy = 42, iw = 240, ih = 46;
  gfx->fillRoundRect(ix, iy, iw, ih, 14, RGB565(16, 18, 22));   // 近黑悬浮底
  gfx->drawRoundRect(ix, iy, iw, ih, 14, RGB565(70, 74, 82));   // 细灰边，模拟灵动岛边缘反光

  // 左侧红色警示三角 + 白色感叹号（三角顶点朝上）
  const int ax = ix + 26;                                        // 三角水平中心
  gfx->fillTriangle(ax, iy + 12, ax - 12, iy + 34, ax + 12, iy + 34, C_SIGNRED);
  gfx->fillRect(ax - 1, iy + 18, 2, 9, C_WHITE);                 // 感叹号竖
  gfx->fillRect(ax - 1, iy + 29, 2, 2, C_WHITE);                 // 感叹号点

  if (!text[0]) return;
  const float scale = 0.72f;
  const int clipX0 = ix + 48, clipX1 = ix + iw - 10;             // 文字区避开左侧图标
  const int clipY0 = iy + 4, clipY1 = iy + ih - 4;
  const int avail = clipX1 - clipX0 - 2;
  const int rawW = cnTextWidth(cn24, text);
  const int tw = (int)(rawW * scale + 0.5f);
  const int lineH = (int)(cn24.line * scale + 0.5f);
  const int ty = iy + (ih - lineH) / 2 + 1;                      // 纵向居中
  if (tw <= avail) {
    cruiseRoadScrolling = false;
    cnText(cn24, text, clipX0, ty, C_WHITE, 0, scale);           // 短文本左对齐紧挨图标
  } else {
    cruiseRoadScrolling = true;
    const int loopW = tw + 16;                                   // 尾部留白，首尾不粘连
    if (cruiseRoadOffset > loopW) {
      cruiseRoadOffset = 0;
      cruiseRoadHoldUntil = millis() + 600;
    }
    const int drawX = clipX0 - cruiseRoadOffset;
    cnTextWindow(cn24, text, drawX, ty, C_WHITE, clipX0, clipY0, clipX1, clipY1, 0, scale);
    cnTextWindow(cn24, text, drawX + loopW, ty, C_WHITE, clipX0, clipY0, clipX1, clipY1, 0, scale);
  }
}

// PLAN-072/T-095：巡航天气小卡片（图标+温度），两套布局共用、位置统一在右侧中部。
// 数据来自 WeatherPage.h 的全局 wxHave/wxIcon/wxTemp（iOS #W 命令，约10分钟一更），零协议改动。
// 卡片中心 (380,233) 100×56，四角距圆心 max≈199<233；与两布局车速/限速/路名/里程区间均不重叠。
// 每帧全清重绘，wxHave=false 时不画（无数据不留空框），符合禁局部擦除铁律。
static void drawCruiseWeather() {
  if (!wxHave) return;
  const int sx = 380, sy = 293, w = 100, h = 56;
  ui::Painter painter(gfx);
  // 半透明深色背景（PLAN-073/T-096 改用 Painter 通用 API）：alpha=140≈55% 深色，调透明度只改末参数。
  const int r = 6;
  painter.fillRoundRectCenter(sx, sy, w, h, r, RGB565(16, 17, 19), 140);
  painter.roundRectCenter(sx, sy, w, h, r, RGB565(60, 60, 60));   // 边框保留实色勾勒轮廓
  // 图标偏左（s≈16 即半宽），垂直居中；drawWxIcon 内部按 id 画 12 种天气图形。
  drawWxIcon(wxIcon, sx - 22, sy, 16);
  // 温度偏右：小字号整数 + 手绘度数小圈（不用 drawTemp(size=8)，那是天气页大字号）。
  // printCentered 的 y 是字顶；size=2 字高≈14，ty 取 sy-7 令文字垂直居中；度数圈贴右上角（oy=ty+3，同天气页）。
  const String t = String(wxTemp);
  const int tx = sx + 18, ty = sy - 7;
  printCentered(t, tx, ty, 2, C_WHITE);
  const float ox = tx - 2 + t.length() * 6 + 3, oy = ty + 3;
  for (int a = 0; a < 360; a += 30)
    aaDisc(ox + cosf(a * PI / 180) * 2.6f, oy + sinf(a * PI / 180) * 2.6f, 0.9f, C_WHITE);
}

// PLAN-042 layout 0：现有布局，行为保持不变。
// 车速 + 顶部居中的限速牌；底部胶囊 warn 优先、否则路名。
static void drawCruiseLayout0(bool over) {
  drawSpeedBlockCruiseDashboard(over);


  char roadFit[CRUISE_ROAD_MAX] = {0};
  const bool showWarn = cruiseWarnTxt[0] != 0;
  const uint16_t colorText = showWarn ? RGB565(0, 0, 0) : C_WHITE;
  if (showWarn != cruiseShownWarn) { cruiseShownWarn = showWarn; cruiseRoadResetScroll(); }
  if (showWarn) cnTextCap(cn24, cruiseWarnTxt, roadFit, sizeof(roadFit));
  else if (cruiseRoadTxt[0]) cnTextCap(cn24, cruiseRoadTxt, roadFit, sizeof(roadFit));
  const uint16_t fill = showWarn ? RGB565(232, 192, 24) : RGB565(36, 78, 153);
  drawCruisePillText(roadFit, colorText, fill, CX - 85, 390, 170, 34);


    // 底部巡航里程 · 时长（纯 ASCII 数字 + cnText 中文标签）
  if (cruiseDistM > 0 || cruiseDurS > 0) {
    const float scale = 0.82f;

    ui::Painter painter(gfx);

    const int lineH = (int)(cn24.line * scale + 0.5f);

    const int w = 100;
    const int h = 60;
    
    // 中点
    const int sx = 80;
    const int sy = CY;
    painter.fillRoundRectCenter(sx, sy, w, h, 6, RGB565(22, 99, 254));
    painter.roundRectCenter(sx, sy, w - 10, h - 10, 6, RGB565(251, 251, 251));

    char buf[48];
    const int km = cruiseDistM / 1000, mins = cruiseDurS / 60;
    snprintf(buf, sizeof(buf), "%d.%dkm", km, (cruiseDistM % 1000) / 100);
    painter.cnTextVisualCenter(cn24, buf, sx, sy - h / 4.0f + 5, RGB565(255, 255, 255), scale);

    snprintf(buf, sizeof(buf), "%dmin", mins);
    painter.cnTextVisualCenter(cn24, buf, sx, sy + h / 4.0f - 5, RGB565(255, 255, 255), scale);
  }
  drawCruiseWeather();                                 // PLAN-072/T-095：右侧中部天气卡片
}

// PLAN-042 layout 1：示意图布局。
// 路名顶部居中；车速原位；限速右上圆形边缘；底部里程；前方提示在顶部弹出、盖住路名。
static void drawCruiseLayout1(bool over) {
  drawCruiseSpeedNumber(over);                         // 车速原位 CX/150
  drawCruiseCamSign(over, CX + 180, CY - 80);                    // 限速移到右上圆形边缘

  // 底部巡航里程 · 时长（纯 ASCII 数字 + cnText 中文标签）
  if (cruiseDistM > 0 || cruiseDurS > 0) {
    const float scale = 0.82f;
    char buf[48];
    const int km = cruiseDistM / 1000, mins = cruiseDurS / 60;
    snprintf(buf, sizeof(buf), "%d.%dkm · %dmin", km, (cruiseDistM % 1000) / 100, mins);

    ui::Painter painter(gfx);

    const int lineH = (int)(cn24.line * scale + 0.5f);
    const int sx = CX;
    const int sy = 420 + (36 - lineH) / 2 + 1;
    painter.fillRoundRectCenter(sx, sy, 180, 36, 6, RGB565(16, 17, 19));
    painter.roundRectCenter(sx, sy, 180, 36, 6, RGB565(60, 60, 60));
    painter.cnTextVisualCenter(cn24, buf, sx, sy, RGB565(255, 255, 255), scale);
  }

  char roadFit[CRUISE_ROAD_MAX] = {0};
  if (cruiseRoadTxt[0]) {
    cnTextCap(cn24, cruiseRoadTxt, roadFit, sizeof(roadFit));
    drawCruisePillText(roadFit, C_WHITE, RGB565(36, 78, 153), CX - 95, 46, 190, 38);  // 顶部路名
  }

  // 前方设施预警：非空时在顶部弹出灵动岛面板（黑底 + 红色警示三角），盖住下方路名；清空后靠全清重绘自动恢复。
  const bool showWarn = cruiseWarnTxt[0] != 0;
  if (showWarn != cruiseShownWarn) { cruiseShownWarn = showWarn; cruiseRoadResetScroll(); }
  if (showWarn) {
    char warnFit[CRUISE_ROAD_MAX] = {0};
    cnTextCap(cn24, cruiseWarnTxt, warnFit, sizeof(warnFit));
    drawCruiseWarnIsland(warnFit);
  }
  drawCruiseWeather();                                 // PLAN-072/T-095：右侧中部天气卡片
}

// PLAN-070/T-093：板端退出巡航的确认弹层（BOOT 短按触发，单个大确认按钮）。
// 全屏半透明遮罩 + 居中卡片 + 警示图标 + 标题/说明 + 一个大号「确认退出」按钮。
// 绘制与命中(IncomingCall.h)共用 DeviceContext.h 的 CE_CARD_*/CE_BTN_* 宏，调位置只改宏一处。
void drawCruiseExitDialog() {
  // 全屏压暗：直接逐像素 blend（dimRect 的 r=0 无法画实心矩形），非擦除、每帧全清后叠加。
  uint16_t *fb = gfx->getFramebuffer();
  if (fb) {
    for (int i = 0; i < LCD_WIDTH * LCD_HEIGHT; i++)
      fb[i] = blend565(C_BLACK, fb[i], 96);              // keep=96 → 约 62% 黑罩
  }
  // 卡片（几何宏见 DeviceContext.h：CE_CARD_*）
  gfx->fillRoundRect(CE_CARD_X0, CE_CARD_Y0, CE_CARD_W, CE_CARD_H, 12, RGB565(24, 26, 30));
  gfx->drawRoundRect(CE_CARD_X0, CE_CARD_Y0, CE_CARD_W, CE_CARD_H, 12, RGB565(90, 96, 104));
  // 警示图标：琥珀圆 + 感叹号
  aaDisc(CX, CY - 62, 19, RGB565(255, 170, 40));
  printCentered("!", CX, CY - 42, 3, C_BLACK);
  // 标题与说明
  cnTextCentered(cn24, "结束巡航？", CX, CY - 20, C_WHITE);
  cnTextCentered(cn24, "结束后返回表盘主页", CX, CY + 8, C_GREY, 0.72f);
  cnTextCentered(cn24, "并同步手机停止导航", CX, CY + 28, C_GREY, 0.72f);
  // 唯一确认按钮（大）：几何宏见 DeviceContext.h（CE_BTN_*）
  gfx->fillRoundRect(CE_BTN_X0, CE_BTN_Y0, CE_BTN_W, CE_BTN_H, 10, RGB565(200, 52, 48));
  cnTextVisualCenter(cn24, "确认退出", CX, CE_BTN_Y0 + CE_BTN_H / 2, C_WHITE, 1.0f);
}

// PLAN-076/T-099 电源键长按系统菜单：全局弹层，一级「重启/关机」，二级「确认/取消」。
// 全屏黑罩逐像素 blend（每帧全清后叠加，非擦除），几何宏与命中(IncomingCall)共用。
void drawSysMenu() {
  if (!sysMenuOn) return;
  if (millis() - sysMenuAt >= SM_TIMEOUT) { sysMenuCancel(); return; }  // 15s 无操作自动关闭
  uint16_t *fb = gfx->getFramebuffer();
  if (fb) {
    for (int i = 0; i < LCD_WIDTH * LCD_HEIGHT; i++)
      fb[i] = blend565(C_BLACK, fb[i], 96);
  }
  gfx->fillRoundRect(SM_CARD_X0, SM_CARD_Y0, SM_CARD_W, SM_CARD_H, 12, RGB565(24, 26, 30));
  gfx->drawRoundRect(SM_CARD_X0, SM_CARD_Y0, SM_CARD_W, SM_CARD_H, 12, RGB565(90, 96, 104));
  if (sysMenuConfirm == 0) {
    // 一级：标题 + 副标题 + 重启(琥珀) / 关机(红) 两按钮 + 底部提示
    cnTextCentered(cn24, "系统菜单", CX, CY - 92, C_WHITE);
    cnTextCentered(cn24, "长按电源键唤出", CX, CY - 68, C_GREY, 0.7f);
    gfx->fillRoundRect(SM_BTN_X0, SM_REBOOT_Y0, SM_BTN_W, SM_BTN_H, 10, RGB565(200, 150, 40));
    cnTextVisualCenter(cn24, "重启", CX, SM_REBOOT_Y0 + SM_BTN_H / 2, C_BLACK, 1.0f);
    gfx->fillRoundRect(SM_BTN_X0, SM_SHUTDOWN_Y0, SM_BTN_W, SM_BTN_H, 10, RGB565(200, 52, 48));
    cnTextVisualCenter(cn24, "关机", CX, SM_SHUTDOWN_Y0 + SM_BTN_H / 2, C_WHITE, 1.0f);
    cnTextCentered(cn24, "点按钮执行 · 点外围取消", CX, CY + 92, C_GREY, 0.62f);
  } else {
    // 二级：警示图标 + 文案 + 确认(危险色) / 取消(灰) 两按钮
    const bool reboot = sysMenuConfirm == 1;
    aaDisc(CX, CY - 78, 16, reboot ? RGB565(200, 150, 40) : RGB565(200, 52, 48));
    printCentered("!", CX, CY - 58, 3, C_BLACK);
    cnTextCentered(cn24, reboot ? "确定重启？" : "确定关机？", CX, CY - 30, C_WHITE);
    cnTextCentered(cn24, reboot ? "设备将重新启动" : "设备将断电关机", CX, CY - 6, C_GREY, 0.7f);
    gfx->fillRoundRect(SM_BTN_X0, SM_YES_Y0, SM_BTN_W, SM_BTN_H, 10,
                       reboot ? RGB565(200, 150, 40) : RGB565(200, 52, 48));
    cnTextVisualCenter(cn24, "确认", CX, SM_YES_Y0 + SM_BTN_H / 2, C_WHITE, 1.0f);
    gfx->fillRoundRect(SM_BTN_X0, SM_NO_Y0, SM_BTN_W, SM_BTN_H, 10, RGB565(70, 74, 80));
    cnTextVisualCenter(cn24, "取消", CX, SM_NO_Y0 + SM_BTN_H / 2, C_WHITE, 1.0f);
  }
  needFlush = true;
}

// 命中：hx/hy 为已转换的画布坐标；按钮区与绘制共用 DeviceContext.h 的 SM_* 宏。
void sysMenuTap(int hx, int hy) {
  const bool inCard = hx >= SM_CARD_X0 && hx <= SM_CARD_X0 + SM_CARD_W &&
                      hy >= SM_CARD_Y0 && hy <= SM_CARD_Y0 + SM_CARD_H;
  const bool inReboot   = hx >= SM_BTN_X0 && hx <= SM_BTN_X0 + SM_BTN_W &&
                          hy >= SM_REBOOT_Y0 && hy <= SM_REBOOT_Y0 + SM_BTN_H;
  const bool inShutdown = hx >= SM_BTN_X0 && hx <= SM_BTN_X0 + SM_BTN_W &&
                          hy >= SM_SHUTDOWN_Y0 && hy <= SM_SHUTDOWN_Y0 + SM_BTN_H;
  const bool inYes = hx >= SM_BTN_X0 && hx <= SM_BTN_X0 + SM_BTN_W &&
                     hy >= SM_YES_Y0 && hy <= SM_YES_Y0 + SM_BTN_H;
  const bool inNo  = hx >= SM_BTN_X0 && hx <= SM_BTN_X0 + SM_BTN_W &&
                     hy >= SM_NO_Y0 && hy <= SM_NO_Y0 + SM_BTN_H;
  if (sysMenuConfirm == 0) {
    if (inReboot)        { sysMenuConfirm = 1; return; }
    else if (inShutdown) { sysMenuConfirm = 2; return; }
    else if (!inCard)    { sysMenuCancel(); }           // 点卡片外 → 关闭菜单
    // 点卡片内非按钮区不响应，防误关
  } else {
    if (inNo) { sysMenuConfirm = 0; return; }           // 取消 → 返回一级（便于改选）
    else if (inYes) {
      const int action = sysMenuConfirm;
      sysMenuCancel();
      if (action == 1) { delay(100); esp_rom_printf("[RST] NavigationPage.h:322 sysMenu reboot\r\n"); ESP.restart(); }
      else             { delay(100); idlePowerOffShutdown(); }
    } else if (!inCard)  { sysMenuCancel(); }           // 点卡片外 → 关闭整个菜单
  }
}

void sysMenuCancel() {
  sysMenuOn = false; sysMenuConfirm = 0;
  sysMenuSwallowUntil = millis() + 300;                 // 关菜单后短时间吞掉短按，防误熄屏
  needFlush = true;
}

// PLAN-034 巡航精简仪表 + PLAN-035 背景图：只显示锁屏后稳定可得的信息，不进地图渲染路径。
// 背景为整幅 RGB565 实拍夜景（车身/车道已含在图中），叠加层只保留数据；不再画几何车模/车道/弧光带。
// PLAN-052：全真数据——公共帧头（背景/状态栏）之后按 cruiseLayout 分流到两个布局。
void drawCruiseDashboard() {
  // PLAN-070/T-093：弹层 10s 超时自动取消（巡航页每帧全清重绘，无需额外 tick）。
  if (cruiseExitConfirm && millis() - cruiseExitConfirmAt >= CE_CONFIRM_TIMEOUT) cruiseExitConfirm = false;
  bool over = hasCam && camLimit > 0 && speedKmh > camLimit;
  // PLAN-045：背景走多套索引层。第0套静态；第1套4帧动图，帧索引按 millis() 与
  // 33ms 置脏解耦（3fps 换帧），无局部擦除、无副作用。
  // PLAN-044：超速且奇数秒时运行时叠红环（隔秒闪烁节奏不变），两套背景共用。
  // GFX 接口要 uint16_t*，Flash 常量只读，const_cast 安全。
  // 叠加在 drawStatus() 之前，红环只染背景，数据层文字不受影响。
  const int bgSet = constrain(cruiseBgStyle, 0, CruiseBgSets::COUNT - 1);
  // PLAN-048：首次进入第 2 套（含开机后 NVS=2 / 串口切到 2）时惰性挂载用户图。
  // ensureBuffer 内部有 mount 标志与失败节流，未上传/PSRAM 失败很快返回 false → frame(2) 回退内置。
  if (bgSet == 2 && !CruiseBgSets::userPixels) UserBackground::ensureBuffer();
  const int nf = CruiseBgSets::frameCount(bgSet);
  const int bgSub = nf > 1 ? (millis() / (1000 / CruiseBgSets::fps(bgSet))) % nf : 0;
  gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t *>(CruiseBgSets::frame(bgSet, bgSub)),
                          CruiseBg::W, CruiseBg::H);
  if (over && (cruiseDurS % 2 == 1)) CruiseGlow::overlay();
  drawStatus();

  if (cruiseLayout == 0) drawCruiseLayout0(over);
  else                   drawCruiseLayout1(over);

  // PLAN-070/T-093：确认弹层叠在两套布局之上；关闭后下一帧全清自动消失。
  if (cruiseExitConfirm) drawCruiseExitDialog();

  needFlush = true;
}

// 按当前全部状态画一整帧导航画面
void drawNavFrame() {
  onWaitScreen = false;                                 // v3.6 离开首页，猫猫不再动
  if (inNav) resourceMarkStage(RESOURCE_STAGE_NAV, "navigation");

  // PLAN-034：巡航优先于地图判断，无论地图数据是否有效都走精简仪表，彻底不进 mapInit/drawMapFrame
  if (cruiseOn) { drawCruiseDashboard(); return; }

  if (inNav && !cruiseOn && !mapResourcesReady) {
    gfx->fillScreen(C_BLACK);
    drawStatus();
    drawSpeedBlock(hasCam && camLimit > 0 && speedKmh > camLimit);
    printCentered("MAP MEMORY LOW", CX, 285, 2, C_ORANGE);
    printCentered("STOP NAV TO RETRY", CX, 320, 1, C_GREY);
    needFlush = true;
    return;
  }
  if (mapModeActive()) { drawMapFrame(); return; }      // v2.0 小地图
  viewInit = false;
  gfx->fillScreen(C_BLACK);
  bool isS = (navDir == "S");
  bool isFar = !isS && navDist > STAGE_FAR_M;
  bool lanes = laneN > 0;                              // 与地图页一样，跟随 SDK 显示／隐藏
  bool over = hasCam && camLimit > 0 && speedKmh > camLimit;
  float laneK = lanes ? 0.85f : 1.0f;
  float iconCy = lanes ? ICON_CY_LANE : ICON_CY;

  // 边缘：进度环 / 超速红边
  float tp = ringActive ? -1 : tripFrac();              // v7.4 平时外圈是行程环，转弯倒计时时让位
  if (tp >= 0) drawTripRing(tp);
  else if (!isS) drawRingTrack();
  if (ringActive) {
    bool isNear = navDist <= STAGE_NEAR_M;
    drawRingProgress(ringShown, isNear ? 14 : 10, isNear ? C_ORANGE : C_YELLOW);
  }
  if (over) fillRingBand(0, 1, 228, 233, C_RED);

  drawStatus();
  drawSpeedBlock(over);

  // 中间图标
  // v1.8.2 图标可用区域：车速下方 ~ 车道（或距离数字）上方，各留 8 像素
  float iconTop = ICON_TOP, iconBot = (lanes ? LANES_Y : DIST_Y) - 8;
  if (isFar)     drawPreview(navDir, iconCy, 0.66f * laneK, iconTop, iconBot);
  else if (isS)  drawBigIcon("S", C_WHITE, iconCy, laneK, iconTop, iconBot);
  else           drawBigIcon(navDir, navDist <= STAGE_NEAR_M ? C_ORANGE : C_WHITE, iconCy, laneK, iconTop, iconBot);

  // 车道、距离、路名、底部信息
  if (lanes) drawLanes(LANES_Y);
  printCentered(distText(navDist), CX, lanes ? DIST_Y_LANE : DIST_Y, lanes ? 6 : 7, C_WHITE);
  drawTextImg(0, lanes ? ROAD_Y_LANE : ROAD_Y, 0xDD);
  drawTextImg(1, BOTTOM_Y, 0x99);                      // v1.7.3：常驻显示
  drawNavHints(128);                                    // v5.0
  needFlush = true;
}
