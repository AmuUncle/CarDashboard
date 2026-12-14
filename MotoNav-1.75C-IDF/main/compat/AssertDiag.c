/* T-116 临时诊断：拦截 libmultinet.a 内部的 assert 失败，用 ROM 直写打印
 * 文件名/行号/表达式，绕过本工程 UART0 console 在 app 阶段看不到 ESP_LOG 的问题。
 * 定位结束后按铁律删除本文件及顶层 --wrap 链接选项。 */
#include <esp_rom_sys.h>
#include <esp_debug_helpers.h>

void __real___assert_func(const char *file, int line, const char *func,
                          const char *failed);

void __wrap___assert_func(const char *file, int line, const char *func,
                          const char *failed)
{
    esp_rom_printf("\r\n[ASSERT] %s:%d %s: %s\r\n",
                   file ? file : "?", line,
                   func ? func : "?", failed ? failed : "?");
    esp_backtrace_print(24);
    __real___assert_func(file, line, func, failed);
}
