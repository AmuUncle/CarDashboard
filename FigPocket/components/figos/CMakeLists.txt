# figOS: the device OS. core/ services, ui/ toolkit, sys/ system UI and the app API (sys/figos.h).
include(${CMAKE_CURRENT_LIST_DIR}/assets/fonts/fonts.cmake)

# FigPocket: the Waveshare 1.75C board only (core/board.c, core/qspi_io.c).
idf_component_register(SRCS "core/board.c" "core/qspi_io.c"
                            "core/gfx.c" "core/image.c" "core/shapes.c" "core/shapes_ref.c" "core/text.c" "core/text_fonts.c"
                            "core/theme.c" "core/audio.c" "core/settings.c" "core/imu.c" "core/place.c" "core/console.c" "core/perf.c" "core/pm.c" "core/hwinfo.c"
                            "core/secret.c" "core/part.c" "core/recstore.c" "core/store.c" "core/logring.c" "core/cdinfo.c"
                            "ui/spring.c" "ui/curved_text.c" "ui/scaling_list.c" "ui/icons.c" "ui/list.c" "ui/widgets.c" "ui/pill.c" "ui/circ.c" "ui/carousel.c"
                            "ui/dot_dial.c" "ui/wheels.c" "ui/mode_dial.c" "ui/thermo.c" "ui/ring.c" "ui/slices.c" "ui/pad.c" "ui/dialog.c" "ui/sheet.c"
                            "ui/loading.c" "ui/menu.c" "ui/top_bar.c" "ui/app_icon.c"
                            "sys/nav.c" "sys/rotary.c" "sys/leds.c" "sys/os.c" "sys/device.c" "sys/clock.c" "sys/notify.c" "sys/power.c"
                            "sys/launcher.c" "sys/ongoing.c" "sys/recovery.c" "sys/recovery_ui.c" "sys/store_api.c" "sys/fig_err.c" "sys/wasm_none.c"
                            "third_party/monocypher/monocypher.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "core" "ui" "sys" "third_party/monocypher" "."
                       REQUIRES esp_lcd esp_driver_gpio esp_driver_i2c esp_driver_usb_serial_jtag nvs_flash esp_timer
                                espressif__esp_lcd_co5300 espressif__esp_codec_dev waveshare__esp32_s3_touch_amoled_1_75c
                                esp_driver_spi esp_driver_pcnt esp_driver_rmt esp_driver_ledc esp_mm esp_hw_support esp_pm
                                esp_partition spi_flash espcoredump esp_app_format
                       EMBED_FILES ${FIGOS_FONT_FILES})
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-function -Wno-unused-variable)
