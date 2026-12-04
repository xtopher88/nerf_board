# Shared by every module: the hardware test registry, the consoles' command runner, a JSON writer, and the
# flash-write pause hooks.
idf_component_register(
    SRCS "hwtest.cpp" "json.cpp" "flash_pause.cpp"
    INCLUDE_DIRS "include"
    REQUIRES console esp_timer freertos)
