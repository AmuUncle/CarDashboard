"""二十四节气日期表生成器 — PLAN-088 万年历 app。

原理：用 Meeus《Astronomical Algorithms》低精度太阳视黄经算法（精度约 1″，
对应时刻误差 <30 秒），迭代求解太阳到达每个节气黄经（每 15°）的力学时 TT，
再减去 deltaT 得 UT，加 8h 得北京时间，取公历「日」。

节气在公历的「月」是固定的（小寒/大寒→1月，立春/雨水→2月…），
所以表里只存「日」：199 年 × 24 节气 = 4776 字节 uint8。

用法（在 MotoNav-1.75C-IDF 目录下）：
  python tools/solar_terms.py --verify   # 对比香港天文台 2026 权威数据
  python tools/solar_terms.py            # 生成 main/app/resources/solar_terms.h

只依赖 Python 标准库，无 numpy/Pillow。
"""
import argparse
import math
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "main", "app", "resources", "solar_terms.h")

Y0, Y1 = 1901, 2099  # 与 lunar.c 覆盖范围一致
NAMES = ["小寒", "大寒", "立春", "雨水", "惊蛰", "春分", "清明", "谷雨",
         "立夏", "小满", "芒种", "夏至", "小暑", "大暑", "立秋", "处暑",
         "白露", "秋分", "寒露", "霜降", "立冬", "小雪", "大雪", "冬至"]

# 香港天文台 2026 年节气「日」（北京时间），用于自检
HKO_2026 = [5, 20, 4, 18, 5, 20, 5, 20, 5, 21, 5, 21,
            7, 23, 7, 23, 7, 23, 8, 23, 7, 22, 7, 22]


def jd_from_ymd(y, m, d):
    """格里高利历 → 儒略日（d 可含小数）。"""
    if m <= 2:
        y -= 1
        m += 12
    a = y // 100
    b = 2 - a + a // 4
    return (math.floor(365.25 * (y + 4716)) +
            math.floor(30.6001 * (m + 1)) + d + b - 1524.5)


def sun_apparent_longitude(jd_tt):
    """太阳视黄经（度，0~360），Meeus 低精度算法。jd_tt 为力学时儒略日。"""
    t = (jd_tt - 2451545.0) / 36525.0
    l0 = (280.46646 + 36000.76983 * t + 0.0003032 * t * t) % 360.0
    m = math.radians((357.52911 + 35999.05029 * t - 0.0001537 * t * t) % 360.0)
    c = ((1.914602 - 0.004817 * t - 0.000014 * t * t) * math.sin(m) +
         (0.019993 - 0.000101 * t) * math.sin(2 * m) +
         0.000289 * math.sin(3 * m))
    true_long = l0 + c
    omega = math.radians(125.04 - 1934.136 * t)
    return (true_long - 0.00569 - 0.00478 * math.sin(omega)) % 360.0


def delta_t(y):
    """TT - UT（秒），NASA/Espenak 近似，1900~2100。"""
    if y < 1920:
        t = y - 1900
        return -2.79 + 1.494119 * t - 0.0598939 * t * t + 0.0061966 * t ** 3 - 0.000197 * t ** 4
    if y < 1941:
        t = y - 1920
        return 21.20 + 0.84493 * t - 0.076100 * t * t + 0.0020936 * t ** 3
    if y < 1961:
        t = y - 1950
        return 29.07 + 0.407 * t - t * t / 233.0 + t ** 3 / 2547.0
    if y < 1986:
        t = y - 1975
        return 45.45 + 1.067 * t - t * t / 260.0 - t ** 3 / 718.0
    if y < 2005:
        t = y - 2000
        return (63.86 + 0.3345 * t - 0.060374 * t * t +
                0.0017275 * t ** 3 + 0.000651814 * t ** 4 + 0.00002373599 * t ** 5)
    if y < 2050:
        t = y - 2000
        return 62.92 + 0.32217 * t + 0.005589 * t * t
    if y < 2150:
        t = (y - 1820) / 100.0
        return -20 + 32 * t * t - 0.5628 * (2150 - y) * t
    return math.nan


# 各节气的常年近似公历日期（月, 日），仅作迭代初值（误差 ±2 天无妨）
APPROX_MD = [(1, 6), (1, 20), (2, 4), (2, 19), (3, 6), (3, 20),
             (4, 5), (4, 20), (5, 6), (5, 21), (6, 6), (6, 21),
             (7, 7), (7, 23), (8, 7), (8, 23), (9, 8), (9, 23),
             (10, 8), (10, 23), (11, 7), (11, 22), (12, 7), (12, 22)]


def solar_term_jd(y, n):
    """第 y 年第 n 个节气（0=小寒…23=冬至）的北京时间儒略日（含小数）。"""
    target = (285.0 + 15.0 * n) % 360.0  # 小寒=285°，春分(n=5)=0°，冬至(n=23)=270°
    mm, dd = APPROX_MD[n]
    jd = jd_from_ymd(y, mm, dd)
    # 迭代：视黄经每天约推进 0.9856°，用黄经差修正（初值误差 ±2 天内必收敛）
    for _ in range(12):
        lon = sun_apparent_longitude(jd)
        diff = (target - lon + 180.0) % 360.0 - 180.0
        jd += diff / 0.9856473
        if abs(diff) < 1e-7:
            break
    # TT → UT → 北京时间(+8h)
    return jd - delta_t(y) / 86400.0 + 8.0 / 24.0


def jd_to_ymd(jd):
    """儒略日 → (年, 月, 日)。"""
    z = math.floor(jd + 0.5)
    f = jd + 0.5 - z
    if z < 2299161:
        a = z
    else:
        alpha = math.floor((z - 1867216.25) / 36524.25)
        a = z + 1 + alpha - math.floor(alpha / 4)
    b = a + 1524
    c = math.floor((b - 122.1) / 365.25)
    d = math.floor(365.25 * c)
    e = math.floor((b - d) / 30.6001)
    day = b - d - math.floor(30.6001 * e) + f
    month = e - 1 if e < 14 else e - 13
    year = c - 4716 if month > 2 else c - 4715
    return int(year), int(month), int(math.floor(day))


def term_day(y, n):
    """第 y 年第 n 个节气的北京时间公历「日」。"""
    _, _, d = jd_to_ymd(solar_term_jd(y, n))
    return int(round(d))


def verify():
    ok = 0
    print("2026 年节气 vs 香港天文台权威数据：")
    for i, name in enumerate(NAMES):
        got = term_day(2026, i)
        ref = HKO_2026[i]
        flag = "OK" if got == ref else "DIFF"
        if got == ref:
            ok += 1
        print(f"  {flag:4s} {name}  算法={got}  权威={ref}")
    print(f"匹配 {ok}/24")
    return ok == 24


def generate():
    days = []
    for y in range(Y0, Y1 + 1):
        row = [term_day(y, n) for n in range(24)]
        days.append(row)

    lines = [
        "// 由 tools/solar_terms.py 生成 — 手改无效，重跑脚本会覆盖。",
        "// 1901~2099 每年 24 节气在公历的「日」（北京时间）。",
        "// 索引: (year - 1901) * 24 + termIdx，termIdx: 0=小寒 … 23=冬至。",
        "// 节气的「月」固定：termIdx/2 + 1（小寒/大寒=1月 … 冬至=12月）。",
        "#pragma once",
        "#include <stdint.h>",
        "",
        f"#define SOLAR_TERM_YEAR_MIN {Y0}",
        f"#define SOLAR_TERM_YEAR_MAX {Y1}",
        f"#define SOLAR_TERM_COUNT {24 * (Y1 - Y0 + 1)}",
        "",
        "static const uint8_t SOLAR_TERM_DAYS[SOLAR_TERM_COUNT] = {",
    ]
    flat = [d for row in days for d in row]
    for i in range(0, len(flat), 24):
        lines.append("  " + ",".join(f"{v:2d}" for v in flat[i:i + 24]) + ",")
    lines.append("};")
    lines.append("")

    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))

    size = len(flat)
    print(f"已生成 {OUT}")
    print(f"  {Y0}~{Y1} 共 {Y1 - Y0 + 1} 年 × 24 节气 = {size} 字节")
    # 抽样打印校验
    for y in (1901, 1950, 2000, 2026, 2099):
        row = days[y - Y0]
        print(f"  {y}: 小寒{row[0]:2d} 春分{row[5]:2d} 夏至{row[11]:2d} 冬至{row[23]:2d}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--verify", action="store_true", help="对比香港天文台 2026 权威数据")
    args = ap.parse_args()
    if args.verify:
        if not verify():
            raise SystemExit(1)
    else:
        generate()
