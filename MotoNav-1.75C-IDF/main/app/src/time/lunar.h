/* lunar.h —— 公历→农历换算（PLAN-018）。
 * 算法移植自 feiyangqingyun《LunarCalendarInfo》（倪大侠原作）的
 * year_2099 查表路径，剥掉 Qt 依赖：QList→static const 数组、QString→
 * const char* 字表。能力范围刻意裁剪到主页日期行所需：农历月/日、
 * 闰月、干支年；节气表/节日表不移植（主页三行格式用不到，省 1.6KB+）。
 *
 * 数据：农历年表 199 项（1901~2099）+ 名称字表，全部 .rodata（PSRAM
 * 镜像约 2.6KB，heap 零占用）。运算为纯查表+位运算，微秒级。
 * 准确性说明：民间查表法，春节/闰月/大小月与权威历书一致；±1 天级
 * 边界风险理论上存在于个别年份，日常显示场景可接受。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* lunar.c 以 C 编译，Calendar.h 以 C++ 调用：必须用 C 链接约定，
 * 否则 C++ 按修饰名（lunar_from_ymd(int,int,int,lunar_info_t*)）查找而链接失败。 */
#ifdef __cplusplus
extern "C" {
#endif

/* 农历信息（out 参数，由 lunar_from_ymd 填充） */
typedef struct {
    int  year;    /* 农历年（2026）——已按春节分界回退，非公历年 */
    int  month;   /* 农历月 1..12 */
    int  day;     /* 农历日 1..30 */
    bool leap;    /* 是否闰月（month 对应闰 X 月） */
} lunar_info_t;

/* 公历→农历。支持 1901~2099；公历 1 月且在春节前会回退到上一年表，
 * 故 year-1 也须 ≥1901（1901-01-01~1901 春节间返回 false）。
 * 成功返回 true 并填充 out；失败（越界）返回 false。 */
bool lunar_from_ymd(int y, int m, int d, lunar_info_t *out);

/* 农历年→干支（"丙午"，不含"年"字）。仅支持农历年 >1924，
 * 越界返回 NULL。 */
const char *lunar_ganzhi(int lunar_year);

/* 农历月→名称（"正月".."腊月"；闰月自动加"闰"前缀，如"闰六月"）。 */
const char *lunar_month_name(int lunar_month, bool leap);

/* 农历日→名称（"初一".."初十"、"十一".."二十"、"廿一".."三十"）。 */
const char *lunar_day_name(int lunar_day);

#ifdef __cplusplus
}
#endif
