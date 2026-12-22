// Host builds do not include the ESP-IDF heap capability APIs or HYC components.
// hyc_diag_init() is a no-op defined in src/board_host.c (the real header stays includable).
