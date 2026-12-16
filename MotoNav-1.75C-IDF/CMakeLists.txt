# MotoNav-1.75C-IDF — ESP-IDF v5.5.6
# 来源：CircleBase/firmware/CMakeLists.txt 与 HaloWatch-IDF/CMakeLists.txt（均已真机跑通）
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# 照抄源工程 firmware/build.py:50 的 compiler.c.elf.extra_flags：
# IpcStackGuard 用 __wrap_xTaskCreatePinnedToCore 修复 IPC0 栈溢出（README.txt + build.py:50）。
# 必须在 project() 之前设置：IDF 在 project.cmake 内部的 idf_build_executable() 就读取
# LINK_OPTIONS 并固化到 ELF 的 LINK_FLAGS，project() 之后再设不会出现在实际链接命令里。
idf_build_set_property(LINK_OPTIONS "-Wl,--wrap=xTaskCreatePinnedToCore" APPEND)
# T-116 临时诊断：拦截 esp-sr 库内部 assert，ROM 直写 file/line 后交给原 handler。
idf_build_set_property(LINK_OPTIONS "-Wl,--wrap=__assert_func" APPEND)

project(motonav_175c)

# PLAN-086 / T-136：小财犬 DOG2 资源（静态财神 + 图片序列）放独立 Flash data 分区，
# 避免 RLE 进入 app .rodata/PSRAM 映射窗口。旧 dog_frames.bin（DOG1 动画）保留作回退，不再烧录。
esptool_py_flash_to_partition(flash "dogres"
    "${CMAKE_CURRENT_SOURCE_DIR}/main/app/resources/dog_pack.bin")

# 源工程 Arduino 构建未开 -Werror；源头文件里有同行的 if/else 紧凑写法（AppleMediaClient.h:135、
# DeviceInstruments.h:128），IDF 的 -Werror=misleading-indentation 会拒绝。保持源工程零改动，关掉该警告。
idf_build_set_property(COMPILE_OPTIONS "-Wno-error=misleading-indentation" APPEND)
idf_build_set_property(COMPILE_OPTIONS "-Wno-error=format-truncation" APPEND)

# SensorLib 与源工程一样走 Arduino API 分支（其 begin(TwoWire&,...)、touch begin(Wire,addr,sda,scl)
# 都由 #if defined(ARDUINO) 门控）；Arduino.h / TwoWire / Stream 由 main/compat 垫片提供。
# 这是源工程 build.py 的真实编译环境（arduino-cli + esp32 core），不是臆造。
idf_build_set_property(COMPILE_OPTIONS "-DARDUINO=10812" APPEND)
