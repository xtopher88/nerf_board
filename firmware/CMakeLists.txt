# Nerf board firmware (ESP-IDF 6.0, C++). See README.md.
cmake_minimum_required(VERSION 3.22)

# Base settings, then one fragment per subsystem, so each component's owner edits only its own file.
set(SDKCONFIG_DEFAULTS
    "sdkconfig.defaults"
    "config/usb.defaults"
    "config/net.defaults"
    "config/ble.defaults"
    "config/audio.defaults"
    "config/power.defaults")

# Overlays on top, e.g. the development USB mode:
#   idf.py -B build_jtag -D SDKCONFIG=build_jtag/sdkconfig -D NERF_EXTRA_DEFAULTS=config/usb_jtag.defaults build
if(DEFINED NERF_EXTRA_DEFAULTS)
    list(APPEND SDKCONFIG_DEFAULTS ${NERF_EXTRA_DEFAULTS})
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nerf_fw)
