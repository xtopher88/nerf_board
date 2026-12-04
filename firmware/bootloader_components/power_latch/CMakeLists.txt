# Bootloader hook for the power latch (PWR_HOLD). Built into the second-stage bootloader only: ESP-IDF adds every
# directory in the project's bootloader_components/ to the bootloader build. The app's power component includes
# include/power_latch/latch_shared.h for the record format.
#
# board/pins.h and board/board.h are C-compatible on purpose; the board component itself is not part of the
# bootloader build, so its include directory is added directly.
idf_component_register(
    SRCS "power_latch.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "../../components/board/include"
    REQUIRES bootloader_support esp_hw_support esp_rom soc
    PRIV_REQUIRES esp_hal_gpio)
