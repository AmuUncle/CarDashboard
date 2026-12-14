# VoiceProbe-1.75C — ESP32-S3-Touch-AMOLED-1.75C voice wake/command validation
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# espressif/zlib 1.4.0 组件包漏打 zconf.h（CHECKSUMS.json 中也没有），
# 但内层 zlib/CMakeLists.txt:54,59 会 file(READ zconf.h)，导致 configure 失败。
# 包内 zconf.h.in 与官方 zconf.h 内容一致，仅换行不同；内层按 245/244 字节
# 切分，必须是 LF（CRLF 切分错位），故用 configure_file 强制 NEWLINE_STYLE LF。
# zconf.h 被上游 .gitignore 忽略，每次 configure 自检补全。
set(_vp_zlib_dir "${CMAKE_CURRENT_LIST_DIR}/managed_components/espressif__zlib/zlib")
if(EXISTS "${_vp_zlib_dir}/zconf.h.in" AND NOT EXISTS "${_vp_zlib_dir}/zconf.h")
    configure_file("${_vp_zlib_dir}/zconf.h.in" "${_vp_zlib_dir}/zconf.h" @ONLY NEWLINE_STYLE LF)
    message(STATUS "zlib: generated missing zconf.h from zconf.h.in")
endif()
unset(_vp_zlib_dir)

add_compile_options(-Wno-format)
project(VoiceProbe_175C)
