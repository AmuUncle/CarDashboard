# 单编译单元：源工程 86 个 .h 靠 #include 顺序共享全局变量，拆组件必炸（PLAN-000 §5.2）
# 结构照抄 HaloWatch-IDF/main/CMakeLists.txt（SRCS + INCLUDE_DIRS + REQUIRES 显式列依赖）

# P2-B：SensorLib 全部 .cpp（源工程 build.py 用 arduino-cli 自动编 libraries 下全部 .cpp）。
# ARDUINO 宏已在顶层 CMakeLists 定义，库走 Arduino API 分支（begin(TwoWire&,...)，与业务调用一致）。
file(GLOB_RECURSE SENSORLIB_SRCS "app/libraries/SensorLib/src/*.cpp")

idf_component_register(
    SRCS
        "app_main.cpp"
        "compat/ArduinoCompat.cpp"
        ${SENSORLIB_SRCS}
        "compat/SerialCompat.cpp"
        "compat/WireCompat.cpp"
        "compat/AssertDiag.c"
        # P2-B：源工程 app/src/audio/es8311.c 原样接入（开机音 DAC）。它 include 的
        # esp32-hal-i2c.h 由 compat 提供，底层复用 WireCompat 的 I2C0 总线。
        "app/src/audio/es8311.c"
        "compat/ArduinoHalI2c.cpp"
        "compat/PrefsCompat.cpp"
        # P2-A：BLE 垫片原生内核（NUS + HID + DIS + BAS + 安全；静态 GATT 表 + 统一 gap 分发）
        "compat/ble_nimble_core.cpp"
        # P2-B：源工程 build.py:50 的 IPC 栈守卫（--wrap=xTaskCreatePinnedToCore，顶层 CMakeLists 已设链接选项）
        "app/libraries/MotoNavIpcStackGuard/src/MotoNavIpcStackGuard.cpp"
        # P1：GFX 库核心 8 文件以独立编译单元接入（与 Arduino 构建一致；它们只 include
        # 自己的头，不碰业务符号，单编译单元原则只约束业务 .h，PLAN-002 §3 第 5 项）
        "app/libraries/GFX_Library_for_Arduino/src/Arduino_DataBus.cpp"
        "app/libraries/GFX_Library_for_Arduino/src/Arduino_G.cpp"
        "app/libraries/GFX_Library_for_Arduino/src/Arduino_GFX.cpp"
        "app/libraries/GFX_Library_for_Arduino/src/Arduino_TFT.cpp"
        "app/libraries/GFX_Library_for_Arduino/src/Arduino_OLED.cpp"
        "app/libraries/GFX_Library_for_Arduino/src/databus/Arduino_ESP32QSPI.cpp"
        "app/libraries/GFX_Library_for_Arduino/src/display/Arduino_CO5300.cpp"
        "app/libraries/GFX_Library_for_Arduino/src/canvas/Arduino_Canvas.cpp"
        # PLAN-034：全量中文点阵字库编进镜像，巡航精简仪表用 cnText 直画中文。
        "app/resources/cn_assets.cpp"
        # PLAN-035：巡航背景图 RGB565 裸数组（独立 TU，避免 1.66 MB 初始化列表拖慢主编译单元）。
        "app/resources/cruise_bg.cpp"
        # PLAN-081 / T-128：Halo 光环表盘预烘焙底板（两张 466x466，独立 TU 避免拖慢主编译单元）。
        "app/resources/halo_plate.cpp"
        # PLAN-082 / T-130：夏日圆盘材质索引图 + Q4 数字轮廓表（独立 TU 避免拖慢主编译单元）。
        "app/resources/summer_tables.cpp"
        # 应用中心 9 个占位图标，APPI v1（96x96 RGB565+alpha RLE，131KiB，独立 TU）。
        "app/resources/apps_icons.cpp"
        # T-139：驾驶员表盘三态插画，DRVF v1（300x300 RGB565 RLE，210KiB，独立 TU）。
        "app/resources/driver_faces.cpp"
        # PLAN-044：超速红环 alpha 遮罩 RLE（运行时叠加），独立 TU。
        # 替代原 cruise_bg_over.cpp（预合成超速图 424KiB），省 357.5KiB Flash。
        "app/resources/cruise_glow.cpp"
        # T-064：第1套巡航背景（bg4-2 静态图）+ 多套索引层，独立 TU。
        # 原 4 帧动图（cruise_bg2_f0..f3）已改静态，仅保留单帧 cruise_bg2.cpp。
        # 第0套 cruise_bg.cpp 保持不变（已验收字节不动）。
        "app/resources/cruise_bg2.cpp"
        "app/resources/cruise_bg_sets.cpp"
        # PLAN-077 / T-103：离线语音（esp-sr 2.4.7 vendor 组件）。纯 C TU，不碰业务 .h。
        # audio_hw.c 不依赖 Waveshare BSP：复用主工程 I2C0 + 自建 I2S 直驱 ES7210。
        # voice_i2c_bridge.cpp 把 Wire.busHandle() 暴露给 C（C++ 单文件，仅桥接）。
        "app/src/voice/audio_hw.c"
        "app/src/voice/sr_engine.c"
        "app/src/voice/voice_words.c"
        "app/src/voice/voice_i2c_bridge.cpp"
        # PLAN-062：robot-face v0.3.1 表情动画库 7 个 core .c（独立 TU，纯 C99，无 malloc/全局状态）。
        # 不取 face_ssd1306.c（I2C 适配器，会引入 esp_lcd/i2c 依赖）；只依赖 math.h/string.h。
        "app/libraries/robot_face/src/face.c"
        "app/libraries/robot_face/src/face_draw.c"
        "app/libraries/robot_face/src/face_emoji.c"
        "app/libraries/robot_face/src/face_model.c"
        "app/libraries/robot_face/src/face_noise.c"
        "app/libraries/robot_face/src/face_overlays.c"
        "app/libraries/robot_face/src/face_presets.c"
        # PLAN-088 / T-108：公历→农历换算（独立 C TU，纯查表，1901~2099）
        "app/src/time/lunar.c"
    INCLUDE_DIRS
        "."
        "compat"
        "app"
        "app/src"
        "app/src/audio"
        "app/src/voice"
        "app/src/time"
        "app/libraries/GFX_Library_for_Arduino/src"
        "app/libraries/SensorLib/src"
        "app/libraries/MotoNavIpcStackGuard"
        "app/libraries/MotoNavIpcStackGuard/src"
        "app/libraries/robot_face/include"
        "app/libraries/robot_face/src"
    REQUIRES
        nvs_flash
        esp_system
        esp_timer
        esp_psram
        esp_partition
        driver
        bt
        freertos
        heap
        esp_hw_support
        soc
        esp-sr
        esp_codec_dev
        esp-dsp
        dl_fft
        cjson
        spiffs
)
