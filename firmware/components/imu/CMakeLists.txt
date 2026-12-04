# Motion: BMI270 over I2C, using Bosch's BMI270 SensorAPI (bmi270_api/, vendored unchanged; see VENDOR.txt).
idf_component_register(
    SRCS "imu.cpp" "bmi270_api/bmi2.c" "bmi270_api/bmi270.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "bmi270_api"
    REQUIRES board nerf_core esp_driver_i2c
    PRIV_REQUIRES esp_driver_gpio esp_timer)
