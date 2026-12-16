// The LED layers (docs/modes.md "Lights").
//
// Base effects stay until another base effect replaces them on the same LEDs, or until their for_ms has passed. Top
// effects play over the base for their time (or for_ms), then end. Where layers overlap, the brighter value wins on
// each colour channel.
//
// The frame made here is before global brightness and the current limit: the LED driver (leds/core.h) applies those,
// on the board and in the page.
#pragma once

#include <cstdint>
#include <vector>

#include "engine/profile.h"

namespace engine {

class Lights {
public:
    void configure(const BoardConfig& board);
    void clear();
    // Starts an effect at time now. seed varies sparkle patterns.
    void apply(const LightAction& a, int64_t now, uint32_t seed);
    // Draws the frame at now into rgb: 3 bytes per LED, count() LEDs. A bar shows fracs[its variable] (0..1), or
    // battery_frac for the battery. fracs has an entry for every variable a bar can name.
    void render(int64_t now, const float* fracs, float battery_frac, uint8_t* rgb);
    int count() const { return board_.led_count; }
    size_t active() const { return base_.size() + top_.size(); }

private:
    struct Item {
        Fx fx;
        bool top;
        std::vector<uint16_t> idx;
        int64_t t0;
        float c[3], c2[3];
        bool has_c2;
        uint32_t ms, period;
        int64_t until;  // -1: no end of its own (top effects still end after their time)
        int16_t value;
        uint32_t seed;
    };
    void pixel(const Item& o, int k, int m, float e, const float* fracs, float battery, float out[3]) const;
    static float life(const Item& o);
    BoardConfig board_;
    std::vector<Item> base_, top_;
    std::vector<float> buf_;
};

}  // namespace engine
