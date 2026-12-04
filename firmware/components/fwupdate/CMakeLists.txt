# Firmware update by file (system/firmware.bin on the USB drive), rollback confirmation, fw.* test commands.
idf_component_register(
    SRCS "fwupdate.cpp"
    INCLUDE_DIRS "include"
    REQUIRES
    PRIV_REQUIRES storage nerf_core app_update esp_app_format bootloader_support nvs_flash esp_system)
