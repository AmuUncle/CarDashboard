#pragma once
// PLAN-054 / T-076：ANCS 通知消费 + 顶部横幅叠加层。
// 由 MotoNav.ino 在 appleAncs.tick() 之后调用 ancsConsume()：来电复用 callOn/callNum 整屏页，
// 其它类别进横幅队列。横幅遵循每帧全清重绘架构——显示期间每帧叠画，不缓存、不局部擦除。
#include "src/core/CnText.h"

#define ANCS_BANNER_MS   4000UL              // 每条横幅停留时长
#define ANCS_BANNER_GAP  250UL               // 多条切换间隔（先快速过一遍）
#define ANCS_QUEUE_MAX   4                   // 横幅最多缓存 4 条，旧的丢弃

// ANCS CategoryID（苹果规范）
#define ANCS_CAT_CALL    1
#define ANCS_CAT_MISSED  2
#define ANCS_CAT_VOICEMAIL  3

struct AncsBannerItem {
  char app[32], text[96];
  uint32_t at;                               // 显示开始时间
  bool used;
};
AncsBannerItem ancsBanners[ANCS_QUEUE_MAX];
uint8_t ancsBannerActive = 0xff;             // 当前显示槽（0xff = 无）
uint32_t ancsBannerNextAt = 0;               // 下一条切换时间

// 收到 Removed 且正在显示的来电 → 收起整屏页
void ancsDismissCall() {
  if (callOn && callFromAncs) { callOn = false; }
}

// 把一条 ANCS 通知压入横幅队列
void ancsQueueBanner(const AppleAncsClient::Notice &n) {
  // 文本：优先标题，其次摘要；都为空就用来源名
  char raw[192];
  raw[0] = 0;
  if (n.title[0]) strncpy(raw, n.title, sizeof(raw) - 1);
  else if (n.message[0]) strncpy(raw, n.message, sizeof(raw) - 1);
  else strncpy(raw, n.app, sizeof(raw) - 1);
  raw[sizeof(raw) - 1] = 0;
  char fit[80];
  cnTextCap(cn24, raw, fit, sizeof(fit), 26);  // 26 字形 @0.6 缩放，宽度安全

  int slot = -1;
  for (int i = 0; i < ANCS_QUEUE_MAX; ++i) if (!ancsBanners[i].used) { slot = i; break; }
  if (slot < 0) {                              // 队列满：整体前移一格，丢最旧
    for (int i = 0; i < ANCS_QUEUE_MAX - 1; ++i) ancsBanners[i] = ancsBanners[i + 1];
    slot = ANCS_QUEUE_MAX - 1;
    if (ancsBannerActive > 0) --ancsBannerActive;
    else ancsBannerActive = 0;
  }
  strncpy(ancsBanners[slot].app, n.app, sizeof(ancsBanners[slot].app) - 1);
  ancsBanners[slot].app[sizeof(ancsBanners[slot].app) - 1] = 0;
  strncpy(ancsBanners[slot].text, fit, sizeof(ancsBanners[slot].text) - 1);
  ancsBanners[slot].text[sizeof(ancsBanners[slot].text) - 1] = 0;
  ancsBanners[slot].at = 0;                    // at=0 表示还没开始显示，由 consume 调度
  ancsBanners[slot].used = true;
}

// 主循环调用：消费 ANCS 输出，分发到来电页 / 横幅队列
void ancsConsume(uint32_t now) {
  AppleAncsClient::Notice n;
  while (appleAncs.take(n)) {
    if (!n.valid()) continue;
    if (n.category == ANCS_CAT_CALL) {
      if (n.eventId == 2) { ancsDismissCall(); continue; }   // 挂断
      // 来电：复用现有整屏页；号码取 title，最多 16 字（和 #i 分支一致）
      String num = String(n.title);
      if (num.length() > 16) num = num.substring(0, 16);
      if (!callOn) { callAt = now; callAnswerSent = false; touchHoldAt = now; touchHold = 0; }
      callSeenAt = now;
      callNum = num;
      callFromAncs = true;
      callOn = true;
      continue;                               // 来电不进横幅（整屏页已占用）
    }
    if (n.eventId == 2) continue;              // 其它类别的 Removed 不展示
    ancsQueueBanner(n);
  }

  // 横幅调度：到期切下一条；全部显示完则清空
  bool wasActive = ancsBannerActive != 0xff;
  if (wasActive) {
    bool done = ancsBanners[ancsBannerActive].at &&
                (int32_t)(ancsBanners[ancsBannerActive].at + ANCS_BANNER_MS - now) <= 0;
    if (done) { ancsBanners[ancsBannerActive].used = false; ancsBannerActive = 0xff; }
  }
  // 横幅最后一条消失：触发当前页重绘，避免静态页（只在唤醒帧重画）残留横幅像素。
  // 对齐来电页消失的处理（MotoNav.ino wasCall 分支），不做局部擦除。
  if (wasActive && ancsBannerActive == 0xff) {
    if (page == 2) musicDirty = true;
    else if (page == 1) wxDirty = true;
    else if (inNav) navDirty = true;
    else drawWaiting((bleConnected && bleAuthed) ? WAIT_READY : WAIT_NOLINK);
  }
  if (ancsBannerActive == 0xff && (int32_t)(ancsBannerNextAt - now) <= 0) {
    for (int i = 0; i < ANCS_QUEUE_MAX; ++i) {
      if (ancsBanners[i].used && !ancsBanners[i].at) {
        ancsBannerActive = i; ancsBanners[i].at = now;
        ancsBannerNextAt = now + ANCS_BANNER_MS + ANCS_BANNER_GAP;
        break;
      }
    }
  }
}

// 画当前横幅：在推屏前叠加（copy over navigation, never replace）。
// 显示期间每帧重画，消失后由页面自身的全清重绘覆盖，不做局部擦除。
void drawAncsBanner() {
  if (ancsBannerActive == 0xff) return;
  if (callOn || pairOn || deviceControls.stableBoot) return;   // 来电/配对/开机页优先
  if (fxOn || sliding || staleShown) return;                   // 特效/滑屏/数据中断优先
  AncsBannerItem &b = ancsBanners[ancsBannerActive];
  if (!b.used || !b.at) return;

  const int w = 320, h = 62, x = CX - w / 2, y = 74;
  gfx->fillRoundRect(x, y, w, h, 12, 0x0860);                  // 深青灰底（RGB565）
  gfx->drawRoundRect(x, y, w, h, 12, C_CYAN);
  // 来源名（右上角小字，青色）
  char src[40];
  cnTextCap(cn24, b.app, src, sizeof(src), 12);
  cnText(cn24, src, CX, y + 6, C_CYAN, 1, 0.45f);
  // 正文（摘要，白色，单行居中）
  cnText(cn24, b.text, CX, y + 28, C_WHITE, 1, 0.60f);
  needFlush = true;
}
