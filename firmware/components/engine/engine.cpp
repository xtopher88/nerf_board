// The behaviour engine. See engine.h.
#include "engine/engine.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace engine {

namespace {

constexpr int64_t kShutdownMs = 1500;  // sounds and lights have this long after "shutdown"
constexpr float kBatteryLowV = 3.5f;   // firmware-plan.md section 9: warning
constexpr float kBatteryEmptyV = 3.3f; // 0 %, as the link's battery_percent
constexpr float kBatteryFullV = 4.15f; // 100 %
constexpr int64_t kPollMs = 10;        // a wait until is checked after every input, and at least this often

bool truthy(double v) { return v != 0.0; }

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// A button or motion event matches a start block or a wait if it is the same event of the same button or motion,
// and for held and idle, the same time.
bool matches(const EventRef& want, const EventRef& got) {
    if (want.ev != got.ev) return false;
    switch (want.ev) {
        case Ev::Press:
        case Ev::Release:
        case Ev::Click:
        case Ev::Double:
        case Ev::Motion:
        case Ev::MotionEnd: return want.arg == got.arg;
        case Ev::Held: return want.arg == got.arg && want.ms == got.ms;
        case Ev::Idle: return want.ms == got.ms;
        default: return true;
    }
}

}  // namespace

const char* name(PageEvent e) {
    switch (e) {
        case PageEvent::Start: return "start";
        case PageEvent::End: return "end";
        case PageEvent::Stop: return "stop";
        case PageEvent::Refused: return "refused";
        case PageEvent::NoRoom: return "no room";
    }
    return "?";
}

Engine::Engine(Sink& sink) : sink_(sink) {
    lights_.configure(board_);
    sounds_.reserve(kMaxSounds);
}

void Engine::set_board(const BoardConfig& board) {
    board_ = board;
    lights_.configure(board_);
}

void Engine::set_profile(const Profile& p) {
    kill_all();  // threads point into the old profile
    std::vector<std::pair<std::string, int32_t>> old;
    for (size_t i = 0; i < p_.vars.size() && i < vars_.size(); ++i) old.emplace_back(p_.vars[i].name, vars_[i]);
    p_ = p;
    reset_vars();
    if (on_)
        for (const auto& o : old) {
            const int i = p_.find_var(o.first);
            if (i < 0) continue;
            const VarDef& d = p_.vars[static_cast<size_t>(i)];
            vars_[static_cast<size_t>(i)] = std::max(d.min, std::min(d.max, o.second));
        }
    state_page_ = state_thread_ = -1;
    det_.configure(p_.motions);
    sink_.timing(p_.timing);
    prepare();
}

void Engine::reset_vars() {
    vars_.assign(p_.vars.size(), 0);
    for (size_t i = 0; i < p_.vars.size(); ++i) vars_[i] = p_.vars[i].init;
    fracs_.assign(p_.vars.size(), 0.0f);
}

void Engine::prepare() {
    for (auto& h : held_ms_) h.clear();
    idle_ms_.clear();
    for (const auto& s : p_.starts) {
        if (s.event.ev == Ev::Held) held_ms_[s.event.arg & 1].push_back(s.event.ms);
        if (s.event.ev == Ev::Idle) idle_ms_.push_back(s.event.ms);
    }
    auto tidy = [](std::vector<uint32_t>& v) {
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
    };
    tidy(held_ms_[0]);
    tidy(held_ms_[1]);
    tidy(idle_ms_);
    // A held time already passed (on a new profile) is not fired again.
    for (int b = 0; b < 2; ++b) held_next_[b] = down_[b] ? held_ms_[b].size() : 0;
    idle_next_ = idle_ ? idle_ms_.size() : 0;
    becomes_.assign(p_.starts.size(), 0);
    const Ctx c{last_act_, last_act_};
    for (size_t i = 0; i < p_.starts.size(); ++i)
        if (p_.starts[i].event.ev == Ev::Becomes) becomes_[i] = truthy(eval(p_.starts[i].cond, c));
}

uint32_t Engine::rand() {
    uint32_t x = rng_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_ = x;
}

float Engine::battery_frac() const {
    return std::max(0.0f, std::min(1.0f, (battery_ - kBatteryEmptyV) / (kBatteryFullV - kBatteryEmptyV)));
}

int Engine::battery_percent() const { return static_cast<int>(std::lround(battery_frac() * 100.0f)); }

// ---- Values ----

double Engine::eval(const Expr& e, const Ctx& c) {
    auto arg = [&](size_t i) { return i < e.args.size() ? eval(e.args[i], c) : 0.0; };
    switch (e.op) {
        case Op::Num: return e.num;
        case Op::Var: return var(e.index);
        case Op::VarMin: return e.index >= 0 && e.index < static_cast<int>(p_.vars.size()) ? p_.vars[e.index].min : 0;
        case Op::VarMax: return e.index >= 0 && e.index < static_cast<int>(p_.vars.size()) ? p_.vars[e.index].max : 0;
        case Op::Pitch: return att_.pitch();
        case Op::Roll: return att_.roll();
        case Op::Battery: return battery_percent();
        case Op::Usb: return usb_ ? 1 : 0;
        case Op::Down: return down_[e.index & 1] ? 1 : 0;
        case Op::HeldMs: {
            const int b = e.index & 1;
            return down_[b] ? static_cast<double>(c.now - press_t_[b]) : last_held_[b];
        }
        case Op::PageMs: return static_cast<double>(c.now - c.t0);
        case Op::Add: {
            double s = 0;
            for (size_t i = 0; i < e.args.size(); ++i) s += arg(i);
            return s;
        }
        case Op::Mul: {
            double s = 1;
            for (size_t i = 0; i < e.args.size(); ++i) s *= arg(i);
            return s;
        }
        case Op::Sub: return arg(0) - arg(1);
        case Op::Div: {
            const double b = arg(1);
            return b == 0 ? 0 : arg(0) / b;
        }
        case Op::Mod: {
            const double b = arg(1);
            return b == 0 ? 0 : std::fmod(arg(0), b);
        }
        case Op::Min:
        case Op::Max: {
            double s = arg(0);
            for (size_t i = 1; i < e.args.size(); ++i) s = e.op == Op::Min ? std::min(s, arg(i)) : std::max(s, arg(i));
            return s;
        }
        case Op::Random: {
            double a = std::round(arg(0)), b = std::round(arg(1));
            if (b < a) std::swap(a, b);
            const double span = b - a + 1;
            return a + std::floor(span * (rand() / 4294967296.0));
        }
        case Op::Eq: return arg(0) == arg(1);
        case Op::Ne: return arg(0) != arg(1);
        case Op::Lt: return arg(0) < arg(1);
        case Op::Le: return arg(0) <= arg(1);
        case Op::Gt: return arg(0) > arg(1);
        case Op::Ge: return arg(0) >= arg(1);
        case Op::And:
            for (size_t i = 0; i < e.args.size(); ++i)
                if (!truthy(arg(i))) return 0;
            return 1;
        case Op::Or:
            for (size_t i = 0; i < e.args.size(); ++i)
                if (truthy(arg(i))) return 1;
            return 0;
        case Op::Not: return truthy(arg(0)) ? 0 : 1;
    }
    return 0;
}

void Engine::assign(const Block& b, const Ctx& c) {
    if (b.var < 0 || b.var >= static_cast<int>(vars_.size())) return;
    const VarDef& d = p_.vars[static_cast<size_t>(b.var)];
    int32_t& v = vars_[static_cast<size_t>(b.var)];
    double x = eval(b.value, c);
    if (b.kind == BlockKind::Change) x += v;
    long long n = std::llround(std::max(-2e9, std::min(2e9, x)));
    if (b.wrap && d.has_min && d.has_max) {
        const long long span = static_cast<long long>(d.max) - d.min + 1;
        n = d.min + (((n - d.min) % span) + span) % span;
    }
    const int32_t was = v;
    v = static_cast<int32_t>(std::max<long long>(d.min, std::min<long long>(d.max, n)));
    if (v != was) sink_.var(c.now, b.var, v);
}

// ---- Sounds ----

uint32_t Engine::play(const Block& b, int64_t t) {
    if (b.files.empty()) return 0;
    const std::string& file = b.files.size() == 1 ? b.files[0] : b.files[rand() % b.files.size()];
    if (!b.channel.empty()) {
        for (size_t i = 0; i < sounds_.size(); ++i) {
            const ActiveSound& s = sounds_[i];
            // A loop already playing the same file on the channel keeps going.
            if (b.loop && s.loop && s.channel == b.channel && s.file == file) return s.id;
        }
        // The sink replaces the sound on the channel; it ends now.
        for (size_t i = sounds_.size(); i-- > 0;)
            if (sounds_[i].channel == b.channel) release_sound(i);
    }
    SoundCmd c;
    c.file = file;
    c.gain = b.gain;
    c.loop = b.loop;
    c.channel = b.channel;
    const uint32_t id = sink_.play(t, c);
    if (id) {
        if (sounds_.size() >= static_cast<size_t>(kMaxSounds)) release_sound(0);
        sounds_.push_back({id, b.loop, file, b.channel});
    }
    return id;
}

void Engine::release_sound(size_t i) {
    const uint32_t id = sounds_[i].id;
    sounds_.erase(sounds_.begin() + static_cast<long>(i));
    for (int k = 0; k < kMaxThreads; ++k) {
        Thread& th = threads_[k];
        if (th.used && th.wait == Wait::Sound && th.sound == id) ready(k);
    }
}

void Engine::stop_sounds(const std::string& target, int64_t t) {
    sink_.stop(t, target);
    const std::string lt = lower(target);
    for (size_t i = sounds_.size(); i-- > 0;) {
        const ActiveSound& s = sounds_[i];
        if (lt == "all" || s.channel == target || lower(s.file) == lt) release_sound(i);
    }
}

void Engine::sound_done(uint32_t id, int64_t now) {
    advance(now);
    for (size_t i = 0; i < sounds_.size(); ++i)
        if (sounds_[i].id == id) {
            release_sound(i);
            break;
        }
    settle(now);
}

// ---- Threads ----

int Engine::new_thread(int page, int parent, const std::vector<Block>& list, int64_t t0) {
    for (int i = 0; i < kMaxThreads; ++i) {
        Thread& th = threads_[i];
        if (th.used) continue;
        const uint32_t gen = th.gen + 1;
        th = Thread();
        th.used = true;
        th.gen = gen;
        th.page = static_cast<int16_t>(page);
        th.parent = static_cast<int8_t>(parent);
        th.t0 = t0;
        th.stack[0] = {nullptr, &list, 0, 0};
        th.depth = 1;
        ready(i);
        return i;
    }
    return -1;
}

void Engine::ready(int ti) {
    Thread& th = threads_[ti];
    th.wait = Wait::Ready;
    th.due = -1;
    th.block = nullptr;
    th.order = ++order_;
}

void Engine::kill(int ti) {
    for (int k = 0; k < kMaxThreads; ++k)
        if (threads_[k].used && threads_[k].parent == ti) kill(k);
    threads_[ti].used = false;
    ++threads_[ti].gen;
}

void Engine::kill_all() {
    for (int k = 0; k < kMaxThreads; ++k)
        if (threads_[k].used) {
            threads_[k].used = false;
            ++threads_[k].gen;
        }
    state_thread_ = -1;
}

int Engine::root_of(int ti) const {
    for (int guard = 0; guard < kMaxThreads && threads_[ti].parent >= 0; ++guard) ti = threads_[ti].parent;
    return ti;
}

int Engine::thread_of_page(int page) const {
    for (int k = 0; k < kMaxThreads; ++k)
        if (threads_[k].used && threads_[k].parent < 0 && threads_[k].page == page) return k;
    return -1;
}

int Engine::threads() const {
    int n = 0;
    for (const auto& th : threads_) n += th.used;
    return n;
}

std::vector<int> Engine::running() const {
    std::vector<int> out;
    if (state_thread_ >= 0) out.push_back(threads_[state_thread_].page);
    for (int k = 0; k < kMaxThreads; ++k)
        if (threads_[k].used && threads_[k].parent < 0 && k != state_thread_) out.push_back(threads_[k].page);
    return out;
}

// The rules of docs/blocks.md "Interruption".
bool Engine::begin_page(int pi, bool restart, int64_t t, bool force) {
    if (pi < 0 || pi >= static_cast<int>(p_.pages.size()) || !on_) return false;
    const Page& pg = p_.pages[static_cast<size_t>(pi)];
    if (pg.state) {
        if (state_page_ >= 0) {
            const Page& cur = p_.pages[static_cast<size_t>(state_page_)];
            if (!force && (pg.priority < cur.priority || (pg.priority == cur.priority && !restart))) {
                sink_.page(t, pi, PageEvent::Refused);
                return false;
            }
            const int old = state_page_, ot = state_thread_;
            state_page_ = state_thread_ = -1;
            stop_page(old, ot, t);
        }
    } else {
        const int ot = thread_of_page(pi);
        if (ot >= 0) {
            if (!restart) {
                sink_.page(t, pi, PageEvent::Refused);
                return false;
            }
            stop_page(pi, ot, t);
        }
    }
    const int ti = new_thread(pi, -1, pg.blocks, t);
    if (ti < 0) {
        sink_.page(t, pi, PageEvent::NoRoom);
        return false;
    }
    if (pg.state) {
        state_page_ = pi;
        state_thread_ = ti;
    }
    sink_.page(t, pi, PageEvent::Start);
    return true;
}

// Interrupted: the thread goes, then the page's stopped blocks run at once.
void Engine::stop_page(int pi, int ti, int64_t t) {
    const int64_t t0 = ti >= 0 ? threads_[ti].t0 : t;
    if (ti >= 0) kill(ti);
    int budget = kBudget;
    run_instant(p_.pages[static_cast<size_t>(pi)].stopped, Ctx{t, t0}, budget);
    sink_.page(t, pi, PageEvent::Stop);
}

void Engine::end_root(int root, int64_t t, PageEvent why) {
    const int page = threads_[root].page;
    kill(root);
    sink_.page(t, page, why);
    if (state_thread_ == root) {
        state_thread_ = -1;
        // The Idle page stays the state after its blocks end; any other state page hands over to it (settle()).
        if (page != p_.idle_page || why == PageEvent::Stop) state_page_ = -1;
    }
}

// A thread came to the end of its blocks.
void Engine::finish(int ti, int64_t t) {
    const int parent = threads_[ti].parent;
    if (parent < 0) {
        end_root(ti, t, PageEvent::End);
        return;
    }
    kill(ti);
    Thread& pt = threads_[parent];
    if (!pt.used || pt.wait != Wait::Children) return;
    if (pt.any || --pt.children <= 0) {
        for (int k = 0; k < kMaxThreads; ++k)
            if (threads_[k].used && threads_[k].parent == parent) kill(k);
        ready(parent);
    }
}

void Engine::pump(int64_t t) {
    if (pumping_) return;
    pumping_ = true;
    for (int guard = 0; guard < 10000; ++guard) {
        int best = -1;
        for (int k = 0; k < kMaxThreads; ++k) {
            const Thread& th = threads_[k];
            if (th.used && th.wait == Wait::Ready && (best < 0 || th.order < threads_[best].order)) best = k;
        }
        if (best < 0) break;
        run_thread(best, t);
    }
    pumping_ = false;
}

void Engine::run_thread(int ti, int64_t t) {
    Thread& th = threads_[ti];
    const uint32_t gen = th.gen;
    th.wait = Wait::Ready;
    th.due = -1;
    th.block = nullptr;
    const Ctx c{t, th.t0};
    auto alive = [&] { return th.used && th.gen == gen; };
    auto wait = [&](Wait w, int64_t due, const Block* b) {
        th.wait = w;
        th.due = due;
        th.block = b;
        th.order = ++order_;
    };
    for (int budget = kBudget;; --budget) {
        if (budget <= 0) {
            wait(Wait::Time, t + 1, nullptr);
            return;
        }
        Frame& f = th.stack[th.depth - 1];
        if (f.pc >= f.list->size()) {
            if (f.owner && f.owner->kind == BlockKind::Repeat && --f.left > 0) {
                f.pc = 0;
                continue;
            }
            if (f.owner && f.owner->kind == BlockKind::RepeatWhile && truthy(eval(f.owner->value, c))) {
                f.pc = 0;
                continue;
            }
            if (--th.depth == 0) {
                finish(ti, t);
                return;
            }
            continue;
        }
        const Block& b = (*f.list)[f.pc++];
        auto push = [&](const Block* owner, const std::vector<Block>& list, int32_t left) {
            if (list.empty() || th.depth > kMaxNesting) return;
            th.stack[th.depth++] = {owner, &list, 0, left};
        };
        switch (b.kind) {
            case BlockKind::Sound: {
                const uint32_t id = play(b, t);
                if (b.wait && id) {
                    wait(Wait::Sound, -1, &b);
                    th.sound = id;
                }
                break;
            }
            case BlockKind::Stop: stop_sounds(b.stop, t); break;
            case BlockKind::Light: lights_.apply(b.light, t, rand()); break;
            case BlockKind::Wait: {
                const double ms = eval(b.value, c);
                if (ms >= 1) wait(Wait::Time, t + static_cast<int64_t>(std::llround(std::min(ms, 86400000.0))), &b);
                break;
            }
            case BlockKind::WaitFor: wait(Wait::Event, b.ms ? t + b.ms : -1, &b); break;
            case BlockKind::WaitUntil:
                if (!truthy(eval(b.value, c))) {
                    wait(Wait::Cond, b.ms ? t + b.ms : -1, &b);
                    th.poll = t + kPollMs;
                }
                break;
            case BlockKind::Set:
            case BlockKind::Change: assign(b, c); break;
            case BlockKind::If: push(nullptr, truthy(eval(b.value, c)) ? b.body : b.other, 0); break;
            case BlockKind::Repeat: {
                const double n = eval(b.value, c);
                if (n >= 1) push(&b, b.body, static_cast<int32_t>(std::min(n, 1e6)));
                break;
            }
            case BlockKind::RepeatWhile:
                if (truthy(eval(b.value, c))) {
                    if (b.body.empty()) {  // nothing inside: check again 1 ms later
                        --f.pc;
                        wait(Wait::Time, t + 1, nullptr);
                    } else {
                        push(&b, b.body, 0);
                    }
                }
                break;
            case BlockKind::Together: {
                int free = 0, need = 0;
                for (const auto& x : threads_) free += !x.used;
                for (const auto& br : b.branches) need += !br.empty();
                if (need > free) {
                    sink_.page(t, th.page, PageEvent::NoRoom);
                    break;
                }
                th.children = 0;
                th.any = b.any;
                for (const auto& br : b.branches)
                    if (!br.empty() && new_thread(th.page, ti, br, th.t0) >= 0) ++th.children;
                if (th.children) wait(Wait::Children, -1, &b);
                break;
            }
            case BlockKind::Goto: {
                const int root = root_of(ti);
                end_root(root, t, PageEvent::Stop);
                begin_page(b.page, true, t);
                return;
            }
            case BlockKind::Start: begin_page(b.page, b.restart, t); break;
            case BlockKind::End: end_root(root_of(ti), t, PageEvent::End); return;
            case BlockKind::Power:
                off_pending_ = true;
                end_root(root_of(ti), t, PageEvent::End);
                return;
        }
        if (!alive() || th.wait != Wait::Ready) return;
    }
}

// The stopped blocks: everything at once. Waits are skipped, and so are blocks that start or end pages.
void Engine::run_instant(const std::vector<Block>& list, const Ctx& c, int& budget) {
    for (const Block& b : list) {
        if (--budget < 0) return;
        switch (b.kind) {
            case BlockKind::Sound: play(b, c.now); break;
            case BlockKind::Stop: stop_sounds(b.stop, c.now); break;
            case BlockKind::Light: lights_.apply(b.light, c.now, rand()); break;
            case BlockKind::Set:
            case BlockKind::Change: assign(b, c); break;
            case BlockKind::If: run_instant(truthy(eval(b.value, c)) ? b.body : b.other, c, budget); break;
            case BlockKind::Repeat:
                for (double n = eval(b.value, c); n >= 1 && budget > 0; --n) run_instant(b.body, c, budget);
                break;
            case BlockKind::RepeatWhile:
                while (budget > 0 && truthy(eval(b.value, c))) {
                    --budget;
                    run_instant(b.body, c, budget);
                }
                break;
            case BlockKind::Together:
                for (const auto& br : b.branches) run_instant(br, c, budget);
                break;
            default: break;
        }
    }
}

// After anything happens: run what is ready, then "becomes" start blocks and wait-until conditions, and make sure a
// state page runs.
void Engine::settle(int64_t t) {
    if (settling_) return;
    settling_ = true;
    bool idle_tried = false;
    for (int round = 0; round < kMaxChained; ++round) {
        pump(t);
        if (off_pending_) {
            off_pending_ = false;
            shutdown(t);
            continue;
        }
        if (!on_) break;
        bool more = false;
        for (size_t i = 0; i < p_.starts.size() && !stopping_; ++i) {
            const Start& s = p_.starts[i];
            if (s.event.ev != Ev::Becomes) continue;
            const bool v = truthy(eval(s.cond, Ctx{t, t}));
            const bool was = becomes_[i] != 0;
            becomes_[i] = v;
            if (v && !was) {
                std::vector<int> started;
                const bool ok = begin_page(s.page, s.restart, t);
                sink_.start(t, static_cast<int>(i), ok);
                if (ok) started.push_back(s.page);
                sink_.event(t, "becomes", started);
                more = true;
            }
        }
        for (int k = 0; k < kMaxThreads; ++k) {
            Thread& th = threads_[k];
            if (th.used && th.wait == Wait::Cond && th.block && truthy(eval(th.block->value, Ctx{t, th.t0}))) {
                ready(k);
                more = true;
            }
        }
        if (!stopping_ && state_page_ < 0 && p_.idle_page >= 0 && !idle_tried) {
            idle_tried = true;
            begin_page(p_.idle_page, true, t);
            more = true;
        }
        if (!more) break;
    }
    settling_ = false;
}

// ---- Events ----

void Engine::fire(const EventRef& e, int64_t t) {
    if (!on_ || (stopping_ && e.ev != Ev::Shutdown)) return;
    const uint64_t before = order_;
    for (int k = 0; k < kMaxThreads; ++k) {
        Thread& th = threads_[k];
        if (th.used && th.wait == Wait::Event && th.order <= before && th.block && matches(th.block->event, e)) ready(k);
    }
    std::vector<int> started;
    for (size_t i = 0; i < p_.starts.size(); ++i) {
        const Start& s = p_.starts[i];
        if (!matches(s.event, e)) continue;
        if (s.has_cond && !truthy(eval(s.cond, Ctx{t, t}))) continue;
        const bool ok = begin_page(s.page, s.restart, t);
        sink_.start(t, static_cast<int>(i), ok);
        if (ok) started.push_back(s.page);
    }
    std::string n = event_name(p_, e);
    if (e.ev == Ev::Held || e.ev == Ev::Idle) n += " " + std::to_string(e.ms) + "ms";
    sink_.event(t, n, started);
    settle(t);
}

void Engine::activity(int64_t t) {
    last_act_ = t;
    idle_ = false;
    idle_next_ = 0;
}

void Engine::power_on(int64_t now) {
    if (on_) return;
    on_ = true;
    stopping_ = false;
    idle_ = false;
    off_pending_ = false;
    off_at_ = -1;
    kill_all();
    state_page_ = -1;
    reset_vars();
    sounds_.clear();
    lights_.clear();
    det_.reset();
    last_act_ = now;
    prepare();
    fire(EventRef{Ev::Boot, 0, 0}, now);
}

void Engine::request_off(int64_t now) {
    advance(now);
    shutdown(now);
    settle(now);
}

void Engine::shutdown(int64_t t) {
    if (!on_ || stopping_) return;
    kill_all();
    state_page_ = -1;
    stopping_ = true;
    off_at_ = t + kShutdownMs;
    fire(EventRef{Ev::Shutdown, 0, 0}, t);
}

void Engine::power_down(int64_t t) {
    on_ = false;
    stopping_ = false;
    idle_ = false;
    off_at_ = -1;
    kill_all();
    state_page_ = -1;
    lights_.clear();
    sounds_.clear();
    sink_.stop(t, "all");
    sink_.power_off(t);
}

// ---- Inputs ----

void Engine::button(Button b, ButtonEvent e, int64_t now, uint32_t held_ms, uint16_t /*repeat*/) {
    advance(now);
    const int bi = static_cast<int>(b);
    if (e == ButtonEvent::Press) {
        down_[bi] = true;
        press_t_[bi] = now;
        held_next_[bi] = 0;
    }
    if (e == ButtonEvent::Release) {
        if (down_[bi]) last_held_[bi] = held_ms ? held_ms : static_cast<uint32_t>(now - press_t_[bi]);
        down_[bi] = false;
    }
    if (!on_ || stopping_ || e == ButtonEvent::Hold || e == ButtonEvent::Repeat) return;
    activity(now);
    const Ev ev = e == ButtonEvent::Press     ? Ev::Press
                : e == ButtonEvent::Release   ? Ev::Release
                : e == ButtonEvent::Click     ? Ev::Click
                                              : Ev::Double;
    fire(EventRef{ev, static_cast<int16_t>(bi), 0}, now);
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
        sink_.motion(t, p_.motions[static_cast<size_t>(idx)].name + (end ? ".end" : ""));
        if (on_ && !stopping_) {
            activity(t);
            fire(EventRef{end ? Ev::MotionEnd : Ev::Motion, static_cast<int16_t>(idx), 0}, t);
        }
    });
    if (on_) settle(now);
}

void Engine::set_battery(float volts, int64_t now) {
    advance(now);
    const float old = battery_;
    battery_ = volts;
    if (on_ && old >= kBatteryLowV && volts < kBatteryLowV) fire(EventRef{Ev::BatteryLow, 0, 0}, now);
    if (on_) settle(now);
}

void Engine::set_usb(bool present, int64_t now) {
    advance(now);
    if (present == usb_) return;
    usb_ = present;
    fire(EventRef{present ? Ev::UsbIn : Ev::UsbOut, 0, 0}, now);
}

void Engine::start_page(int i, int64_t now) {
    advance(now);
    if (!on_ || stopping_) return;
    begin_page(i, true, now, true);
    settle(now);
}

// ---- By hand ----

bool Engine::inject(const std::string& name, int64_t now, std::string* err) {
    auto fail = [&](const std::string& why) {
        if (err) *err = why;
        return false;
    };
    // "trigger.held 1200" or "trigger.held 1200ms": a time after the name
    std::string ev = name;
    uint32_t ms = 0;
    const size_t sp = name.find(' ');
    if (sp != std::string::npos) {
        ev = name.substr(0, sp);
        std::string n = name.substr(sp + 1);
        if (n.size() > 2 && n.compare(n.size() - 2, 2, "ms") == 0) n.resize(n.size() - 2);
        if (n.empty() || n.find_first_not_of("0123456789") != std::string::npos || n.size() > 9)
            return fail("the time after the name should be ms, such as \"trigger.held 1200\"");
        ms = static_cast<uint32_t>(std::stoul(n));
    }
    EventRef e;
    if (!parse_event(p_, ev, e)) return fail("no such event: " + ev);
    if (e.ev == Ev::Shutdown) return fail("shutdown happens when the board turns off: use a turn-off block");
    if (e.ev == Ev::Becomes) return fail("becomes happens when its condition turns true");
    advance(now);
    if (!on_ || stopping_) return fail("the engine is off");
    const int b = e.arg & 1;
    switch (e.ev) {
        case Ev::Press: button(static_cast<Button>(b), ButtonEvent::Press, now); break;
        case Ev::Release: button(static_cast<Button>(b), ButtonEvent::Release, now); break;
        case Ev::Click: button(static_cast<Button>(b), ButtonEvent::Click, now); break;
        case Ev::Double: button(static_cast<Button>(b), ButtonEvent::Double, now); break;
        case Ev::Held:
        case Ev::Idle: {
            std::vector<uint32_t> times = e.ev == Ev::Held ? held_ms_[b] : idle_ms_;
            if (ms) times.assign(1, ms);
            if (times.empty()) times.push_back(e.ev == Ev::Held ? p_.timing.hold_ms : 0);
            for (uint32_t x : times) {
                if (e.ev == Ev::Held) activity(now);
                else idle_ = true;
                fire(EventRef{e.ev, e.arg, x}, now);
            }
            break;
        }
        case Ev::Motion:
        case Ev::MotionEnd:
            activity(now);
            fire(e, now);
            break;
        default: fire(e, now); break;
    }
    settle(now);
    return true;
}

bool Engine::fire_start(int i, int64_t now, std::string* err) {
    auto fail = [&](const std::string& why) {
        if (err) *err = why;
        return false;
    };
    int k = -1;  // i is the place in the file; a start block with a problem was left out of p_.starts
    for (size_t j = 0; j < p_.starts.size(); ++j)
        if (p_.starts[j].index == i) k = static_cast<int>(j);
    if (k < 0) return fail("no such start block");
    advance(now);
    if (!on_ || stopping_) return fail("the engine is off");
    const Start& s = p_.starts[static_cast<size_t>(k)];
    if (s.has_cond && !truthy(eval(s.cond, Ctx{now, now}))) return fail("its condition is false");
    if (s.event.ev == Ev::Held || s.event.ev == Ev::Click || s.event.ev == Ev::Double || s.event.ev == Ev::Press ||
        s.event.ev == Ev::Motion || s.event.ev == Ev::MotionEnd)
        activity(now);
    const bool ok = begin_page(s.page, s.restart, now);
    sink_.start(now, k, ok);
    settle(now);
    if (!ok) return fail("its page was not started (a page of higher priority is running, or 8 are)");
    return true;
}

bool Engine::set_var(int i, int32_t value, int64_t now) {
    if (i < 0 || i >= static_cast<int>(vars_.size())) return false;
    advance(now);
    const VarDef& d = p_.vars[static_cast<size_t>(i)];
    int32_t& v = vars_[static_cast<size_t>(i)];
    const int32_t was = v;
    v = std::max(d.min, std::min(d.max, value));
    if (v != was) sink_.var(now, i, v);
    if (on_) settle(now);
    return true;
}

bool Engine::halt_page(int page, int64_t now) {
    advance(now);
    const int ti = thread_of_page(page);
    if (ti < 0 || !on_) return false;
    if (ti == state_thread_) state_page_ = state_thread_ = -1;
    stop_page(page, ti, now);
    settle(now);
    return true;
}

void Engine::stop_all(int64_t now) {
    advance(now);
    for (int k = 0; k < kMaxThreads; ++k)
        if (threads_[k].used && threads_[k].parent < 0) {
            const int page = threads_[k].page;
            kill(k);
            sink_.page(now, page, PageEvent::Stop);
        }
    state_page_ = state_thread_ = -1;
    stop_sounds("all", now);
    lights_.clear();
    if (on_) settle(now);
}

std::string Engine::path_of(int ti) const {
    const Thread& th = threads_[ti];
    std::string out;
    const std::vector<Block>* root = th.depth ? th.stack[0].list : nullptr;
    if (th.parent >= 0) {
        // A branch: the parent's path (to its together block), then which branch.
        const Thread& pt = threads_[th.parent];
        out = path_of(th.parent);
        if (pt.block && pt.block->kind == BlockKind::Together)
            for (size_t i = 0; i < pt.block->branches.size(); ++i)
                if (&pt.block->branches[i] == root) out += ".together." + std::to_string(i);
    } else {
        out = "do";
    }
    for (int k = 0; k < th.depth; ++k) {
        const Frame& f = th.stack[k];
        if (f.list->empty()) break;
        const bool top = k == th.depth - 1;
        uint32_t i = top && th.wait == Wait::Ready ? f.pc : (f.pc ? f.pc - 1 : 0);
        if (i >= f.list->size()) i = static_cast<uint32_t>(f.list->size() - 1);
        const Block& b = (*f.list)[i];
        out += "." + std::to_string(b.src);
        if (top) break;
        const std::vector<Block>* next = th.stack[k + 1].list;
        if (next == &b.body) out += b.kind == BlockKind::If ? ".then" : ".do";
        else if (next == &b.other) out += ".else";
        else break;
    }
    return out;
}

std::vector<ThreadView> Engine::snapshot(int64_t now) const {
    std::vector<ThreadView> out;
    auto add = [&](int k) {
        const Thread& th = threads_[k];
        ThreadView v;
        v.thread = k;
        v.parent = th.parent;
        v.page = th.page;
        v.path = path_of(k);
        switch (th.wait) {
            case Wait::Ready: v.wait = "ready"; break;
            case Wait::Time: v.wait = "time"; break;
            case Wait::Event: v.wait = "event"; break;
            case Wait::Cond: v.wait = "until"; break;
            case Wait::Sound: v.wait = "sound"; break;
            case Wait::Children: v.wait = "together"; break;
        }
        if (th.due >= 0 && th.wait != Wait::Ready && th.wait != Wait::Children) v.left_ms = std::max<int64_t>(0, th.due - now);
        if (th.wait == Wait::Sound) v.sound = th.sound;
        if (th.wait == Wait::Event && th.block) v.event = event_name(p_, th.block->event);
        out.push_back(std::move(v));
    };
    for (int k = 0; k < kMaxThreads; ++k)
        if (threads_[k].used && threads_[k].parent < 0) add(k);
    for (int k = 0; k < kMaxThreads; ++k)
        if (threads_[k].used && threads_[k].parent >= 0) add(k);
    return out;
}

// ---- Time ----

int64_t Engine::next_due() const {
    int64_t due = -1;
    auto take = [&](int64_t d) {
        if (d >= 0 && (due < 0 || d < due)) due = d;
    };
    for (const auto& th : threads_) {
        if (th.used && th.wait != Wait::Ready && th.wait != Wait::Children) take(th.due);
        if (th.used && th.wait == Wait::Cond) take(th.poll);
    }
    if (on_ && !stopping_) {
        for (int b = 0; b < 2; ++b)
            if (down_[b] && held_next_[b] < held_ms_[b].size()) take(press_t_[b] + held_ms_[b][held_next_[b]]);
        if (idle_next_ < idle_ms_.size()) take(last_act_ + idle_ms_[idle_next_]);
    }
    take(off_at_);
    return due;
}

void Engine::advance(int64_t now) {
    for (int guard = 0; guard < 100000; ++guard) {
        // The earliest thing due. Ties: threads (in the order they started waiting), held buttons, idle, the turn-off,
        // then wait-until checks.
        int64_t best = -1;
        int kind = -1, which = -1;
        auto offer = [&](int64_t d, int k, int w, uint64_t order) {
            if (d < 0 || d > now) return;
            if (best < 0 || d < best || (d == best && (k < kind || (k == kind && k == 0 && order < threads_[which].order)))) {
                best = d;
                kind = k;
                which = w;
            }
        };
        for (int k = 0; k < kMaxThreads; ++k) {
            const Thread& th = threads_[k];
            if (th.used && th.wait != Wait::Ready && th.wait != Wait::Children) offer(th.due, 0, k, th.order);
            if (th.used && th.wait == Wait::Cond) offer(th.poll, 4, k, th.order);
        }
        if (on_ && !stopping_) {
            for (int b = 0; b < 2; ++b)
                if (down_[b] && held_next_[b] < held_ms_[b].size()) offer(press_t_[b] + held_ms_[b][held_next_[b]], 1, b, 0);
            if (idle_next_ < idle_ms_.size()) offer(last_act_ + idle_ms_[idle_next_], 2, 0, 0);
        }
        offer(off_at_, 3, 0, 0);
        if (best < 0) break;
        switch (kind) {
            case 0: ready(which); break;  // a wait ended, or gave up
            case 1: {
                const uint32_t ms = held_ms_[which][held_next_[which]++];
                activity(best);
                fire(EventRef{Ev::Held, static_cast<int16_t>(which), ms}, best);
                break;
            }
            case 2: {
                const uint32_t ms = idle_ms_[idle_next_++];
                idle_ = true;
                fire(EventRef{Ev::Idle, 0, ms}, best);
                break;
            }
            case 3: power_down(best); break;
            case 4: {
                Thread& th = threads_[which];
                if (truthy(eval(th.block->value, Ctx{best, th.t0}))) ready(which);
                else th.poll = best + kPollMs;
                break;
            }
        }
        settle(best);
    }
    if (on_) settle(now);
}

void Engine::render(int64_t now, uint8_t* rgb) {
    if (!on_) {
        std::fill(rgb, rgb + board_.led_count * 3, 0);
        return;
    }
    for (size_t i = 0; i < vars_.size() && i < fracs_.size(); ++i) {
        const VarDef& d = p_.vars[i];
        fracs_[i] = d.max > d.min && d.has_max ? static_cast<float>(vars_[i] - d.min) / static_cast<float>(d.max - d.min)
                                               : (vars_[i] > 0 ? 1.0f : 0.0f);
    }
    lights_.render(now, fracs_.data(), battery_frac(), rgb);
}

}  // namespace engine
