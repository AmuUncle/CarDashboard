/* lunar.c —— 见 lunar.h。查表算法逐句移植自 LunarCalendarInfo.cpp 的
 * year_2099 分支（该分支覆盖 1901~2099 全范围），未改任何表项与位序；
 * 已用 2026-11-20 → 十月十二/丙午、2026-02-17 → 正月初一 手工验算。
 * 位格式（每项 uint32）：
 *   bit20..23 闰月号（0=无闰）；bit7..19 13 个月大小标志（1=大月30天，
 *   0=小月29天，bit19=正月……）；bit5..6 春节月份（1=1月，2=2月；
 *   已据 2026/2023 表项核实，原注释写反）；bit0..4 春节日-1。 */
#include "lunar.h"

/* 农历年表 1901~2099（199 项），与原库逐项一致 */
static const uint32_t s_table[199] = {
    0x04AE53, 0x0A5748, 0x5526BD, 0x0D2650, 0x0D9544, 0x46AAB9, 0x056A4D, 0x09AD42, 0x24AEB6, 0x04AE4A, /* 1901-1910 */
    0x6A4DBE, 0x0A4D52, 0x0D2546, 0x5D52BA, 0x0B544E, 0x0D6A43, 0x296D37, 0x095B4B, 0x749BC1, 0x049754, /* 1911-1920 */
    0x0A4B48, 0x5B25BC, 0x06A550, 0x06D445, 0x4ADAB8, 0x02B64D, 0x095742, 0x2497B7, 0x04974A, 0x664B3E, /* 1921-1930 */
    0x0D4A51, 0x0EA546, 0x56D4BA, 0x05AD4E, 0x02B644, 0x393738, 0x092E4B, 0x7C96BF, 0x0C9553, 0x0D4A48, /* 1931-1940 */
    0x6DA53B, 0x0B554F, 0x056A45, 0x4AADB9, 0x025D4D, 0x092D42, 0x2C95B6, 0x0A954A, 0x7B4ABD, 0x06CA51, /* 1941-1950 */
    0x0B5546, 0x555ABB, 0x04DA4E, 0x0A5B43, 0x352BB8, 0x052B4C, 0x8A953F, 0x0E9552, 0x06AA48, 0x6AD53C, /* 1951-1960 */
    0x0AB54F, 0x04B645, 0x4A5739, 0x0A574D, 0x052642, 0x3E9335, 0x0D9549, 0x75AABE, 0x056A51, 0x096D46, /* 1961-1970 */
    0x54AEBB, 0x04AD4F, 0x0A4D43, 0x4D26B7, 0x0D254B, 0x8D52BF, 0x0B5452, 0x0B6A47, 0x696D3C, 0x095B50, /* 1971-1980 */
    0x049B45, 0x4A4BB9, 0x0A4B4D, 0xAB25C2, 0x06A554, 0x06D449, 0x6ADA3D, 0x0AB651, 0x093746, 0x5497BB, /* 1981-1990 */
    0x04974F, 0x064B44, 0x36A537, 0x0EA54A, 0x86B2BF, 0x05AC53, 0x0AB647, 0x5936BC, 0x092E50, 0x0C9645, /* 1991-2000 */
    0x4D4AB8, 0x0D4A4C, 0x0DA541, 0x25AAB6, 0x056A49, 0x7AADBD, 0x025D52, 0x092D47, 0x5C95BA, 0x0A954E, /* 2001-2010 */
    0x0B4A43, 0x4B5537, 0x0AD54A, 0x955ABF, 0x04BA53, 0x0A5B48, 0x652BBC, 0x052B50, 0x0A9345, 0x474AB9, /* 2011-2020 */
    0x06AA4C, 0x0AD541, 0x24DAB6, 0x04B64A, 0x69573D, 0x0A4E51, 0x0D2646, 0x5E933A, 0x0D534D, 0x05AA43, /* 2021-2030 */
    0x36B537, 0x096D4B, 0xB4AEBF, 0x04AD53, 0x0A4D48, 0x6D25BC, 0x0D254F, 0x0D5244, 0x5DAA38, 0x0B5A4C, /* 2031-2040 */
    0x056D41, 0x24ADB6, 0x049B4A, 0x7A4BBE, 0x0A4B51, 0x0AA546, 0x5B52BA, 0x06D24E, 0x0ADA42, 0x355B37, /* 2041-2050 */
    0x09374B, 0x8497C1, 0x049753, 0x064B48, 0x66A53C, 0x0EA54F, 0x06B244, 0x4AB638, 0x0AAE4C, 0x092E42, /* 2051-2060 */
    0x3C9735, 0x0C9649, 0x7D4ABD, 0x0D4A51, 0x0DA545, 0x55AABA, 0x056A4E, 0x0A6D43, 0x452EB7, 0x052D4B, /* 2061-2070 */
    0x8A95BF, 0x0A9553, 0x0B4A47, 0x6B553B, 0x0AD54F, 0x055A45, 0x4A5D38, 0x0A5B4C, 0x052B42, 0x3A93B6, /* 2071-2080 */
    0x069349, 0x7729BD, 0x06AA51, 0x0AD546, 0x54DABA, 0x04B64E, 0x0A5743, 0x452738, 0x0D264A, 0x8E933E, /* 2081-2090 */
    0x0D5252, 0x0DAA47, 0x66B53B, 0x056D4F, 0x04AE45, 0x4A4EB9, 0x0A4D4C, 0x0D1541, 0x2D92B5,             /* 2091-2099 */
};

/* 公历每月之前的天数（平年） */
static const uint16_t s_month_add[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };

static const char *const s_month_name[13] = {
    "*", "正月", "二月", "三月", "四月", "五月", "六月",
    "七月", "八月", "九月", "十月", "冬月", "腊月",
};

static const char *const s_day_name[31] = {
    "*", "初一", "初二", "初三", "初四", "初五", "初六", "初七", "初八", "初九", "初十",
    "十一", "十二", "十三", "十四", "十五", "十六", "十七", "十八", "十九", "二十",
    "廿一", "廿二", "廿三", "廿四", "廿五", "廿六", "廿七", "廿八", "廿九", "三十",
};

static const char *const s_tian_gan[10] = {
    "甲", "乙", "丙", "丁", "戊", "己", "庚", "辛", "壬", "癸",
};

static const char *const s_di_zhi[12] = {
    "子", "丑", "寅", "卯", "辰", "巳", "午", "未", "申", "酉", "戌", "亥",
};

/* 公历平年 2 月 28 天 */
static bool is_leap_gregorian(int y)
{
    return ((0 == y % 4) && (0 != y % 100)) || (0 == y % 400);
}

static int month_size(uint32_t tbl, int index)
{
    /* 原库：bit(0x80000>>(index-1)) 为 1 → 大月 30 天 */
    return (tbl & (0x80000u >> (index - 1))) ? 30 : 29;
}

bool lunar_from_ymd(int y, int m, int d, lunar_info_t *out)
{
    if (!out) return false;
    if (y < 1901 || y > 2099 || m < 1 || m > 12 || d < 1 || d > 31) return false;

    uint32_t tbl = s_table[y - 1901];

    /* 春节距当年元旦的天数 */
    int spring_off;
    if (((tbl & 0x60u) >> 5) == 1) {
        spring_off = (int)(tbl & 0x1Fu) - 1;           /* 春节在 2 月 */
    } else {
        spring_off = (int)(tbl & 0x1Fu) - 1 + 31;      /* 春节在 1 月 */
    }

    /* 当日距当年元旦的天数（闰年 3 月起 +1） */
    int new_year_off = s_month_add[m - 1] + d - 1;
    if (is_leap_gregorian(y) && m > 2) new_year_off++;

    int ly;          /* 农历年 */
    int lmonth;      /* 农历月 */
    int lday;
    int index;       /* 月大小标志位序（1..13） */
    int flag = 0;    /* 闰月占位翻转标志（原库 ~flag 技法）：
                      * flag != 0 ⇔ 当前正处在闰月内（两个分支均成立） */
    uint32_t cur_tbl = tbl;

    if (new_year_off >= spring_off) {
        /* 当日在春节后：属当年农历 */
        new_year_off -= spring_off;
        ly    = y;
        lmonth = 1;
        index = 1;
        flag  = 0;

        int mc = month_size(tbl, index);
        while (new_year_off >= mc) {
            new_year_off -= mc;
            index++;
            if (lmonth == (int)((tbl & 0xF00000u) >> 20)) {   /* 走到闰月位 */
                flag = ~flag;
                if (flag == 0) lmonth++;                      /* 离开闰月补一位 */
            } else {
                lmonth++;
            }
            mc = month_size(tbl, index);
        }
        lday = new_year_off + 1;
    } else {
        /* 当日在春节前：属上一年农历（从腊月倒推）。
         * 时间序 1..12（+闰）中闰月居中，倒推时 lmonth 在闰月上停留
         * 两轮（flag 翻转两次），与正推的计数语义对齐。 */
        spring_off -= new_year_off;
        ly = y - 1;
        if (ly < 1901) return false;
        cur_tbl = s_table[ly - 1901];
        lmonth = 12;
        flag = 0;

        int leap_b = (int)((cur_tbl & 0xF00000u) >> 20);
        index = (leap_b == 0) ? 12 : 13;

        int mc = month_size(cur_tbl, index);
        while (spring_off > mc) {
            spring_off -= mc;
            index--;
            if (flag == 0) lmonth--;
            if (lmonth == leap_b) flag = ~flag;
            mc = month_size(cur_tbl, index);
        }
        lday = mc - spring_off + 1;
    }

    int leap = (int)((cur_tbl & 0xF00000u) >> 20);
    /* 闰月判定用 flag 而非原库的 day==1 启发式：flag!=0 ⇔ 正处闰月，
     * 对闰月内任意一天都成立（原库启发式会把闰月内非初一误显示为
     * 平月、把平月初一误显示为闰月，此处已修正）。 */
    bool is_leap = (leap != 0 && lmonth == leap && flag != 0);

    out->year  = ly;
    out->month = lmonth;
    out->day   = lday;
    out->leap  = is_leap;
    return true;
}

const char *lunar_ganzhi(int lunar_year)
{
    if (lunar_year <= 1924) return 0;
    int t = lunar_year - 1924;
    static char buf[7];                          /* 干支 2 字 UTF-8 = 6B + NUL */
    const char *tg = s_tian_gan[t % 10];
    const char *dz = s_di_zhi[t % 12];
    int i = 0;
    while (*tg) buf[i++] = *tg++;
    while (*dz) buf[i++] = *dz++;
    buf[i] = '\0';
    return buf;
}

const char *lunar_month_name(int lunar_month, bool leap)
{
    if (lunar_month < 1 || lunar_month > 12) return 0;
    static char buf[16];                         /* "闰"+2 汉字 = 9B，取整 */
    const char *base = s_month_name[lunar_month];
    int i = 0;
    if (leap) {
        const char *l = "闰";
        while (*l) buf[i++] = *l++;
    }
    while (*base) buf[i++] = *base++;
    buf[i] = '\0';
    return buf;
}

const char *lunar_day_name(int lunar_day)
{
    if (lunar_day < 1 || lunar_day > 30) return 0;
    return s_day_name[lunar_day];
}
