# figOS: the device OS. core/ services, ui/ toolkit, sys/ system UI and the app API (sys/figos.h).
include(${CMAKE_CURRENT_LIST_DIR}/assets/fonts/fonts.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/bt/CMakeLists.txt)

# The board's own code (design/os/multi-size.md section 3.1): one file implementing core/board.h per board.
idf_build_get_property(figos_board FIGOS_BOARD)
if(figos_board STREQUAL "crowpanel-1.28")
  set(FIGOS_BOARD_SRCS "core/board_crowpanel.c")
else()
  set(FIGOS_BOARD_SRCS "core/board.c" "core/qspi_io.c")
endif()
# PLAN-018: the 3.34 MiB dial bank is embedded in the app image on the 32 MiB Waveshare board, so the four art-heavy
# MotoNav dials no longer need a separate assets_1 flash bank (or a separate esptool write). CrowPanel's 16 MiB table
# has no assets partitions and its app slot is ~5.5 MiB, so it keeps the placeholder path and does not embed the bank.
if(NOT figos_board STREQUAL "crowpanel-1.28")
  set(FIG_DIAL_BANK_FILE "assets/dials/dial_bank.bin")
  # Use CMAKE_CURRENT_LIST_DIR, not CMAKE_CURRENT_SOURCE_DIR: IDF's requirements pass
  # include()s this file, where CMAKE_CURRENT_SOURCE_DIR is the caller's (build) dir.
  if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/${FIG_DIAL_BANK_FILE}")
    message(FATAL_ERROR "dial bank is missing: run 'python tools/gen_dial_assets.py' from the project root")
  endif()
else()
  set(FIG_DIAL_BANK_FILE)
endif()

# PLAN-023: the 636 KiB boot splash (466×466 RGB888, tools/gen_splash.py) is embedded on the 32 MiB Waveshare
# board only; os.c draws it once after board+gfx so the panel shows the logo through the voice/BLE stages.
# CrowPanel's 16 MiB app slot has no room and its 240 px frame would overflow the copy, so it skips both.
if(NOT figos_board STREQUAL "crowpanel-1.28")
  set(FIG_SPLASH_FILE "assets/images/boot_splash.bin")
  if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/${FIG_SPLASH_FILE}")
    message(FATAL_ERROR "boot splash is missing: run 'python tools/gen_splash.py' from the project root")
  endif()
else()
  set(FIG_SPLASH_FILE)
endif()

# PLAN-019: offline speech only on the 32 MiB Waveshare board. CrowPanel (16 MiB, no audio/models) omits the
# component dependency; voice.c is an empty TU there, so it needs no esp-sr headers.
if(NOT figos_board STREQUAL "crowpanel-1.28")
  set(FIG_VOICE_REQ esp-sr)
else()
  set(FIG_VOICE_REQ)
endif()

idf_component_register(SRCS ${FIGOS_BOARD_SRCS} "core/gfx.c" "core/image.c" "core/shapes.c" "core/shapes_ref.c" "core/text.c" "core/text_fonts.c"
                            "core/theme.c" "core/audio.c" "core/settings.c" "core/imu.c" "core/place.c" "core/console.c" "core/perf.c" "core/pm.c" "core/hwinfo.c"
                            "ui/spring.c" "ui/curved_text.c" "ui/scaling_list.c" "ui/icons.c" "ui/list.c" "ui/widgets.c" "ui/pill.c" "ui/circ.c" "ui/carousel.c" "ui/dot_dial.c" "ui/wheels.c" "ui/mode_dial.c" "ui/thermo.c" "ui/ring.c" "ui/slices.c" "ui/pad.c" "ui/dialog.c" "ui/sheet.c" "ui/talkbar.c" "ui/text_edit.c" "ui/textview.c" "ui/loading.c"
                            "sys/nav.c" "sys/rotary.c" "sys/leds.c" "sys/os.c" "sys/home.c" "sys/qs.c" "sys/settings_app.c" "sys/clock.c" "sys/lunar.c" "sys/fig_weather.c" "sys/fig_cruise.c" "sys/fig_guidance.c" "sys/fig_dial_art.c" "sys/fig_userbg.c" "sys/datetime_ui.c" "sys/notify.c" "sys/power.c" "sys/launcher.c" "sys/tour.c"                             "sys/face.c" "sys/face_classic.c" "ui/menu.c" "ui/top_bar.c" "ui/app_icon.c" "sys/settings_icon.c"
                            "core/secret.c" "sys/perm.c" "sys/recovery.c" "sys/recovery_ui.c" "sys/store_api.c" "sys/fig_err.c" "core/part.c" "core/recstore.c" "core/store.c" "core/logring.c" "core/cdinfo.c"
                            "sys/voice.c"
                            "third_party/monocypher/monocypher.c"
                            "dial/robot_face/src/robot_face.c" "dial/robot_face/src/robot_face_draw.c" "dial/robot_face/src/robot_face_emoji.c"
                            "dial/robot_face/src/robot_face_model.c" "dial/robot_face/src/robot_face_noise.c"
                            "dial/robot_face/src/robot_face_overlays.c" "dial/robot_face/src/robot_face_presets.c"
                            "sys/wasm_apps.c"
                            ${FIG_BT_SRCS}
                       INCLUDE_DIRS "include" ${FIG_BT_INCLUDE_DIRS}
                       PRIV_INCLUDE_DIRS "core" "ui" "sys" "third_party/monocypher" "dial/robot_face/include" "dial/robot_face/src" "."
                       REQUIRES esp_lcd esp_driver_gpio esp_driver_i2c esp_driver_usb_serial_jtag nvs_flash esp_timer bt
                                espressif__esp_lcd_co5300 espressif__esp_codec_dev waveshare__esp32_s3_touch_amoled_1_75c espressif__esp_lcd_gc9a01 espressif__led_strip esp_driver_spi esp_driver_pcnt esp_driver_rmt esp_driver_ledc esp_mm esp_hw_support esp_pm esp_partition spi_flash espcoredump esp_app_format wamr ${FIG_VOICE_REQ}
                       EMBED_FILES ${FIGOS_FONT_FILES} "assets/test/dictation.pcm"
                                  "assets/images/cruise_bg0.bin" "assets/images/cruise_bg1.bin" "assets/images/cruise_glow.bin"
                                  ${FIG_SPLASH_FILE}
                                  ${FIG_DIAL_BANK_FILE})
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-function -Wno-unused-variable)
