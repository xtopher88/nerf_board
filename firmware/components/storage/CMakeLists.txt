# The USB drive's FAT volume on the `storage` partition (wear levelling), its ownership (firmware or PC), the fs.*
# test commands and system/log.txt. See components/usbdev/README.md.
idf_component_register(
    SRCS "storage.cpp" "storage_cmds.cpp"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES nerf_core
    PRIV_REQUIRES fatfs wear_levelling esp_partition spi_flash esp_timer vfs)
