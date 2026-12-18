// LED core: chip table, colour order, frame encoders, current estimate and limiter.
//
// Plain C++ with no ESP-IDF dependency, so it can be built and unit-tested on a PC. The ESP-IDF side (leds.cpp) only
// moves the bytes made here out through SPI or RMT.
#pragma once

#include <cstddef>
#include <cstdint>

namespace leds {

// One pixel. w is used by RGBW chips; on RGB chips it is added to r, g and b (saturating).
struct Rgbw {
    uint8_t r = 0, g = 0, b = 0, w = 0;
};

enum class Type : uint8_t {
    APA102,       // clocked, 5-bit brightness field is PWM
    SK9822,       // clocked, APA102 clone: brightness field sets current; needs a reset frame before the end frame
    HD107S,       // clocked, APA102 format
    WS2812B,      // one-wire, 800 kHz
    WS2813,       // one-wire, 800 kHz
    WS2811,       // one-wire, 5 V pixels in 800 kHz mode
    SK6812,       // one-wire RGB
    SK6812_RGBW,  // one-wire RGBW, 4 bytes per LED
    Custom,       // one-wire with timings from set_custom_timing(); 3 or 4 channels from the order string
    kCount
};

// Test effects drawn by the render task (effects.cpp).
enum class Effect : uint8_t { None, Solid, Rainbow, Chase, Bar };

// One-wire bit timings (ns) and the reset (latch) gap after a frame (us).
struct OneWireTiming {
    uint16_t t0h_ns, t0l_ns, t1h_ns, t1l_ns;
    uint16_t reset_us;
};

struct TypeInfo {
    Type type;
    const char* name;           // as used by commands and config.json
    const char* alias;          // second accepted name, or nullptr
    bool clocked;               // SPI (clock and data) or one-wire (RMT)
    uint8_t channels;           // 3 or 4 (Custom: taken from the order)
    const char* default_order;  // wire order of the colour bytes
    OneWireTiming timing;       // one-wire types only
};

const TypeInfo& type_info(Type t);
// Accepts the name or alias, case-insensitive, or the wire count: "3-wire" is WS2812B, "4-wire" is APA102. Returns
// false if unknown.
bool parse_type(const char* s, Type* out);

// Wire order of the colour bytes: idx[k] is the channel (0 R, 1 G, 2 B, 3 W) sent in position k.
struct Order {
    uint8_t idx[4] = {0, 1, 2, 3};
    uint8_t n = 3;
};
// "RGB", "grb", "BGR", "GRBW", ... Each letter once. channels is 3 or 4; a 3-letter order for a 4-channel chip gets
// W appended. Returns false if the string does not fit the chip.
bool parse_order(const char* s, uint8_t channels, Order* out);
void order_to_string(const Order& o, char out[5]);

// Value of channel c (0 R, 1 G, 2 B, 3 W) of p as sent to a chip with nch channels (W folded into RGB if nch is 3).
uint8_t channel_value(const Rgbw& p, uint8_t c, uint8_t nch);

// ---- Encoders ----

// Clocked frame: 4 zero bytes (start), 4 bytes per LED (0xE0 | brightness, then the colours in wire order), for
// SK9822 4 more zero bytes (its reset frame), then max(4, (n + 15) / 16) zero bytes (the end frame: n/2 extra clock
// edges push the data to the last LED). Zeros are used for the end frame so that LEDs past the configured count are
// not lit.
size_t clocked_frame_bytes(Type t, uint16_t n);
// hw_brightness is the 5-bit field, 0..31. Returns bytes written, or 0 if cap is too small.
size_t encode_clocked(Type t, const Rgbw* px, uint16_t n, const Order& o, uint8_t hw_brightness, uint8_t* out,
                      size_t cap);

// One-wire frame: the colour bytes in wire order, o.n bytes per LED. The reset gap is added by the transmitter.
size_t onewire_frame_bytes(const Order& o, uint16_t n);
size_t encode_onewire(const Rgbw* px, uint16_t n, const Order& o, uint8_t* out, size_t cap);

// ---- Current estimate (firmware-plan.md section 6) ----

struct CurrentModel {
    uint16_t ma_per_channel = 20;    // one channel at 255, brightness field 31
    uint16_t idle_ua_per_led = 1000; // quiescent current of one LED, all channels off
    uint8_t hw_brightness = 31;      // clocked types' brightness field, 0..31 (one-wire: 31)
};

// Sum of all channel values of a frame, as sent (W folded into RGB when nch is 3).
uint32_t channel_sum(const Rgbw* px, uint16_t n, uint8_t nch);
// Idle current of n LEDs plus the channel current for a frame whose channel values sum to sum. In microamps.
uint32_t estimate_ua(uint32_t sum, uint16_t n, const CurrentModel& m);

// Q16 scale: 65536 is 1.0. out = (in * q) >> 16, every channel.
constexpr uint32_t kQ16One = 65536;
void scale_frame(const Rgbw* in, Rgbw* out, uint16_t n, uint32_t q16);
// Global brightness 0..255 as Q16.
inline uint32_t brightness_q16(uint8_t b) { return (static_cast<uint32_t>(b) * kQ16One + 127) / 255; }

// The ceiling in force: the board's (battery or USB) or the configured one, whichever is lower.
uint32_t effective_ceiling_ma(uint32_t configured_ma, bool usb_present, uint32_t board_battery_ma,
                              uint32_t board_usb_ma);

// Scales whole frames down when their estimate is over the ceiling. Goes down at once (never over the ceiling) and
// back up slowly (release_steps frames from 0 to full), so a frame that hovers at the limit does not flicker.
class Limiter {
public:
    explicit Limiter(uint32_t release_steps = 50) : step_(kQ16One / (release_steps ? release_steps : 1)) {}

    // sum: channel_sum of the frame after global brightness, n: LED count. Returns the scale (Q16) for this frame.
    uint32_t update(uint32_t sum, uint16_t n, const CurrentModel& m, uint32_t ceiling_ma);
    // The scale the frame wants with no smoothing (Q16).
    static uint32_t target(uint32_t sum, uint16_t n, const CurrentModel& m, uint32_t ceiling_ma);
    uint32_t scale() const { return scale_; }
    bool settled(uint32_t target_q16) const { return scale_ >= target_q16; }
    void reset() { scale_ = kQ16One; }

private:
    uint32_t step_;
    uint32_t scale_ = kQ16One;
};

// ---- Self test ----

// Runs the encoders and the current scaling on known frames and checks the results. Each check calls
// log(ctx, line) with "ok ..." or "FAIL ...". Returns the number of failures.
using LogFn = void (*)(void* ctx, const char* line);
int self_test(LogFn log, void* ctx);

}  // namespace leds
