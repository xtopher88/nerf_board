// The engine for the web page: the firmware's own C++ (firmware/components/engine), compiled to WebAssembly.
//
// A small C interface: JSON strings in and out, and an outbox the page empties each frame. Times are the page's
// performance.now() in ms. Built by tools/web_engine.py into web/engine.js (one file, the WebAssembly inside).
//
// The page keeps what is the board's hardware: the sound mixer (Web Audio), drawing the LEDs, and making motion.
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "engine/engine.h"
#include "engine/trace.h"
#include "leds/core.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define API extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define API extern "C"
#endif

using namespace engine;

namespace {

Trace g_trace(256);  // the same records and snapshots the board sends (trace.stream)

// Collects outputs as JSON objects until the page drains them.
struct Outbox : Sink {
    std::string items;
    const Profile* prof = nullptr;
    uint32_t next_id = 0;
    void add(const Value& v) {
        if (!items.empty()) items += ',';
        write_json(v, items);
    }
    static Value base(const char* type, int64_t t) {
        Value o = Value::object();
        o.set("type", Value::string(type));
        o.set("t", Value::number(static_cast<double>(t)));
        return o;
    }
    Value page_name(int i) const {
        if (prof && i >= 0 && i < static_cast<int>(prof->pages.size())) return Value::string(prof->pages[static_cast<size_t>(i)].name);
        return Value::number(i);
    }
    // The page plays the sound and calls bfx_sound_done(id) when it ends.
    uint32_t play(int64_t t, const SoundCmd& c) override {
        const uint32_t id = ++next_id;
        Value o = base("play", t);
        o.set("id", Value::number(id));
        o.set("file", Value::string(c.file));
        o.set("gain", Value::number(c.gain));
        if (c.loop) o.set("loop", Value::boolean(true));
        if (!c.channel.empty()) o.set("channel", Value::string(c.channel));
        add(o);
        g_trace.sound(t, c.file, id);
        return id;
    }
    void stop(int64_t t, const std::string& target) override {
        Value o = base("stop", t);
        o.set("target", Value::string(target));
        add(o);
    }
    void power_off(int64_t t) override { add(base("off", t)); }
    void event(int64_t t, const std::string& name, const std::vector<int>& started) override {
        if (prof) g_trace.event(t, name);
        Value o = base("event", t);
        o.set("name", Value::string(name));
        Value f = Value::array();
        for (int i : started) f.push(page_name(i));
        o.set("started", f);
        add(o);
    }
    void page(int64_t t, int page, PageEvent e) override {
        if (prof) g_trace.page(t, *prof, page, e);
        Value o = base("page", t);
        o.set("page", page_name(page));
        o.set("what", Value::string(name(e)));
        add(o);
    }
    void start(int64_t t, int i, bool ok) override {
        if (prof) g_trace.start(t, *prof, i, ok);
    }
    void var(int64_t t, int i, int32_t v) override {
        if (prof) g_trace.var(t, *prof, i, v);
    }
    void motion(int64_t t, const std::string& name) override {
        Value o = base("motion", t);
        o.set("name", Value::string(name));
        add(o);
    }
};

Outbox g_out;
Engine g_eng(g_out);
ButtonFsm g_btn[2];
MountCalibration g_cal;
leds::Limiter g_limiter;
std::vector<uint8_t> g_rgb, g_frame;
std::string g_ret;
leds::CurrentModel g_model;
uint32_t g_ceiling = 400;
uint32_t g_est_ma = 0;

int64_t ms(double t) { return static_cast<int64_t>(std::floor(t)); }

void emit_button(int b, ButtonEvent e, int64_t t, uint32_t held, uint16_t rep) {
    g_eng.button(b == 0 ? Button::Trigger : Button::Side, e, t, held, rep);
}

const char* ret(const Value& v) {
    g_ret.clear();
    write_json(v, g_ret);
    return g_ret.c_str();
}

}  // namespace

// Loads the board's config.json and a profile (both JSON text). Returns
// {"ok": bool, "issues": [...], "board_issues": [...], "pages": [names], "vars": [names]}. ok is false only if the
// profile is not JSON (the engine then keeps the profile it had).
API const char* bfx_load(const char* profile_json, const char* board_json) {
    Value out = Value::object();
    std::vector<Issue> bi;
    Value bv;
    ParseError pe;
    BoardConfig board;
    if (parse_json(board_json ? board_json : "{}", bv, &pe)) load_board_config(bv, board, bi);
    else bi.push_back({Level::Error, "config.json", pe.to_string()});
    g_eng.set_board(board);
    g_model.ma_per_channel = board.ma_per_channel;
    g_model.idle_ua_per_led = board.idle_ua_per_led;

    std::vector<Issue> pi;
    Profile p;
    const bool ok = load_profile(std::string(profile_json ? profile_json : ""), p, pi);
    if (ok) {
        check_profile_on_board(p, board, pi);
        g_eng.set_profile(p);
        g_out.prof = &g_eng.profile();
        for (auto& b : g_btn) b.set_timing(p.timing);
    }
    out.set("ok", Value::boolean(ok));
    out.set("issues", issues_to_json(pi));
    out.set("board_issues", issues_to_json(bi));
    Value pages = Value::array(), vars = Value::array();
    for (const auto& pg : g_eng.profile().pages) pages.push(Value::string(pg.name));
    for (const auto& v : g_eng.profile().vars) vars.push(Value::string(v.name));
    out.set("pages", pages);
    out.set("vars", vars);
    return ret(out);
}

API void bfx_seed(uint32_t seed) { g_eng.set_seed(seed); }

// A button changed (0 trigger, 1 side). While off, pulling the trigger turns it on, and that pull is not a shot.
API void bfx_button(int b, int down, double t) {
    if (b < 0 || b > 1) return;
    const int64_t now = ms(t);
    auto emit = [b](ButtonEvent e, int64_t at, uint32_t held, uint16_t rep) { emit_button(b, e, at, held, rep); };
    if (!g_eng.on() && !g_eng.stopping()) {
        if (b == 0 && down) {
            g_eng.power_on(now);
            g_btn[0].begin_held(now);
        }
        return;
    }
    g_btn[b].set(down != 0, now, emit);
}

API void bfx_power(int on, double t) {
    const int64_t now = ms(t);
    if (on) {
        g_eng.power_on(now);
        for (auto& b : g_btn) b.reset();
    } else {
        g_eng.request_off(now);
    }
}

// One sensor sample: acceleration in g, rate in deg/s, sensor axes. The calibration sees it too, while it runs.
API void bfx_motion(double t, double ax, double ay, double az, double gx, double gy, double gz, double dt) {
    const float a[3] = {static_cast<float>(ax), static_cast<float>(ay), static_cast<float>(az)};
    const float g[3] = {static_cast<float>(gx), static_cast<float>(gy), static_cast<float>(gz)};
    g_cal.sample(ms(t), a, g);
    g_eng.motion_sample(ms(t), a, g, static_cast<float>(dt));
}

API void bfx_battery(double volts, double t) { g_eng.set_battery(static_cast<float>(volts), ms(t)); }
// A sound from a play output has ended (played out, or stopped by the page's mixer).
API void bfx_sound_done(uint32_t id, double t) {
    g_trace.done(ms(t), id);
    g_eng.sound_done(id, ms(t));
}
API void bfx_usb(int present, double t) { g_eng.set_usb(present != 0, ms(t)); }

// Runs everything due by t (button timing too). Call each frame.
API void bfx_advance(double t) {
    const int64_t now = ms(t);
    for (int b = 0; b < 2; ++b)
        g_btn[b].tick(now, [b](ButtonEvent e, int64_t at, uint32_t held, uint16_t rep) { emit_button(b, e, at, held, rep); });
    g_eng.advance(now);
}

// Draws the frame at t with global brightness (0..1) and the current limit, as the LED driver will. Returns a pointer
// to 3 bytes per LED; bfx_led_count() LEDs.
API const uint8_t* bfx_render(double t, double brightness) {
    const int n = g_eng.board().led_count;
    g_rgb.resize(static_cast<size_t>(n) * 3);
    g_frame.resize(static_cast<size_t>(n) * 3);
    g_eng.render(ms(t), g_rgb.data());
    // Global brightness, then the estimate and the ceiling (leds/core.h).
    std::vector<leds::Rgbw> px(static_cast<size_t>(n));
    const uint32_t bq = leds::brightness_q16(static_cast<uint8_t>(std::lround(std::max(0.0, std::min(1.0, brightness)) * 255)));
    for (int i = 0; i < n; ++i) {
        px[static_cast<size_t>(i)] = {g_rgb[static_cast<size_t>(i) * 3], g_rgb[static_cast<size_t>(i) * 3 + 1],
                                      g_rgb[static_cast<size_t>(i) * 3 + 2], 0};
    }
    leds::scale_frame(px.data(), px.data(), static_cast<uint16_t>(n), bq);
    const uint32_t sum = leds::channel_sum(px.data(), static_cast<uint16_t>(n), 3);
    g_ceiling = leds::effective_ceiling_ma(g_eng.board().max_ma, g_eng.usb(), 400, g_eng.board().usb_ma);
    const uint32_t q = g_eng.on() ? g_limiter.update(sum, static_cast<uint16_t>(n), g_model, g_ceiling) : leds::kQ16One;
    g_est_ma = g_eng.on() ? leds::estimate_ua(sum, static_cast<uint16_t>(n), g_model) / 1000 : 0;
    leds::scale_frame(px.data(), px.data(), static_cast<uint16_t>(n), q);
    for (int i = 0; i < n; ++i) {
        g_frame[static_cast<size_t>(i) * 3] = px[static_cast<size_t>(i)].r;
        g_frame[static_cast<size_t>(i) * 3 + 1] = px[static_cast<size_t>(i)].g;
        g_frame[static_cast<size_t>(i) * 3 + 2] = px[static_cast<size_t>(i)].b;
    }
    return g_frame.data();
}

API int bfx_led_count() { return g_eng.board().led_count; }

// Everything the page shows, as JSON.
API const char* bfx_state() {
    Value o = Value::object();
    o.set("on", Value::boolean(g_eng.on()));
    o.set("stopping", Value::boolean(g_eng.stopping()));
    o.set("idle", Value::boolean(g_eng.idle()));
    const Profile& p = g_eng.profile();
    Value vars = Value::object();
    for (size_t i = 0; i < p.vars.size(); ++i) vars.set(p.vars[i].name, Value::number(g_eng.var(static_cast<int>(i))));
    o.set("vars", vars);
    const int sp = g_eng.state_page();
    o.set("state", sp >= 0 ? Value::string(p.pages[static_cast<size_t>(sp)].name) : Value());
    Value run = Value::array();
    for (int i : g_eng.running()) run.push(Value::string(p.pages[static_cast<size_t>(i)].name));
    o.set("running", run);
    o.set("threads", Value::number(g_eng.threads()));
    Value down = Value::array();
    down.push(Value::boolean(g_eng.button_down(Button::Trigger)));
    down.push(Value::boolean(g_eng.button_down(Button::Side)));
    o.set("down", down);
    o.set("battery", Value::number(g_eng.battery_percent()));
    o.set("pitch", Value::number(std::round(g_eng.pitch() * 10) / 10));
    o.set("roll", Value::number(std::round(g_eng.roll() * 10) / 10));
    Value lin = Value::array(), gyr = Value::array();
    for (int k = 0; k < 3; ++k) {
        lin.push(Value::number(std::round(g_eng.lin()[k] * 1000) / 1000));
        gyr.push(Value::number(std::round(g_eng.gyr()[k] * 10) / 10));
    }
    o.set("lin", lin);
    o.set("gyr", gyr);
    Value led = Value::object();
    led.set("ma", Value::number(g_est_ma));
    led.set("ceil", Value::number(g_ceiling));
    led.set("scale", Value::number(std::round(g_limiter.scale() * 1000.0 / leds::kQ16One) / 1000));
    o.set("led", led);
    Value cal = Value::object();
    const char* steps[] = {"idle", "level", "tilt", "done"};
    cal.set("step", Value::string(steps[static_cast<int>(g_cal.step())]));
    cal.set("progress", Value::number(std::round(g_cal.progress() * 100) / 100));
    cal.set("still", Value::boolean(g_cal.still()));
    if (!g_cal.message().empty()) cal.set("msg", Value::string(g_cal.message()));
    if (g_cal.step() == MountCalibration::Step::Done) {
        cal.set("tilt_deg", Value::number(std::round(g_cal.tilt_deg())));
        cal.set("imu", mount_to_json(g_cal.mount(), g_cal.gyro_bias()));
    }
    o.set("cal", cal);
    return ret(o);
}

// The outputs since the last call, as a JSON list.
API const char* bfx_drain() {
    g_ret = "[" + g_out.items + "]";
    g_out.items.clear();
    return g_ret.c_str();
}

// Starts page i (an index in the load result's pages) as a start block with "restart" would.
API void bfx_start_page(int i, double t) { g_eng.start_page(i, ms(t)); }

// The motion after the last sample, without JSON (it is read 200 times a second): linear acceleration (g) and rate
// (deg/s) in prop axes, then pitch and roll. 8 floats.
API const float* bfx_motion_view() {
    static float v[8];
    for (int k = 0; k < 3; ++k) {
        v[k] = g_eng.lin()[k];
        v[3 + k] = g_eng.gyr()[k];
    }
    v[6] = g_eng.pitch();
    v[7] = g_eng.roll();
    return v;
}

API void bfx_cal_start(double t) { g_cal.start(ms(t)); }
API void bfx_cal_cancel() { g_cal.cancel(); }

// Checks a mount given as config.json's imu section; returns {"ok":bool,"msg":"..."}.
API const char* bfx_mount_from_axes(const char* forward, const char* up) {
    Mount m;
    std::string err;
    Value o = Value::object();
    const bool ok = mount_from_axes(forward ? forward : "", up ? up : "", m, &err);
    o.set("ok", Value::boolean(ok));
    if (ok) {
        const float zero[3] = {0, 0, 0};
        o.set("imu", mount_to_json(m, zero));
    } else {
        o.set("msg", Value::string(err));
    }
    return ret(o);
}

// ---- Running parts of a profile by hand, and the trace: the same as the board's engine.* and trace.stream ----

// An event by name, as if it happened ("trigger.press", "side.held 1200", "motion.rack"). {"ok":bool,"error":"..."}
API const char* bfx_inject(const char* name, double t) {
    std::string err;
    Value o = Value::object();
    const bool ok = g_eng.inject(name ? name : "", ms(t), &err);
    o.set("ok", Value::boolean(ok));
    if (!ok) o.set("error", Value::string(err));
    return ret(o);
}
// The start block at place i in main.starts alone, as if its event happened: {"ok":true} or {"ok":false,"error":...}.
API const char* bfx_fire_start(int i, double t) {
    std::string err;
    Value o = Value::object();
    const bool ok = g_eng.fire_start(i, ms(t), &err);
    o.set("ok", Value::boolean(ok));
    if (!ok) o.set("error", Value::string(err));
    return ret(o);
}
// 1 if there is such a variable.
API int bfx_set_var(const char* name, int value, double t) {
    return g_eng.set_var(g_eng.profile().find_var(name ? name : ""), value, ms(t)) ? 1 : 0;
}
// Stops page i as an interruption does (its stopped blocks run); 1 if it was running. -1: every page, quietly.
API int bfx_stop_page(int i, double t) {
    if (i < 0) {
        g_eng.stop_all(ms(t));
        return 1;
    }
    return g_eng.halt_page(i, ms(t)) ? 1 : 0;
}
// The trace since the last call: {"rec": [records], "drop": n, "snap": snapshot or null}. snap is null when nothing
// but the time left on waits changed, unless all is 1. The LEDs are those of the last bfx_render. all 2: only
// {"t", "snap"}, leaving the records and what counts as changed for the next call (engine.state on the pretend board).
API const char* bfx_trace(double t, int all) {
    Value o = Value::object();
    o.set("t", Value::number(static_cast<double>(ms(t))));
    if (all == 2) {
        o.set("snap", Trace::snapshot(g_eng, ms(t), g_frame.empty() ? nullptr : g_frame.data(), static_cast<int>(g_frame.size() / 3)));
        return ret(o);
    }
    o.set("rec", g_trace.take(256));
    o.set("drop", Value::number(g_trace.dropped()));
    Value snap = Trace::snapshot(g_eng, ms(t), g_frame.empty() ? nullptr : g_frame.data(), static_cast<int>(g_frame.size() / 3));
    const bool ch = g_trace.changed(snap);
    o.set("snap", ch || all ? snap : Value());
    return ret(o);
}

API const char* bfx_version() { return "engine 2 (" __DATE__ ")"; }
