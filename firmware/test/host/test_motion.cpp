// Mounting, calibration, orientation and detectors (engine/motion.h), and motion through the engine.
#include <cmath>
#include <random>

#include "check.h"
#include "engine/motion.h"
#include "helpers.h"

using namespace engine;

namespace {

constexpr float kD2R = 0.017453292519943295f;

// A rotation from Euler angles (deg): prop = R * sensor.
Mount rotation(float yaw, float pitch, float roll) {
    const float cy = std::cos(yaw * kD2R), sy = std::sin(yaw * kD2R);
    const float cp = std::cos(pitch * kD2R), sp = std::sin(pitch * kD2R);
    const float cr = std::cos(roll * kD2R), sr = std::sin(roll * kD2R);
    const float Rz[3][3] = {{cy, -sy, 0}, {sy, cy, 0}, {0, 0, 1}};
    const float Ry[3][3] = {{cp, 0, sp}, {0, 1, 0}, {-sp, 0, cp}};
    const float Rx[3][3] = {{1, 0, 0}, {0, cr, -sr}, {0, sr, cr}};
    float t[3][3] = {};
    Mount m;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) t[i][j] += Rz[i][k] * Ry[k][j];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            m.m[i][j] = 0;
            for (int k = 0; k < 3; ++k) m.m[i][j] += t[i][k] * Rx[k][j];
        }
    return m;
}

// sensor = R^T * prop
void to_sensor(const Mount& R, const float prop[3], float out[3]) {
    for (int k = 0; k < 3; ++k) out[k] = R.m[0][k] * prop[0] + R.m[1][k] * prop[1] + R.m[2][k] * prop[2];
}

// The accelerometer's reading at rest with the prop pitched (nose up +) and rolled (right +), prop axes.
void up_in_prop(float pitch, float roll, float out[3]) {
    const float P = pitch * kD2R, R = roll * kD2R;
    out[0] = std::sin(P);
    out[1] = std::cos(P) * std::sin(R);
    out[2] = std::cos(P) * std::cos(R);
}

void check_same(const Mount& a, const Mount& b, float tol) {
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) CHECK_NEAR(a.m[r][k], b.m[r][k], tol);
}

}  // namespace

TEST(mount_from_axes_names) {
    Mount m;
    std::string err;
    CHECK(mount_from_axes("+x", "+z", m, &err));
    CHECK(m.is_identity());
    // Board upside down, its +y down the barrel.
    CHECK(mount_from_axes("+y", "-z", m, &err));
    float s[3] = {0, 1, 0}, p[3];
    m.apply(s, p);
    CHECK_NEAR(p[0], 1, 1e-6);
    float s2[3] = {0, 0, -1};
    m.apply(s2, p);
    CHECK_NEAR(p[2], 1, 1e-6);
    float s3[3] = {1, 0, 0};  // sensor +x: y = z cross x, so prop y (left) is ... sensor +x here
    m.apply(s3, p);
    CHECK_NEAR(p[1], 1, 1e-6);
    CHECK(!mount_from_axes("+x", "-x", m, &err));
    CHECK(!mount_from_axes("up", "+z", m, &err));
}

TEST(mount_from_gravity_recovers_any_rotation) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> ang(-180, 180), tilt(25, 85);
    for (int i = 0; i < 200; ++i) {
        const Mount R = rotation(ang(rng), ang(rng) / 2, ang(rng));
        const float t = tilt(rng);
        float up_l[3], up_t[3], s_l[3], s_t[3];
        up_in_prop(0, 0, up_l);
        up_in_prop(t, 0, up_t);
        to_sensor(R, up_l, s_l);
        to_sensor(R, up_t, s_t);
        Mount m;
        float got = 0;
        std::string err;
        CHECK(mount_from_gravity(s_l, s_t, m, &got, &err));
        CHECK_NEAR(got, t, 0.05);
        check_same(m, R, 1e-4f);
    }
    float a[3] = {0, 0, 1}, b[3] = {0.1f, 0, 0.995f};
    Mount m;
    std::string err;
    CHECK(!mount_from_gravity(a, b, m, nullptr, &err));  // only 6 degrees
    float c[3] = {0, 0, 2};
    CHECK(!mount_from_gravity(c, b, m, nullptr, &err));  // not 1 g
}

TEST(calibration_session) {
    const Mount R = rotation(130, 20, -75);  // the board somewhere odd in the prop
    const float bias[3] = {1.5f, -0.8f, 0.3f};
    std::mt19937 rng(3);
    std::normal_distribution<float> na(0, 0.004f), ng(0, 0.3f);
    MountCalibration cal;
    cal.start(0);
    int64_t t = 0;
    auto feed = [&](float pitch, float roll, float rate_y, int ms) {
        for (int i = 0; i < ms / 5; ++i, t += 5) {
            float up[3], s[3], gp[3] = {0, rate_y, 0}, gs[3];
            up_in_prop(pitch, roll, up);
            to_sensor(R, up, s);
            to_sensor(R, gp, gs);
            for (int k = 0; k < 3; ++k) {
                s[k] += na(rng);
                gs[k] += bias[k] + ng(rng);
            }
            cal.sample(t, s, gs);
        }
    };
    feed(0, 0, 0, 500);
    CHECK(cal.step() == MountCalibration::Step::Level);
    CHECK(cal.progress() > 0.2f);
    feed(0, 0, 0, 1200);
    CHECK(cal.step() == MountCalibration::Step::Tilt);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(cal.gyro_bias()[k], bias[k], 0.1);
    // Tip the nose up 50 degrees over half a second (nose up is a negative y rate), then hold.
    for (int i = 0; i < 100; ++i) feed(0.5f * static_cast<float>(i), 0, -100, 5);
    CHECK(cal.step() == MountCalibration::Step::Tilt);
    feed(50, 0, 0, 1000);
    CHECK(cal.step() == MountCalibration::Step::Tilt);
    feed(50, 0, 0, 1000);
    CHECK(cal.step() == MountCalibration::Step::Done);
    CHECK_NEAR(cal.tilt_deg(), 50, 1);
    check_same(cal.mount(), R, 0.02f);
}

TEST(calibration_waits_for_stillness_and_tilt) {
    MountCalibration cal;
    cal.start(0);
    std::mt19937 rng(5);
    std::normal_distribution<float> shake(0, 0.2f);
    // Shaking: never still.
    for (int64_t t = 0; t < 5000; t += 5) {
        float a[3] = {shake(rng), shake(rng), 1 + shake(rng)}, g[3] = {0, 0, 0};
        cal.sample(t, a, g);
    }
    CHECK(cal.step() == MountCalibration::Step::Level);
    // Still and level: level done. Still again without tipping: stays at Tilt.
    for (int64_t t = 5000; t < 12000; t += 5) {
        float a[3] = {0, 0, 1}, g[3] = {0, 0, 0};
        cal.sample(t, a, g);
    }
    CHECK(cal.step() == MountCalibration::Step::Tilt);
}

TEST(attitude_signs) {
    for (float p : {-60.f, -20.f, 0.f, 30.f, 70.f})
        for (float r : {-40.f, 0.f, 25.f}) {
            Attitude att;
            float a[3], g[3] = {0, 0, 0};
            up_in_prop(p, r, a);
            for (int i = 0; i < 400; ++i) att.update(a, g, 0.005f);
            CHECK_NEAR(att.pitch(), p, 0.5);
            CHECK_NEAR(att.roll(), r, 0.5);
            for (int k = 0; k < 3; ++k) CHECK_NEAR(att.lin()[k], 0, 0.01);
        }
    // Turning nose up at 90 deg/s for 0.5 s from level, with the accelerometer agreeing.
    Attitude att;
    float g[3] = {0, -90, 0};
    for (int i = 0; i <= 100; ++i) {
        float a[3];
        up_in_prop(0.45f * static_cast<float>(i), 0, a);
        att.update(a, g, 0.005f);
    }
    CHECK_NEAR(att.pitch(), 45, 1.5);
}

TEST(engine_applies_mount_and_bias) {
    // The board is upside down with its +y down the barrel; config.json says so.
    Recorder rec;
    Engine eng(rec);
    BoardConfig b = example_board();
    std::string err;
    CHECK(mount_from_axes("+y", "-z", b.mount, &err));
    b.gyro_bias_dps[0] = 2;
    eng.set_board(b);
    eng.set_profile(load_example_profile("rifle"));
    rec.prof = &eng.profile();
    eng.power_on(0);
    eng.advance(1000);  // past the boot page, which nothing below it may interrupt
    // Prop nose up 60 degrees, held: sensor reads up = R^T * prop-up.
    float up[3], s[3], g[3] = {2, 0, 0};
    up_in_prop(60, 0, up);
    to_sensor(b.mount, up, s);
    for (int64_t t = 1000; t < 3000; t += 5) eng.motion_sample(t, s, g, 0.005f);
    CHECK_NEAR(eng.pitch(), 60, 0.5);
    CHECK_NEAR(eng.roll(), 0, 0.5);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(eng.gyr()[k], 0, 1e-4);
    CHECK(rec.has("1300 motion aim_up"));  // above 50 for 300 ms
    CHECK(rec.has("1300 event motion.aim_up [Scan]"));
    CHECK(rec.has("1300 play scan.wav"));
}

TEST(detectors_one_event_per_movement) {
    Profile p = load_example_profile("rifle");
    Detectors d;
    d.configure(p.motions);
    std::vector<std::string> fired;
    auto fire = [&](int i, bool end, int64_t t) { fired.push_back(std::to_string(t) + " " + p.motions[i].name + (end ? ".end" : "")); };
    const float zero[3] = {0, 0, 0};
    int64_t t = 0;
    auto run = [&](int ms, float lx, float gx, float pitch) {
        for (int i = 0; i < ms / 5; ++i, t += 5) {
            float lin[3] = {lx, 0, 0}, gyr[3] = {gx, 0, 0};
            d.step(t, lin, gyr, pitch, 0, fire);
        }
    };
    run(100, 0, 0, 0);
    // Recoil: a 30 ms spike of -3.5 g along x.
    run(30, -3.5f, 0, 0);
    run(100, 0, 0, 0);
    CHECK_EQ(fired.size(), static_cast<size_t>(1));
    CHECK_EQ(fired[0], std::string("100 recoil"));
    // Rack: back -1.8 g, a pause, then forward +1.8 g, within 500 ms.
    fired.clear();
    run(60, -1.8f, 0, 0);
    run(100, 0, 0, 0);
    run(60, 1.8f, 0, 0);
    run(300, 0, 0, 0);
    CHECK_EQ(fired.size(), static_cast<size_t>(1));
    CHECK(fired[0].find("rack") != std::string::npos);
    // A rack too slow (forward 700 ms later) is not a rack.
    fired.clear();
    run(700, 0, 0, 0);
    run(60, -1.8f, 0, 0);
    run(700, 0, 0, 0);
    run(60, 1.8f, 0, 0);
    run(300, 0, 0, 0);
    CHECK_EQ(fired.size(), static_cast<size_t>(0));
    // Spin: 720 deg/s about x for 400 ms: one event (min 150 ms).
    run(400, 0, 720, 0);
    run(300, 0, 0, 0);
    CHECK_EQ(fired.size(), static_cast<size_t>(1));
    CHECK(fired[0].find("spin") != std::string::npos);
    // Aim up: above 50 degrees for 300 ms, then the end once it drops below 45.
    fired.clear();
    run(200, 0, 0, 55);
    CHECK(fired.empty());
    run(200, 0, 0, 55);
    run(500, 0, 0, 47);  // inside the hysteresis: still aiming up
    run(100, 0, 0, 30);
    CHECK_EQ(fired.size(), static_cast<size_t>(2));
    CHECK(fired[0].find("aim_up") != std::string::npos);
    CHECK(fired[1].find("aim_up.end") != std::string::npos);
    (void)zero;
}

TEST(shake_needs_count_moves) {
    Profile p = load_example_profile("charge_pistol");
    Detectors d;
    d.configure(p.motions);
    int shakes = 0;
    auto fire = [&](int i, bool, int64_t) {
        if (p.motions[i].name == "shake") ++shakes;
    };
    int64_t t = 0;
    auto bump = [&](float g) {
        for (int i = 0; i < 8; ++i, t += 5) {
            float lin[3] = {0, g, 0}, gyr[3] = {0, 0, 0};
            d.step(t, lin, gyr, 0, 0, fire);
        }
        for (int i = 0; i < 16; ++i, t += 5) {
            float lin[3] = {0, 0, 0}, gyr[3] = {0, 0, 0};
            d.step(t, lin, gyr, 0, 0, fire);
        }
    };
    bump(2);
    bump(-2);
    CHECK_EQ(shakes, 0);
    bump(2);
    CHECK_EQ(shakes, 1);
}
