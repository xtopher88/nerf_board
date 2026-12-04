// Test effects for the LED render task. Plain C++, no ESP-IDF, so they can be unit-tested on a PC.
#pragma once

#include <cstdint>

#include "leds/core.h"

namespace leds::fx {

struct Params {
    Effect kind = Effect::None;
    Rgbw color{};                 // solid, chase, bar
    uint32_t period_ms = 5000;    // rainbow: one turn of the colour wheel; chase: one lap
    uint16_t value_permille = 0;  // bar: 0..1000
};

// Draws the effect at time t_ms into px[0..n). Returns false for Effect::None (px unchanged).
bool render(const Params& p, uint32_t t_ms, Rgbw* px, uint16_t n);

// Hue 0..65535 around the wheel, full saturation, value v.
Rgbw hsv(uint16_t hue, uint8_t v);

// Checks the effects on known inputs, like leds::self_test. Returns the number of failures.
int self_test(LogFn log, void* ctx);

}  // namespace leds::fx
