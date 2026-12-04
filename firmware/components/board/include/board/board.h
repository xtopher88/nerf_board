// Board facts from the schematic (design.py, docs/rev-b.md, firmware-plan.md). These are design values, not user
// settings: user settings come from config.json on the drive and may only make the limits below stricter.
// C-compatible, so the bootloader hook can include it.
#pragma once

#include "sdkconfig.h"
#include "board/pins.h"

#if CONFIG_NERF_HW_DEVKIT
#define NERF_IS_DEVKIT 1
#else
#define NERF_IS_DEVKIT 0
#endif

// Battery: VBAT_SENSE is VBAT through a 1:1 divider (design.py, "battery / 2").
#define NERF_VBAT_DIVIDER 2.0f
// Resting-voltage thresholds in mV (firmware-plan.md section 9). Profiles may raise them, never lower them.
#define NERF_VBAT_WARN_MV 3500
#define NERF_VBAT_OFF_MV 3300
#define NERF_VBAT_CRIT_MV 3100  // turn off immediately, even under load

// LED current ceilings in mA (firmware-plan.md section 6, D7). config.json may lower them, never raise them.
#define NERF_LED_MAX_MA_BATTERY 400
#define NERF_LED_MAX_MA_USB 150

// Motion sensor: BMI270 on I2C, SDO low.
#define NERF_IMU_I2C_ADDR 0x68
#define NERF_I2C_HZ 400000

// Active levels (design.py). Inputs are pulled up on the board, so pressed / present / charging is low.
#define NERF_TRIG_PRESSED_LEVEL 0
#define NERF_MODE_PRESSED_LEVEL 0
#define NERF_BOOT_PRESSED_LEVEL 0
#define NERF_USB_PRESENT_LEVEL 0  // USB_PGOOD low = USB power present
#define NERF_CHARGING_LEVEL 0     // CHG_STAT low = charging
