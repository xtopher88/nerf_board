// Motion: the board's mounting in the prop, its calibration, the orientation filter and the motion detectors.
//
// Axes: the sensor's own axes ("sensor axes") become the prop's axes through the mount, a rotation measured by the
// calibration or written in config.json. Prop axes: x down the barrel, y to the left, z up. Pitch is positive nose
// up; roll is positive rolling right. The accelerometer reads +1 g up at rest.
//
// Plain C++17, no ESP-IDF.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "engine/profile.h"

namespace engine {

// ---- Calibration ----

// A mount from two gravity readings taken while still, both in sensor axes (the accelerometer's reading, so "up"):
//   up_level: the prop held level and upright;
//   up_tilted: the prop with its nose tipped up, not rolled. 30 degrees or more is best.
// tilt_deg gets the angle between the two. Fails if either reading is far from 1 g or the tilt is under 15 degrees.
bool mount_from_gravity(const float up_level[3], const float up_tilted[3], Mount& out, float* tilt_deg,
                        std::string* err);

// Guided calibration, fed with raw sensor samples (any rate from 50 Hz up):
//   1. Level: hold the prop level and upright, still, for 1.5 s. Also measures the gyro's bias.
//   2. Tilt: tip the nose up (30 degrees or more, without rolling it) and hold it still for 1.5 s.
// No sensor can tell a nose-up tilt from a roll (gravity moves the same way relative to the turn), so the result
// must be checked by the person: tipping the nose up should raise the pitch.
class MountCalibration {
public:
    enum class Step : uint8_t { Idle, Level, Tilt, Done };

    void start(int64_t t_ms);
    void cancel() { step_ = Step::Idle; }
    // Returns true when the step changes (or a message appears).
    bool sample(int64_t t_ms, const float a[3], const float g[3]);

    Step step() const { return step_; }
    float progress() const;                          // 0..1 of the current still window
    bool still() const { return still_n_ > 0; }      // the current window is still
    const std::string& message() const { return msg_; }  // why the last attempt was refused, or empty
    const Mount& mount() const { return mount_; }
    const float* gyro_bias() const { return bias_; }
    float tilt_deg() const { return tilt_deg_; }

    static constexpr int64_t kStillMs = 1500;

private:
    void reset_window(int64_t t);
    Step step_ = Step::Idle;
    std::string msg_;
    int64_t win_t0_ = 0, last_t_ = 0;
    int still_n_ = 0;
    double sa_[3] = {}, sg_[3] = {};
    float ref_a_[3] = {};
    float up_level_[3] = {};
    float bias_[3] = {};
    float tilt_deg_ = 0;
    Mount mount_;
};

// ---- Orientation ----

// Complementary filter in prop axes: the gyro is integrated and pulled toward gravity from the accelerometer,
// 2 % per 5 ms. The accelerometer is ignored while its magnitude is outside 0.7 to 1.3 g (recoil, swings).
class Attitude {
public:
    void reset() { init_ = false; }
    void update(const float a[3], const float g[3], float dt_s);
    float pitch() const { return pitch_; }
    float roll() const { return roll_; }
    const float* lin() const { return lin_; }  // acceleration with gravity removed, g

private:
    bool init_ = false;
    float pitch_ = 0, roll_ = 0;
    float lin_[3] = {};
};

// ---- Detectors ----

// The detectors of a profile's motions (docs/modes.md "Motions"). Each has hysteresis and a cooldown, so one
// movement gives one event.
class Detectors {
public:
    // index into the motions list; end: a tilt left its angle.
    using Fire = std::function<void(int index, bool end, int64_t t_ms)>;

    void configure(const std::vector<MotionDef>& motions);
    void reset();
    void step(int64_t t_ms, const float lin[3], const float gyr[3], float pitch, float roll, const Fire& fire);

private:
    struct State {
        bool armed = true;
        int64_t last = -1000000000;
        int phase = 0;
        int64_t t1 = 0;
        bool have_above = false;
        int64_t above = 0;
        bool inside = false;
        bool have_cand = false;
        int64_t cand = 0;
        std::vector<int64_t> hits;
    };
    std::vector<MotionDef> defs_;
    std::vector<State> st_;
};

}  // namespace engine
