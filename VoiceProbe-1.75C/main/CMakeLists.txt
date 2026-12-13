idf_component_register(
    SRCS
        "app_main.c"
        "voice_words.c"
        "audio/audio_hw.c"
        "sr/sr_engine.c"
        "ui/ui.c"
        "ui/font_zh_24.c"
        "ui/font_zh_16.c"
        "stats/stats.c"
    INCLUDE_DIRS "." "audio" "sr" "ui" "stats"
)
