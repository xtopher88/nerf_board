# Power latch, turn-off order, battery, charger and USB power. The latch record format is shared with the bootloader
# hook in bootloader_components/power_latch.
idf_component_register(
    SRCS "power.cpp"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "." "../../bootloader_components/power_latch/include"
    REQUIRES board nerf_core
    PRIV_REQUIRES status_led bootloader_support esp_adc esp_driver_gpio esp_hw_support esp_hal_gpio esp_rom
                  esp_system esp_timer freertos log soc)
