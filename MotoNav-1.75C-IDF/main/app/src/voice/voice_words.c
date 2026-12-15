#include "voice_words.h"

#include <stddef.h>

/* Pinyin rules for MultiNet7 Chinese: lowercase, space separated syllables,
 * no tones / digits / punctuation. Synonyms share one command ID and are
 * separated by ';'. esp_mn_commands_add() validates each string at startup. */
const vp_word_t g_vp_words[VP_WORD_COUNT] = {
    [VP_ID_WAKE] = {
        .id      = VP_ID_WAKE,
        .display = "你好小鑫",
        .pinyin  = "",             /* WakeNet model wn9_nihaoxiaoxin_tts, not MultiNet */
        .color   = 0xA78BFA,       /* purple */
    },
    [VP_ID_LIGHT_ON] = {
        .id      = VP_ID_LIGHT_ON,
        .display = "打开灯光",
        .pinyin  = "da kai deng guang;kai deng",
        .color   = 0x22D3EE,       /* cyan */
    },
    [VP_ID_LIGHT_OFF] = {
        .id      = VP_ID_LIGHT_OFF,
        .display = "关闭灯光",
        .pinyin  = "guan bi deng guang;guan deng",
        .color   = 0x60A5FA,       /* blue */
    },
    [VP_ID_COLOR] = {
        .id      = VP_ID_COLOR,
        .display = "切换颜色",
        .pinyin  = "qie huan yan se",
        .color   = 0xFBBF24,       /* amber */
    },
    [VP_ID_MEMORY] = {
        .id      = VP_ID_MEMORY,
        .display = "显示内存",
        .pinyin  = "xian shi nei cun",
        .color   = 0x4ADE80,       /* green */
    },
    [VP_ID_TEST_START] = {
        .id      = VP_ID_TEST_START,
        .display = "开始测试",
        .pinyin  = "kai shi ce shi",
        .color   = 0xFB7185,       /* coral */
    },
    [VP_ID_TEST_STOP] = {
        .id      = VP_ID_TEST_STOP,
        .display = "停止测试",
        .pinyin  = "ting zhi ce shi",
        .color   = 0xEF4444,       /* red */
    },
    [VP_ID_STANDBY] = {
        .id      = VP_ID_STANDBY,
        .display = "回到待机",
        .pinyin  = "hui dao dai ji",
        .color   = 0x94A3B8,       /* grey */
    },
    [VP_ID_CRUISE_ON] = {
        .id      = VP_ID_CRUISE_ON,
        .display = "开启巡航",
        .pinyin  = "kai xun hang;kai shi xun hang;qi dong xun hang;da kai xun hang",
        .color   = 0x2DD4BF,       /* teal */
    },
    [VP_ID_CRUISE_OFF] = {
        .id      = VP_ID_CRUISE_OFF,
        .display = "关闭巡航",
        .pinyin  = "guan bi xun hang;guan xun hang",
        .color   = 0xF472B6,       /* pink */
    },
    [VP_ID_DIAL_NEXT] = {
        .id      = VP_ID_DIAL_NEXT,
        .display = "切换表盘",
        .pinyin  = "qie huan biao pan",
        .color   = 0xFDBA74,       /* orange */
    },
};

const vp_word_t *vp_word_by_id(int id)
{
    if (id < 0 || id >= VP_WORD_COUNT) {
        return NULL;
    }
    return &g_vp_words[id];
}
