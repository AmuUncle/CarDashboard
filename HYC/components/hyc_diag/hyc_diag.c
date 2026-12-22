// HYC-specific serial diagnostics. figOS keeps its own `heap` command and console core unchanged.
#include "hyc_diag.h"

#include "fig_console.h"
#include "fig_bt.h"                    // fig_bt_diag() (public: components/figos/bt/include, on the REQUIRES=figos path)

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_heap_caps.h"

// The subsystem printers this aggregate reuses. fig__info_diag / fig__perf_diag live in sys/os.c and voiceConsole in
// sys/voice.c, whose headers are PRIVATE to figos (core/ui/sys are PRIV_INCLUDE_DIRS), so they are declared here
// rather than included. voice.c is an empty translation unit on the CrowPanel, so its symbol is absent there.
void fig__info_diag(void);            // screen, page, notifications, tour, foreground app, depth, moving, dialog, locked, heap
void fig__perf_diag(void);            // the last frame-rate window: loops/s, frames drawn/s, loop ms
#if !defined(FIG_BOARD_CROWPANEL)
void voiceConsole(const char *a, const char *b);   // read-only speech diagnostics
#endif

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

static void mem_report(void)
{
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

static void cmd_mem(const char *arg, const char *rest)
{
    (void)arg;
    (void)rest;
    mem_report();
}

// One line runs everything: system state, frame rate, memory, Bluetooth, voice.
static void cmd_diag(const char *arg, const char *rest)
{
    (void)arg;
    (void)rest;
    printf("@OK diag === system ===\n");  fig__info_diag();
    printf("@OK diag === frame rate ===\n"); fig__perf_diag();
    printf("@OK diag === memory ===\n");   mem_report();
    printf("@OK diag === bluetooth ===\n"); fig_bt_diag();
    printf("@OK diag === voice ===\n");
#if !defined(FIG_BOARD_CROWPANEL)
    voiceConsole(NULL, NULL);
#else
    printf("@OK voice (speech not built for this board)\n");
#endif
}

void hyc_diag_init(void)
{
    fig_console_add("$MEM", cmd_mem);
    fig_console_add("$DIAG", cmd_diag);
}
