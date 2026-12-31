# FigPocket — a pocket game console on figOS for the Waveshare ESP32-S3-Touch-AMOLED-1.75C.
# Build: . ~/esp/esp-idf/export.sh && idf.py build (flash: bin/figos-board flash).
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/apps)
set(FIGOS_BOARD waveshare-amoled-1.75c)
# No WiFi, no Bluetooth, no network: keep IDF's wireless and HTTP components out of the build graph.
set(EXCLUDE_COMPONENTS
    bt
    wpa_supplicant esp_coex
    esp_http_client esp_http_server esp_https_server esp_https_ota
    esp-tls tcp_transport http_parser
    protocomm wifi_provisioning esp_local_ctrl
    mqtt openthread ieee802154 esp_hal_ieee802154
    esp_hid esp_eth)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(FIGOS_BOARD ${FIGOS_BOARD})
# The version in the app description (what esp_app_get_description and `version` show): core/fig_version.h's number,
# then the commit. Worked out when CMake runs, so a commit reconfigures; -dirty is as of that run.
file(STRINGS components/figos/core/fig_version.h fig_v REGEX "^#define FIG_OS_VERSION")
string(REGEX MATCH "\"([^\"]+)\"" fig_v "${fig_v}")
set(fig_v ${CMAKE_MATCH_1})
execute_process(COMMAND git rev-parse --short=8 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE fig_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE fig_dirty ERROR_QUIET)
if(NOT fig_commit)
  set(fig_commit unknown)
elseif(fig_dirty)
  string(APPEND fig_commit -dirty)
endif()
set(PROJECT_VER "${fig_v}+${fig_commit}")
if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/.git/logs/HEAD)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/.git/logs/HEAD)
endif()
project(FigPocket)

# esp_common probes every optional error-code header with __has_include(). esp_wifi stays in the build graph as a
# config-only component (CONFIG_ESP_WIFI_ENABLED=n, no lwIP), so esp_mesh.h is found and includes lwip/ip_addr.h,
# which this build does not provide. Mesh error strings are unused: suppress that header for esp_common only so
# esp_err_to_name.c compiles without restoring lwIP.
idf_component_get_property(fig_esp_common_lib esp_common COMPONENT_LIB)
target_compile_definitions(${fig_esp_common_lib} PRIVATE __ESP_MESH_H__=1)
