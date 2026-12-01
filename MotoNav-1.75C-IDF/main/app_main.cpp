// MotoNav-1.75C-IDF — P1 入口：点亮屏（CO5300 + GFX 库接入）
// 结构照抄 HaloWatch-IDF/main/app_main.cpp（app_main → nvs_flash_init → setup → for(;;) loop）
// 屏幕对象与初始化序列逐行照抄源工程：
//   - 对象构造：main/app/src/core/DeviceContext.h:42-55（bus/panel/SwapCanvas/gfx）
//   - 初始化：  main/app/MotoNav.ino:60-92（读 NVS qspi → begin → setBrightness → fillScreen → flush）
// P2 打开 MOTONAV_INCLUDE_APP 后，本文件 #else 分支整体让位给业务代码（app_includes.h
// 自带同名定义，无双份冲突；PLAN-002 §2）。
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_sleep.h"
#include "nvs_flash.h"
#include "compat/ArduinoCompat.h"

// P2 起置 1，按原 .ino 顺序接入全部业务头文件（单编译单元，不拆组件）。
// P1 保持 0：GFX 库 8 个 .cpp 已独立接入，app_main 做 CO5300 点屏自检（PLAN-002）。
#define MOTONAV_INCLUDE_APP 1

#if MOTONAV_INCLUDE_APP
// 源工程 MotoNav.ino 本身就是单编译单元：它的 :5-45 include 全部业务头，
// :48-163 定义 setup()，:169+ 定义 loop()。直接 include 整个 .ino（一个字节不改），
// 保持与 Arduino 构建完全一致——全局变量只有一份。（app_includes.h 只含头、无 setup/loop 实现）
#include "app/MotoNav.ino"
#else
// ===== 照抄 DeviceContext.h:42-55（一字不改，仅改名加 p1_ 前缀避让 P2 业务全局）=====
#include "Arduino_GFX_Library.h"
#include "app/pin_config.h"

Arduino_DataBus *p1_bus = new Arduino_ESP32QSPI(
  LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3, true);
Arduino_CO5300 *p1_panel = new Arduino_CO5300(
  p1_bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);
// 先画在内存里的"画布"上，画完再一次性推到屏幕（需要 PSRAM：OPI PSRAM）
class P1SwapCanvas : public Arduino_Canvas {
public:
  P1SwapCanvas(int16_t w, int16_t h, Arduino_G *out) : Arduino_Canvas(w, h, out) {}
  void setFramebuffer(uint16_t *f) { _framebuffer = f; }
};
P1SwapCanvas *p1_gfx = new P1SwapCanvas(LCD_WIDTH, LCD_HEIGHT, p1_panel);
int p1_qspiMHz = 40;               // v2.3 屏幕数据线速度（默认 40MHz，和官方示例一样）

// P1 点屏自检：黑屏 → 亮度 200 → 红绿蓝白黑循环，每秒 flush 一帧（照抄 .ino:88-90 起手式）
static void p1_display_smoke_test(void) {
    // 照抄 .ino:61-74：从 NVS motonav/qspi 读保存过的屏线速度（没有就用 40）
    {
        Preferences pr;
        pr.begin("motonav", true);
        p1_qspiMHz = pr.getInt("qspi", 40);
        pr.end();
        if (p1_qspiMHz != 40 && p1_qspiMHz != 60 && p1_qspiMHz != 80) p1_qspiMHz = 40;
    }
    // 照抄 .ino:76-77
    if (!p1_gfx->begin(p1_qspiMHz * 1000000)) Serial.println("gfx->begin() failed!");
    p1_panel->setBrightness(200);

    // 照抄 .ino:88-90：Begin with black instead of briefly displaying garbage.
    p1_gfx->fillScreen(0);
    p1_gfx->flush();

    static const uint16_t cycle[] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000}; // 红绿蓝白黑
    static const char *name[] = {"RED", "GREEN", "BLUE", "WHITE", "BLACK"};
    int i = 0;
    uint32_t frames = 0, acc = 0, last = millis();
    for (;;) {
        uint32_t t0 = millis();
        p1_gfx->fillScreen(cycle[i]);
        p1_gfx->flush();
        acc += millis() - t0; frames++;
        if (millis() - last >= 5000) {
            Serial.printf("P1 flush: %u frames / %u ms (%.1f fps, %u ms/frame avg)\n",
                          (unsigned)frames, (unsigned)acc,
                          (double)frames * 5.0, (unsigned)(acc / (frames ? frames : 1)));
            last = millis(); frames = 0; acc = 0;
        }
        Serial.printf("P1 color %s\n", name[i]);
        i = (i + 1) % 5;
        delay(1000);
    }
}
#endif

static const char *TAG = "motonav";

// 版本号照抄 src/core/FirmwareConfig.h:3（README 里的 pages.5 是旧记录）
static const char *FW = "v7.12.10-pages.175c.9";

extern "C" void app_main(void) {
#if MOTONAV_INCLUDE_APP
    // P2：照抄 HaloWatch-IDF/main/app_main.cpp 的 app_main → nvs_flash_init → setup → for(;;) loop。
    // nvs_flash_init 必须先于 setup()（其 Preferences 垫片用 nvs）。
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    ESP_LOGI(TAG, "MotoNav-1.75C-IDF P2, firmware %s, IDF %s", FW, esp_get_idf_version());
    ESP_LOGI(TAG, "PSRAM free=%u, internal free=%u, tick=%lu Hz",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned long)configTICK_RATE_HZ);

    setup();                    // 源工程 MotoNav.ino:48-163（BLE + 屏 + 触控 + PMU + 音频 + AMS）
    for (;;) {
        loop();                 // 源工程 MotoNav.ino:169+（收消息 / 输入 / 页面 / 绘图 / 推屏）
    }
#else
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0);
    Serial.printf("Reset reason=%d, sleep wake=%d\n",
                  (int)esp_reset_reason(), (int)esp_sleep_get_wakeup_cause());
    ESP_LOGI(TAG, "MotoNav-1.75C-IDF P1 display, firmware %s, IDF %s", FW, esp_get_idf_version());
    Serial.println(String("MotoNav P1 display, firmware ") + FW);
    p1_display_smoke_test();    // 内部死循环：色块 + flush 帧率打印（真机验收 PLAN-002 §4）
#endif
}
