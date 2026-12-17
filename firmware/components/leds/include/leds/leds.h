// LED output: LED_EN power order, clocked LEDs over SPI and one-wire LEDs over RMT, current estimate and limit.
//
// Every function is thread-safe: the console, USB serial and HTTP tasks may call them at any time. Pixels are drawn
// into a frame here; a render task (100 Hz) sends it. It turns the LEDs' 5 V on when the frame is not black and off
// again when it has been black for a while (CONFIG_NERF_LEDS_AUTO_OFF_MS).
//
// Pixel indices run over chain 1 (LED_DATA, or clock and data) and then chain 2 (one-wire only, on LED_CLK).
// See components/leds/README.md for the commands and what to measure on hardware.
#pragma once

#include <cstdint>

#include "esp_err.h"
#include "leds/core.h"

namespace leds {

constexpr uint16_t kMaxPerChain = 300;

// Bring the module up with the Kconfig defaults (type, count, clock), the LEDs off, and register the test commands,
// the "leds" status and the flash-pause hook.
esp_err_t init();

// Turn off in order: send black, hold clock and data low, then LED_EN low. Stops any effect and returns when done.
// For the power manager's shutdown hook. A later non-black frame turns the LEDs on again.
void off();

// Turn the 5 V on now and keep it on, even while black, until off(). For measuring the rail and the idle current.
esp_err_t hold_on();

// ---- Configuration (also what config.json will call) ----

// chain 0: any type. chain 1: one-wire types only, on LED_CLK, and only while chain 0 is one-wire (count 0 turns it
// off). order nullptr or "" means the type's usual order. Turns the LEDs off before changing; the next frame turns
// them on again.
esp_err_t set_chain(int chain, Type type, uint16_t count, const char* order = nullptr);
// SPI clock for clocked types, 100 kHz to 20 MHz.
esp_err_t set_clock_hz(uint32_t hz);
// Timings for Type::Custom.
esp_err_t set_custom_timing(const OneWireTiming& t);
// Global brightness 0..255, applied before the current limit.
void set_brightness(uint8_t b);
// Clocked types' 5-bit brightness field, 0..31 (SK9822: sets the current). Used in the current estimate.
esp_err_t set_hw_brightness(uint8_t level);
// The per-channel and idle currents used by the estimate.
void set_current_model(uint16_t ma_per_channel, uint16_t idle_ua_per_led);
// Configured ceiling in mA. The ceiling in force is the lower of this and the board's (board.h): it can only make the
// limit stricter, never raise it.
void set_max_ma(uint32_t ma);
// The power module's view of USB power. Until it says otherwise, USB is assumed present, so the stricter USB ceiling
// (NERF_LED_MAX_MA_USB) applies.
void set_usb_present(bool present);

// ---- Pixels: each call stops any effect and changes the frame at once (no partial frames) ----

uint16_t count();  // both chains
void set_pixel(uint16_t i, Rgbw c);
void set_pixels(uint16_t first, const Rgbw* px, uint16_t n);
void fill(Rgbw c);
void clear();

// ---- The behaviour engine's frame ----
// 3 bytes per LED (r, g, b) from LED 0, before brightness and the current limit, like set_pixels() but it gives way:
// for kManualHoldMs after a pixel call above, a test effect or hold_on(), and while a test effect runs, engine frames
// are ignored (returns false), so a test command's result stays to be seen. give_way(ms) does the same on request.
constexpr uint32_t kManualHoldMs = 10000;
bool set_engine_frame(const uint8_t* rgb, uint16_t n);
void give_way(uint32_t ms);

// ---- Test effects (stopped by any pixel call above) ----

void effect_solid(Rgbw c);
void effect_rainbow(uint32_t period_ms);
void effect_chase(Rgbw c, uint32_t lap_ms);
void effect_bar(uint16_t permille, Rgbw c);
void stop_effect();

// ---- State ----

struct Status {
    Type type;
    uint16_t count;  // chain 1
    char order[5];
    Type type2;
    uint16_t count2;  // chain 2 (0: none)
    char order2[5];
    uint32_t clock_hz;       // requested SPI clock
    uint32_t clock_real_hz;  // what the SPI driver set (0 until first used)
    bool powered;
    bool held_on;
    bool paused;  // flash write in progress: frame held
    uint8_t brightness;
    uint8_t hw_brightness;
    uint16_t ma_per_channel;
    uint16_t idle_ua_per_led;
    uint32_t est_ma;   // estimate for the last frame sent (0 while off)
    uint32_t want_ma;  // estimate for the last frame before the limit
    uint32_t ceiling_ma;  // in force
    uint32_t config_max_ma;
    bool usb_present;
    uint16_t limit_permille;  // limiter scale, 1000 = not limiting
    Effect effect;
    uint32_t frames;  // frames sent since start
    uint32_t errors;  // failed transfers or driver starts
    uint32_t engine_frames;   // set_engine_frame() calls taken
    uint32_t engine_ignored;  // and given way
};
Status status();
const char* effect_name(Effect e);

}  // namespace leds
