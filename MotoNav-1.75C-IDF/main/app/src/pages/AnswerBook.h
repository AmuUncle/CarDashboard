#pragma once
// 答案之书 app（page 8）：心中默念问题，轻触/BOOT/摇一摇随机翻出一条答案。
// 三态：INTRO 主界面 → FLIPPING 翻页动画 → REVEAL 答案页 → 轻触回 INTRO。
// 全部文字用 cn24（字体铁律），黑底白/彩字，465 圆屏安全区内绘制。
// 摇一摇：读 gRawA（原始三轴加速度，单位 g），检测合成模长偏离 1g 的冲击，
//         加冷却+去抖，避免静止时的噪声误触发。IMU 仅在本页激活时采样。
#include <math.h>
#include "core/CnText.h"
#include "resources/cn_assets.h"

// gRawA 定义在 DeviceInstruments.h（MotoNav.ino 更晚包含），此处只声明引用，
// 避免提前 include 该头触发其大量全局对象在错误位置构造。类型来自 GInstrumentMath.h。
extern GInstrument::Vec gRawA;

namespace AnswerBook {

// 自定义色加 AB_ 前缀，避开 DeviceContext.h 的全局 C_* 宏（防止宏展开撞名编译错误）。
static const uint16_t AB_TITLE  = 0xE1C8;  // 标题暗红
static const uint16_t AB_LINE    = 0x4495;  // 答案页上下细线（蓝灰）
static const uint16_t AB_DOT_ON  = 0xE1C8;
static const uint16_t AB_DOT_OFF = 0x4208;

// 50 条经典答案之书风格中文短句（可用 utf8 中文，cn24 字集已覆盖；缺字会静默跳过）。
static const char *const kAnswers[50] = {
  "顺其自然", "再想想", "就是现在", "好事多磨", "会好的",
  "别急", "可以的", "相信直觉", "去吧", "不一定",
  "放下", "坚持", "换个角度", "等等看", "大胆去做",
  "时机未到", "随缘", "有惊喜", "小心", "值得",
  "算了", "睡一觉再说", "答案在心里", "十有八九", "别犹豫",
  "重新来过", "保持沉默", "主动出击", "会有转机", "三思",
  "放手一搏", "无所谓", "明天再说", "你懂的", "十拿九稳",
  "不要强求", "有贵人相助", "静观其变", "值得一试", "别太认真",
  "会有答案", "勇敢一点", "退一步", "命中注定", "有可能",
  "需要耐心", "水到渠成", "相信你", "一切安好", "顺其自然就好"
};

enum State : uint8_t { ST_INTRO = 0, ST_FLIPPING = 1, ST_REVEAL = 2 };
static State  s_state    = ST_INTRO;
static uint32_t s_stateAt = 0;
static int    s_answerIdx = 0;
static uint32_t s_enterAt = 0;   // 进入页面时刻：2s 冷静期内忽略轻触/BOOT/摇一摇

// 摇一摇去抖状态提到 namespace 级，进入页面时重置，避免上次残留误触发。
static uint32_t s_lastImpact = 0, s_lastFlip = 0;
static bool s_seenImpact = false;
inline void resetShake() { s_lastImpact = 0; s_lastFlip = 0; s_seenImpact = false; }

inline void draw();   // 前向声明：flip/activate/tick 在定义之前调用 draw

// 基于 millis/micros 的轻量 LCG，避免引入 esp_random 头文件依赖。
inline uint32_t nextRand() {
  static uint32_t s = 0;
  s = s * 1664525u + 1013904223u + (uint32_t)micros();
  return s;
}

inline void onEnter() {
  s_state = ST_INTRO;
  s_stateAt = millis();
  s_enterAt = s_stateAt;
  resetShake();
}

inline bool isFlipping() { return s_state == ST_FLIPPING; }

// 翻页：随机抽取一条答案，进入 FLIPPING（tick 里 3000ms 后转 REVEAL）。
// 进入页面后 2s 为冷静期，期间轻触/BOOT/摇一摇一律不触发翻页。
inline void flip() {
  if (page != 8 || s_state == ST_FLIPPING) return;
  if (millis() - s_enterAt < 2000) return;
  s_answerIdx = (int)(nextRand() % 50);
  s_state = ST_FLIPPING;
  s_stateAt = millis();
  draw();
}

// 轻触/BOOT 统一入口：主界面→翻页，答案页→回主界面，翻页中忽略。
inline void activate() {
  if (page != 8) return;
  if (s_state == ST_FLIPPING) return;
  if (s_state == ST_REVEAL) {
    s_state = ST_INTRO;
    s_stateAt = millis();
    draw();
  } else {
    flip();
  }
}

// 兼容 IncomingCall tap 分发风格（忽略坐标）。
inline void tap(int, int) { activate(); }

// 摇一摇检测：合成加速度模长 |a| 偏离 1g 超过阈值视为一次冲击。
// 两次冲击间隔 260~1200ms 内记一次有效摇动；连续摇动有冷却避免连翻。
inline void shakeTick(uint32_t now) {
  if (now - s_enterAt < 2000) return;              // 进入后 2s 冷静期：不采样摇动
  const float ax = gRawA.x, ay = gRawA.y, az = gRawA.z;
  const float mag = sqrtf(ax * ax + ay * ay + az * az);
  const bool impact = fabsf(mag - 1.0f) > 0.65f;   // 明显甩动（静止约 1g）
  if (impact) {
    if (!s_seenImpact) {
      s_seenImpact = true;
      s_lastImpact = now;
    }
  } else if (s_seenImpact && now - s_lastImpact >= 260 && now - s_lastImpact <= 1200) {
    s_seenImpact = false;
    if (now - s_lastFlip >= 1400) {                // 冷却：1.4s 内只翻一次
      s_lastFlip = now;
      flip();
    }
  }
  // 超时未形成第二次有效节奏则复位，避免长按住误判
  if (s_seenImpact && now - s_lastImpact > 1400) s_seenImpact = false;
}

// 状态机驱动：FLIPPING 3000ms 后进入 REVEAL；翻页动画 90ms 刷新。
inline void tick(uint32_t now) {
  if (page != 8) return;
  if (s_state == ST_FLIPPING) {
    if (now - s_stateAt >= 3000) {
      s_state = ST_REVEAL;
      s_stateAt = now;
      draw();
    } else {
      static uint32_t animAt = 0;
      if (now - animAt >= 90) { animAt = now; draw(); }
    }
  }
}

inline void draw() {
  gfx->fillScreen(C_BLACK);
  needFlush = true;   // 翻页动画/摇一摇/BOOT 都是自驱重绘，必须主动请求刷新；
                      // 漏掉会停在"翻页中"那帧（状态已进 REVEAL 但屏幕不更新）

  if (s_state == ST_INTRO) {
    cnTextVisualCenter(cn24, "答案之书", CX, 158, AB_TITLE, 1.5f);
    cnTextVisualCenter(cn24, "心中默念问题", CX, 226, C_WHITE, 0.85f);
    cnTextVisualCenter(cn24, "轻触屏幕 · 翻开答案", CX, 288, C_GREY, 0.5f);
    cnTextVisualCenter(cn24, "或摇一摇", CX, 314, C_GREY, 0.48f);
    // 底部三点（中间高亮）
    for (int i = -1; i <= 1; ++i)
      aaDisc(CX + i * 16, 342, 3.2f, i == 0 ? AB_DOT_ON : AB_DOT_OFF);
  } else if (s_state == ST_FLIPPING) {
    // 三个依次点亮的翻页点
    const int phase = (int)((millis() - s_stateAt) / 180) % 3;
    for (int i = 0; i < 3; ++i)
      aaDisc(CX + (i - 1) * 22, 214, 4.0f, i == phase ? C_WHITE : AB_DOT_OFF);
    cnTextVisualCenter(cn24, "翻页中...", CX, 252, C_WHITE, 0.8f);
  } else {  // ST_REVEAL
    char pageBuf[16];
    snprintf(pageBuf, sizeof(pageBuf), "第 %d 页", s_answerIdx + 1);
    cnTextVisualCenter(cn24, pageBuf, CX, 152, AB_TITLE, 0.7f);
    gfx->drawFastHLine(CX - 96, 190, 192, AB_LINE);
    cnTextVisualCenter(cn24, kAnswers[s_answerIdx], CX, 232, C_WHITE, 1.45f);
    gfx->drawFastHLine(CX - 96, 276, 192, AB_LINE);
    cnTextVisualCenter(cn24, "轻触回到主界面", CX, 322, C_GREY, 0.5f);
    for (int i = -1; i <= 1; ++i)
      aaDisc(CX + i * 16, 348, 3.0f, i == 1 ? AB_DOT_ON : AB_DOT_OFF);
  }
}

} // namespace AnswerBook
