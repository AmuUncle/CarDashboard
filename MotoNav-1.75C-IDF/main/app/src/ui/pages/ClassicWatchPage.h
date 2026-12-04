#pragma once
// 拟真指针时钟页（page 7）—— PLAN-018 T-016，第三个 ui::Page 子类。
// ============================================================================
// 风格：黑底 + 60 分钟刻度 + 1~12 阿拉伯数字 + 银白锥形时分针 + 红色扫秒针
//       + 中心红点 + 3 点位「星期 / 日」白底日期窗（参考用户提供的腕表图）。
//       参考图中的卡路里/步数/SLEEP 三项健康数据按用户决定【不实现】。
//
// 依赖与包含顺序（单编译单元强约束）：
//   本文件由 MotoNav.ino 在 ui 三件套之后、PageNavigation.h 之前 include，
//   且必须在 HomePage.h 之后 —— 后者提供 homeClock / CY / cn24(CnText.h)。
//
// 硬约束：
//   - 颜色全 uint16_t RGB565，无 24 位色；
//   - draw() 首行 p.clear() 全屏重绘，禁止局部擦除；
//   - 时间从 ctx.now 读（不读全局 page），preview=true 时无副作用；
//   - needFlush 由 renderPage 适配层统一置位，本页不写任何全局状态。
// ============================================================================
#include "../Page.h"

class ClassicWatchPage : public ui::Page {
 public:
  void draw(ui::Painter &p, const ui::DrawContext &ctx) override {
    p.clear(C_BLACK);

    // ── 时间：ctx.now 驱动，未校时时用 12:00:00 占位 ──────────────
    HomeClock::Reading t;
    const bool valid = homeClock.read(ctx.now, t);
    const int hour = valid ? t.hour : 12;
    const int minute = valid ? t.minute : 0;
    const float second = valid ? (t.second + t.millisecond / 1000.f) : 0.f;

    // ── 外圈分钟刻度：60 格，5 分钟粗白线，其余细灰线 ─────────────
    // 12 点位置画两根平行短线（参考图的罗马式双线）。
    for (int i = 0; i < 60; ++i) {
      const bool major = (i % 5 == 0);
      float x0, y0, x1, y1;
      polar(i * 6.f, major ? 182.f : 194.f, x0, y0);
      polar(i * 6.f, 205.f, x1, y1);
      if (major) {
        if (i == 0) {
          p.aaNeedle(x0 - 4.f, y0, x1 - 4.f, y1, 2.6f, C_WHITE);
          p.aaNeedle(x0 + 4.f, y0, x1 + 4.f, y1, 2.6f, C_WHITE);
        } else {
          p.aaNeedle(x0, y0, x1, y1, 3.2f, C_WHITE);
        }
      } else {
        p.line(x0, y0, x1, y1, 0x9536);
      }
    }

    // ── 阿拉伯数字 1~12：GFX size5（30×40），中心半径 152 ──────────
    // textCentered 的 y 是顶边，减 20 使数字中心落在极坐标点上。
    for (int n = 1; n <= 12; ++n) {
      float x, y;
      polar(n * 30.f, 152.f, x, y);
      char s[3];
      snprintf(s, sizeof(s), "%d", n);
      p.textCentered(s, ui::pRound(x), ui::pRound(y) - 20, 5, C_WHITE);
    }

    // ── 3 点位日期窗：白底黑字「星期 / 日」────────────────────────
    // HomeClock::Reading 无 weekday 字段，用蔡勒公式从年月日推算。
    // 蔡勒返回值 0=周六、1=周日、2=周一 … 6=周五，与 weekNames 一一对应。
    static const char *weekNames[7] = {"六", "日", "一", "二", "三", "四", "五"};
    char weekTxt[4] = "--";
    char dayTxt[4] = "--";
    if (valid) {
      int yy = t.year, mm = t.month;
      if (mm < 3) { mm += 12; --yy; }
      const int K = yy % 100, J = yy / 100;
      const int wd = (t.day + 13 * (mm + 1) / 5 + K + K / 4 + J / 4 + 5 * J) % 7;
      memcpy(weekTxt, weekNames[wd], 4);              // UTF-8 汉字 3 字节 + '\0'
      snprintf(dayTxt, sizeof(dayTxt), "%02d", t.day);
    }
    const int wx = CX + 69 - 10, wy = CY - 17;             // 窗口左上角，避开「3」数字
    p.fillRect(wx, wy, 30, 34, C_WHITE);
    p.fillRect(wx + 34, wy, 34, 34, C_WHITE);
    // cnTextCentered 的 cy 是字面底部（基线），不是几何中心：
    // 底层换算 y = cy - ascent*scale（cn24 ascent=23），字面主体落在 [cy-24, cy]。
    // 窗口高 34px，要让 24px 字上下各留 5px，cy 取 wy+29。
    p.cnTextCentered(cn24, weekTxt, wx + 15, wy + 27, C_BLACK, 1.f);
    p.textCentered(dayTxt, wx + 51, wy + 11, 2, C_BLACK);

    // ── 时分针：抗锯齿锥形，银白色 ────────────────────────────────
    p.needle(CX, CY, (hour % 12 + minute / 60.f) * 30.f, 105.f, 14.f, 8.f, C_WHITE);
    p.needle(CX, CY, (minute + second / 60.f) * 6.f, 155.f, 10.f, 5.f, C_WHITE);

    // ── 秒针：红色细杆 + V 形箭头，扫秒 ───────────────────────────
    float dx, dy;
    polar(second * 6.f, 1.f, dx, dy);
    dx -= CX; dy -= CY;
    const float tipX = CX + dx * 165.f, tipY = CY + dy * 165.f;
    const float perpX = -dy, perpY = dx;
    p.aaNeedle(CX - dx * 34.f, CY - dy * 34.f, tipX, tipY, 2.5f, C_RED);
    p.aaNeedle(tipX - dx * 9.f + perpX * 5.f, tipY - dy * 9.f + perpY * 5.f, tipX, tipY, 2.f, C_RED);
    p.aaNeedle(tipX - dx * 9.f - perpX * 5.f, tipY - dy * 9.f - perpY * 5.f, tipX, tipY, 2.f, C_RED);

    // ── 中心毂：白盘 + 红点 ────────────────────────────────────────
    p.aaCircle(CX, CY, 8.f, C_WHITE);
    p.aaCircle(CX, CY, 4.f, C_RED);
  }

  const char *name() const override { return "ClassicWatch"; }

 private:
  // 极坐标 → 画布坐标：deg 0=正上、顺时针（与 DialCommon::point 语义一致）。
  static void polar(float deg, float r, float &x, float &y) {
    const float a = (deg - 90.f) * 0.01745329252f;
    x = CX + cosf(a) * r;
    y = CY + sinf(a) * r;
  }
};

// 单编译单元内唯一实例；挂载在 MotoNav.ino 的 setup() 中统一完成。
ClassicWatchPage classicWatchPage;
