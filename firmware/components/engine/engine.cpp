// The behaviour engine. See engine.h.
#include "engine/engine.h"

#include <algorithm>
#include <climits>
#include <cmath>

namespace engine {

namespace {

constexpr int64_t kShutdownMs = 1500;  // sounds and lights have this long after "shutdown"
constexpr float kBatteryLowV = 3.5f;   // firmware-plan.md section 9: warning
constexpr int kMaxSequenceDepth = 8;
constexpr int kMaxChainedEvents = 64;  // events caused by events, per input: stops a mode.enter that changes mode

bool starts_with(const std::string& s, const char* p) { return s.compare(0, std::char_traits<char>::length(p), p) == 0; }

// Button and motion events end idle (mode.enter is not a button event).
bool is_activity(const std::string& n) {
    if (starts_with(n, "motion.")) return true;
    if (!starts_with(n, "trigger.") && !starts_with(n, "mode.")) return false;
    const std::string e = n.substr(n.find('.') + 1);
    return e == "press" || e == "release" || e == "click" || e == "double" || e == "hold" || e == "repeat";
}

}  // namespace

Engine::Engine(Sink& sink) : sink_(sink) { lights_.configure(board_); }

void Engine::set_board(const BoardConfig& board) {
    board_ = board;
    lights_.configure(board_);
}

void Engine::set_profile(const Profile& p) {
    p_ = p;
    // Waits and repeats point into the old profile: drop them.
    timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [](const Timer& t) { return t.kind != Timer::Kind::Off; }),
                  timers_.end());
    pending_.clear();
    ++mode_gen_;
    det_.configure(p_.motions);
    sink_.timing(p_.timing);
    if (on_) {
        const int n = static_cast<int>(p_.modes.size());
        mode_ = n ? std::min(mode_, n - 1) : 0;
        ammo_ = std::min(ammo_, p_.capacity);
    }
}

uint32_t Engine::rand() {
    uint32_t x = rng_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_ = x;
}

float Engine::ammo_frac() const { return p_.capacity ? static_cast<float>(ammo_) / static_cast<float>(p_.capacity) : 1.0f; }

float Engine::battery_frac() const { return std::max(0.0f, std::min(1.0f, (battery_ - 3.3f) / 0.9f)); }

Vars Engine::vars(const EventInfo& info) const {
    Vars v;
    v[Var::Ammo] = p_.capacity ? ammo_ : 1e9;
    v[Var::Capacity] = p_.capacity;
    v[Var::HeldMs] = info.held_ms;
    v[Var::Repeat] = info.repeat;
    v[Var::Pitch] = att_.pitch();
    v[Var::Roll] = att_.roll();
    v[Var::Battery] = battery_;
    return v;
}

const Rule* Engine::rule_at(int scope, int index) const {
    const std::vector<Rule>* list = nullptr;
    if (scope < 0) list = &p_.rules;
    else if (scope < static_cast<int>(p_.modes.size())) list = &p_.modes[static_cast<size_t>(scope)].rules;
    if (!list || index < 0 || index >= static_cast<int>(list->size())) return nullptr;
    return &(*list)[static_cast<size_t>(index)];
}

void Engine::schedule(Timer tm) {
    tm.order = order_++;
    timers_.push_back(tm);
}

// ---- Power ----

void Engine::power_on(int64_t now) {
    if (on_) return;
    on_ = true;
    stopping_ = false;
    idle_ = false;
    mode_ = 0;
    ammo_ = p_.capacity;
    last_act_ = now;
    ++gen_;
    ++mode_gen_;
    timers_.clear();
    pending_.clear();
    lights_.clear();
    det_.reset();
    dispatch("boot", now);
}

void Engine::request_off(int64_t now) {
    advance(now);
    shutdown(now);
}

void Engine::shutdown(int64_t t) {
    if (!on_ || stopping_) return;
    dispatch("shutdown", t);
    stopping_ = true;
    Timer tm{};
    tm.due = t + kShutdownMs;
    tm.kind = Timer::Kind::Off;
    tm.gen = gen_;
    schedule(tm);
}

// ---- Events ----

void Engine::activity(int64_t t) {
    last_act_ = t;
    if (idle_) {
        idle_ = false;
        dispatch("wake", t);
    }
}

void Engine::queue_event(const std::string& name) { pending_.push_back(name); }

void Engine::drain(int64_t t) {
    if (draining_) return;
    draining_ = true;
    int n = 0;
    while (!pending_.empty()) {
        if (++n > kMaxChainedEvents) {  // e.g. a mode.enter rule that changes mode: stop the loop
            pending_.clear();
            break;
        }
        std::string name = pending_.front();
        pending_.erase(pending_.begin());
        dispatch(name, t);
    }
    draining_ = false;
}

void Engine::dispatch(const std::string& name, int64_t t, const EventInfo& info) {
    if (!on_ || (stopping_ && name != "shutdown")) return;
    if (is_activity(name)) activity(t);
    std::vector<RuleRef> fired;
    // The scopes are fixed when the event starts: a mode change by one rule does not run the new mode's rules for
    // this event (the new mode gets mode.enter).
    const int scopes[2] = {-1, p_.modes.empty() ? INT_MIN : mode_};
    for (int scope : scopes) {
        if (scope == INT_MIN) continue;
        const std::vector<Rule>& rules = scope < 0 ? p_.rules : p_.modes[static_cast<size_t>(scope)].rules;
        for (size_t i = 0; i < rules.size(); ++i) {
            if (rules[i].when != name) continue;
            if (run_rule(scope, static_cast<int>(i), 0, info, t)) fired.push_back({scope, rules[i].source_index});
            if (!on_) break;  // cannot happen today; guards against a future synchronous turn-off
        }
    }
    sink_.event(t, name, info, fired);
    drain(t);
}

bool Engine::run_rule(int scope, int index, int iter, const EventInfo& info, int64_t t) {
    const Rule* r = rule_at(scope, index);
    if (!r || stopping_) return false;
    const Repeat& rep = r->repeat;
    if (iter > 0 && rep.while_held) {
        const bool trig = starts_with(r->when, "trigger.");
        const bool mode = starts_with(r->when, "mode.");
        if ((trig && !down_[0]) || (mode && !down_[1])) return false;
    }
    if (!r->cond.eval(vars(info))) return false;
    run_actions(r->actions, 0, 0, t);
    const int times = rep.times > 0 ? rep.times : (rep.while_held ? INT_MAX : 1);
    if (iter + 1 < times) {
        Timer tm{};
        tm.due = t + std::max<uint32_t>(20, rep.every_ms);
        tm.kind = Timer::Kind::Repeat;
        tm.scope = scope;
        tm.rule = index;
        tm.iter = iter + 1;
        tm.info = info;
        tm.gen = gen_;
        tm.mode_gen = mode_gen_;
        schedule(tm);
    }
    return true;
}

void Engine::run_actions(const std::vector<Action>& list, size_t i, int depth, int64_t t) {
    for (; i < list.size(); ++i) {
        const Action& a = list[i];
        if (a.kind == ActionKind::Wait) {
            Timer tm{};
            tm.due = t + a.wait_ms;
            tm.kind = Timer::Kind::Actions;
            tm.list = &list;
            tm.index = i + 1;
            tm.depth = depth;
            tm.gen = gen_;
            schedule(tm);
            return;
        }
        do_action(a, depth, t);
    }
}

void Engine::do_action(const Action& a, int depth, int64_t t) {
    switch (a.kind) {
        case ActionKind::Sound: {
            if (a.files.empty()) break;
            SoundCmd c;
            c.file = a.files.size() == 1 ? a.files[0] : a.files[rand() % a.files.size()];
            c.gain = a.gain;
            c.loop = a.loop;
            c.channel = a.channel;
            sink_.play(t, c);
            break;
        }
        case ActionKind::Stop: sink_.stop(t, a.stop.empty() ? "all" : a.stop); break;
        case ActionKind::Light: lights_.apply(a.light, t, rand()); break;
        case ActionKind::Ammo: change_ammo(a); break;
        case ActionKind::Mode: {
            const int n = static_cast<int>(p_.modes.size());
            if (!n) break;
            int i = a.mode_to == ModeTo::Next ? (mode_ + 1) % n
                  : a.mode_to == ModeTo::Prev ? (mode_ - 1 + n) % n
                                              : a.mode_index;
            if (i >= 0 && i < n) set_mode(i, t);
            break;
        }
        case ActionKind::Wait: break;  // handled by run_actions
        case ActionKind::Run:
            if (a.sequence >= 0 && a.sequence < static_cast<int>(p_.sequences.size()) && depth < kMaxSequenceDepth)
                run_actions(p_.sequences[static_cast<size_t>(a.sequence)].actions, 0, depth + 1, t);
            break;
        case ActionKind::Power: shutdown(t); break;
    }
}

void Engine::change_ammo(const Action& a) {
    const int cap = p_.capacity;
    if (!cap) return;
    const int old = ammo_;
    const int n = std::max(0, std::min(cap, a.refill ? cap : old + a.delta));
    ammo_ = n;
    if (old > 0 && n == 0) queue_event("ammo.empty");
    else if (p_.low > 0 && old > p_.low && n <= p_.low) queue_event("ammo.low");
    if (old < cap && n == cap) queue_event("ammo.full");
}

void Engine::set_mode(int i, int64_t /*t*/) {
    if (i == mode_) return;
    mode_ = i;
    ++mode_gen_;  // stops the old mode's repeats
    lights_.clear();
    queue_event("mode.enter");
}

// ---- Inputs ----

void Engine::button(Button b, ButtonEvent e, int64_t now, uint32_t held_ms, uint16_t repeat) {
    advance(now);
    if (e == ButtonEvent::Press) down_[static_cast<int>(b)] = true;
    if (e == ButtonEvent::Release) down_[static_cast<int>(b)] = false;
    if (!on_) return;
    EventInfo info;
    info.held_ms = held_ms;
    info.repeat = repeat;
    dispatch(std::string(b == Button::Trigger ? "trigger." : "mode.") + name(e), now, info);
}

void Engine::motion_sample(int64_t now, const float a_s[3], const float g_s[3], float dt_s) {
    advance(now);
    float g_c[3] = {g_s[0] - board_.gyro_bias_dps[0], g_s[1] - board_.gyro_bias_dps[1], g_s[2] - board_.gyro_bias_dps[2]};
    float a[3];
    board_.mount.apply(a_s, a);
    board_.mount.apply(g_c, gyr_);
    att_.update(a, gyr_, dt_s);
    const float* lin = att_.lin();
    if (on_ && !stopping_) {
        const float lm = std::sqrt(lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2]);
        const float gm = std::sqrt(gyr_[0] * gyr_[0] + gyr_[1] * gyr_[1] + gyr_[2] * gyr_[2]);
        if (lm > 0.3f || gm > 40.0f) activity(now);
    }
    det_.step(now, lin, gyr_, att_.pitch(), att_.roll(), [&](int idx, bool end, int64_t t) {
        const std::string n = p_.motions[static_cast<size_t>(idx)].name + (end ? ".end" : "");
        sink_.motion(t, n);
        if (on_ && !stopping_) dispatch("motion." + n, t);
    });
}

void Engine::set_battery(float volts, int64_t now) {
    advance(now);
    const float old = battery_;
    battery_ = volts;
    if (on_ && old >= kBatteryLowV && volts < kBatteryLowV) dispatch("battery.low", now);
}

void Engine::set_usb(bool present, int64_t now) {
    advance(now);
    if (present == usb_) return;
    usb_ = present;
    dispatch(present ? "usb.in" : "usb.out", now);
}

void Engine::select_mode(int i, int64_t now) {
    advance(now);
    if (!on_ || stopping_ || i < 0 || i >= static_cast<int>(p_.modes.size())) return;
    set_mode(i, now);
    drain(now);
}

// ---- Time ----

int64_t Engine::next_due() const {
    int64_t due = -1;
    for (const auto& t : timers_)
        if (due < 0 || t.due < due) due = t.due;
    if (on_ && !stopping_ && !idle_) {
        const double s = p_.modes.empty() ? 30.0 : p_.modes[static_cast<size_t>(mode_)].idle_after_s;
        if (s > 0) {
            const int64_t idle_at = last_act_ + static_cast<int64_t>(s * 1000.0);
            if (due < 0 || idle_at < due) due = idle_at;
        }
    }
    return due;
}

void Engine::advance(int64_t now) {
    for (int guard = 0; guard < 100000; ++guard) {
        // The earliest timer (ties: the one scheduled first), or idle, whichever is first.
        int best = -1;
        for (size_t i = 0; i < timers_.size(); ++i) {
            const Timer& t = timers_[i];
            if (t.due > now) continue;
            if (best < 0 || t.due < timers_[static_cast<size_t>(best)].due ||
                (t.due == timers_[static_cast<size_t>(best)].due && t.order < timers_[static_cast<size_t>(best)].order))
                best = static_cast<int>(i);
        }
        int64_t idle_at = -1;
        if (on_ && !stopping_ && !idle_) {
            const double s = p_.modes.empty() ? 30.0 : p_.modes[static_cast<size_t>(mode_)].idle_after_s;
            if (s > 0) idle_at = last_act_ + static_cast<int64_t>(s * 1000.0);
            if (idle_at > now) idle_at = -1;
        }
        if (best < 0 && idle_at < 0) return;
        if (idle_at >= 0 && (best < 0 || idle_at < timers_[static_cast<size_t>(best)].due)) {
            idle_ = true;
            dispatch("idle", idle_at);
            continue;
        }
        const Timer tm = timers_[static_cast<size_t>(best)];
        timers_.erase(timers_.begin() + best);
        if (tm.gen != gen_) continue;
        switch (tm.kind) {
            case Timer::Kind::Actions:
                run_actions(*tm.list, tm.index, tm.depth, tm.due);
                drain(tm.due);
                break;
            case Timer::Kind::Repeat:
                if (tm.mode_gen != mode_gen_) break;
                run_rule(tm.scope, tm.rule, tm.iter, tm.info, tm.due);
                drain(tm.due);
                break;
            case Timer::Kind::Off:
                on_ = false;
                stopping_ = false;
                idle_ = false;
                ++gen_;
                timers_.clear();
                pending_.clear();
                lights_.clear();
                sink_.stop(tm.due, "all");
                sink_.power_off(tm.due);
                break;
        }
    }
}

void Engine::render(int64_t now, uint8_t* rgb) {
    if (!on_) {
        std::fill(rgb, rgb + board_.led_count * 3, 0);
        return;
    }
    lights_.render(now, ammo_frac(), battery_frac(), rgb);
}

}  // namespace engine
