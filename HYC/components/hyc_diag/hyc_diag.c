// HYC-specific serial diagnostics. figOS keeps its own `heap` command and console core unchanged.
#include "hyc_diag.h"

#include "fig_console.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_heap_caps.h"

typedef struct {
    const char *name;
    uint32_t caps;
    bool min_ever;
    bool largest;
} heap_region_t;

static const heap_region_t heap_regions[] = {
    { "psram",   MALLOC_CAP_SPIRAM,                      true,  true  },
    { "int8",    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT,  true,  true  },
    { "intDMA",  MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA,    true,  true  },
    { "int32",   MALLOC_CAP_INTERNAL | MALLOC_CAP_32BIT,  false, true  },
    { "rtc",     MALLOC_CAP_RTCRAM,                       false, false },
};

static void cmd_mem(const char *arg, const char *rest)
{
    (void)arg;
    (void)rest;

    for (unsigned i = 0; i < sizeof heap_regions / sizeof heap_regions[0]; i++) {
        const heap_region_t *r = &heap_regions[i];
        printf("@OK MEM %s free=%u total=%u", r->name,
               (unsigned)heap_caps_get_free_size(r->caps),
               (unsigned)heap_caps_get_total_size(r->caps));
        if (r->largest) printf(" largest=%u", (unsigned)heap_caps_get_largest_free_block(r->caps));
        if (r->min_ever) printf(" minEver=%u", (unsigned)heap_caps_get_minimum_free_size(r->caps));
        printf("\n");
    }
}

void hyc_diag_init(void)
{
    fig_console_add("$MEM", cmd_mem);
}
