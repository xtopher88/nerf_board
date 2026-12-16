# The config protocol link (firmware-plan.md section 10): framing, MessagePack and request handling (portable, also
# built for the host tests), and on the board the Bluetooth transport and the board's commands. See README.md.
set(LINK_PORTABLE "codec.cpp" "server.cpp" "sense.cpp")

if(ESP_PLATFORM)
    idf_component_register(
        SRCS ${LINK_PORTABLE} "link.cpp" "commands.cpp" "ble.cpp"
        INCLUDE_DIRS "include"
        REQUIRES engine
        PRIV_REQUIRES board nerf_core storage power imu inputs bt esp_timer esp_app_format)
else()
    list(TRANSFORM LINK_PORTABLE PREPEND "${CMAKE_CURRENT_LIST_DIR}/")
    add_library(nerf_link STATIC ${LINK_PORTABLE})
    target_include_directories(nerf_link PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
    target_link_libraries(nerf_link PUBLIC engine)
    target_compile_features(nerf_link PUBLIC cxx_std_17)
endif()
