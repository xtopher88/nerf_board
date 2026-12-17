# imu: BMI270 motion sensor

The BMI270 on I2C, through Bosch's BMI270 SensorAPI. Plan: `docs/firmware-plan.md` section 8 (motion).

**Runs on the revision B board.** The board's features were checked with it in December 2026. The list under "Check on hardware" was written before the boards were built. Which of its detailed measurements have been done is not recorded here.

## How it works

- I2C master bus on SDA GPIO1, SCL GPIO13 at 400 kHz (`NERF_I2C_HZ`). The board has 4.7k pull-ups; the internal
  pull-ups are also on, which only matters on a bare breakout.
- The IMU owns the bus for now. `imu::bus()` returns the handle, so another device can be added with
  `i2c_master_bus_add_device()`. The driver keeps transactions on one bus apart.
- `imu::init()` checks that 0x68 answers and that the chip ID is 0x24, then returns. If the sensor is missing it
  returns `ESP_ERR_NOT_FOUND` (wrong chip: `ESP_ERR_INVALID_RESPONSE`). It does not hang. `i2c.scan` still works.
- A task then loads Bosch's 8 KB configuration file (`bmi270_init()`, which soft-resets the sensor first). This runs
  in the background so it does not delay the boot sound (plan section 14). The time it took is in the status as
  `config_load_ms`.
- Settings: accelerometer +-8 g, gyroscope +-2000 deg/s, both 200 Hz, performance mode. Advanced power save off.
- INT1 is push-pull, active high, pulsed (not latched), mapped to data ready. It drives IMU_INT (GPIO12), which
  interrupts on the rising edge. A pulsed interrupt means one missed edge cannot stop the stream.
- The task reads each sample when the interrupt fires. If no interrupt comes for 50 ms it reads anyway, and counts
  that in `polled_reads`. So a broken interrupt line shows up as about 20 samples per second and a rising
  `polled_reads`, not as no data.
- Pitch and roll come from a complementary filter: the gyro is integrated, and pulled 2 % per sample toward the
  angle of gravity from the accelerometer. The accelerometer is ignored while its magnitude is outside 0.7 to 1.3 g
  (recoil, swings).
- The plan says FIFO. This first version reads each sample on data ready, which is simpler and enough at 200 Hz.
  The FIFO comes with the gesture detectors, if reading at 200 Hz costs too much.

### Axes

Samples are in the sensor's own axes as it sits on the board (**board axes**). The sensor is on the back of the
board, and the board's mounting in the blaster is not known yet. `kBoardToBody` in `imu.cpp` is the one place where
board axes become blaster axes (x down the barrel, y left, z up). It is the identity for now. Only pitch and roll
use it. Later it comes from `config.json`.

## Bosch SensorAPI

`bmi270_api/` holds `bmi2.c`, `bmi2.h`, `bmi2_defs.h`, `bmi270.c`, `bmi270.h` and `LICENSE` (BSD-3-Clause), copied
unchanged from https://github.com/boschsensortec/BMI270_SensorAPI at commit
`41129fcfe39c583ee5462d79195741945d51c1fe` (2025-06-18). See `bmi270_api/VENDOR.txt`. The 8 KB configuration file is
the `bmi270_config_file` array in `bmi270.c`.

## API (`imu/imu.h`)

| Function | What it does |
|---|---|
| `init()` | Bus, probe, chip ID, interrupt; starts the task that loads the config |
| `ready()` | True once samples arrive |
| `latest(Sample&)` | Newest sample: time, accel in g, gyro in deg/s, board axes |
| `attitude(pitch, roll)` | Degrees, from the filter |
| `bus()` | The I2C bus handle |

## Commands

| Command | Flags | What it does |
|---|---|---|
| `i2c.scan` | A | Probe 0x08 to 0x77. Passes if 0x68 answers |
| `imu.id` | A | Read the chip ID. Passes if 0x24. Prints the config load time |
| `imu.read` | A | Wait for a new sample; print g, deg/s, pitch and roll. Fails if none in 100 ms, or all zeros, or full scale on every axis |
| `imu.stream [seconds] [hz]` | | CSV lines `t_ms,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,pitch,roll`. Default 5 s at 20 Hz; at most 60 s and 200 Hz |
| `imu.int` | A | Count IMU_INT edges for 1 s. Passes at 200 Hz +-10 % |
| `imu.selftest` | A | Bosch accelerometer self-test (keep the board still). It ends with a soft reset, so the config is loaded again. Samples stop for about half a second |

Status `imu`: `ok`, `state` (absent, loading, running, selftest, error), `error` (Bosch code), `config_load_ms`,
`rate_hz` (measured), `int_count`, `polled_reads`, `read_errors`, `pitch`, `roll`, and the last `sample`.

## Check on hardware

1. `i2c.scan` finds 0x68 and nothing unexpected. On the analyser: SCL at 400 kHz, clean edges with the 4.7k pull-ups.
2. `imu.id` reads 0x24.
3. **Config load time.** `config_load_ms` in the status (expect roughly 200 to 300 ms at 400 kHz: 8 KB plus
   Bosch's waits). Confirm on the analyser. Check that the boot sound is not delayed by it.
4. **Interrupt rate.** `imu.int` passes (200 Hz +-10 %), `polled_reads` stays near 0, and on the analyser IMU_INT
   shows short high pulses every 5 ms.
5. **Values at rest.** `imu.read` flat on the bench: |a| close to 1.000 g, gyro near 0 deg/s.
6. **Self-test.** `imu.selftest` passes, and `imu.read` works again afterwards.
7. **Axis directions.** With `imu.stream`, tilt and turn the board one axis at a time. Write down which board axis
   points where, and the sign, for the board in its real position in the blaster. That gives `kBoardToBody`
   (the sensor is on the back of the board, so expect a flip).
8. **Pitch and roll.** Tilt the board nose up 45 degrees: pitch reads about 45 after a second (after the mapping).
9. **Recoil range.** Record `imu.stream 10 200` with the board taped in a real blaster, firing. Check that +-8 g does
   not clip on the barrel axis (plan section 8).
