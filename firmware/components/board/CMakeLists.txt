# Pins (generated from design.py) and board facts. Header-only, so the bootloader hook can use it too.
idf_component_register(INCLUDE_DIRS "include" REQUIRES esp_driver_gpio)
