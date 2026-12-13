// Motion: BMI270 over I2C with Bosch's SensorAPI (bmi270_api/, vendored). See README.md.
#include "imu/imu.h"

#include <atomic>
#include <cmath>
#include <cstring>

#include "bmi270.h"
#include "board/board.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nerf_core/hwtest.h"
#include "nerf_core/json.h"

namespace imu {
namespace {

const char* TAG = "imu";

constexpr uint8_t kChipId = BMI270_CHIP_ID;  // 0x24
constexpr int kXferMs = 50;                  // I2C transaction timeout
constexpr float kOdrHz = 200.0f;             // firmware-plan.md section 8
constexpr float kAccRangeG = BMI2_ACC_RANGE_8G_VAL;
constexpr float kGyrRangeDps = BMI2_GYR_RANGE_2000_VAL;
constexpr float kAlpha = 0.98f;              // complementary filter: weight of the integrated gyro
constexpr uint32_t kPollMs = 50;             // read anyway if no interrupt comes for this long

// Board axes -> blaster ("body") axes: x down the barrel, y to the left, z up. Identity until config.json gives the
// mounting (firmware-plan.md section 8, TODO.md). The sensor is on the back of the board, so expect at least one
// sign flip. Only the attitude uses this; Sample stays in board axes.
struct AxisMap {
    uint8_t src[3];  // body axis i takes board axis src[i]
    int8_t sign[3];
};
constexpr AxisMap kBoardToBody = {{0, 1, 2}, {1, 1, 1}};

enum class State : uint8_t { Absent, Loading, Running, SelfTest, Error };

const char* to_string(State s) {
    switch (s) {
        case State::Absent: return "absent";
        case State::Loading: return "loading";
        case State::Running: return "running";
        case State::SelfTest: return "selftest";
        case State::Error: return "error";
    }
    return "?";
}

i2c_master_bus_handle_t g_bus = nullptr;
i2c_master_dev_handle_t g_dev = nullptr;
bmi2_dev g_bmi = {};
SemaphoreHandle_t g_dev_lock = nullptr;  // the bmi2_dev and the sensor: task reads vs commands
TaskHandle_t g_task = nullptr;

std::atomic<State> g_state{State::Absent};
std::atomic<int> g_bmi_err{0};
std::atomic<uint32_t> g_load_ms{0};
std::atomic<uint32_t> g_read_errors{0};
std::atomic<uint32_t> g_polled{0};
DRAM_ATTR volatile uint32_t g_int_count = 0;  // written by the GPIO ISR only

// Latest sample and attitude, under g_mux.
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
Sample g_sample = {};
bool g_have_sample = false;
float g_pitch = 0.0f, g_roll = 0.0f;
float g_rate_hz = 0.0f;
Sample g_hist[kHistory];  // ring: sample n is at g_hist[n % kHistory]
uint32_t g_stored = 0;    // samples stored since boot

// ---- Bosch SensorAPI interface ----

BMI2_INTF_RETURN_TYPE bmi_read(uint8_t reg, uint8_t* data, uint32_t len, void* intf) {
    auto dev = static_cast<i2c_master_dev_handle_t>(intf);
    return i2c_master_transmit_receive(dev, &reg, 1, data, len, kXferMs) == ESP_OK ? BMI2_INTF_RET_SUCCESS : -1;
}

BMI2_INTF_RETURN_TYPE bmi_write(uint8_t reg, const uint8_t* data, uint32_t len, void* intf) {
    auto dev = static_cast<i2c_master_dev_handle_t>(intf);
    i2c_master_transmit_multi_buffer_info_t bufs[2] = {{&reg, 1}, {data, len}};
    return i2c_master_multi_buffer_transmit(dev, bufs, 2, kXferMs) == ESP_OK ? BMI2_INTF_RET_SUCCESS : -1;
}

void bmi_delay(uint32_t us, void*) {
    if (us < 1000) {
        esp_rom_delay_us(us);
    } else {
        // vTaskDelay(n) can return up to one tick early: add one.
        vTaskDelay(pdMS_TO_TICKS((us + 999) / 1000) + 1);
    }
}

const char* bmi_err_name(int e) {
    switch (e) {
        case BMI2_OK: return "ok";
        case BMI2_E_NULL_PTR: return "null pointer";
        case BMI2_E_COM_FAIL: return "I2C communication failed";
        case BMI2_E_DEV_NOT_FOUND: return "device not found (wrong chip ID)";
        case BMI2_E_OUT_OF_RANGE: return "out of range";
        case BMI2_E_ACC_INVALID_CFG: return "invalid accel config";
        case BMI2_E_GYRO_INVALID_CFG: return "invalid gyro config";
        case BMI2_E_ACC_GYR_INVALID_CFG: return "invalid accel/gyro config";
        case BMI2_E_CONFIG_LOAD: return "config file load failed";
        case BMI2_E_SELF_TEST_FAIL: return "self-test failed";
        case BMI2_E_INVALID_INT_PIN: return "invalid interrupt pin";
        default: return "BMI2 error";
    }
}

// Soft reset, 8 KB config load (bmi270_init), then ranges, rates and the data-ready interrupt. Call with g_dev_lock.
int8_t configure() {
    g_state = State::Loading;
    g_bmi = {};
    g_bmi.intf = BMI2_I2C_INTF;
    g_bmi.read = bmi_read;
    g_bmi.write = bmi_write;
    g_bmi.delay_us = bmi_delay;
    g_bmi.intf_ptr = g_dev;
    g_bmi.read_write_len = 128;  // config file burst size: even, and divides 8192
    g_bmi.config_file_ptr = nullptr;  // Bosch's file in bmi270.c

    const int64_t t0 = esp_timer_get_time();
    int8_t r = bmi270_init(&g_bmi);
    g_load_ms = static_cast<uint32_t>((esp_timer_get_time() - t0) / 1000);
    if (r != BMI2_OK) return r;

    bmi2_sens_config cfg[2] = {};
    cfg[0].type = BMI2_ACCEL;
    cfg[1].type = BMI2_GYRO;
    r = bmi2_get_sensor_config(cfg, 2, &g_bmi);
    if (r != BMI2_OK) return r;
    r = bmi2_map_data_int(BMI2_DRDY_INT, BMI2_INT1, &g_bmi);
    if (r != BMI2_OK) return r;

    cfg[0].cfg.acc.odr = BMI2_ACC_ODR_200HZ;
    cfg[0].cfg.acc.range = BMI2_ACC_RANGE_8G;
    cfg[0].cfg.acc.bwp = BMI2_ACC_NORMAL_AVG4;
    cfg[0].cfg.acc.filter_perf = BMI2_PERF_OPT_MODE;
    cfg[1].cfg.gyr.odr = BMI2_GYR_ODR_200HZ;
    cfg[1].cfg.gyr.range = BMI2_GYR_RANGE_2000;
    cfg[1].cfg.gyr.bwp = BMI2_GYR_NORMAL_MODE;
    cfg[1].cfg.gyr.noise_perf = BMI2_PERF_OPT_MODE;
    cfg[1].cfg.gyr.filter_perf = BMI2_PERF_OPT_MODE;

    // INT1: push-pull, active high, pulsed (not latched), so a missed edge cannot stop the stream.
    bmi2_int_pin_config pin = {};
    r = bmi2_get_int_pin_config(&pin, &g_bmi);
    if (r != BMI2_OK) return r;
    pin.pin_type = BMI2_INT1;
    pin.pin_cfg[0].input_en = BMI2_INT_INPUT_DISABLE;
    pin.pin_cfg[0].lvl = BMI2_INT_ACTIVE_HIGH;
    pin.pin_cfg[0].od = BMI2_INT_PUSH_PULL;
    pin.pin_cfg[0].output_en = BMI2_INT_OUTPUT_ENABLE;
    pin.int_latch = BMI2_INT_NON_LATCH;
    r = bmi2_set_int_pin_config(&pin, &g_bmi);
    if (r != BMI2_OK) return r;
    r = bmi2_set_sensor_config(cfg, 2, &g_bmi);
    if (r != BMI2_OK) return r;

    const uint8_t sensors[2] = {BMI2_ACCEL, BMI2_GYRO};
    r = bmi2_sensor_enable(sensors, 2, &g_bmi);  // after the configuration (Bosch's note)
    if (r != BMI2_OK) return r;
    // Advanced power save adds 450 us after every register access; the sensors run continuously anyway.
    return bmi2_set_adv_power_save(BMI2_DISABLE, &g_bmi);
}

int8_t configure_and_report() {
    int8_t r = configure();
    g_bmi_err = r;
    g_state = r == BMI2_OK ? State::Running : State::Error;
    if (r == BMI2_OK)
        ESP_LOGI(TAG, "BMI270 configured (config load %u ms): +-8 g, +-2000 dps, 200 Hz, data ready on INT1",
                 static_cast<unsigned>(g_load_ms.load()));
    else
        ESP_LOGE(TAG, "BMI270 setup failed: %d (%s)", r, bmi_err_name(r));
    return r;
}

// ---- Samples ----

void IRAM_ATTR on_int(void*) {
    g_int_count = g_int_count + 1;
    BaseType_t woken = pdFALSE;
    if (g_task) vTaskNotifyGiveFromISR(g_task, &woken);
    if (woken) portYIELD_FROM_ISR();
}

constexpr float kRadToDeg = 57.2957795f;

void store(const bmi2_sens_data& d, int64_t t_us) {
    Sample s;
    s.t_us = t_us;
    const float ka = kAccRangeG / 32768.0f;
    const float kg = kGyrRangeDps / 32768.0f;
    s.ax = d.acc.x * ka;
    s.ay = d.acc.y * ka;
    s.az = d.acc.z * ka;
    s.gx = d.gyr.x * kg;
    s.gy = d.gyr.y * kg;
    s.gz = d.gyr.z * kg;

    const float a_board[3] = {s.ax, s.ay, s.az};
    const float g_board[3] = {s.gx, s.gy, s.gz};
    float a[3], g[3];
    for (int i = 0; i < 3; ++i) {
        a[i] = kBoardToBody.sign[i] * a_board[kBoardToBody.src[i]];
        g[i] = kBoardToBody.sign[i] * g_board[kBoardToBody.src[i]];
    }
    const float acc_pitch = atan2f(-a[0], sqrtf(a[1] * a[1] + a[2] * a[2])) * kRadToDeg;
    const float acc_roll = atan2f(a[1], a[2]) * kRadToDeg;
    const float mag = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    const bool acc_trust = mag > 0.7f && mag < 1.3f;  // not during recoil or a swing

    // Filter state: only this task touches it. A reconfigure (self-test) restarts it from the accelerometer.
    static bool s_init = false;
    static float s_pitch = 0.0f, s_roll = 0.0f;
    static int64_t s_last_us = 0;
    static int64_t s_win_us = 0;
    static uint32_t s_win_n = 0;
    static float s_rate = 0.0f;

    float dt = static_cast<float>(t_us - s_last_us) * 1e-6f;
    if (!s_init || dt < 0.0f || dt > 0.1f) {
        s_pitch = acc_pitch;
        s_roll = acc_roll;
        s_init = true;
    } else {
        float p = s_pitch + g[1] * dt;  // small-angle: rate about y is pitch rate, about x is roll rate
        float r = s_roll + g[0] * dt;
        if (acc_trust) {
            p = kAlpha * p + (1.0f - kAlpha) * acc_pitch;
            // Roll wraps at +-180: blend toward the accelerometer along the short way round.
            float dr = acc_roll - r;
            if (dr > 180.0f) dr -= 360.0f;
            if (dr < -180.0f) dr += 360.0f;
            r += (1.0f - kAlpha) * dr;
        }
        if (r > 180.0f) r -= 360.0f;
        if (r < -180.0f) r += 360.0f;
        s_pitch = p;
        s_roll = r;
    }
    s_last_us = t_us;

    if (s_win_us == 0 || t_us - s_win_us > 5000000) {  // first sample, or after a long gap
        s_win_us = t_us;
        s_win_n = 0;
    }
    ++s_win_n;
    if (t_us - s_win_us >= 1000000) {
        s_rate = static_cast<float>(s_win_n - 1) * 1e6f / static_cast<float>(t_us - s_win_us);
        s_win_us = t_us;
        s_win_n = 1;
    }

    taskENTER_CRITICAL(&g_mux);
    g_sample = s;
    g_have_sample = true;
    g_hist[g_stored % kHistory] = s;
    ++g_stored;
    g_pitch = s_pitch;
    g_roll = s_roll;
    g_rate_hz = s_rate;
    taskEXIT_CRITICAL(&g_mux);
}

void imu_task(void*) {
    xSemaphoreTake(g_dev_lock, portMAX_DELAY);
    configure_and_report();
    xSemaphoreGive(g_dev_lock);

    for (;;) {
        const uint32_t notified = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kPollMs));
        if (g_state != State::Running) continue;
        if (xSemaphoreTake(g_dev_lock, pdMS_TO_TICKS(10)) != pdTRUE) continue;  // a command holds the sensor
        bmi2_sens_data d = {};
        int8_t r = BMI2_E_COM_FAIL;
        if (g_state == State::Running) r = bmi2_get_sensor_data(&d, &g_bmi);
        xSemaphoreGive(g_dev_lock);
        const int64_t t = esp_timer_get_time();
        if (!notified) g_polled.fetch_add(1, std::memory_order_relaxed);
        if (r != BMI2_OK) {
            g_read_errors.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        if (d.status & BMI2_DRDY_ACC) store(d, t);
    }
}

esp_err_t read_chip_id(uint8_t& id) {
    uint8_t reg = BMI2_CHIP_ID_ADDR;
    return i2c_master_transmit_receive(g_dev, &reg, 1, &id, 1, kXferMs);
}

// ---- Status and commands ----

void status(hwtest::JsonWriter& w) {
    Sample s;
    bool have;
    float pitch, roll, rate;
    taskENTER_CRITICAL(&g_mux);
    s = g_sample;
    have = g_have_sample;
    pitch = g_pitch;
    roll = g_roll;
    rate = g_rate_hz;
    taskEXIT_CRITICAL(&g_mux);

    const State st = g_state.load();
    w.begin_object()
        .kv("ok", st == State::Running && have)
        .kv("state", to_string(st))
        .kv("error", g_bmi_err.load())
        .kv("config_load_ms", static_cast<unsigned>(g_load_ms.load()))
        .kv("rate_hz", static_cast<double>(rate), 1)
        .kv("int_count", static_cast<unsigned>(g_int_count))
        .kv("polled_reads", static_cast<unsigned>(g_polled.load()))
        .kv("read_errors", static_cast<unsigned>(g_read_errors.load()));
    if (have) {
        w.kv("pitch", static_cast<double>(pitch), 1).kv("roll", static_cast<double>(roll), 1);
        w.key("sample")
            .begin_object()
            .kv("t_ms", static_cast<long long>(s.t_us / 1000))
            .kv("ax", static_cast<double>(s.ax), 3)
            .kv("ay", static_cast<double>(s.ay), 3)
            .kv("az", static_cast<double>(s.az), 3)
            .kv("gx", static_cast<double>(s.gx), 1)
            .kv("gy", static_cast<double>(s.gy), 1)
            .kv("gz", static_cast<double>(s.gz), 1)
            .end_object();
    }
    w.end_object();
}

hwtest::Result not_running(hwtest::Context& c) {
    c.printf("IMU not running: state %s, error %d (%s)\n", to_string(g_state.load()), g_bmi_err.load(),
             bmi_err_name(g_bmi_err.load()));
    return hwtest::Result::Fail;
}

hwtest::Result cmd_scan(hwtest::Context& c) {
    if (!g_bus) {
        c.printf("I2C bus not created\n");
        return hwtest::Result::Fail;
    }
    c.printf("I2C scan on SDA GPIO%d, SCL GPIO%d, %u Hz:\n", NERF_PIN_I2C_SDA, NERF_PIN_I2C_SCL,
             static_cast<unsigned>(NERF_I2C_HZ));
    int found = 0;
    bool imu = false;
    for (uint16_t a = 0x08; a < 0x78; ++a) {
        if (i2c_master_probe(g_bus, a, 20) == ESP_OK) {
            c.printf("  0x%02x%s\n", a, a == NERF_IMU_I2C_ADDR ? "  BMI270" : "");
            ++found;
            imu |= a == NERF_IMU_I2C_ADDR;
        }
    }
    c.printf("%d device(s); BMI270 at 0x%02x %s\n", found, NERF_IMU_I2C_ADDR, imu ? "answers" : "MISSING");
    return imu ? hwtest::Result::Pass : hwtest::Result::Fail;
}

hwtest::Result cmd_id(hwtest::Context& c) {
    if (!g_dev) {
        c.printf("BMI270 not found at init (state %s)\n", to_string(g_state.load()));
        return hwtest::Result::Fail;
    }
    uint8_t id = 0;
    xSemaphoreTake(g_dev_lock, portMAX_DELAY);
    esp_err_t err = read_chip_id(id);
    xSemaphoreGive(g_dev_lock);
    if (err != ESP_OK) {
        c.printf("chip ID read failed: %s\n", esp_err_to_name(err));
        return hwtest::Result::Fail;
    }
    c.printf("chip ID 0x%02x (expected 0x%02x); state %s; config load took %u ms\n", id, kChipId,
             to_string(g_state.load()), static_cast<unsigned>(g_load_ms.load()));
    return id == kChipId ? hwtest::Result::Pass : hwtest::Result::Fail;
}

// Waits up to timeout_ms for a sample newer than after_us.
bool wait_sample(Sample& s, int64_t after_us, uint32_t timeout_ms) {
    const int64_t end = esp_timer_get_time() + static_cast<int64_t>(timeout_ms) * 1000;
    do {
        if (latest(s) && s.t_us > after_us) return true;
        vTaskDelay(pdMS_TO_TICKS(2));
    } while (esp_timer_get_time() < end);
    return false;
}

hwtest::Result cmd_read(hwtest::Context& c) {
    if (g_state != State::Running) return not_running(c);
    Sample s;
    if (!wait_sample(s, esp_timer_get_time(), 100)) {
        c.printf("no new sample within 100 ms\n");
        return hwtest::Result::Fail;
    }
    const float mag = sqrtf(s.ax * s.ax + s.ay * s.ay + s.az * s.az);
    c.printf("accel g   x %7.3f  y %7.3f  z %7.3f  |a| %.3f\n", static_cast<double>(s.ax), static_cast<double>(s.ay),
             static_cast<double>(s.az), static_cast<double>(mag));
    c.printf("gyro dps  x %7.1f  y %7.1f  z %7.1f\n", static_cast<double>(s.gx), static_cast<double>(s.gy),
             static_cast<double>(s.gz));
    float p, r;
    if (attitude(p, r)) c.printf("pitch %.1f, roll %.1f (board axes)\n", static_cast<double>(p), static_cast<double>(r));
    // A sensor that answers but reads all zeros or saturates on every axis is not working.
    const bool zero = s.ax == 0.0f && s.ay == 0.0f && s.az == 0.0f;
    const bool sat = fabsf(s.ax) >= kAccRangeG * 0.999f && fabsf(s.ay) >= kAccRangeG * 0.999f &&
                     fabsf(s.az) >= kAccRangeG * 0.999f;
    if (zero || sat) c.printf("accelerometer reads %s\n", zero ? "all zeros" : "full scale on every axis");
    return zero || sat ? hwtest::Result::Fail : hwtest::Result::Pass;
}

hwtest::Result cmd_stream(hwtest::Context& c) {
    if (g_state != State::Running) return not_running(c);
    long secs = c.arg_int(1, 5);
    long hz = c.arg_int(2, 20);
    if (secs < 1) secs = 1;
    if (secs > 60) secs = 60;
    if (hz < 1) hz = 1;
    if (hz > 200) hz = 200;
    c.printf("t_ms,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,pitch,roll\n");
    const uint32_t period_ms = static_cast<uint32_t>(1000 / hz);
    const int64_t end = esp_timer_get_time() + secs * 1000000LL;
    TickType_t wake = xTaskGetTickCount();
    int64_t last = 0;
    while (esp_timer_get_time() < end) {
        Sample s;
        float p = 0, r = 0;
        if (latest(s) && s.t_us != last) {
            last = s.t_us;
            attitude(p, r);
            c.printf("%lld,%.3f,%.3f,%.3f,%.1f,%.1f,%.1f,%.1f,%.1f\n", static_cast<long long>(s.t_us / 1000),
                     static_cast<double>(s.ax), static_cast<double>(s.ay), static_cast<double>(s.az),
                     static_cast<double>(s.gx), static_cast<double>(s.gy), static_cast<double>(s.gz),
                     static_cast<double>(p), static_cast<double>(r));
        }
        xTaskDelayUntil(&wake, pdMS_TO_TICKS(period_ms ? period_ms : 1));
    }
    return hwtest::Result::Info;
}

hwtest::Result cmd_int(hwtest::Context& c) {
    if (g_state != State::Running) return not_running(c);
    const uint32_t n0 = g_int_count;
    const uint32_t p0 = g_polled.load();
    const int64_t t0 = esp_timer_get_time();
    vTaskDelay(pdMS_TO_TICKS(1000));
    const uint32_t n = g_int_count - n0;
    const uint32_t polled = g_polled.load() - p0;
    const float secs = static_cast<float>(esp_timer_get_time() - t0) * 1e-6f;
    const float rate = static_cast<float>(n) / secs;
    const bool ok = rate >= kOdrHz * 0.9f && rate <= kOdrHz * 1.1f;
    c.printf("IMU_INT (GPIO%d): %u edges in %.3f s = %.1f Hz (expected %.0f +-10%%); %u reads without an interrupt\n",
             NERF_PIN_IMU_INT, static_cast<unsigned>(n), static_cast<double>(secs), static_cast<double>(rate),
             static_cast<double>(kOdrHz), static_cast<unsigned>(polled));
    return ok ? hwtest::Result::Pass : hwtest::Result::Fail;
}

hwtest::Result cmd_selftest(hwtest::Context& c) {
    if (!g_dev || g_state == State::Absent || g_state == State::Loading) return not_running(c);
    c.printf("accelerometer self-test (keep the board still); samples stop for about half a second\n");
    xSemaphoreTake(g_dev_lock, portMAX_DELAY);
    g_state = State::SelfTest;
    const int64_t t0 = esp_timer_get_time();
    const int8_t st = bmi2_perform_accel_self_test(&g_bmi);  // ends with a soft reset: the config is gone
    const uint32_t st_ms = static_cast<uint32_t>((esp_timer_get_time() - t0) / 1000);
    const int8_t re = configure_and_report();
    xSemaphoreGive(g_dev_lock);
    c.printf("self-test: %s (%d), %u ms; reconfigured: %s, config load %u ms\n", bmi_err_name(st), st,
             static_cast<unsigned>(st_ms), bmi_err_name(re), static_cast<unsigned>(g_load_ms.load()));
    return st == BMI2_OK && re == BMI2_OK ? hwtest::Result::Pass : hwtest::Result::Fail;
}

void register_commands() {
    hwtest::add({"i2c.scan", "", "List I2C devices; passes if the BMI270 (0x68) answers", cmd_scan, hwtest::kAuto});
    hwtest::add({"imu.id", "", "Read the BMI270 chip ID (0x24)", cmd_id, hwtest::kAuto});
    hwtest::add({"imu.read", "", "One sample in g and deg/s, with pitch and roll", cmd_read, hwtest::kAuto});
    hwtest::add({"imu.stream", "[seconds] [hz]", "Print samples as CSV (default 5 s at 20 Hz)", cmd_stream,
                 hwtest::kNone});
    hwtest::add({"imu.int", "", "Count IMU_INT edges for 1 s; expects 200 Hz +-10%", cmd_int, hwtest::kAuto});
    hwtest::add({"imu.selftest", "", "Bosch accelerometer self-test, then reload the config (keep still)",
                 cmd_selftest, hwtest::kAuto});
    hwtest::add_status("imu", status);
}

}  // namespace

// ---- Public API ----

esp_err_t init() {
    static bool registered = false;
    if (!registered) {
        registered = true;
        register_commands();
    }
    if (g_task) return ESP_OK;
    if (!g_dev_lock) g_dev_lock = xSemaphoreCreateMutex();
    if (!g_dev_lock) return ESP_ERR_NO_MEM;

    if (!g_bus) {
        i2c_master_bus_config_t bc = {};
        bc.i2c_port = -1;
        bc.sda_io_num = pins::I2C_SDA;
        bc.scl_io_num = pins::I2C_SCL;
        bc.clk_source = I2C_CLK_SRC_DEFAULT;
        bc.glitch_ignore_cnt = 7;
        bc.flags.enable_internal_pullup = 1;  // the board has 4.7k; this only helps a bare breakout
        esp_err_t err = i2c_new_master_bus(&bc, &g_bus);
        if (err != ESP_OK) {
            g_bus = nullptr;
            ESP_LOGE(TAG, "I2C bus: %s", esp_err_to_name(err));
            return err;
        }
    }

    if (i2c_master_probe(g_bus, NERF_IMU_I2C_ADDR, kXferMs) != ESP_OK) {
        ESP_LOGE(TAG, "no answer from the BMI270 at 0x%02x", NERF_IMU_I2C_ADDR);
        g_state = State::Absent;
        return ESP_ERR_NOT_FOUND;
    }
    if (!g_dev) {
        i2c_device_config_t dc = {};
        dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dc.device_address = NERF_IMU_I2C_ADDR;
        dc.scl_speed_hz = NERF_I2C_HZ;
        esp_err_t err = i2c_master_bus_add_device(g_bus, &dc, &g_dev);
        if (err != ESP_OK) {
            g_dev = nullptr;
            return err;
        }
    }
    uint8_t id = 0;
    esp_err_t err = read_chip_id(id);
    if (err != ESP_OK) return err;
    if (id != kChipId) {
        ESP_LOGE(TAG, "chip ID 0x%02x at 0x%02x, expected 0x%02x (BMI270)", id, NERF_IMU_I2C_ADDR, kChipId);
        g_state = State::Error;
        return ESP_ERR_INVALID_RESPONSE;
    }

    // IMU_INT: rising edge (INT1 is set push-pull, active high). Pulled down until the sensor drives it.
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << pins::IMU_INT;
    io.mode = GPIO_MODE_INPUT;
    io.pull_down_en = GPIO_PULLDOWN_ENABLE;
    io.intr_type = GPIO_INTR_POSEDGE;
    err = gpio_config(&io);
    if (err != ESP_OK) return err;
    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;  // INVALID_STATE: another module installed it
    err = gpio_isr_handler_add(pins::IMU_INT, on_int, nullptr);
    if (err != ESP_OK) return err;

    g_state = State::Loading;
    if (xTaskCreate(imu_task, "imu", 4096, nullptr, 10, &g_task) != pdPASS) {
        g_task = nullptr;
        g_state = State::Error;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "BMI270 found (chip ID 0x%02x); loading its config in the background", id);
    return ESP_OK;
}

bool ready() {
    bool have;
    taskENTER_CRITICAL(&g_mux);
    have = g_have_sample;
    taskEXIT_CRITICAL(&g_mux);
    return g_state == State::Running && have;
}

bool latest(Sample& out) {
    bool have;
    taskENTER_CRITICAL(&g_mux);
    have = g_have_sample;
    if (have) out = g_sample;
    taskEXIT_CRITICAL(&g_mux);
    return have;
}

uint32_t stored() {
    taskENTER_CRITICAL(&g_mux);
    const uint32_t n = g_stored;
    taskEXIT_CRITICAL(&g_mux);
    return n;
}

size_t since(uint32_t& cursor, Sample* out, size_t max, uint32_t* lost) {
    size_t n = 0;
    taskENTER_CRITICAL(&g_mux);
    const uint32_t end = g_stored;
    if (end - cursor > kHistory) {  // unsigned: right across the counter's wrap too
        if (lost) *lost += end - cursor - kHistory;
        cursor = end - kHistory;
    }
    while (cursor != end && n < max) out[n++] = g_hist[cursor++ % kHistory];
    taskEXIT_CRITICAL(&g_mux);
    return n;
}

bool attitude(float& pitch_deg, float& roll_deg) {
    bool have;
    taskENTER_CRITICAL(&g_mux);
    have = g_have_sample;
    pitch_deg = g_pitch;
    roll_deg = g_roll;
    taskEXIT_CRITICAL(&g_mux);
    return have;
}

i2c_master_bus_handle_t bus() { return g_bus; }

}  // namespace imu
