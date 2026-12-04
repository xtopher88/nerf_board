idf_component_register(
    SRCS "status_led.cpp"
    INCLUDE_DIRS "include"
    REQUIRES board nerf_core
    PRIV_REQUIRES esp_driver_gpio esp_timer freertos log)
