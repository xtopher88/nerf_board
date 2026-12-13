// Motion: BMI270 over I2C, its configuration load, samples and the interrupt (firmware-plan.md section 8).
//
// init() opens the I2C bus and checks that the BMI270 answers with its chip ID, then returns. A task loads Bosch's
// 8 KB configuration file in the background (so it does not delay the boot sound), sets accel +-8 g and gyro
// +-2000 dps at 200 Hz with the data-ready interrupt on INT1 (IMU_INT), and then reads every sample when the pin
// fires. ready() turns true when the first sample arrives.
//
// Axes: samples are in the sensor's own axes as mounted on the board ("board axes"). The sensor is on the back of
// the board and the board's mounting in the blaster is not known yet, so there is no mapping to blaster axes yet;
// it will come from config.json (see kBoardToBody in imu.cpp, the one place to change).
//
// All functions are thread-safe.
#pragma once

#include <cstddef>
#include <cstdint>

#include "driver/i2c_master.h"
#include "esp_err.h"

namespace imu {

struct Sample {
    int64_t t_us;        // esp_timer time when the sample was read (within about 1 ms of the interrupt)
    float ax, ay, az;    // acceleration in g, board axes
    float gx, gy, gz;    // rotation rate in deg/s, board axes
};

// Bring the module up and register its hardware test commands and status. Returns an error if the bus cannot be
// created or the BMI270 does not answer (ESP_ERR_NOT_FOUND) or answers with the wrong chip ID
// (ESP_ERR_INVALID_RESPONSE); the i2c.* commands still work then. Never blocks for long.
esp_err_t init();

// True once the configuration is loaded and samples are arriving.
bool ready();

// The newest sample. False if none yet.
bool latest(Sample& out);

// Every sample, for a stream: copies the samples stored after `cursor` into out (oldest first, at most max) and moves
// cursor past them. Start with cursor = stored() to get only new samples. The last kHistory samples (320 ms at
// 200 Hz) are kept: if the reader falls further behind, the oldest are skipped and counted in *lost.
constexpr size_t kHistory = 64;
uint32_t stored();
size_t since(uint32_t& cursor, Sample* out, size_t max, uint32_t* lost = nullptr);

// Pitch and roll in degrees from a complementary filter (gyro integrated, pulled toward the accelerometer's
// gravity direction). In board axes until the mapping exists. False if no sample yet.
bool attitude(float& pitch_deg, float& roll_deg);

// The I2C bus on I2C_SDA / I2C_SCL at NERF_I2C_HZ, created by init(); nullptr before. The IMU owns it for now; another
// device may be added with i2c_master_bus_add_device() (the driver serialises transactions on the bus).
i2c_master_bus_handle_t bus();

}  // namespace imu
