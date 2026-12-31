// ----- 组合箭头字形（52 单位局部坐标，与 docs/mockups/amap_lane_types.html 逐点一致）-----
// 每个方向由若干「矩形条 + 三角头」组成；多方向共用同一根竖杆原位叠加成单个图标。
// part.dir：该图元所属的方向位；0 表示共用主干（有任意推荐方向即高亮）。
typedef struct {
    uint8_t n;
    uint8_t dir;
    float p[8];
} nl_part_t;

typedef struct {
    const nl_part_t *parts;
    float ext;
} nl_shape_t;

#define NL_END { 0, 0, { 0.0f } }
#define NL_RECT(x0, x1, y0, y1, d) { 4, (d), { (x0), (y0), (x1), (y0), (x1), (y1), (x0), (y1) } }
#define NL_TRI(x0, y0, x1, y1, x2, y2, d) { 3, (d), { (x0), (y0), (x1), (y1), (x2), (y2), 0.0f, 0.0f } }

static const nl_part_t NL_P_1[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(-11.0f, -12.0f, 11.0f, -12.0f, 0.0f, -26.0f, 1),
    NL_END
};
static const nl_shape_t NL_SH_1 = { NL_P_1, 11.0f };

static const nl_part_t NL_P_2[] = {
    NL_RECT(-3.3f, 3.3f, -6.0f, 26.0f, 0),
    NL_RECT(-14.0f, 3.3f, -9.0f, -3.0f, 2),
    NL_TRI(-14.0f, -16.0f, -14.0f, 4.0f, -28.0f, -6.0f, 2),
    NL_END
};
static const nl_shape_t NL_SH_2 = { NL_P_2, 28.0f };

static const nl_part_t NL_P_4[] = {
    NL_RECT(-3.3f, 3.3f, -6.0f, 26.0f, 0),
    NL_RECT(-3.3f, 14.0f, -9.0f, -3.0f, 4),
    NL_TRI(14.0f, -16.0f, 14.0f, 4.0f, 28.0f, -6.0f, 4),
    NL_END
};
static const nl_shape_t NL_SH_4 = { NL_P_4, 28.0f };

static const nl_part_t NL_P_8[] = {
    NL_RECT(-3.3f, 3.3f, -8.0f, 26.0f, 0),
    NL_RECT(-16.0f, 3.3f, -13.0f, -7.5f, 8),
    NL_RECT(-16.0f, -11.0f, -13.0f, 4.0f, 8),
    NL_TRI(-18.5f, 4.0f, -8.5f, 4.0f, -13.5f, 19.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_8 = { NL_P_8, 18.5f };

static const nl_part_t NL_P_16[] = {
    NL_RECT(-3.3f, 3.3f, -8.0f, 26.0f, 0),
    NL_RECT(-3.3f, 16.0f, -13.0f, -7.5f, 16),
    NL_RECT(11.0f, 16.0f, -13.0f, 4.0f, 16),
    NL_TRI(18.5f, 4.0f, 8.5f, 4.0f, 13.5f, 19.0f, 16),
    NL_END
};
static const nl_shape_t NL_SH_16 = { NL_P_16, 18.5f };

static const nl_part_t NL_P_3[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(-10.5f, -12.0f, 10.5f, -12.0f, 0.0f, -26.0f, 1),
    NL_RECT(-13.0f, 3.3f, -7.0f, -1.0f, 2),
    NL_TRI(-13.0f, -13.0f, -13.0f, 5.0f, -26.0f, -4.0f, 2),
    NL_END
};
static const nl_shape_t NL_SH_3 = { NL_P_3, 26.0f };

static const nl_part_t NL_P_5[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(10.5f, -12.0f, -10.5f, -12.0f, 0.0f, -26.0f, 1),
    NL_RECT(-3.3f, 13.0f, -7.0f, -1.0f, 4),
    NL_TRI(13.0f, -13.0f, 13.0f, 5.0f, 26.0f, -4.0f, 4),
    NL_END
};
static const nl_shape_t NL_SH_5 = { NL_P_5, 26.0f };

static const nl_part_t NL_P_6[] = {
    NL_RECT(-3.3f, 3.3f, -6.0f, 26.0f, 0),
    NL_RECT(-13.0f, 3.3f, -7.0f, -1.0f, 2),
    NL_TRI(-13.0f, -13.0f, -13.0f, 5.0f, -26.0f, -4.0f, 2),
    NL_RECT(-3.3f, 13.0f, -7.0f, -1.0f, 4),
    NL_TRI(13.0f, -13.0f, 13.0f, 5.0f, 26.0f, -4.0f, 4),
    NL_END
};
static const nl_shape_t NL_SH_6 = { NL_P_6, 26.0f };

static const nl_part_t NL_P_7[] = {
    NL_RECT(-3.3f, 3.3f, -14.0f, 26.0f, 0),
    NL_TRI(-9.5f, -14.0f, 9.5f, -14.0f, 0.0f, -26.0f, 1),
    NL_RECT(-13.0f, 3.3f, -9.0f, -3.0f, 2),
    NL_TRI(-13.0f, -15.0f, -13.0f, 3.0f, -26.0f, -6.0f, 2),
    NL_RECT(-3.3f, 13.0f, -9.0f, -3.0f, 4),
    NL_TRI(13.0f, -15.0f, 13.0f, 3.0f, 26.0f, -6.0f, 4),
    NL_END
};
static const nl_shape_t NL_SH_7 = { NL_P_7, 26.0f };

static const nl_part_t NL_P_9[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(-10.5f, -12.0f, 10.5f, -12.0f, 0.0f, -26.0f, 1),
    NL_RECT(-16.0f, 3.3f, -8.0f, -2.5f, 8),
    NL_RECT(-16.0f, -11.0f, -8.0f, 8.0f, 8),
    NL_TRI(-18.5f, 8.0f, -8.5f, 8.0f, -13.5f, 22.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_9 = { NL_P_9, 18.5f };

static const nl_part_t NL_P_10[] = {
    NL_RECT(-3.3f, 3.3f, -16.0f, 26.0f, 0),
    NL_RECT(-13.0f, 3.3f, -16.0f, -10.0f, 2),
    NL_TRI(-13.0f, -22.0f, -13.0f, -4.0f, -26.0f, -13.0f, 2),
    NL_RECT(-16.0f, 3.3f, -3.0f, 2.5f, 8),
    NL_RECT(-16.0f, -11.0f, -3.0f, 10.0f, 8),
    NL_TRI(-18.5f, 10.0f, -8.5f, 10.0f, -13.5f, 24.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_10 = { NL_P_10, 26.0f };

static const nl_part_t NL_P_11[] = {
    NL_RECT(-3.3f, 3.3f, -14.0f, 26.0f, 0),
    NL_TRI(-9.0f, -16.0f, 9.0f, -16.0f, 0.0f, -26.0f, 1),
    NL_RECT(-13.0f, 3.3f, -14.0f, -8.0f, 2),
    NL_TRI(-13.0f, -20.0f, -13.0f, -2.0f, -26.0f, -11.0f, 2),
    NL_RECT(-16.0f, 3.3f, -1.0f, 4.5f, 8),
    NL_RECT(-16.0f, -11.0f, -1.0f, 10.0f, 8),
    NL_TRI(-18.5f, 10.0f, -8.5f, 10.0f, -13.5f, 24.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_11 = { NL_P_11, 26.0f };

static const nl_part_t NL_P_12[] = {
    NL_RECT(-3.3f, 3.3f, -13.0f, 26.0f, 0),
    NL_RECT(-3.3f, 13.0f, -13.0f, -7.0f, 4),
    NL_TRI(13.0f, -19.0f, 13.0f, -1.0f, 26.0f, -10.0f, 4),
    NL_RECT(-16.0f, 3.3f, -2.0f, 3.5f, 8),
    NL_RECT(-16.0f, -11.0f, -2.0f, 11.0f, 8),
    NL_TRI(-18.5f, 11.0f, -8.5f, 11.0f, -13.5f, 25.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_12 = { NL_P_12, 26.0f };

static const nl_part_t NL_P_13[] = {
    NL_RECT(-3.3f, 3.3f, -14.0f, 26.0f, 0),
    NL_TRI(-9.0f, -16.0f, 9.0f, -16.0f, 0.0f, -26.0f, 1),
    NL_RECT(-3.3f, 13.0f, -14.0f, -8.0f, 4),
    NL_TRI(13.0f, -20.0f, 13.0f, -2.0f, 26.0f, -11.0f, 4),
    NL_RECT(-16.0f, 3.3f, -1.0f, 4.5f, 8),
    NL_RECT(-16.0f, -11.0f, -1.0f, 10.0f, 8),
    NL_TRI(-18.5f, 10.0f, -8.5f, 10.0f, -13.5f, 24.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_13 = { NL_P_13, 26.0f };

static const nl_part_t NL_P_14[] = {
    NL_RECT(-3.3f, 3.3f, -11.0f, 26.0f, 0),
    NL_RECT(-13.0f, 3.3f, -17.0f, -11.0f, 2),
    NL_TRI(-13.0f, -23.0f, -13.0f, -5.0f, -26.0f, -14.0f, 2),
    NL_RECT(-3.3f, 13.0f, -17.0f, -11.0f, 4),
    NL_TRI(13.0f, -23.0f, 13.0f, -5.0f, 26.0f, -14.0f, 4),
    NL_RECT(-16.0f, 3.3f, -4.0f, 1.5f, 8),
    NL_RECT(-16.0f, -11.0f, -4.0f, 10.0f, 8),
    NL_TRI(-18.5f, 10.0f, -8.5f, 10.0f, -13.5f, 24.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_14 = { NL_P_14, 26.0f };

static const nl_part_t NL_P_17[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(10.5f, -12.0f, -10.5f, -12.0f, 0.0f, -26.0f, 1),
    NL_RECT(-3.3f, 16.0f, -8.0f, -2.5f, 16),
    NL_RECT(11.0f, 16.0f, -8.0f, 8.0f, 16),
    NL_TRI(18.5f, 8.0f, 8.5f, 8.0f, 13.5f, 22.0f, 16),
    NL_END
};
static const nl_shape_t NL_SH_17 = { NL_P_17, 18.5f };

static const nl_part_t NL_P_18[] = {
    NL_RECT(-3.3f, 3.3f, -13.0f, 26.0f, 0),
    NL_RECT(-13.0f, 3.3f, -13.0f, -7.0f, 2),
    NL_TRI(-13.0f, -19.0f, -13.0f, -1.0f, -26.0f, -10.0f, 2),
    NL_RECT(-3.3f, 16.0f, -2.0f, 3.5f, 16),
    NL_RECT(11.0f, 16.0f, -2.0f, 11.0f, 16),
    NL_TRI(18.5f, 11.0f, 8.5f, 11.0f, 13.5f, 25.0f, 16),
    NL_END
};
static const nl_shape_t NL_SH_18 = { NL_P_18, 26.0f };

static const nl_part_t NL_P_20[] = {
    NL_RECT(-3.3f, 3.3f, -16.0f, 26.0f, 0),
    NL_RECT(-3.3f, 13.0f, -16.0f, -10.0f, 4),
    NL_TRI(13.0f, -22.0f, 13.0f, -4.0f, 26.0f, -13.0f, 4),
    NL_RECT(-3.3f, 16.0f, -3.0f, 2.5f, 16),
    NL_RECT(11.0f, 16.0f, -3.0f, 10.0f, 16),
    NL_TRI(18.5f, 10.0f, 8.5f, 10.0f, 13.5f, 24.0f, 16),
    NL_END
};
static const nl_shape_t NL_SH_20 = { NL_P_20, 26.0f };

static const nl_shape_t *nl_shape_for(uint8_t flags)
{
    switch (flags) {
        case 1: return &NL_SH_1;
        case 2: return &NL_SH_2;
        case 3: return &NL_SH_3;
        case 4: return &NL_SH_4;
        case 5: return &NL_SH_5;
        case 6: return &NL_SH_6;
        case 7: return &NL_SH_7;
        case 8: return &NL_SH_8;
        case 9: return &NL_SH_9;
        case 10: return &NL_SH_10;
        case 11: return &NL_SH_11;
        case 12: return &NL_SH_12;
        case 13: return &NL_SH_13;
        case 14: return &NL_SH_14;
        case 16: return &NL_SH_16;
        case 17: return &NL_SH_17;
        case 18: return &NL_SH_18;
        case 20: return &NL_SH_20;
        default: return &NL_SH_1;                        // 未知组合兜底直行
    }
}
