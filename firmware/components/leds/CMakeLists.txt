# LED output. core.cpp and effects.cpp are plain C++ (no ESP-IDF) so they can get host unit tests.
idf_component_register(
    SRCS "leds.cpp" "commands.cpp" "core.cpp" "effects.cpp"
    INCLUDE_DIRS "include"
    REQUIRES board nerf_core esp_driver_gpio esp_driver_spi esp_driver_rmt esp_timer)
