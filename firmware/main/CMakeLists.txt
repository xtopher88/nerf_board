idf_component_register(
    SRCS "main.cpp" "settings.cpp" "player.cpp"
    INCLUDE_DIRS "."
    REQUIRES board nerf_core power status_led storage usbdev fwupdate inputs leds audio imu net link engine
             nvs_flash esp_app_format app_update)
