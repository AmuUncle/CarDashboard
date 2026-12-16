#pragma once
// PLAN-086 / T-136：小财犬表盘 = 静态财神 + 图片序列信息层，坐标照搬 Qt widget.cpp。
// 资源由 DogPack 解码（DOG2，dogres 分区）；本头只负责绘制顺序与坐标。
// 注意 include 顺序：本头在 HomePage.h 内 include（早于 WeatherPage.h），
// 天气全局量需前向声明，定义在 WeatherPage.h。
extern bool wxHave;
extern int wxIcon, wxTemp;

namespace DialDog {
static uint32_t startedAt = 0;

inline void enter(uint32_t now) { startedAt = now; }

// 自驱脏判断：分钟 key + 天气状态组合。无动画后不再按帧推进。
inline int64_t stateKey(uint32_t now) {
  const int64_t mk = homeClock.minuteKey(now);       // 未校时 -1
  const int wx = wxHave ? (wxIcon * 1000 + wxTemp + 5000) : 0;
  return mk * 100000 + wx;
}

inline void drawUnavailable() {
  gfx->fillScreen(C_BLACK);
  printCentered("DOG DATA", CX, CY - 12, 3, C_ORANGE);
  printCentered("CHECK FLASH", CX, CY + 28, 1, C_GREY);
}

// wxIcon(0~11) → 天气文字图 img_arr_0002 索引（PLAN-086 §5.1 语义映射）
static const uint8_t WX_TEXT_IDX[12] = {
  0,  // 0 晴     → 晴天
  1,  // 1 多云   → 多云
  2,  // 2 阴     → 阴天
  6,  // 3 雨     → 雨
  8,  // 4 大雨   → 雨
  3,  // 5 雷雨   → 雷阵雨
  11, // 6 雪     → 雪（待放大图最终核对，候选 4 冰雹 / 11）
  12, // 7 雾霾   → 霾
  16, // 8 雨夹雪 → （待核对）
  14, // 9 沙尘   → 沙尘暴
  0,  // 10 夜晴  → 晴天
  1   // 11 夜多云→ 多云
};

// 蔡勒公式：HomeClock::Reading 无 weekday 字段。
// 素材 img_arr_0004 实际顺序：0=星期日 1=星期一 … 6=星期六（已核对拼图）。
static inline int weekdayIndex(const HomeClock::Reading &t) {
  int yy = t.year, mm = t.month;
  if (mm < 3) { mm += 12; --yy; }
  const int K = yy % 100, J = yy / 100;
  const int wd = (t.day + 13 * (mm + 1) / 5 + K + K / 4 + J / 4 + 5 * J) % 7;
  // 蔡勒 0=周六 1=周日 2=周一 … 6=周五 → 素材 0=周日 1=周一 … 6=周六
  return (wd + 6) % 7;
}

inline bool draw(uint32_t now) {
  if (!DogPack::ensureBuffers()) return false;

  HomeClock::Reading t;
  const bool valid = homeClock.read(now, t);

  gfx->fillScreen(C_BLACK);  // 背景画布 464×464 比 466×466 屏每边少 1px，先清底防残影

  // 1) 背景（全屏）：G_BACK 已在 PC 端三合一合成 img_0001 ⊕ 财神 ⊕ 表壳，
  //    满幅不透明；财神/表壳不再单独绘制（v2 起无 G_GOD/G_CASE 组）
  DogPack::decode(DogPack::G_BACK, 0, 0, 0);

  // 2) 祝福语 6 张，按分钟 /10（Qt 固定 idx5，本方案按分钟段轮换）
  {
    const int minute = valid ? t.minute : 0;
    const int w = DogPack::groupWidth(DogPack::G_BLESS);
    const int h = DogPack::groupHeight(DogPack::G_BLESS);
    DogPack::decode(DogPack::G_BLESS, minute % 6, CX - w / 2 + 6, CY - h / 2 + 145);
  }

  // 4) 天气文字 + 温度（无数据留空）
  if (wxHave) {
    const int wi = wxIcon >= 0 && wxIcon <= 11 ? wxIcon : 0;
    DogPack::decode(DogPack::G_WEATHER, WX_TEXT_IDX[wi], 70, 106);
    // 温度：负号借符号组 idx10；十位≥10 才画；个位常画
    const int temp = wxTemp < -99 ? -99 : (wxTemp > 99 ? 99 : wxTemp);
    const int absT = temp < 0 ? -temp : temp;
    if (temp < 0) DogPack::decode(DogPack::G_SYMBOL, 10, 75, 132);
    if (absT >= 10) DogPack::decode(DogPack::G_DIGIT, absT / 10, 85, 132);
    DogPack::decode(DogPack::G_DIGIT, absT % 10, 95, 132);
  }

  // 5) 星期 + 日期（未校时留空）
  if (valid) {
    DogPack::decode(DogPack::G_WEEK, weekdayIndex(t), 345, 110);
    DogPack::decode(DogPack::G_DIGIT, t.month / 10, 345, 136);
    DogPack::decode(DogPack::G_DIGIT, t.month % 10, 355, 136);
    DogPack::decode(DogPack::G_DIGIT, t.day / 10, 375, 136);
    DogPack::decode(DogPack::G_DIGIT, t.day % 10, 385, 136);
  }

  // 6) 时间 4 位大数字 arr_0006(64×80)，24h 补零；Qt widget.cpp:119-135 步进52、冒号位+20
  //    坐标 124/176/248/300，冒号位(x 228~248)留空（未校时留空）
  if (valid) {
    DogPack::decode(DogPack::G_TIME, t.hour / 10, 124, 68);
    DogPack::decode(DogPack::G_TIME, t.hour % 10, 172, 68);
    DogPack::decode(DogPack::G_TIME, t.minute / 10, 248, 68);
    DogPack::decode(DogPack::G_TIME, t.minute % 10, 300, 68);
  }

  // 表壳同样已合成进 G_BACK，不再单独绘制。
  // v2 起所有动态层（祝福/天气/温度/星期/日期/时间）经 dogBlend 按 alpha 混合，
  // 半透明边缘复现 Qt drawPixmap 的柔和过渡，不再有硬黑边。
  return true;
}
}
