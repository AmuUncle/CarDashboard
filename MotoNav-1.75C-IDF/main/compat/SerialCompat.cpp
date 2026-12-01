// Serial 兼容层实现 —— 逐行照抄 HaloWatch-IDF/components/halo/src/halo_core.cpp:25-86
// 的 hc_*（USJ 裸驱动），仅把 Serial 方法转发过去。不经过 printf/VFS，保证 shot/rec/trace
// 等二进制调试流逐字节一致（PLAN-000 §1 硬约束第 4 条）。
#include "SerialCompat.h"
#include <cstdio>
#include <cstring>
#include "driver/usb_serial_jtag.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static int s_tx_wait_ms = 0;
static bool s_rx_ready = false;

void hc_uart_init(uint32_t baud) {
    (void)baud;
    // 应用必须独占 USJ 数据通道：主 console 走 UART0、副 console NONE
    // （sdkconfig.defaults 已固定，否则 VFS 会抢走 RX 字节）。
    if (!usb_serial_jtag_is_driver_installed()) {
        usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
        cfg.tx_buffer_size = 4096;
        cfg.rx_buffer_size = 256;
        esp_err_t err = usb_serial_jtag_driver_install(&cfg);
        if (err != ESP_OK) return;
    }
    s_rx_ready = true;
}
void hc_tx_timeout(int ms) { s_tx_wait_ms = ms; }

size_t hc_write(const void *buf, size_t len) {
    if (!len) return 0;
    TickType_t to = s_tx_wait_ms > 0 ? pdMS_TO_TICKS(s_tx_wait_ms) : 0;
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        int n = usb_serial_jtag_write_bytes(p + done, len - done, to);
        if (n <= 0) break;
        done += (size_t)n;
    }
    return done;
}
void hc_flush() { usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(2000)); }
void hc_puts(const char *s) { if (s) hc_write(s, strlen(s)); }
void hc_putln(const char *s) { hc_puts(s); hc_puts("\n"); }
void hc_printf(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n > 0) hc_write(line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
}

static uint8_t s_rx_buf[128];
static size_t s_rx_head = 0, s_rx_len = 0;
static void rx_fill() {
    if (s_rx_len) return;
    int n = usb_serial_jtag_read_bytes(s_rx_buf, sizeof(s_rx_buf), 0);
    s_rx_head = 0;
    s_rx_len = n > 0 ? (size_t)n : 0;
}
int hc_available() { rx_fill(); return (int)s_rx_len; }
int hc_read() {
    rx_fill();
    if (!s_rx_len) return -1;
    int c = s_rx_buf[s_rx_head++];
    if (s_rx_head >= s_rx_len) s_rx_head = s_rx_len = 0;
    return c;
}

// ---- Serial 方法（转发到 hc_*）----
void SerialCompat::begin(uint32_t baud) { hc_uart_init(baud); }
void SerialCompat::end() {}
void SerialCompat::setTxTimeoutMs(int ms) { hc_tx_timeout(ms); }
void SerialCompat::setTxBufferSize(size_t) {}
size_t SerialCompat::write(const void *buf, size_t len) { return hc_write(buf, len); }
size_t SerialCompat::write(uint8_t c) { return hc_write(&c, 1); }
size_t SerialCompat::print(const char *s) { hc_puts(s); return s ? strlen(s) : 0; }
size_t SerialCompat::print(const String &s) { hc_puts(s.c_str()); return s.length(); }
size_t SerialCompat::print(int v) { char b[16]; int n = snprintf(b, sizeof(b), "%d", v); hc_write(b, n); return n; }
size_t SerialCompat::print(unsigned int v) { char b[16]; int n = snprintf(b, sizeof(b), "%u", v); hc_write(b, n); return n; }
size_t SerialCompat::print(long v) { char b[24]; int n = snprintf(b, sizeof(b), "%ld", v); hc_write(b, n); return n; }
size_t SerialCompat::print(unsigned long v) { char b[24]; int n = snprintf(b, sizeof(b), "%lu", v); hc_write(b, n); return n; }
size_t SerialCompat::print(double v, int digits) { char b[48]; int n = snprintf(b, sizeof(b), "%.*f", digits, v); hc_write(b, n); return n; }
size_t SerialCompat::println() { hc_puts("\n"); return 1; }
size_t SerialCompat::println(const char *s) { size_t n = print(s); return n + println(); }
size_t SerialCompat::println(const String &s) { size_t n = print(s); return n + println(); }
size_t SerialCompat::println(int v) { size_t n = print(v); return n + println(); }
int SerialCompat::printf(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n > 0) hc_write(line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
    return n;
}
int SerialCompat::available() { return hc_available(); }
int SerialCompat::read() { return hc_read(); }
void SerialCompat::flush() { hc_flush(); }

SerialCompat Serial;
