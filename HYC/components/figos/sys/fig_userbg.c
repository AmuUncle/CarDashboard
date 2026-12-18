// PLAN-015: user cruise background over BLE bulk type=5. Mirrors MotoNav's BulkReceiver + UserBackground with HYC's
// own primitives: part_open("assets_0") instead of a userbg partition, esp_rom_crc32_le instead of a hand-rolled CRC,
// and fig_bt_notify for ACKs. No IRQ/heap work in the BLE callback: every frame is handed here from the frame loop.
#include "fig_userbg.h"

#include <stdio.h>
#include <string.h>

#include "fig_features.h"

#include "esp_rom_crc.h"                                // esp_rom_crc32_le (commit + boot-time image check)

#ifndef HOST
#include "fig_bt.h"                                     // the real NUS notify, firmware only
#else
int fig_bt_notify(const uint8_t *data, uint16_t len);   // HOST stub in fig_cruise.c
#endif
#include "fig_cruise.h"
#include "fig_os.h"

static const char *MAGIC = "HYCB";

#if FIG_FEATURE_DEBUG_BT_RX
#define USERBG_DBG(...) printf("@DBG userbg " __VA_ARGS__)
#else
#define USERBG_DBG(...) do { } while (0)
#endif

static uint8_t *s_pixels;                               // PSRAM, FIG_USERBG_IMG_BYTES
static bool s_valid;

// Reassembly state for the current upload (id/total/parts define a transfer; a mismatch restarts it).
static uint8_t s_id;
static uint32_t s_total, s_parts;
static uint8_t *s_buf;                                  // PSRAM staging buffer
static uint8_t *s_mask;                                 // PSRAM, parts <= 4096 -> 512 bytes, one bit per seq
static uint16_t s_got;                                  // distinct parts received

static void send_text(const char *s)
{
    fig_bt_notify((const uint8_t *)s, (uint16_t)strlen(s));
}

static void ack_frame(int id)
{
    char b[24];
    snprintf(b, sizeof b, "K,5,%d", id);
    send_text(b);
}

static void fail(int id, const char *reason)
{
    USERBG_DBG("fail id=%d reason=%s\n", id, reason);
    char b[32];
    snprintf(b, sizeof b, "BGERR,%s", reason);
    send_text(b);
    ack_frame(id);                                      // let the phone's chunk queue finish
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static bool alloc_staging(void)
{
    if (!s_buf) {
#ifdef HOST
        s_buf = (uint8_t *)malloc(FIG_USERBG_IMG_BYTES);
#else
        s_buf = (uint8_t *)heap_caps_malloc(FIG_USERBG_IMG_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    }
    if (!s_mask) {
#ifdef HOST
        s_mask = (uint8_t *)calloc(512, 1);
#else
        s_mask = (uint8_t *)heap_caps_calloc(512, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    }
    return s_buf && s_mask;
}

static bool commit(const uint8_t *pixels, uint32_t total)
{
    part_t p;
    if (total != FIG_USERBG_IMG_BYTES) {                 // MotoNav: header declares a full 466x466 image
        USERBG_DBG("commit bad total=%u\n", (unsigned)total);
        return false;
    }
    if (!part_open("assets_0", &p) || p.size < FIG_USERBG_HEADER + FIG_USERBG_IMG_BYTES) {
        USERBG_DBG("commit no assets_0 partition\n");
        return false;
    }
    uint8_t h[FIG_USERBG_HEADER];
    memset(h, 0, sizeof h);
    memcpy(h, MAGIC, 4);
    h[4] = 1;                                           // valid
    h[5] = (uint8_t)(FIG_USERBG_W & 0xFF); h[6] = (uint8_t)(FIG_USERBG_W >> 8);
    h[7] = (uint8_t)(FIG_USERBG_H & 0xFF); h[8] = (uint8_t)(FIG_USERBG_H >> 8);
    uint32_t crc = esp_rom_crc32_le(0, pixels, total);
    for (int i = 0; i < 4; i++) { h[9 + i] = (uint8_t)(FIG_USERBG_IMG_BYTES >> (8 * i)); h[13 + i] = (uint8_t)(crc >> (8 * i)); }

    // part_t.erase() is one 4 KB sector; MotoNav erases the whole [header, pixels) range.
    if (!part_erase_range("assets_0", 0, FIG_USERBG_HEADER + FIG_USERBG_IMG_BYTES, NULL)) {
        USERBG_DBG("commit erase failed\n");
        return false;
    }
    if (!p.write(p.ctx, 0, h, sizeof h)) {
        USERBG_DBG("commit header write failed\n");
        return false;
    }
    if (!p.write(p.ctx, FIG_USERBG_HEADER, pixels, total)) {
        USERBG_DBG("commit pixels write failed\n");
        return false;
    }

    if (!s_pixels) {
#ifdef HOST
        s_pixels = (uint8_t *)malloc(FIG_USERBG_IMG_BYTES);
#else
        s_pixels = (uint8_t *)heap_caps_malloc(FIG_USERBG_IMG_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    }
    if (!s_pixels) {
        USERBG_DBG("commit psram alloc failed\n");
        return false;
    }
    memcpy(s_pixels, pixels, total);
    s_valid = true;
    fig__cruise_user_bg_ready_set(true);
    USERBG_DBG("commit ok crc=%08x\n", (unsigned)crc);
    return true;
}

bool fig__userbg_feed(const uint8_t *data, uint16_t len)
{
#if !FIG_FEATURE_USER_BG
    // Compile-time off: consume the bulk frame so the phone's queue finishes, but never accept an image.
    if (data && len >= 3 && data[0] == 'M' && data[1] == 5) {
        static bool warned;
        if (!warned) { warned = true; send_text("BGERR,disabled"); }
        ack_frame(data[2]);
    }
    return true;
#endif
    if (!data || len < 15 || data[0] != 'M' || data[1] != 5) return false;
    int id = data[2];
    uint16_t parts = rd16(data + 3), seq = rd16(data + 5);
    uint32_t total = rd32(data + 7), off = rd32(data + 11);
    uint16_t chunk = (uint16_t)(len - 15);

    if (total != FIG_USERBG_IMG_BYTES || parts == 0 || parts > 4096 || seq >= parts) {
        fail(id, "size");
        return true;
    }
    if (off > total || chunk > total - off) { fail(id, "size"); return true; }
    if (!alloc_staging()) { fail(id, "alloc"); return true; }
    if (!s_buf || s_id != id || s_total != total || s_parts != parts) {
        // A new transfer: stale bytes and the old seq bitmap must not leak into the image.
        memset(s_buf, 0, FIG_USERBG_IMG_BYTES);
        memset(s_mask, 0, 512);
        s_id = (uint8_t)id; s_total = total; s_parts = parts;
        s_got = 0;
        USERBG_DBG("new id=%u parts=%u total=%u chunk=%u\n",
                   (unsigned)id, (unsigned)parts, (unsigned)total, (unsigned)chunk);
    }
    uint8_t bit = (uint8_t)(1u << (seq & 7));
    uint8_t *word = s_mask + (seq >> 3);
    if (*word & bit) { USERBG_DBG("dup id=%u seq=%u\n", (unsigned)id, (unsigned)seq); return true; }
    memcpy(s_buf + off, data + 15, chunk);
    *word |= bit;
    s_got++;
    if ((seq % 128) == 0 || seq + 1 == parts)
        USERBG_DBG("recv id=%u seq=%u got=%u/%u\n",
                   (unsigned)id, (unsigned)seq, (unsigned)s_got, (unsigned)parts);

    // MotoNav's BulkReceiver ACKs only on completion, duplicate-after-done or failure. An ACK per
    // fragment makes iOS clear the whole queued transfer (BleBulkWriteQueue.acknowledge) and stall at 99%.
    if (s_got < parts) return true;

    USERBG_DBG("complete id=%u got=%u/%u total=%u\n",
               (unsigned)id, (unsigned)s_got, (unsigned)parts, (unsigned)total);
    if (!commit(s_buf, total)) { fail(id, "write"); return true; }
    fig__cruise_set_bg(FIG_CRUISE_BG_USER);             // upload completes and selects the new background (NVS too)
    send_text("BG,2,3");
    ack_frame(id);
    USERBG_DBG("sent BG,2,3 and K,%d\n", id);
    return true;
}

const uint8_t *fig_userbg_pixels(void)
{
#if FIG_FEATURE_USER_BG
    return s_valid ? s_pixels : NULL;
#else
    return NULL;
#endif
}

void fig__userbg_init(void)
{
#if !FIG_FEATURE_USER_BG
    return;
#endif
    part_t p;
    uint8_t h[FIG_USERBG_HEADER];
    if (!part_open("assets_0", &p) || !p.read(p.ctx, 0, h, sizeof h)) return;
    if (memcmp(h, MAGIC, 4) != 0 || h[4] != 1) return;
    if (rd16(h + 5) != FIG_USERBG_W || rd16(h + 7) != FIG_USERBG_H) return;
    if (rd32(h + 9) != FIG_USERBG_IMG_BYTES) return;
    if (!alloc_staging()) return;
    if (!p.read(p.ctx, FIG_USERBG_HEADER, s_buf, FIG_USERBG_IMG_BYTES)) return;
    if (esp_rom_crc32_le(0, s_buf, FIG_USERBG_IMG_BYTES) != rd32(h + 13)) return;
    if (!s_pixels) {
#ifdef HOST
        s_pixels = (uint8_t *)malloc(FIG_USERBG_IMG_BYTES);
#else
        s_pixels = (uint8_t *)heap_caps_malloc(FIG_USERBG_IMG_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    }
    if (!s_pixels) return;
    memcpy(s_pixels, s_buf, FIG_USERBG_IMG_BYTES);
    s_valid = true;
    fig__cruise_user_bg_ready_set(true);
}
