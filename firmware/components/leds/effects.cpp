#include "effects.h"

#include <cstdio>

namespace leds::fx {

Rgbw hsv(uint16_t hue, uint8_t v) {
    // Six sectors of 65536 / 6 each.
    uint32_t h = static_cast<uint32_t>(hue) * 6;
    uint8_t sector = static_cast<uint8_t>(h >> 16);
    uint32_t frac = h & 0xFFFF;  // position within the sector, Q16
    uint8_t up = static_cast<uint8_t>((v * frac) >> 16);
    uint8_t down = static_cast<uint8_t>(v - up);
    switch (sector) {
        case 0: return {v, up, 0, 0};
        case 1: return {down, v, 0, 0};
        case 2: return {0, v, up, 0};
        case 3: return {0, down, v, 0};
        case 4: return {up, 0, v, 0};
        default: return {v, 0, down, 0};
    }
}

namespace {

Rgbw scaled(const Rgbw& c, uint32_t q16) {
    Rgbw out;
    scale_frame(&c, &out, 1, q16);
    return out;
}

}  // namespace

bool render(const Params& p, uint32_t t_ms, Rgbw* px, uint16_t n) {
    uint32_t period = p.period_ms ? p.period_ms : 1;
    switch (p.kind) {
        case Effect::None:
            return false;
        case Effect::Solid:
            for (uint16_t i = 0; i < n; ++i) px[i] = p.color;
            return true;
        case Effect::Rainbow: {
            // The whole wheel spread over the strip, turning once per period.
            uint32_t base = static_cast<uint32_t>((static_cast<uint64_t>(t_ms % period) << 16) / period);
            for (uint16_t i = 0; i < n; ++i) {
                uint32_t off = n ? (static_cast<uint32_t>(i) << 16) / n : 0;
                px[i] = hsv(static_cast<uint16_t>(base + off), 255);
            }
            return true;
        }
        case Effect::Chase: {
            // One bright LED with a tail of three, one lap per period.
            for (uint16_t i = 0; i < n; ++i) px[i] = Rgbw{};
            if (n == 0) return true;
            uint32_t head = static_cast<uint32_t>(static_cast<uint64_t>(t_ms % period) * n / period);
            static const uint32_t kTail[] = {kQ16One, kQ16One / 3, kQ16One / 9, kQ16One / 27};
            for (uint32_t k = 0; k < 4 && k < n; ++k) {
                uint32_t i = (head + n - k) % n;
                px[i] = scaled(p.color, kTail[k]);
            }
            return true;
        }
        case Effect::Bar: {
            // value_permille of the strip lit, the last LED partly.
            uint32_t lit_q16 = static_cast<uint32_t>(static_cast<uint64_t>(p.value_permille > 1000 ? 1000 : p.value_permille) *
                                                     n * kQ16One / 1000);
            for (uint16_t i = 0; i < n; ++i) {
                uint32_t start = static_cast<uint32_t>(i) << 16;
                if (lit_q16 >= start + kQ16One)
                    px[i] = p.color;
                else if (lit_q16 > start)
                    px[i] = scaled(p.color, lit_q16 - start);
                else
                    px[i] = Rgbw{};
            }
            return true;
        }
    }
    return false;
}

int self_test(LogFn log, void* ctx) {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        char line[120];
        snprintf(line, sizeof line, "%s %s", ok ? "ok  " : "FAIL", what);
        if (!ok) ++fails;
        if (log) log(ctx, line);
    };
    Rgbw px[10];
    Rgbw red = hsv(0, 255), green = hsv(65536 / 3, 255), blue = hsv(2 * 65536 / 3, 255);
    check(red.r == 255 && red.g == 0 && red.b == 0, "fx: hue 0 is red");
    check(green.g == 255 && green.r <= 1 && green.b == 0, "fx: hue 1/3 is green");
    check(blue.b == 255 && blue.r == 0 && blue.g <= 1, "fx: hue 2/3 is blue");

    Params p;
    p.kind = Effect::Bar;
    p.color = {200, 0, 0, 0};
    p.value_permille = 550;  // 5.5 of 10 LEDs
    render(p, 0, px, 10);
    check(px[4].r == 200 && px[5].r == 100 && px[6].r == 0, "fx: bar at 55% of 10 lights 5 LEDs and half of the 6th");

    p.kind = Effect::Chase;
    p.color = {90, 0, 0, 0};
    p.period_ms = 1000;
    render(p, 500, px, 10);  // half a lap: head on LED 5
    check(px[5].r == 90 && px[4].r >= 29 && px[4].r <= 30 && px[3].r >= 9 && px[3].r <= 10 && px[6].r == 0,
          "fx: chase head and tail at half a lap");

    p.kind = Effect::None;
    check(!render(p, 0, px, 10), "fx: none draws nothing");
    return fails;
}

}  // namespace leds::fx
