# Host unit tests: the parts of the firmware that need no hardware, built for the PC.
#   python tools/host_test.py          (configures, builds and runs; finds the compiler)
cmake_minimum_required(VERSION 3.16)
project(nerf_host_tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

set(FW "${CMAKE_CURRENT_LIST_DIR}/../..")
add_subdirectory("${FW}/components/engine" engine)
add_subdirectory("${FW}/components/link" link)

# Portable parts of other components.
add_library(portable STATIC
    "${FW}/components/leds/core.cpp"
    "${FW}/components/leds/effects.cpp"
    "${FW}/components/audio/wav.cpp")
target_include_directories(portable PUBLIC
    "${FW}/components/leds/include"
    "${FW}/components/leds"
    "${FW}/components/audio")

add_executable(host_tests
    main.cpp
    test_value.cpp
    test_profile.cpp
    test_engine.cpp
    test_motion.cpp
    test_lights_buttons.cpp
    test_link.cpp
    test_wav.cpp)
target_link_libraries(host_tests PRIVATE engine nerf_link portable)
target_compile_definitions(host_tests PRIVATE EXAMPLES_DIR="${FW}/examples"
    LINK_VECTORS="${CMAKE_CURRENT_LIST_DIR}/link_vectors.json"
    WAV_DATA_DIR="${CMAKE_CURRENT_LIST_DIR}/data")

enable_testing()
add_test(NAME host_tests COMMAND host_tests)
