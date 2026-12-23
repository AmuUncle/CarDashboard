// PLAN-015: user cruise background over BLE bulk type=5. Mirrors MotoNav's BulkReceiver + UserBackground with HYC's
// own primitives: part_open("figstore") instead of a userbg partition (PLAN-018 deleted assets_0; figstore's 2 MiB is
// otherwise unused since PLAN-012 dropped Link), esp_rom_crc32_le instead of a hand-rolled CRC, and fig_bt_notify for
// ACKs. The vanilla MotoNav app uploads RGB565; the receiver expands it to RGB888 row by row at commit and writes it
// straight to flash (PLAN-020 §10.9). Drawing reads the stored image in place through a flash map (XIP, like
// face_classic's baked base but mapped at runtime, since the image arrives over BLE and cannot be rodata): nothing
// big stays in PSRAM; only when the MMU has no window left does a 636 KB PSRAM copy stand in. Every draw is the same
// row-wise memcpy fast path as the built-in backgrounds. No IRQ/heap work in the BLE callback: every frame is handed
// here from the frame loop.
#include "fig_userbg.h"

#include <stdio.h>
#include <string.h>

#include "fig_features.h"

#include "esp_rom_crc.h"                                // esp_rom_crc32_le (commit + boot-time image check)
#include "esp_task_wdt.h"                                // fed through commit's flash runs (the §10.9 watchdog crash)

#ifndef HOST
#include "fig_bt.h"                                     // the real NUS notify, firmware only
#include "esp_partition.h"                              // esp_partition_find_first / esp_partition_mmap (XIP drawing)
#include "spi_flash_mmap.h"                             // ESP_PARTITION_MMAP_DATA, esp_partition_mmap_handle_t
#else
int fig_bt_notify(const uint8_t *data, uint16_t len);   // HOST stub in fig_cruise.c
#endif
#include "fig_cruise.h"
#include "fig_os.h"

static const char *MAGIC = "HYCB";
static const char *MAGIC_SPLASH = "HYCS";              // PLAN-023A: the boot splash slot's header

#if FIG_FEATURE_DEBUG_BT_RX
#define USERBG_DBG(...) printf("@DBG userbg " __VA_ARGS__)
#else
#define USERBG_DBG(...) do { } while (0)
#endif

static uint8_t *s_pixels;                               // PSRAM fallback copy, FIG_USERBG_STORE_BYTES (only when no XIP map)
#ifndef HOST
static const uint8_t *s_xip;                            // figstore mapped in place: pixels past the 32-byte header
static esp_partition_mmap_handle_t s_xip_handle;
static bool s_xip_tried;
#endif
static bool s_valid;

// Reassembly state for the current upload (id/total/parts define a transfer; a mismatch restarts it).
static uint8_t s_id;
static uint8_t s_kind;                                  // 5: cruise background, 6: boot splash (PLAN-023A)
static uint32_t s_total, s_parts;
static uint8_t *s_buf;                                  // PSRAM staging buffer (RGB565 payload; freed after commit)
static uint8_t *s_mask;                                 // PSRAM, parts <= 4096 -> 512 bytes, one bit per seq
static uint16_t s_got;                                  // distinct parts received

static void send_text(const char *s)
{
    fig_bt_notify((const uint8_t *)s, (uint16_t)strlen(s));
}

static void ack_frame(int kind, int id)
{
    char b[24];
    snprintf(b, sizeof b, "K,%d,%d", kind, id);
    send_text(b);
}

static void fail(int kind, int id, const char *reason)
{
    USERBG_DBG("fail id=%d reason=%s\n", id, reason);
    char b[32];
    // PLAN-023A: the splash's failures say SPERR so the phone never routes them to the background's state.
    snprintf(b, sizeof b, "%s,%s", kind == 7 ? "SPERR" : "BGERR", reason);
    send_text(b);
    ack_frame(kind, id);                                // let the phone's chunk queue finish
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
        s_buf = (uint8_t *)malloc(FIG_USERBG_WIRE_BYTES);
#else
        s_buf = (uint8_t *)heap_caps_malloc(FIG_USERBG_WIRE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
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

static bool alloc_pixels(void)
{
    if (!s_pixels) {
#ifdef HOST
        s_pixels = (uint8_t *)malloc(FIG_USERBG_STORE_BYTES);
#else
        s_pixels = (uint8_t *)heap_caps_malloc(FIG_USERBG_STORE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    }
    return s_pixels;
}

static void free_staging(void)
{
#ifdef HOST
    free(s_buf); free(s_mask);
#else
    heap_caps_free(s_buf); heap_caps_free(s_mask);
#endif
    s_buf = NULL; s_mask = NULL;
}

// Commit scratch: rows are gathered in PSRAM and written in one flash call. Every esp_partition_write pays a
// cache/interrupt shutdown (part.c), and the PLAN-020 §10.9 crash log showed 466 per-row writes blowing the frame
// loop past the 5 s watchdog: chunked, commit is 41 calls and ~1.9 s of flash time (erase + 2545 page writes).
// 16 rows (22368 B) keep every chunk offset 4-byte aligned off the 32-byte header.
#define FIG_USERBG_ROW_BYTES (FIG_USERBG_W * FIG_USERBG_STORE_BPP)
#define FIG_USERBG_CHUNK_BYTES (16 * FIG_USERBG_ROW_BYTES)
static uint8_t *s_cb;

static bool alloc_chunk(void)
{
    if (!s_cb) {
#ifdef HOST
        s_cb = (uint8_t *)malloc(FIG_USERBG_CHUNK_BYTES);
#else
        s_cb = (uint8_t *)heap_caps_malloc(FIG_USERBG_CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    }
    return s_cb;
}

static void free_chunk(void)
{
#ifdef HOST
    free(s_cb);
#else
    heap_caps_free(s_cb);
#endif
    s_cb = NULL;
}

static void wdt_step(uint32_t done, uint32_t total) { (void)done; (void)total; esp_task_wdt_reset(); }

#ifndef HOST
// Map the committed image in place (PLAN-020 §10.9: the 651 KB resident PSRAM copy goes to zero). The model
// partition's map (PLAN-019) shares the MMU pool, so a failure is not retried and drawing falls back to the
// PSRAM copy rather than losing the feature. figstore starts 64 KB-aligned, so the map is page-packed.
static bool xip_map(void)
{
    if (s_xip) return true;
    if (s_xip_tried) return false;
    s_xip_tried = true;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "figstore");
    if (!p) return false;
    const void *m = NULL;
    if (esp_partition_mmap(p, 0, FIG_USERBG_HEADER + FIG_USERBG_STORE_BYTES, ESP_PARTITION_MMAP_DATA,
                           &m, &s_xip_handle) != ESP_OK || !m) {
        USERBG_DBG("mmap failed\n");
        return false;
    }
    s_xip = (const uint8_t *)m + FIG_USERBG_HEADER;     // header offset 32: the pixel view stays 4-byte aligned
    return true;
}
#endif

// What drawing reads: the XIP map on the board, the PSRAM copy on the host and where mapping failed.
static const uint8_t *draw_src(void)
{
#ifndef HOST
    if (s_xip) return s_xip;
#endif
    return s_pixels;
}

// Point the draw source at the image just committed (or just found at boot). The board's XIP map wins and moves
// no PSRAM: the mapped view shows the bytes the flash ops wrote (the cache is flushed around them). Only when
// there is no MMU window does the 636 KB PSRAM copy stand in.
static bool refresh_draw_source(part_t *p)
{
#ifndef HOST
    if (xip_map()) {
        // A map won (maybe after an earlier PSRAM fallback): the copy is spent, and must go back.
        if (s_pixels) {
            heap_caps_free(s_pixels);
            s_pixels = NULL;
        }
        return true;
    }
#endif
    if (!alloc_pixels()) { USERBG_DBG("psram alloc failed\n"); return false; }
    part_bulk(true);                                    // 636 KB: 4 KB internal-buffer steps, not 256 B pieces (part.c)
    bool ok = p->read(p->ctx, FIG_USERBG_HEADER, s_pixels, FIG_USERBG_STORE_BYTES);
    part_bulk(false);
    if (!ok) USERBG_DBG("readback failed\n");
    return ok;
}

// One RGB565 row (native-endian uint16) expanded to the frame buffer's RGB888 byte order (R, G, B): the same
// top-bit-replicated maths as image.c's rgb565 draw path, done once per upload row so every draw is the rgb888 memcpy.
static void expand_565_888(const uint8_t *src, uint8_t *dst)
{
    const uint16_t *s = (const uint16_t *)src;
    for (int i = 0; i < FIG_USERBG_W; i++, s++, dst += 3) {
        uint8_t v = (uint8_t)((*s >> 11) & 0x1F); dst[0] = (uint8_t)((v << 3) | (v >> 2));
        v = (uint8_t)((*s >> 5) & 0x3F);          dst[1] = (uint8_t)((v << 2) | (v >> 4));
        v = (uint8_t)(*s & 0x1F);                 dst[2] = (uint8_t)((v << 3) | (v >> 2));
    }
}

static bool commit(const uint8_t *staging, uint32_t total, int kind)
{
    part_t p;
    uint32_t off = kind == 7 ? FIG_USERSPLASH_OFF : 0;   // PLAN-023A: the splash has its own slot in figstore
    const char *magic = kind == 7 ? MAGIC_SPLASH : MAGIC;
    if (total != FIG_USERBG_WIRE_BYTES) {                 // the app's header declares a full 466x466 RGB565 image
        USERBG_DBG("commit bad total=%u\n", (unsigned)total);
        return false;
    }
    if (!part_open("figstore", &p) || p.size < off + FIG_USERBG_HEADER + FIG_USERBG_STORE_BYTES) {
        USERBG_DBG("commit no figstore room\n");
        return false;
    }
    // A background rewrite must not draw over an erased slot (cruise falls back to the built-in background while
    // ready is false); a splash commit touches no live draw source at all, so it leaves the background alone.
    if (kind == 5) {
        s_valid = false;
        fig__cruise_user_bg_ready_set(false);
    }
    // part_t.erase() is one 4 KB sector; erase the whole [header, pixels) range before rewriting it. The step
    // feeds the watchdog per erased block (11 × 18–31 ms, part.c's measured range).
    if (!part_erase_range("figstore", off, off + FIG_USERBG_HEADER + FIG_USERBG_STORE_BYTES, wdt_step)) {
        USERBG_DBG("commit erase failed\n");
        return false;
    }
    // Chunked pipeline: expand 16 RGB565 rows into the scratch, write them as one flash call, roll the CRC over it.
    // The PSRAM peak stays at one big buffer: the staging is freed below, and the scratch (22 KB) is spent here.
    if (!alloc_chunk()) {
        USERBG_DBG("commit chunk alloc failed\n");
        return false;
    }
    uint32_t crc = 0, used = 0, at = off + FIG_USERBG_HEADER;
    for (int r = 0; r < FIG_USERBG_H; r++) {
        expand_565_888(staging + (size_t)r * FIG_USERBG_W * FIG_USERBG_WIRE_BPP, s_cb + used);
        used += FIG_USERBG_ROW_BYTES;
        if (used < FIG_USERBG_CHUNK_BYTES && r != FIG_USERBG_H - 1) continue;
        crc = esp_rom_crc32_le(crc, s_cb, used);
        if (!p.write(p.ctx, at, s_cb, used)) {
            USERBG_DBG("commit pixel write failed at=%u\n", (unsigned)at);
            free_chunk();
            return false;
        }
        at += used;
        used = 0;
        esp_task_wdt_reset();                           // ~55 ms of page programs since the last feed
    }
    free_chunk();
    uint8_t h[FIG_USERBG_HEADER];
    memset(h, 0, sizeof h);
    memcpy(h, magic, 4);
    h[4] = 1;                                           // valid
    h[5] = (uint8_t)(FIG_USERBG_W & 0xFF); h[6] = (uint8_t)(FIG_USERBG_W >> 8);
    h[7] = (uint8_t)(FIG_USERBG_H & 0xFF); h[8] = (uint8_t)(FIG_USERBG_H >> 8);
    for (int i = 0; i < 4; i++) { h[9 + i] = (uint8_t)(FIG_USERBG_STORE_BYTES >> (8 * i)); h[13 + i] = (uint8_t)(crc >> (8 * i)); }
    h[17] = FIG_USERBG_STORE_BPP;                       // 3: the image after the header is RGB888
    if (!p.write(p.ctx, off, h, sizeof h)) {             // header last: a half-written commit stays invalid at boot
        USERBG_DBG("commit header write failed\n");
        return false;
    }

    free_staging();                                     // the RGB565 staging is spent (the next upload re-allocs)
    s_id = 0; s_kind = 0; s_total = 0; s_parts = 0; s_got = 0;

    // PLAN-023A: the splash is only read at the next boot (fig__usersplash_load): nothing live to point at it.
    if (kind == 7) {
        USERBG_DBG("splash commit ok crc=%08x\n", (unsigned)crc);
        return true;
    }
    // The flash image is committed (the header went last). If the draw source can't be pointed at it now, the
    // commit is still valid on flash: fig__userbg_init loads it at the next boot; only live drawing waits.
    s_valid = refresh_draw_source(&p);
    fig__cruise_user_bg_ready_set(s_valid);
    USERBG_DBG("commit ok crc=%08x\n", (unsigned)crc);
    return true;
}

bool fig__userbg_feed(const uint8_t *data, uint16_t len)
{
#if !FIG_FEATURE_USER_BG
    // Compile-time off: consume the bulk frames so the phone's queue finishes, but never accept an image.
    if (data && len >= 3 && data[0] == 'M' && (data[1] == 5 || data[1] == 7)) {
        static bool warned;
        if (!warned) { warned = true; send_text(data[1] == 7 ? "SPERR,disabled" : "BGERR,disabled"); }
        ack_frame(data[1], data[2]);
    }
    return true;
#endif
    if (!data || len < 15 || data[0] != 'M' || (data[1] != 5 && data[1] != 7)) return false;
    int kind = data[1];                                 // 5: cruise background, 7: boot splash (PLAN-023A; 6 is the
                                                        // phone's album cover, MotoNav's bulks[6] — never take it)
    int id = data[2];
    uint16_t parts = rd16(data + 3), seq = rd16(data + 5);
    uint32_t total = rd32(data + 7), off = rd32(data + 11);
    uint16_t chunk = (uint16_t)(len - 15);

    if (total != FIG_USERBG_WIRE_BYTES || parts == 0 || parts > 4096 || seq >= parts) {
        fail(kind, id, "size");
        return true;
    }
    if (off > total || chunk > total - off) { fail(kind, id, "size"); return true; }
    if (!alloc_staging()) { fail(kind, id, "alloc"); return true; }
    if (!s_buf || s_kind != kind || s_id != id || s_total != total || s_parts != parts) {
        // A new transfer (a type switch mid-flight counts as one): stale bytes and the old seq bitmap must not
        // leak into the image.
        memset(s_buf, 0, FIG_USERBG_WIRE_BYTES);
        memset(s_mask, 0, 512);
        s_id = (uint8_t)id; s_kind = (uint8_t)kind; s_total = total; s_parts = parts;
        s_got = 0;
        USERBG_DBG("new id=%u kind=%d parts=%u total=%u chunk=%u\n",
                   (unsigned)id, kind, (unsigned)parts, (unsigned)total, (unsigned)chunk);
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
    if (!commit(s_buf, total, kind)) {
        // A failed commit must not pin the 424 KB staging in PSRAM until reboot (PLAN-020 §10.9).
        free_staging();
        s_id = 0; s_kind = 0; s_total = 0; s_parts = 0; s_got = 0;
        // kind 5: commit left s_valid/ready false (its slot was erased) and they stay false — drawing uses the
        // built-in background until the next boot's fig__userbg_init or a good commit. kind 7 never touched them.
        fail(kind, id, "write");
        return true;
    }
    if (kind == 7) send_text("SP,2,3");               // PLAN-023A: the phone's splash-complete signal (used at next boot)
    else {
        fig__cruise_set_bg(FIG_CRUISE_BG_USER);         // upload completes and selects the new background (NVS too)
        send_text("BG,2,3");
    }
    ack_frame(kind, id);
    USERBG_DBG("sent %s and K,%d\n", kind == 7 ? "SP,2,3" : "BG,2,3", id);
    return true;
}

const uint8_t *fig_userbg_pixels(void)
{
#if FIG_FEATURE_USER_BG
    return s_valid ? draw_src() : NULL;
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
    if (!part_open("figstore", &p) || !p.read(p.ctx, 0, h, sizeof h)) return;
    if (memcmp(h, MAGIC, 4) != 0 || h[4] != 1) return;
    if (rd16(h + 5) != FIG_USERBG_W || rd16(h + 7) != FIG_USERBG_H) return;
    if (rd32(h + 9) != FIG_USERBG_STORE_BYTES || h[17] != FIG_USERBG_STORE_BPP) return;   // an older RGB565 commit: ignore
    if (!refresh_draw_source(&p)) return;
    if (esp_rom_crc32_le(0, draw_src(), FIG_USERBG_STORE_BYTES) != rd32(h + 13)) return;   // checked in place on the board
    s_valid = true;
    fig__cruise_user_bg_ready_set(true);
}

// PLAN-023A: the boot's one read of the splash slot (os.c's show_boot_splash). No map and no resident buffer:
// header, then the pixels straight into the caller's destination (the frame buffer), then the CRC over what was
// read. A plain read pass costs ~40 ms of flash time (part_bulk keeps it 4 KB steps), far under the watchdog.
bool fig__usersplash_load(uint8_t *dst)
{
#if !FIG_FEATURE_USER_BG
    (void)dst;
    return false;
#elif defined(HOST)
    (void)dst;                                          // the simulator never shows the boot splash
    return false;
#else
    part_t p;
    uint8_t h[FIG_USERBG_HEADER];
    if (!part_open("figstore", &p) || p.size < FIG_USERSPLASH_OFF + FIG_USERBG_HEADER + FIG_USERBG_STORE_BYTES) return false;
    if (!p.read(p.ctx, FIG_USERSPLASH_OFF, h, sizeof h)) return false;
    if (memcmp(h, MAGIC_SPLASH, 4) != 0 || h[4] != 1) return false;
    if (rd16(h + 5) != FIG_USERBG_W || rd16(h + 7) != FIG_USERBG_H) return false;
    if (rd32(h + 9) != FIG_USERBG_STORE_BYTES || h[17] != FIG_USERBG_STORE_BPP) return false;
    part_bulk(true);                                    // 636 KB: 4 KB internal-buffer steps, not 256 B pieces (part.c)
    bool ok = p.read(p.ctx, FIG_USERSPLASH_OFF + FIG_USERBG_HEADER, dst, FIG_USERBG_STORE_BYTES);
    part_bulk(false);
    esp_task_wdt_reset();
    if (!ok) return false;
    if (esp_rom_crc32_le(0, dst, FIG_USERBG_STORE_BYTES) != rd32(h + 13)) {
        USERBG_DBG("splash crc mismatch\n");
        return false;                                   // the caller overwrites dst with its own image
    }
    return true;
#endif
}
