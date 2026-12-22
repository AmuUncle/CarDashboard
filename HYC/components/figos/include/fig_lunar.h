// fig_lunar.h —— 公历→农历换算。移植自 CircleBase 的 lunar.c/.h,再上溯到
// feiyangqingyun《LunarCalendarInfo》(倪大侠原作)的 year_2099 查表路径,剥掉
// Qt 依赖:QList→static const 数组、QString→const char* 字表。能力范围刻意
// 裁到日期行所需:农历月/日、闰月、干支年;节气表/节日表不移植。
//
// 数据:农历年表 199 项(1901~2099)+ 名称字表,全部 .rodata(PSRAM 镜像约
// 2.6KB,heap 零占用)。运算为纯查表 + 位运算,微秒级,可安全在帧任务里调用。
// 准确性:民间查表法,春节/闰月/大小月与权威历书一致;±1 天级边界风险理论上
// 存在于个别年份,日常显示场景可接受。
//
// 用法(配 fig__clock_now):
//   struct tm tm; if (fig__clock_now(&tm)) {
//       fig_lunar_t l;
//       if (fig__lunar_from_ymd(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, &l)) {
//           // l.month / l.day / l.leap,名称见下面三个函数
//       }
//   }
#pragma once

#include <stdbool.h>
#include <stdint.h>

// 农历信息(out 参数,由 fig__lunar_from_ymd 填充)
typedef struct {
    int  year;    // 农历年(2026)——已按春节分界回退,非公历年
    int  month;   // 农历月 1..12
    int  day;     // 农历日 1..30
    bool leap;    // 是否闰月(month 对应闰 X 月)
} fig_lunar_t;

// 公历→农历。支持 1901~2099;公历 1 月且在春节前会回退到上一年表,
// 故 year-1 也须 ≥1901(1901-01-01~1901 春节间返回 false)。
// 成功返回 true 并填充 out;失败(越界)返回 false。
bool fig__lunar_from_ymd(int y, int m, int d, fig_lunar_t *out);

// 农历年→干支("丙午",不含"年"字)。仅支持农历年 >1924,越界返回 NULL。
// 返回静态 buffer:同帧内取用一次即可,勿同时持有两次调用结果。
const char *fig__lunar_ganzhi(int lunar_year);

// 农历月→名称("正月".."腊月";闰月自动加"闰"前缀,如"闰六月")。返回静态 buffer。
const char *fig__lunar_month_name(int lunar_month, bool leap);

// 农历日→名称("初一".."初十"、"十一".."二十"、"廿一".."三十")。
const char *fig__lunar_day_name(int lunar_day);
