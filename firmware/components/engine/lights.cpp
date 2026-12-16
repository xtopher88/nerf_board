// LED layers and effects. See lights.h.
#include "engine/lights.h"

#include <algorithm>
#include <cmath>

namespace engine {

namespace {

constexpr float kPi = 3.14159265358979f;

float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

// Hash to 0..1, for sparkle.
float hash01(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return static_cast<float>(x) / 4294967296.0f;
}

void hsv(float h, float out[3]) {
    h -= std::floor(h);
    const float hh = h * 6.0f;
    const int i = static_cast<int>(std::floor(hh)) % 6;
    const float f = hh - std::floor(hh), q = 1.0f - f;
    const float m[6][3] = {{1, f, 0}, {q, 1, 0}, {0, 1, f}, {0, q, 1}, {f, 0, 1}, {1, 0, q}};
    for (int k = 0; k < 3; ++k) out[k] = m[i][k] * 255.0f;
}

}  // namespace

void Lights::configure(const BoardConfig& board) {
    board_ = board;
    clear();
}

void Lights::clear() {
    base_.clear();
    top_.clear();
}

float Lights::life(const Item& o) {
    const float ms = o.ms ? static_cast<float>(o.ms) : 1000.0f;
    return o.fx == Fx::Sweep ? ms * 1.5f : ms;
}

void Lights::apply(const LightAction& a, int64_t now, uint32_t seed) {
    const bool top = a.top;
    auto& arr = top ? top_ : base_;
    std::vector<uint16_t> idx = resolve_leds(a.leds, board_);
    // A base effect (or "off") replaces older effects of its layer on the same LEDs; top effects stack.
    if (!top || a.fx == Fx::Off) {
        for (auto it = arr.begin(); it != arr.end();) {
            auto& v = it->idx;
            v.erase(std::remove_if(v.begin(), v.end(),
                                   [&](uint16_t k) { return std::find(idx.begin(), idx.end(), k) != idx.end(); }),
                    v.end());
            it = v.empty() ? arr.erase(it) : it + 1;
        }
    }
    if (a.fx == Fx::Off || idx.empty()) return;
    Item o;
    o.fx = a.fx;
    o.top = top;
    o.idx = std::move(idx);
    o.t0 = now;
    o.c[0] = a.color.r;
    o.c[1] = a.color.g;
    o.c[2] = a.color.b;
    o.has_c2 = a.has_color2;
    o.c2[0] = a.color2.r;
    o.c2[1] = a.color2.g;
    o.c2[2] = a.color2.b;
    o.ms = a.ms;
    o.period = std::max<uint32_t>(50, a.period_ms);
    o.until = a.for_ms ? now + a.for_ms : -1;
    o.value = a.value;
    o.seed = seed;
    arr.push_back(std::move(o));
}

void Lights::pixel(const Item& o, int k, int m, float e, const float* fracs, float battery, float out[3]) const {
    const float* c = o.c;
    float f = 1.0f;
    const float period = static_cast<float>(o.period);
    switch (o.fx) {
        case Fx::Pulse: f = 0.12f + 0.88f * (0.5f - 0.5f * std::cos(2 * kPi * e / period)); break;
        case Fx::Chase: {
            const float pos = std::fmod(e / period * static_cast<float>(m), static_cast<float>(m));
            const float d = std::fmod(pos - static_cast<float>(k) + static_cast<float>(m), static_cast<float>(m));
            f = std::max(0.0f, 1.0f - d / 3.0f);
            break;
        }
        case Fx::Sparkle: {
            const uint32_t slot = static_cast<uint32_t>(e / 70.0f);
            const float r = hash01(static_cast<uint32_t>(k) * 7919u + slot * 104729u + o.seed);
            f = r < 0.18f ? 0.4f + r / 0.18f * 0.6f : 0.05f;
            break;
        }
        case Fx::Flicker:
            f = clampf(0.55f + 0.25f * std::sin(e * 0.013f + k * 1.7f) +
                           0.2f * std::sin(e * 0.031f + k * 4.1f) * std::sin(e * 0.007f + k),
                       0, 1);
            break;
        case Fx::Rainbow:
            hsv(static_cast<float>(k) / static_cast<float>(m) + e / period, out);
            return;
        case Fx::Bar: {
            const float v = o.value < 0 || !fracs ? battery : fracs[o.value];
            const float fr = clampf(v * static_cast<float>(m) - static_cast<float>(k), 0, 1);
            for (int j = 0; j < 3; ++j) {
                const float lo = o.has_c2 ? o.c2[j] : c[j] * 0.05f;
                out[j] = lo + (c[j] - lo) * fr;
            }
            return;
        }
        case Fx::Ramp: f = std::min(1.0f, e / static_cast<float>(o.ms ? o.ms : 800)); break;
        case Fx::Fade: f = std::max(0.0f, 1.0f - e / static_cast<float>(o.ms ? o.ms : 400)); break;
        case Fx::Muzzle: {
            const float ms = static_cast<float>(o.ms ? o.ms : 150), a = ms * 0.25f;
            if (e < a) {
                const float t = e / a;
                for (int j = 0; j < 3; ++j) out[j] = 255.0f + (c[j] - 255.0f) * t;
                return;
            }
            f = std::max(0.0f, 1.0f - (e - a) / (ms - a));
            break;
        }
        case Fx::Sweep: {
            const float ms = static_cast<float>(o.ms ? o.ms : 400);
            f = clampf(e / ms * static_cast<float>(m) - static_cast<float>(k), 0, 1);
            if (o.top && e > ms) f *= std::max(0.0f, 1.0f - (e - ms) / (ms * 0.5f));
            break;
        }
        case Fx::Solid:
        case Fx::Flash:
        case Fx::Off: break;
    }
    for (int j = 0; j < 3; ++j) out[j] = c[j] * f;
}

void Lights::render(int64_t now, const float* fracs, float battery, uint8_t* rgb) {
    const int n = board_.led_count;
    std::vector<float>& px = buf_;  // kept between frames: no allocation per frame on the board
    px.assign(static_cast<size_t>(n) * 3, 0.0f);
    top_.erase(std::remove_if(top_.begin(), top_.end(),
                              [&](const Item& o) {
                                  return static_cast<float>(now - o.t0) >= life(o) || (o.until >= 0 && now >= o.until);
                              }),
               top_.end());
    base_.erase(std::remove_if(base_.begin(), base_.end(), [&](const Item& o) { return o.until >= 0 && now >= o.until; }),
                base_.end());
    float p[3];
    for (const auto& o : base_) {
        const int m = static_cast<int>(o.idx.size());
        for (int j = 0; j < m; ++j) {
            const int k = o.idx[static_cast<size_t>(j)];
            if (k >= n) continue;
            pixel(o, j, m, static_cast<float>(now - o.t0), fracs, battery, p);
            for (int c = 0; c < 3; ++c) px[static_cast<size_t>(k) * 3 + c] = p[c];
        }
    }
    for (const auto& o : top_) {
        const int m = static_cast<int>(o.idx.size());
        for (int j = 0; j < m; ++j) {
            const int k = o.idx[static_cast<size_t>(j)];
            if (k >= n) continue;
            pixel(o, j, m, static_cast<float>(now - o.t0), fracs, battery, p);
            for (int c = 0; c < 3; ++c) {
                float& d = px[static_cast<size_t>(k) * 3 + c];
                d = std::max(d, p[c]);
            }
        }
    }
    for (size_t i = 0; i < px.size(); ++i) rgb[i] = static_cast<uint8_t>(clampf(std::round(px[i]), 0, 255));
}

}  // namespace engine
