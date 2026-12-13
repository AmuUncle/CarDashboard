#!/usr/bin/env bash
# ESP-IDF v5.5.6 environment for Git-Bash / MSYS shells.
# Usage:  source tools/idf-env.sh  &&  idf.py -C <project> build
# On Windows cmd.exe use ..\idf-env.cmd + build.cmd instead.
export IDF_ROOT="D:/Software/Espressif/556"
export IDF_PATH="$IDF_ROOT/v5.5.6/esp-idf"
export IDF_TOOLS_PATH="$IDF_ROOT/tools"
export IDF_PYTHON_ENV_PATH="$IDF_ROOT/tools/python/v5.5.6/venv"
export ESP_ROM_ELF_DIR="$IDF_ROOT/tools/esp-rom-elfs/20260528/"
export OPENOCD_SCRIPTS="$IDF_ROOT/tools/openocd-esp32/v0.12.0-esp32-20260831/openocd-esp32/share/openocd/scripts"
export IDF_CCACHE_ENABLE=1
export ESP_IDF_VERSION=5.5

# idf.py refuses to run when it thinks it is inside an MSYS shell.
unset MSYSTEM MINGW_PREFIX MSYSTEM_PREFIX MSYS2_ENV_CONV_EXCL

export PATH="$IDF_ROOT/tools/ccache/4.12.1/ccache-4.12.1-windows-x86_64:$IDF_ROOT/tools/cmake/3.30.2/bin:$IDF_ROOT/tools/dfu-util/0.11/dfu-util-0.11-win64:$IDF_ROOT/tools/ninja/1.12.1:$IDF_ROOT/tools/esp-rom-elfs/20260528:$IDF_ROOT/tools/esp32ulp-elf/2.38_20240113/esp32ulp-elf/bin:$IDF_ROOT/tools/idf-exe/1.0.3:$IDF_ROOT/tools/xtensa-esp-elf/esp-14.2.0_20260121/xtensa-esp-elf/bin:$IDF_ROOT/tools/xtensa-esp-elf-gdb/17.1_20260402/riscv32-esp-elf-gdb/bin:$IDF_ROOT/tools/python/v5.5.6/venv/Scripts:$PATH"

alias idfpy='"$IDF_PYTHON_ENV_PATH/Scripts/python.exe" "$IDF_PATH/tools/idf.py"'
