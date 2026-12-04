# The USB port: drive (MSC) and test console (CDC) through esp_tinyusb, the ROM bootloader reboot, and the
# development mode on the USB-Serial/JTAG. See README.md.
set(srcs "usbdev.cpp" "console.cpp")
if(CONFIG_NERF_USB_MODE_TINYUSB)
    list(APPEND srcs "tusb.cpp")
else()
    list(APPEND srcs "usj.cpp")
endif()

# esp_tinyusb comes from idf_component.yml (the component manager adds it to this component's requirements).
idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES
    PRIV_REQUIRES storage fwupdate nerf_core board esp_driver_gpio esp_driver_usb_serial_jtag esp_hw_support esp_rom
                  esp_timer soc)

if(CONFIG_NERF_USB_MODE_TINYUSB)
    # esp_tinyusb defines these TinyUSB MSC callbacks for its own storage layer, which mounts and unmounts the
    # volume by itself. Route TinyUSB's calls to the __wrap_ versions in tusb.cpp instead; -u keeps tusb.cpp's
    # object in the link (it also holds tud_msc_inquiry2_cb and tud_msc_scsi_complete_cb, which override weak
    # defaults). start_stop is not wrapped: --wrap cannot reach it (see tusb.cpp).
    foreach(cb test_unit_ready capacity read10 write10)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=tud_msc_${cb}_cb")
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-u,__wrap_tud_msc_${cb}_cb")
    endforeach()
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-u,tud_msc_inquiry2_cb" "-Wl,-u,tud_msc_scsi_complete_cb")
endif()
