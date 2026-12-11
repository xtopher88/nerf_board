// Mounting, calibration, orientation and detectors. See motion.h.
#include "engine/motion.h"

#include <algorithm>
#include <cmath>

namespace engine {

namespace {

constexpr float kD2R = 0.017453292519943295f;
constexpr float kR2D = 57.29577951308232f;

float dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float norm(const float a[3]) { return std::sqrt(dot(a, a)); }
void cross(const float a[3], const float b[3], float o[3]) {
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}
float wrap180(float x) {
    while (x > 180.0f) x -= 360.0f;
    while (x < -180.0f) x += 360.0f;
    return x;
}
float angle_deg(const float a[3], const float b[3]) {
    float na = norm(a), nb = norm(b);
    if (na <= 0 || nb <= 0) return 0;
    float c = std::max(-1.0f, std::min(1.0f, dot(a, b) / (na * nb)));
    return std::acos(c) * kR2D;
}

}  // namespace

// ---- Mount ----

void Mount::apply(const float in[3], float out[3]) const {
    float o[3];
    for (int r = 0; r < 3; ++r) o[r] = m[r][0] * in[0] + m[r][1] * in[1] + m[r][2] * in[2];
    out[0] = o[0];
    out[1] = o[1];
    out[2] = o[2];
}

bool Mount::is_identity() const {
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k)
            if (std::fabs(m[r][k] - (r == k ? 1.0f : 0.0f)) > 1e-4f) return false;
    return true;
}

bool parse_axis_dir(const std::string& s0, float out[3]) {
    std::string s;
    for (char c : s0)
        if (c != ' ') s += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    float sign = 1;
    if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
        sign = s[0] == '-' ? -1.0f : 1.0f;
        s = s.substr(1);
    }
    if (s.size() != 1 || s[0] < 'x' || s[0] > 'z') return false;
    out[0] = out[1] = out[2] = 0;
    out[s[0] - 'x'] = sign;
    return true;
}

bool mount_from_axes(const std::string& forward, const std::string& up, Mount& out, std::string* err) {
    float f[3], u[3];
    if (!parse_axis_dir(forward, f) || !parse_axis_dir(up, u)) {
        if (err) *err = "forward and up should each be one of +x, -x, +y, -y, +z, -z";
        return false;
    }
    if (std::fabs(dot(f, u)) > 0.5f) {
        if (err) *err = "forward and up must be different axes";
        return false;
    }
    float y[3];
    cross(u, f, y);  // y = z x x
    for (int k = 0; k < 3; ++k) {
        out.m[0][k] = f[k];
        out.m[1][k] = y[k];
        out.m[2][k] = u[k];
    }
    return true;
}

bool mount_from_gravity(const float up_level[3], const float up_tilted[3], Mount& out, float* tilt_deg,
                        std::string* err) {
    const float n1 = norm(up_level), n2 = norm(up_tilted);
    if (n1 < 0.8f || n1 > 1.2f || n2 < 0.8f || n2 > 1.2f) {
        if (err) *err = "the sensor did not read about 1 g; hold it still";
        return false;
    }
    float z[3] = {up_level[0] / n1, up_level[1] / n1, up_level[2] / n1};
    float u2[3] = {up_tilted[0] / n2, up_tilted[1] / n2, up_tilted[2] / n2};
    const float t = angle_deg(z, u2);
    if (tilt_deg) *tilt_deg = t;
    if (t < 15.0f) {
        if (err) *err = "tip the nose up further (at least 30 degrees)";
        return false;
    }
    // In prop axes the tilted reading is (sin t, 0, cos t): its part at right angles to z points down the barrel.
    const float d = dot(u2, z);
    float x[3] = {u2[0] - d * z[0], u2[1] - d * z[1], u2[2] - d * z[2]};
    const float nx = norm(x);
    for (float& v : x) v /= nx;
    float y[3];
    cross(z, x, y);
    for (int k = 0; k < 3; ++k) {
        out.m[0][k] = x[k];
        out.m[1][k] = y[k];
        out.m[2][k] = z[k];
    }
    return true;
}

// ---- Calibration ----

void MountCalibration::reset_window(int64_t t) {
    win_t0_ = t;
    still_n_ = 0;
    for (int k = 0; k < 3; ++k) sa_[k] = sg_[k] = 0;
}

void MountCalibration::start(int64_t t_ms) {
    step_ = Step::Level;
    msg_.clear();
    for (float& v : bias_) v = 0;
    last_t_ = t_ms;
    reset_window(t_ms);
}

float MountCalibration::progress() const {
    if (step_ == Step::Done) return 1.0f;
    if (step_ == Step::Idle || still_n_ == 0) return 0.0f;
    return std::min(1.0f, static_cast<float>(last_t_ - win_t0_) / static_cast<float>(kStillMs));
}

bool MountCalibration::sample(int64_t t, const float a[3], const float g[3]) {
    if (step_ == Step::Idle || step_ == Step::Done) return false;
    last_t_ = t;

    // Still: within 0.04 g of where the window started, and turning slower than 6 deg/s (bias not yet known on
    // the first pose, so the limit is generous).
    const float mag = norm(a);
    bool ok = mag > 0.85f && mag < 1.15f;
    if (ok && still_n_ > 0) {
        float da[3] = {a[0] - ref_a_[0], a[1] - ref_a_[1], a[2] - ref_a_[2]};
        ok = norm(da) < 0.04f;
    }
    if (ok) {
        float gb[3] = {g[0] - bias_[0], g[1] - bias_[1], g[2] - bias_[2]};
        ok = norm(gb) < (step_ == Step::Level ? 10.0f : 6.0f);
    }
    if (!ok) {
        reset_window(t);
        return false;
    }
    if (still_n_ == 0) {
        win_t0_ = t;
        for (int k = 0; k < 3; ++k) ref_a_[k] = a[k];
    }
    ++still_n_;
    for (int k = 0; k < 3; ++k) {
        sa_[k] += a[k];
        sg_[k] += g[k];
    }
    if (t - win_t0_ < kStillMs) return false;

    float mean_a[3], mean_g[3];
    for (int k = 0; k < 3; ++k) {
        mean_a[k] = static_cast<float>(sa_[k] / still_n_);
        mean_g[k] = static_cast<float>(sg_[k] / still_n_);
    }
    if (step_ == Step::Level) {
        for (int k = 0; k < 3; ++k) {
            up_level_[k] = mean_a[k];
            bias_[k] = mean_g[k];
        }
        msg_.clear();
        step_ = Step::Tilt;
        reset_window(t);
        return true;
    }
    // Tilt: still somewhere. Wait until it is tipped far enough from level.
    if (angle_deg(up_level_, mean_a) < 15.0f) {
        reset_window(t);
        return false;
    }
    // Gravity alone cannot tell a nose-up tilt from a roll: whichever way it was turned, the direction gravity moved
    // becomes "forward". So the person checks the result afterwards (tip the nose up: pitch rises).
    std::string err;
    Mount m;
    float tilt = 0;
    if (!mount_from_gravity(up_level_, mean_a, m, &tilt, &err)) {
        msg_ = err;
        reset_window(t);
        return true;
    }
    mount_ = m;
    tilt_deg_ = tilt;
    msg_.clear();
    step_ = Step::Done;
    return true;
}

// ---- Attitude ----

void Attitude::update(const float a[3], const float g[3], float dt) {
    const float acc_pitch = std::atan2(a[0], std::sqrt(a[1] * a[1] + a[2] * a[2])) * kR2D;
    const float acc_roll = std::atan2(a[1], a[2]) * kR2D;
    const float mag = norm(a);
    if (!init_ || dt <= 0 || dt > 0.1f) {
        if (mag > 0.3f) {
            pitch_ = acc_pitch;
            roll_ = acc_roll;
        }
        init_ = true;
    } else {
        roll_ += g[0] * dt;
        pitch_ += -g[1] * dt;
        if (mag > 0.7f && mag < 1.3f) {
            const float k = 1.0f - std::pow(0.98f, dt / 0.005f);
            pitch_ += k * (acc_pitch - pitch_);
            roll_ += k * wrap180(acc_roll - roll_);
        }
        roll_ = wrap180(roll_);
        pitch_ = std::max(-90.0f, std::min(90.0f, pitch_));
    }
    const float P = pitch_ * kD2R, R = roll_ * kD2R;
    lin_[0] = a[0] - std::sin(P);
    lin_[1] = a[1] - std::cos(P) * std::sin(R);
    lin_[2] = a[2] - std::cos(P) * std::cos(R);
}

// ---- Detectors ----

void Detectors::configure(const std::vector<MotionDef>& motions) {
    defs_ = motions;
    reset();
}

void Detectors::reset() { st_.assign(defs_.size(), State()); }

void Detectors::step(int64_t t, const float lin[3], const float gyr[3], float pitch, float roll, const Fire& fire) {
    for (size_t n = 0; n < defs_.size(); ++n) {
        const MotionDef& d = defs_[n];
        State& s = st_[n];
        const int64_t cd = d.cooldown_ms;
        switch (d.type) {
            case MotionType::Spike: {
                const float v = lin[d.axis] * static_cast<float>(d.sign ? d.sign : 1);
                if (s.armed && v >= d.g && t - s.last >= cd) {
                    fire(static_cast<int>(n), false, t);
                    s.last = t;
                    s.armed = false;
                } else if (!s.armed && v < d.g * 0.5f) {
                    s.armed = true;
                }
                break;
            }
            case MotionType::Rack: {  // pulled back (negative), then pushed forward (positive), within the time
                const float v = lin[d.axis];
                if (s.phase == 0) {
                    if (-v >= d.g && t - s.last >= cd) {
                        s.phase = 1;
                        s.t1 = t;
                    }
                } else if (t - s.t1 > static_cast<int64_t>(d.within_ms)) {
                    s.phase = 0;
                } else if (s.phase == 1) {
                    if (-v < d.g * 0.5f) s.phase = 2;
                } else if (v >= d.g) {
                    fire(static_cast<int>(n), false, t);
                    s.last = t;
                    s.phase = 0;
                }
                break;
            }
            case MotionType::Turn: {
                const float v = d.sign ? gyr[d.axis] * static_cast<float>(d.sign) : std::fabs(gyr[d.axis]);
                if (v >= d.dps) {
                    if (!s.have_above) {
                        s.have_above = true;
                        s.above = t;
                    }
                    if (s.armed && t - s.above >= static_cast<int64_t>(d.min_ms) && t - s.last >= cd) {
                        fire(static_cast<int>(n), false, t);
                        s.last = t;
                        s.armed = false;
                    }
                } else if (v < d.dps * 0.7f) {
                    s.have_above = false;
                    s.armed = true;
                }
                break;
            }
            case MotionType::Tilt: {
                const float ang = d.pitch ? pitch : roll;
                const bool in_now = d.above ? ang > d.deg : ang < d.deg;
                const bool out_now = d.above ? ang < d.deg - 5.0f : ang > d.deg + 5.0f;
                if (!s.inside) {
                    if (in_now) {
                        if (!s.have_cand) {
                            s.have_cand = true;
                            s.cand = t;
                        }
                        if (t - s.cand >= static_cast<int64_t>(d.hold_ms)) {
                            s.inside = true;
                            fire(static_cast<int>(n), false, t);
                        }
                    } else {
                        s.have_cand = false;
                    }
                } else if (out_now) {
                    s.inside = false;
                    s.have_cand = false;
                    fire(static_cast<int>(n), true, t);
                }
                break;
            }
            case MotionType::Shake: {
                const float mag = norm(lin);
                s.hits.erase(std::remove_if(s.hits.begin(), s.hits.end(),
                                            [&](int64_t x) { return t - x > static_cast<int64_t>(d.within_ms); }),
                             s.hits.end());
                if (s.armed && mag >= d.g) {
                    s.armed = false;
                    s.hits.push_back(t);
                    if (static_cast<int>(s.hits.size()) >= d.count && t - s.last >= cd) {
                        fire(static_cast<int>(n), false, t);
                        s.last = t;
                        s.hits.clear();
                    }
                } else if (!s.armed && mag < d.g * 0.5f) {
                    s.armed = true;
                }
                break;
            }
        }
    }
}

}  // namespace engine
