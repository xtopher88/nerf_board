# Sound: I2S to the MAX98357A, the amplifier order, a small mixer, tones and WAV playback. See README.md.
# wav.cpp has no ESP-IDF dependencies, so the host unit tests can build it later.
idf_component_register(
    SRCS "audio.cpp" "wav.cpp"
    INCLUDE_DIRS "include"
    REQUIRES board nerf_core
    PRIV_REQUIRES esp_driver_i2s esp_driver_gpio esp_timer heap)
