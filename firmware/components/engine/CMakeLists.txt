# The behaviour engine: plain C++17, no ESP-IDF. The same sources build as an ESP-IDF component, as a library for
# the host tests (firmware/test/host) and as WebAssembly for the page (web/engine/).
set(ENGINE_SRCS
    "value.cpp"
    "profile.cpp"
    "motion.cpp"
    "lights.cpp"
    "buttons.cpp"
    "engine.cpp"
    "trace.cpp")

if(ESP_PLATFORM)
    idf_component_register(SRCS ${ENGINE_SRCS} INCLUDE_DIRS "include")
else()
    list(TRANSFORM ENGINE_SRCS PREPEND "${CMAKE_CURRENT_LIST_DIR}/")
    add_library(engine STATIC ${ENGINE_SRCS})
    target_include_directories(engine PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
    target_compile_features(engine PUBLIC cxx_std_17)
endif()
