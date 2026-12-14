#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* IDs are also the MultiNet command_id values (1..N). 0 is reserved for the
 * WakeNet wake word, which is NOT registered into MultiNet. */
#define VP_ID_WAKE       0
#define VP_ID_LIGHT_ON   1
#define VP_ID_LIGHT_OFF  2
#define VP_ID_COLOR      3
#define VP_ID_MEMORY     4
#define VP_ID_TEST_START 5
#define VP_ID_TEST_STOP  6
#define VP_ID_STANDBY    7
#define VP_ID_CRUISE_ON  8
#define VP_ID_CRUISE_OFF 9
#define VP_ID_DIAL_NEXT  10
#define VP_WORD_COUNT    11

typedef struct {
    int         id;
    const char *display;  /* Chinese text drawn on the round screen */
    const char *pinyin;  /* ';' separated synonyms registered into MultiNet7 */
    uint32_t    color;   /* 0xRRGGBB */
} vp_word_t;

extern const vp_word_t g_vp_words[VP_WORD_COUNT];

/* Returns NULL when id is out of range. */
const vp_word_t *vp_word_by_id(int id);

#ifdef __cplusplus
}
#endif
