// LED core: plain C++, no ESP-IDF. See include/leds/core.h.
#include "leds/core.h"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace leds {
namespace {

// Timings from the datasheets, middle of the allowed windows. The reset gap is 300 us for every type: newer WS2812B
// need 280 us, and the gap costs little at 100 frames a second. All to be checked on a scope (README.md).
constexpr OneWireTiming kNoTiming = {0, 0, 0, 0, 0};
constexpr OneWireTiming kWs2812b = {400, 850, 800, 450, 300};
constexpr OneWireTiming kWs2813 = {300, 800, 750, 350, 300};
constexpr OneWireTiming kWs2811 = {250, 1000, 600, 650, 300};  // high-speed (800 kHz) mode
constexpr OneWireTiming kSk6812 = {300, 900, 600, 600, 300};

constexpr TypeInfo kTypes[] = {
    {Type::APA102, "apa102", "apa102c", true, 3, "BGR", kNoTiming},
    {Type::SK9822, "sk9822", nullptr, true, 3, "BGR", kNoTiming},
    {Type::HD107S, "hd107s", nullptr, true, 3, "BGR", kNoTiming},
    {Type::WS2812B, "ws2812b", "ws2812", false, 3, "GRB", kWs2812b},
    {Type::WS2813, "ws2813", nullptr, false, 3, "GRB", kWs2813},
    {Type::WS2811, "ws2811", nullptr, false, 3, "RGB", kWs2811},
    {Type::SK6812, "sk6812", nullptr, false, 3, "GRB", kSk6812},
    {Type::SK6812_RGBW, "sk6812_rgbw", "sk6812w", false, 4, "GRBW", kSk6812},
    {Type::Custom, "custom", nullptr, false, 3, "GRB", kWs2812b},
};
static_assert(sizeof(kTypes) / sizeof(kTypes[0]) == static_cast<size_t>(Type::kCount), "type table");

bool iequal(const char* a, const char* b) {
    if (!a || !b) return false;
    for (; *a && *b; ++a, ++b)
        if (tolower(static_cast<unsigned char>(*a)) != tolower(static_cast<unsigned char>(*b))) return false;
    return *a == *b;
}

uint8_t sat_add(uint8_t a, uint8_t b) {
    unsigned s = static_cast<unsigned>(a) + b;
    return static_cast<uint8_t>(s > 255 ? 255 : s);
}

size_t end_frame_bytes(uint16_t n) {
    size_t e = (static_cast<size_t>(n) + 15) / 16;
    return e < 4 ? 4 : e;
}

constexpr uint32_t kCurrentDenom = 255u * 31u;  // value 0..255, brightness field 0..31

}  // namespace

const TypeInfo& type_info(Type t) {
    size_t i = static_cast<size_t>(t);
    return kTypes[i < static_cast<size_t>(Type::kCount) ? i : 0];
}

bool parse_type(const char* s, Type* out) {
    if (!s) return false;
    for (const auto& ti : kTypes) {
        if (iequal(s, ti.name) || (ti.alias && iequal(s, ti.alias))) {
            *out = ti.type;
            return true;
        }
    }
    // The wire count: "3-wire" (also "3 wire", "3wire", "3_wire") is WS2812B, "4-wire" is APA102.
    char bare[8];
    size_t n = 0;
    for (const char* p = s; *p; ++p) {
        if (*p == '-' || *p == ' ' || *p == '_') continue;
        if (n + 1 >= sizeof(bare)) return false;
        bare[n++] = static_cast<char>(tolower(static_cast<unsigned char>(*p)));
    }
    bare[n] = 0;
    if (strcmp(bare, "3wire") == 0) {
        *out = Type::WS2812B;
        return true;
    }
    if (strcmp(bare, "4wire") == 0) {
        *out = Type::APA102;
        return true;
    }
    return false;
}

bool parse_order(const char* s, uint8_t channels, Order* out) {
    if (!s || (channels != 3 && channels != 4)) return false;
    size_t len = strlen(s);
    if (len != 3 && len != 4) return false;
    if (len == 4 && channels == 3) return false;
    Order o;
    bool seen[4] = {false, false, false, false};
    for (size_t k = 0; k < len; ++k) {
        int c;
        switch (toupper(static_cast<unsigned char>(s[k]))) {
            case 'R': c = 0; break;
            case 'G': c = 1; break;
            case 'B': c = 2; break;
            case 'W': c = 3; break;
            default: return false;
        }
        if (seen[c]) return false;
        if (c == 3 && channels == 3) return false;
        seen[c] = true;
        o.idx[k] = static_cast<uint8_t>(c);
    }
    if (len == 3 && seen[3]) return false;  // three letters must be R, G and B
    o.n = static_cast<uint8_t>(len);
    if (channels == 4 && len == 3) {
        o.idx[3] = 3;
        o.n = 4;
    }
    *out = o;
    return true;
}

void order_to_string(const Order& o, char out[5]) {
    static const char kLetters[] = "RGBW";
    uint8_t n = o.n > 4 ? 4 : o.n;
    for (uint8_t k = 0; k < n; ++k) out[k] = kLetters[o.idx[k] & 3];
    out[n] = '\0';
}

uint8_t channel_value(const Rgbw& p, uint8_t c, uint8_t nch) {
    switch (c) {
        case 0: return nch == 3 ? sat_add(p.r, p.w) : p.r;
        case 1: return nch == 3 ? sat_add(p.g, p.w) : p.g;
        case 2: return nch == 3 ? sat_add(p.b, p.w) : p.b;
        default: return nch == 3 ? 0 : p.w;
    }
}

size_t clocked_frame_bytes(Type t, uint16_t n) {
    size_t reset = (t == Type::SK9822) ? 4 : 0;
    return 4 + 4 * static_cast<size_t>(n) + reset + end_frame_bytes(n);
}

size_t encode_clocked(Type t, const Rgbw* px, uint16_t n, const Order& o, uint8_t hw_brightness, uint8_t* out,
                      size_t cap) {
    size_t total = clocked_frame_bytes(t, n);
    if (cap < total || o.n != 3) return 0;
    uint8_t* p = out;
    for (int i = 0; i < 4; ++i) *p++ = 0x00;
    uint8_t head = static_cast<uint8_t>(0xE0 | (hw_brightness > 31 ? 31 : hw_brightness));
    for (uint16_t i = 0; i < n; ++i) {
        *p++ = head;
        for (uint8_t k = 0; k < 3; ++k) *p++ = channel_value(px[i], o.idx[k], 3);
    }
    size_t tail = total - static_cast<size_t>(p - out);  // SK9822 reset frame and the end frame: all zeros
    memset(p, 0, tail);
    return total;
}

size_t onewire_frame_bytes(const Order& o, uint16_t n) { return static_cast<size_t>(o.n) * n; }

size_t encode_onewire(const Rgbw* px, uint16_t n, const Order& o, uint8_t* out, size_t cap) {
    size_t total = onewire_frame_bytes(o, n);
    if (cap < total) return 0;
    uint8_t* p = out;
    for (uint16_t i = 0; i < n; ++i)
        for (uint8_t k = 0; k < o.n; ++k) *p++ = channel_value(px[i], o.idx[k], o.n);
    return total;
}

uint32_t channel_sum(const Rgbw* px, uint16_t n, uint8_t nch) {
    uint32_t s = 0;
    for (uint16_t i = 0; i < n; ++i)
        for (uint8_t c = 0; c < nch; ++c) s += channel_value(px[i], c, nch);
    return s;
}

uint32_t estimate_ua(uint32_t sum, uint16_t n, const CurrentModel& m) {
    uint64_t dyn = static_cast<uint64_t>(sum) * m.ma_per_channel * 1000u * (m.hw_brightness > 31 ? 31 : m.hw_brightness);
    return static_cast<uint32_t>(static_cast<uint64_t>(n) * m.idle_ua_per_led + dyn / kCurrentDenom);
}

void scale_frame(const Rgbw* in, Rgbw* out, uint16_t n, uint32_t q16) {
    if (q16 > kQ16One) q16 = kQ16One;
    for (uint16_t i = 0; i < n; ++i) {
        out[i].r = static_cast<uint8_t>((in[i].r * q16) >> 16);
        out[i].g = static_cast<uint8_t>((in[i].g * q16) >> 16);
        out[i].b = static_cast<uint8_t>((in[i].b * q16) >> 16);
        out[i].w = static_cast<uint8_t>((in[i].w * q16) >> 16);
    }
}

uint32_t effective_ceiling_ma(uint32_t configured_ma, bool usb_present, uint32_t board_battery_ma,
                              uint32_t board_usb_ma) {
    uint32_t board = usb_present ? board_usb_ma : board_battery_ma;
    return configured_ma < board ? configured_ma : board;
}

uint32_t Limiter::target(uint32_t sum, uint16_t n, const CurrentModel& m, uint32_t ceiling_ma) {
    uint64_t ceiling_ua = static_cast<uint64_t>(ceiling_ma) * 1000u;
    uint64_t idle_ua = static_cast<uint64_t>(n) * m.idle_ua_per_led;
    if (idle_ua >= ceiling_ua) return 0;
    uint64_t budget = ceiling_ua - idle_ua;
    // Channel current at scale 1.0 is D / kCurrentDenom microamps. Find q with q * D / 65536 <= budget * denom.
    uint64_t d = static_cast<uint64_t>(sum) * m.ma_per_channel * 1000u * (m.hw_brightness > 31 ? 31 : m.hw_brightness);
    if (d == 0) return kQ16One;
    uint64_t q = budget * kCurrentDenom * kQ16One / d;
    return q >= kQ16One ? kQ16One : static_cast<uint32_t>(q);
}

uint32_t Limiter::update(uint32_t sum, uint16_t n, const CurrentModel& m, uint32_t ceiling_ma) {
    uint32_t t = target(sum, n, m, ceiling_ma);
    if (t <= scale_) {
        scale_ = t;  // down at once
    } else {
        uint32_t up = scale_ + step_;  // up slowly
        scale_ = up < t ? up : t;
    }
    return scale_;
}

// ---- Self test ----

namespace {

struct Checker {
    LogFn log;
    void* ctx;
    int fails = 0;

    void check(bool ok, const char* what) {
        char line[160];
        snprintf(line, sizeof line, "%s %s", ok ? "ok  " : "FAIL", what);
        if (!ok) ++fails;
        if (log) log(ctx, line);
    }
    void bytes(const uint8_t* got, size_t got_n, const uint8_t* want, size_t want_n, const char* what) {
        bool ok = got_n == want_n && memcmp(got, want, want_n) == 0;
        if (!ok && log) {
            char line[160];
            int p = snprintf(line, sizeof line, "     got %u bytes:", static_cast<unsigned>(got_n));
            for (size_t i = 0; i < got_n && p < static_cast<int>(sizeof line) - 4; ++i)
                p += snprintf(line + p, sizeof line - p, " %02X", got[i]);
            log(ctx, line);
        }
        check(ok, what);
    }
};

}  // namespace

int self_test(LogFn log, void* ctx) {
    Checker c{log, ctx};
    uint8_t buf[64];
    Order o;

    // Colour order parsing.
    c.check(parse_order("bgr", 3, &o) && o.n == 3 && o.idx[0] == 2 && o.idx[1] == 1 && o.idx[2] == 0,
            "order: \"bgr\" parses as B, G, R");
    c.check(!parse_order("RRB", 3, &o), "order: \"RRB\" is refused (letter twice)");
    c.check(!parse_order("RGBW", 3, &o), "order: \"RGBW\" is refused for an RGB chip");
    c.check(!parse_order("RGX", 3, &o), "order: \"RGX\" is refused");
    c.check(parse_order("GRB", 4, &o) && o.n == 4 && o.idx[3] == 3, "order: \"GRB\" on an RGBW chip gets W last");
    {
        Order w;
        char s[5];
        c.check(parse_order("wrgb", 4, &w) && (order_to_string(w, s), strcmp(s, "WRGB") == 0),
                "order: \"wrgb\" round-trips as \"WRGB\"");
    }
    Type t;
    c.check(parse_type("WS2812", &t) && t == Type::WS2812B, "type: \"WS2812\" is ws2812b");
    c.check(parse_type("sk6812w", &t) && t == Type::SK6812_RGBW, "type: \"sk6812w\" is sk6812_rgbw");
    c.check(parse_type("3-wire", &t) && t == Type::WS2812B, "type: \"3-wire\" is ws2812b");
    c.check(parse_type("4 Wire", &t) && t == Type::APA102, "type: \"4 Wire\" is apa102");
    c.check(!parse_type("5-wire", &t), "type: \"5-wire\" is refused");
    c.check(!parse_type("ws2815", &t), "type: \"ws2815\" (12 V) is refused");

    // APA102: start frame, two LEDs in BGR order at brightness 31, end frame of 4 zero bytes.
    const Rgbw two[2] = {{1, 2, 3, 0}, {4, 5, 6, 0}};
    parse_order("BGR", 3, &o);
    {
        const uint8_t want[] = {0, 0, 0, 0, 0xFF, 3, 2, 1, 0xFF, 6, 5, 4, 0, 0, 0, 0};
        size_t n = encode_clocked(Type::APA102, two, 2, o, 31, buf, sizeof buf);
        c.bytes(buf, n, want, sizeof want, "apa102: 2 LEDs, BGR, brightness 31");
    }
    // SK9822: the same plus a 4-byte reset frame before the end frame; brightness 5.
    {
        const uint8_t want[] = {0, 0, 0, 0, 0xE5, 3, 2, 1, 0xE5, 6, 5, 4, 0, 0, 0, 0, 0, 0, 0, 0};
        size_t n = encode_clocked(Type::SK9822, two, 2, o, 5, buf, sizeof buf);
        c.bytes(buf, n, want, sizeof want, "sk9822: 2 LEDs, BGR, brightness 5, reset frame");
    }
    c.check(clocked_frame_bytes(Type::APA102, 100) == 4 + 400 + 7, "apa102: 100 LEDs need 7 end bytes");
    c.check(clocked_frame_bytes(Type::SK9822, 300) == 4 + 1200 + 4 + 19, "sk9822: 300 LEDs frame length");
    c.check(encode_clocked(Type::APA102, two, 2, o, 31, buf, 15) == 0, "apa102: too small a buffer is refused");

    // One-wire: WS2812 GRB; W folded into RGB on a 3-channel chip; SK6812 RGBW.
    {
        parse_order("GRB", 3, &o);
        const Rgbw p[2] = {{1, 2, 3, 0}, {250, 2, 3, 10}};
        const uint8_t want[] = {2, 1, 3, 12, 255, 13};
        size_t n = encode_onewire(p, 2, o, buf, sizeof buf);
        c.bytes(buf, n, want, sizeof want, "ws2812b: GRB, W added to RGB (saturating)");
    }
    {
        parse_order("GRBW", 4, &o);
        const Rgbw p[1] = {{1, 2, 3, 4}};
        const uint8_t want[] = {2, 1, 3, 4};
        size_t n = encode_onewire(p, 1, o, buf, sizeof buf);
        c.bytes(buf, n, want, sizeof want, "sk6812_rgbw: GRBW, 4 bytes per LED");
    }

    // Current estimate: 10 LEDs full white, 20 mA a channel, 1 mA idle each: 10 + 10 x 3 x 20 = 610 mA.
    CurrentModel m;
    Rgbw white[10], out[10];
    for (auto& p : white) p = {255, 255, 255, 0};
    uint32_t sum = channel_sum(white, 10, 3);
    c.check(estimate_ua(sum, 10, m) == 610000, "current: 10 white LEDs at 20 mA a channel = 610 mA");
    {
        CurrentModel half = m;
        half.hw_brightness = 15;  // brightness field 15/31
        uint32_t ua = estimate_ua(sum, 10, half);
        c.check(ua > 10000 + 290000 && ua < 10000 + 291000, "current: brightness field 15 gives 15/31 of 600 mA");
    }

    // Limiter: the same frame against a 150 mA ceiling is scaled to just under 150 mA, all LEDs alike.
    Limiter lim(50);
    uint32_t q = lim.update(sum, 10, m, 150);
    scale_frame(white, out, 10, q);
    uint32_t after = estimate_ua(channel_sum(out, 10, 3), 10, m);
    {
        char what[96];
        snprintf(what, sizeof what, "limit: 610 mA frame scaled to %u.%03u mA (ceiling 150, at least 145)",
                 static_cast<unsigned>(after / 1000), static_cast<unsigned>(after % 1000));
        c.check(after <= 150000 && after >= 145000, what);
    }
    c.check(out[0].r == out[9].b && out[0].r > 0, "limit: the whole frame is scaled evenly");
    // Release: with the overload gone, the scale rises one step a frame, not at once.
    uint32_t q2 = lim.update(0, 10, m, 150);
    c.check(q2 > q && q2 <= q + kQ16One / 50, "limit: recovers by at most 1/50 a frame");
    for (int i = 0; i < 60; ++i) lim.update(0, 10, m, 150);
    c.check(lim.scale() == kQ16One, "limit: fully recovered within 60 frames");
    // An overload after recovery drops at once.
    c.check(lim.update(sum, 10, m, 150) == q, "limit: drops at once on overload");
    // Idle current alone over the ceiling: nothing can be lit.
    c.check(Limiter::target(sum, 200, m, 150) == 0, "limit: 200 LEDs idle (200 mA) over 150 mA gives scale 0");
    // Ceilings: config can only lower the board's value.
    c.check(effective_ceiling_ma(1000, true, 400, 150) == 150, "ceiling: USB present caps at the USB value");
    c.check(effective_ceiling_ma(1000, false, 400, 150) == 400, "ceiling: config cannot raise the battery value");
    c.check(effective_ceiling_ma(250, false, 400, 150) == 250, "ceiling: config can lower it");

    return c.fails;
}

}  // namespace leds
