// Profile and config.json loading and checking. See profile.h.
#include "engine/profile.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace engine {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string strip_spaces(const std::string& s) {
    std::string o;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c))) o += c;
    return o;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string num_str(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

bool is_name(const std::string& s) {
    if (s.empty()) return false;
    if (!(std::islower(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s)
        if (!(std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)) || c == '_'))
            return false;
    return true;
}

bool all_digits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

// Keys starting with _ or $ are for people and tools ("_comment", "$schema") and are never warned about.
bool meta_key(const std::string& k) { return !k.empty() && (k[0] == '_' || k[0] == '$'); }

struct Ctx {
    std::vector<Issue>& out;
    void err(const std::string& where, const std::string& msg) { out.push_back({Level::Error, where, msg}); }
    void warn(const std::string& where, const std::string& msg) { out.push_back({Level::Warning, where, msg}); }

    void unknown_keys(const Value& obj, std::initializer_list<const char*> known, const std::string& where) {
        for (const auto& m : obj.members()) {
            if (meta_key(m.first)) continue;
            bool ok = false;
            for (const char* k : known)
                if (m.first == k) {
                    ok = true;
                    break;
                }
            if (!ok) warn(where, "\"" + m.first + "\" is not a setting here and is ignored");
        }
    }

    // A number field, with a range. Absent: keeps out unchanged.
    template <typename T>
    void number(const Value& obj, const char* key, T& out, double lo, double hi, const std::string& where) {
        const Value* v = obj.find(key);
        if (!v) return;
        if (!v->is_number()) {
            err(where, std::string(key) + " should be a number, not " + v->type_name());
            return;
        }
        double x = v->as_number();
        if (x < lo || x > hi) {
            warn(where, std::string(key) + " " + num_str(x) + " is outside " + num_str(lo) + " to " + num_str(hi) +
                            ", so " + num_str(x < lo ? lo : hi) + " is used");
            x = x < lo ? lo : hi;
        }
        out = static_cast<T>(std::is_integral<T>::value ? std::llround(x) : x);
    }

    void text(const Value& obj, const char* key, std::string& out, const std::string& where) {
        const Value* v = obj.find(key);
        if (!v) return;
        if (!v->is_string()) {
            err(where, std::string(key) + " should be text, not " + v->type_name());
            return;
        }
        out = v->as_string();
    }

    void flag(const Value& obj, const char* key, bool& out, const std::string& where) {
        const Value* v = obj.find(key);
        if (!v) return;
        if (!v->is_bool()) {
            err(where, std::string(key) + " should be true or false, not " + v->type_name());
            return;
        }
        out = v->as_bool();
    }
};

const FxInfo kFx[] = {
    {Fx::Solid, "solid", false, 0, 1000, "#ffffff"},
    {Fx::Pulse, "pulse", false, 0, 2000, "#ffffff"},
    {Fx::Chase, "chase", false, 0, 600, "#ffffff"},
    {Fx::Sparkle, "sparkle", false, 0, 1000, "#ffffff"},
    {Fx::Flicker, "flicker", false, 0, 1000, "#ffffff"},
    {Fx::Rainbow, "rainbow", false, 0, 3000, "#ffffff"},
    {Fx::Bar, "bar", false, 0, 1000, "#ffffff"},
    {Fx::Ramp, "ramp", false, 800, 1000, "#ffffff"},
    {Fx::Flash, "flash", true, 60, 1000, "#ffffff"},
    {Fx::Fade, "fade", true, 400, 1000, "#ffffff"},
    {Fx::Muzzle, "muzzle", true, 150, 1000, "#ff6000"},
    {Fx::Sweep, "sweep", true, 400, 1000, "#ffffff"},
    {Fx::Off, "off", false, 0, 1000, "#000000"},
};

}  // namespace

// ---- Colours and effects ----

bool parse_color(const std::string& s0, Rgb& out) {
    std::string s = trim(s0);
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    if (s.size() == 7 && s[0] == '#') {
        int v[6];
        for (int i = 0; i < 6; ++i)
            if ((v[i] = hex(s[i + 1])) < 0) return false;
        out = {static_cast<uint8_t>(v[0] * 16 + v[1]), static_cast<uint8_t>(v[2] * 16 + v[3]),
               static_cast<uint8_t>(v[4] * 16 + v[5])};
        return true;
    }
    if (s.size() == 4 && s[0] == '#') {
        int v[3];
        for (int i = 0; i < 3; ++i)
            if ((v[i] = hex(s[i + 1])) < 0) return false;
        out = {static_cast<uint8_t>(v[0] * 17), static_cast<uint8_t>(v[1] * 17), static_cast<uint8_t>(v[2] * 17)};
        return true;
    }
    return false;
}

const FxInfo& fx_info(Fx f) { return kFx[static_cast<int>(f)]; }

bool parse_fx(const std::string& s, Fx& out) {
    for (const auto& i : kFx)
        if (s == i.name) {
            out = i.fx;
            return true;
        }
    return false;
}

// ---- LED lists ----

bool leds_spec_ok(const std::string& spec0) {
    std::string s = lower(strip_spaces(spec0));
    if (s.empty() || s == "all") return true;
    size_t start = 0;
    for (;;) {
        size_t c = s.find(',', start);
        std::string tok = s.substr(start, c == std::string::npos ? std::string::npos : c - start);
        size_t dash = tok.find('-');
        bool ok = false;
        if (dash != std::string::npos) ok = all_digits(tok.substr(0, dash)) && all_digits(tok.substr(dash + 1));
        else ok = all_digits(tok) || is_name(tok);
        if (!ok) return false;
        if (c == std::string::npos) return true;
        start = c + 1;
    }
}

namespace {
void add_numeric(const std::string& tok, int count, std::vector<uint16_t>& out) {
    size_t dash = tok.find('-');
    long a = std::strtol(tok.c_str(), nullptr, 10);
    long b = dash == std::string::npos ? a : std::strtol(tok.c_str() + dash + 1, nullptr, 10);
    if (b < a) std::swap(a, b);
    for (long i = a; i <= b && i < count; ++i)
        if (i >= 0 && std::find(out.begin(), out.end(), static_cast<uint16_t>(i)) == out.end())
            out.push_back(static_cast<uint16_t>(i));
}
}  // namespace

std::vector<uint16_t> resolve_leds(const std::string& spec0, const BoardConfig& board, std::string* unknown) {
    std::vector<uint16_t> out;
    const int n = board.led_count;
    auto all = [&] {
        std::vector<uint16_t> a;
        for (int i = 0; i < n; ++i) a.push_back(static_cast<uint16_t>(i));
        return a;
    };
    std::string s = lower(strip_spaces(spec0));
    if (s.empty() || s == "all" || !leds_spec_ok(s)) return all();
    size_t start = 0;
    for (;;) {
        size_t c = s.find(',', start);
        std::string tok = s.substr(start, c == std::string::npos ? std::string::npos : c - start);
        if (tok == "all") return all();
        if (std::isdigit(static_cast<unsigned char>(tok[0]))) {
            add_numeric(tok, n, out);
        } else {
            const LedGroup* g = nullptr;
            for (const auto& x : board.groups)
                if (x.name == tok) g = &x;
            if (!g) {
                if (unknown && unknown->empty()) *unknown = tok;
                return all();
            }
            std::string gs = strip_spaces(g->spec);
            size_t gstart = 0;
            for (;;) {
                size_t gc = gs.find(',', gstart);
                std::string gt = gs.substr(gstart, gc == std::string::npos ? std::string::npos : gc - gstart);
                if (!gt.empty() && std::isdigit(static_cast<unsigned char>(gt[0]))) add_numeric(gt, n, out);
                if (gc == std::string::npos) break;
                gstart = gc + 1;
            }
        }
        if (c == std::string::npos) break;
        start = c + 1;
    }
    std::sort(out.begin(), out.end());
    return out;
}

// ---- Board configuration ----

namespace {

// The chips config.json can choose: the LED driver's table (components/leds/core.cpp) without "custom", whose
// timings config.json cannot set. A host test checks that the driver reads every name here the same way.
struct LedTypeName {
    const char* name;
    const char* canonical;
};
constexpr LedTypeName kLedTypeNames[] = {
    {"apa102", "apa102"},   {"apa102c", "apa102"}, {"sk9822", "sk9822"},           {"hd107s", "hd107s"},
    {"ws2812b", "ws2812b"}, {"ws2812", "ws2812b"}, {"ws2813", "ws2813"},           {"ws2811", "ws2811"},
    {"sk6812", "sk6812"},   {"sk6812_rgbw", "sk6812_rgbw"}, {"sk6812w", "sk6812_rgbw"},
};

bool led_type_clocked(const std::string& t) { return t == "apa102" || t == "sk9822" || t == "hd107s"; }

// "" if s is a colour order that fits the chip (type "" = the firmware's default, which may be either kind of
// chip, so only R, G and B), else what is wrong with it.
std::string led_order_problem(const std::string& s, const std::string& type) {
    const bool rgbw = type == "sk6812_rgbw";
    if (s.size() != 3 && s.size() != 4) return "should be 3 letters, such as GRB";
    bool seen[4] = {false, false, false, false};
    for (char ch : s) {
        const char* p = std::strchr("RGBW", ch);
        if (!p || !ch) return "should use only the letters R, G and B" + std::string(rgbw ? ", and W" : "");
        const size_t k = static_cast<size_t>(p - "RGBW");
        if (seen[k]) return "uses " + std::string(1, ch) + " twice";
        seen[k] = true;
    }
    if (!seen[0] || !seen[1] || !seen[2]) return "needs each of R, G and B once";
    if (seen[3] && !rgbw) return "has W, which only sk6812_rgbw LEDs have";
    return "";
}

}  // namespace

std::string led_type_canonical(const std::string& s) {
    const std::string l = lower(trim(s));
    for (const auto& t : kLedTypeNames)
        if (l == t.name) return t.canonical;
    std::string bare;  // "3-wire", "3 Wire", "3wire", "3_wire"
    for (char ch : l)
        if (ch != '-' && ch != ' ' && ch != '_') bare += ch;
    if (bare == "3wire") return "ws2812b";
    if (bare == "4wire") return "apa102";
    return "";
}

void load_board_config(const Value& v, BoardConfig& out, std::vector<Issue>& issues) {
    Ctx c{issues};
    out = BoardConfig();
    if (!v.is_object()) {
        c.err("config.json", "should be an object { ... }");
        return;
    }
    if (const Value* leds = v.find("leds")) {
        const std::string w = "config.json leds";
        if (const Value* t = leds->find("type")) {
            const std::string name = t->as_string();
            out.led_type = led_type_canonical(name);
            if (out.led_type.empty())
                c.err(w + ".type", "\"" + name + "\" is not an LED type this board knows. Use \"3-wire\" (WS2812B), "
                                   "\"4-wire\" (APA102), or apa102, sk9822, hd107s, ws2812b, ws2813, ws2811, sk6812 "
                                   "or sk6812_rgbw");
        }
        if (const Value* o = leds->find("order")) {
            std::string ord = trim(o->as_string());
            for (auto& ch : ord) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            std::string why = led_order_problem(ord, out.led_type);
            if (why.empty() && led_type_clocked(out.led_type) && ord.size() != 3) why = "should be 3 letters";
            if (why.empty())
                out.led_order = ord;
            else
                c.err(w + ".order", "\"" + o->as_string() + "\" " + why);
        }
        c.number(*leds, "count", out.led_count, 1, 300, w);
        c.number(*leds, "max_ma", out.max_ma, 0, 400, w);
        c.number(*leds, "usb_ma", out.usb_ma, 0, 150, w);
        c.number(*leds, "ma_per_channel", out.ma_per_channel, 1, 100, w);
        if (const Value* g = leds->find("groups")) {
            if (!g->is_object()) c.err(w + ".groups", "should be an object, such as { \"muzzle\": \"0-2\" }");
            for (const auto& m : g->members()) {
                const std::string gw = w + ".groups." + m.first;
                if (!is_name(m.first)) {
                    c.err(gw, "use lower-case letters, digits and _ in a group's name");
                    continue;
                }
                if (m.first == "all") {
                    c.err(gw, "\"all\" is not a group name: it always means every LED");
                    continue;
                }
                std::string spec = m.second.is_number() ? num_str(m.second.as_number()) : m.second.as_string();
                std::string ss = strip_spaces(spec);
                bool ok = !ss.empty();
                size_t st = 0;
                while (ok) {
                    size_t cc = ss.find(',', st);
                    std::string tok = ss.substr(st, cc == std::string::npos ? std::string::npos : cc - st);
                    size_t dash = tok.find('-');
                    ok = dash == std::string::npos ? all_digits(tok)
                                                   : all_digits(tok.substr(0, dash)) && all_digits(tok.substr(dash + 1));
                    if (cc == std::string::npos) break;
                    st = cc + 1;
                }
                if (!ok) {
                    c.err(gw, "\"" + spec + "\" should be LED numbers, such as 0-2 or 3-9,12");
                    continue;
                }
                out.groups.push_back({m.first, ss});
            }
        }
    }
    if (const Value* snd = v.find("sound")) {
        const std::string w = "config.json sound";
        if (!snd->is_object()) {
            c.err(w, "should be an object, such as { \"volume\": 0.7 }");
        } else {
            c.number(*snd, "volume", out.volume, 0, 1, w);
            c.unknown_keys(*snd, {"volume"}, w);
        }
    }
    if (const Value* imu = v.find("imu")) {
        const std::string w = "config.json imu";
        if (const Value* m = imu->find("mount")) {
            std::string e;
            if (m->is_object()) {
                if (mount_from_axes((*m)["forward"].as_string(), (*m)["up"].as_string(), out.mount, &e))
                    out.mount_set = true;
                else
                    c.err(w + ".mount", e);
            } else if (m->is_array() && m->items().size() == 3) {
                bool ok = true;
                for (int r = 0; r < 3; ++r) {
                    const auto& row = m->items()[static_cast<size_t>(r)].items();
                    if (row.size() != 3) ok = false;
                    for (size_t k = 0; ok && k < 3; ++k) {
                        if (!row[k].is_number()) ok = false;
                        else out.mount.m[r][k] = static_cast<float>(row[k].as_number());
                    }
                }
                // Rows must be unit length and at right angles (a rotation). Allow rounding in the file.
                for (int r = 0; ok && r < 3; ++r)
                    for (int q = 0; q < 3; ++q) {
                        float d = 0;
                        for (int k = 0; k < 3; ++k) d += out.mount.m[r][k] * out.mount.m[q][k];
                        if (std::fabs(d - (r == q ? 1.0f : 0.0f)) > 0.02f) ok = false;
                    }
                if (ok) out.mount_set = true;
                else {
                    out.mount = Mount();
                    c.err(w + ".mount", "should be 3 rows of 3 numbers that form a rotation; run the calibration again");
                }
            } else {
                c.err(w + ".mount", "should be { \"forward\": \"+x\", \"up\": \"+z\" } or 3 rows of 3 numbers");
            }
        }
        if (const Value* b = imu->find("gyro_bias_dps")) {
            if (b->is_array() && b->items().size() == 3 && b->items()[0].is_number())
                for (int k = 0; k < 3; ++k)
                    out.gyro_bias_dps[k] = static_cast<float>(b->items()[static_cast<size_t>(k)].as_number());
            else
                c.err(w + ".gyro_bias_dps", "should be 3 numbers");
        }
    }
}

Value mount_to_json(const Mount& m, const float gyro_bias_dps[3]) {
    Value imu = Value::object();
    Value rows = Value::array();
    for (int r = 0; r < 3; ++r) {
        Value row = Value::array();
        for (int k = 0; k < 3; ++k) row.push(Value::number(std::round(m.m[r][k] * 10000.0) / 10000.0));
        rows.push(row);
    }
    imu.set("mount", rows);
    Value b = Value::array();
    for (int k = 0; k < 3; ++k) b.push(Value::number(std::round(gyro_bias_dps[k] * 100.0) / 100.0));
    imu.set("gyro_bias_dps", b);
    return imu;
}

// ---- Expressions ----

namespace {

struct OpName {
    Op op;
    const char* name;
    int min_args, max_args;  // max -1: any number
};

const OpName kOps[] = {
    {Op::Add, "+", 2, -1},  {Op::Sub, "-", 2, 2},   {Op::Mul, "*", 2, -1},  {Op::Div, "/", 2, 2},
    {Op::Mod, "%", 2, 2},   {Op::Min, "min", 2, -1}, {Op::Max, "max", 2, -1}, {Op::Random, "random", 2, 2},
    {Op::Eq, "==", 2, 2},   {Op::Ne, "!=", 2, 2},   {Op::Lt, "<", 2, 2},    {Op::Le, "<=", 2, 2},
    {Op::Gt, ">", 2, 2},    {Op::Ge, ">=", 2, 2},   {Op::And, "and", 2, -1}, {Op::Or, "or", 2, -1},
    {Op::Not, "not", 1, 1},
};

const char* const kButtonIds[2] = {"trigger", "side"};
const char* const kReadings[] = {"pitch", "roll", "battery", "usb", "page_ms"};

int button_id(const std::string& s) {
    for (int b = 0; b < 2; ++b)
        if (s == kButtonIds[b]) return b;
    return -1;
}

}  // namespace

int Profile::find_var(const std::string& n) const {
    for (size_t i = 0; i < vars.size(); ++i)
        if (vars[i].name == n) return static_cast<int>(i);
    return -1;
}

int Profile::find_page(const std::string& n) const {
    for (size_t i = 0; i < pages.size(); ++i)
        if (pages[i].name == n) return static_cast<int>(i);
    return -1;
}

int Profile::find_motion(const std::string& n) const {
    for (size_t i = 0; i < motions.size(); ++i)
        if (motions[i].name == n) return static_cast<int>(i);
    return -1;
}

bool parse_expr(const Value& v, const Profile& p, Expr& out, std::string* err) {
    out = Expr();
    if (v.is_number()) {
        out.num = v.as_number();
        return true;
    }
    if (v.is_bool()) {
        out.num = v.as_bool() ? 1 : 0;
        return true;
    }
    if (v.is_string()) {
        const std::string& s = v.as_string();
        const int var = p.find_var(s);
        if (var >= 0) {
            out.op = Op::Var;
            out.index = static_cast<int16_t>(var);
            return true;
        }
        const Op readings[] = {Op::Pitch, Op::Roll, Op::Battery, Op::Usb, Op::PageMs};
        for (int i = 0; i < 5; ++i)
            if (s == kReadings[i]) {
                out.op = readings[i];
                return true;
            }
        const size_t dot = s.rfind('.');
        if (dot != std::string::npos) {
            const std::string a = s.substr(0, dot), b = s.substr(dot + 1);
            const int vi = p.find_var(a), bi = button_id(a);
            if (vi >= 0 && (b == "min" || b == "max")) {
                out.op = b == "min" ? Op::VarMin : Op::VarMax;
                out.index = static_cast<int16_t>(vi);
                return true;
            }
            if (bi >= 0 && (b == "down" || b == "held_ms")) {
                out.op = b == "down" ? Op::Down : Op::HeldMs;
                out.index = static_cast<int16_t>(bi);
                return true;
            }
        }
        if (err) *err = "\"" + s + "\" is not a variable or a reading";
        return false;
    }
    if (v.is_array() && !v.items().empty() && v.items()[0].is_string()) {
        const std::string& o = v.items()[0].as_string();
        const OpName* info = nullptr;
        for (const auto& k : kOps)
            if (o == k.name) info = &k;
        if (!info) {
            if (err) *err = "\"" + o + "\" is not an operator";
            return false;
        }
        const int n = static_cast<int>(v.items().size()) - 1;
        if (n < info->min_args || (info->max_args >= 0 && n > info->max_args)) {
            if (err)
                *err = "\"" + o + "\" takes " +
                       (info->max_args < 0 ? "at least " + std::to_string(info->min_args)
                                           : std::to_string(info->min_args)) +
                       (info->min_args == 1 && info->max_args == 1 ? " value" : " values");
            return false;
        }
        out.op = info->op;
        for (int i = 1; i <= n; ++i) {
            Expr a;
            if (!parse_expr(v.items()[static_cast<size_t>(i)], p, a, err)) return false;
            out.args.push_back(std::move(a));
        }
        return true;
    }
    if (err) *err = "should be a number, a name, or a list such as [\">\", \"ammo\", 0]";
    return false;
}

Value expr_to_json(const Expr& e, const Profile& p) {
    auto var = [&](int i) { return i >= 0 && i < static_cast<int>(p.vars.size()) ? p.vars[static_cast<size_t>(i)].name : std::string("?"); };
    switch (e.op) {
        case Op::Num: return Value::number(e.num);
        case Op::Var: return Value::string(var(e.index));
        case Op::VarMin: return Value::string(var(e.index) + ".min");
        case Op::VarMax: return Value::string(var(e.index) + ".max");
        case Op::Pitch: return Value::string("pitch");
        case Op::Roll: return Value::string("roll");
        case Op::Battery: return Value::string("battery");
        case Op::Usb: return Value::string("usb");
        case Op::PageMs: return Value::string("page_ms");
        case Op::Down: return Value::string(std::string(kButtonIds[e.index & 1]) + ".down");
        case Op::HeldMs: return Value::string(std::string(kButtonIds[e.index & 1]) + ".held_ms");
        default: break;
    }
    Value a = Value::array();
    for (const auto& k : kOps)
        if (k.op == e.op) a.push(Value::string(k.name));
    for (const auto& x : e.args) a.push(expr_to_json(x, p));
    return a;
}

// ---- Events ----

namespace {

const char* const kButtonEvents[] = {"press", "release", "click", "double", "held"};

struct NamedEv {
    Ev ev;
    const char* name;
};
const NamedEv kOtherEvents[] = {{Ev::Idle, "idle"},         {Ev::Boot, "boot"},     {Ev::Shutdown, "shutdown"},
                                {Ev::BatteryLow, "battery.low"}, {Ev::UsbIn, "usb.in"}, {Ev::UsbOut, "usb.out"},
                                {Ev::Becomes, "becomes"}};

}  // namespace

bool parse_event(const Profile& p, const std::string& name, EventRef& out) {
    out = EventRef();
    const size_t dot = name.find('.');
    if (dot != std::string::npos) {
        const int b = button_id(name.substr(0, dot));
        if (b >= 0) {
            const std::string e = name.substr(dot + 1);
            for (int i = 0; i < 5; ++i)
                if (e == kButtonEvents[i]) {
                    out.ev = static_cast<Ev>(i);
                    out.arg = static_cast<int16_t>(b);
                    return true;
                }
            return false;
        }
    }
    if (name.compare(0, 7, "motion.") == 0) {
        std::string rest = name.substr(7);
        bool end = false;
        if (rest.size() > 4 && rest.compare(rest.size() - 4, 4, ".end") == 0) {
            end = true;
            rest = rest.substr(0, rest.size() - 4);
        }
        const int m = p.find_motion(rest);
        if (m < 0) return false;
        if (end && p.motions[static_cast<size_t>(m)].type != MotionType::Tilt) return false;
        out.ev = end ? Ev::MotionEnd : Ev::Motion;
        out.arg = static_cast<int16_t>(m);
        return true;
    }
    for (const auto& e : kOtherEvents)
        if (name == e.name) {
            out.ev = e.ev;
            return true;
        }
    return false;
}

std::string event_name(const Profile& p, const EventRef& e) {
    switch (e.ev) {
        case Ev::Press:
        case Ev::Release:
        case Ev::Click:
        case Ev::Double:
        case Ev::Held:
            return std::string(kButtonIds[e.arg & 1]) + "." + kButtonEvents[static_cast<int>(e.ev)];
        case Ev::Motion:
        case Ev::MotionEnd: {
            const std::string m = e.arg >= 0 && e.arg < static_cast<int>(p.motions.size())
                                      ? p.motions[static_cast<size_t>(e.arg)].name
                                      : std::string("?");
            return "motion." + m + (e.ev == Ev::MotionEnd ? ".end" : "");
        }
        default: break;
    }
    for (const auto& o : kOtherEvents)
        if (o.ev == e.ev) return o.name;
    return "?";
}

// ---- Profile ----

namespace {

// The block kinds by their key, in the order they are recognised: a sound's "wait" option is not a wait block.
const char* const kBlockKeys[] = {"sound", "light", "stop",     "set",   "change", "if",  "repeat",     "repeat_while",
                                  "together", "goto", "start", "end", "power",  "wait_for", "wait_until", "wait"};
const BlockKind kBlockKinds[] = {BlockKind::Sound,    BlockKind::Light, BlockKind::Stop,  BlockKind::Set,
                                 BlockKind::Change,   BlockKind::If,    BlockKind::Repeat, BlockKind::RepeatWhile,
                                 BlockKind::Together, BlockKind::Goto,  BlockKind::Start, BlockKind::End,
                                 BlockKind::Power,    BlockKind::WaitFor, BlockKind::WaitUntil, BlockKind::Wait};

struct Loader {
    Ctx c;
    Profile& p;
    const Value& root;
    std::vector<bool> used;  // pages something starts

    bool expr(const Value* v, Expr& out, const std::string& where, const char* what) {
        if (!v) {
            c.err(where, std::string("needs ") + what);
            return false;
        }
        std::string e;
        if (!parse_expr(*v, p, out, &e)) {
            c.err(where, std::string(what) + ": " + e);
            return false;
        }
        return true;
    }

    int page_ref(const Value& v, const std::string& where) {
        const int i = p.find_page(v.as_string());
        if (i < 0) c.err(where, v.as_string().empty() ? "names no page" : "there is no page called \"" + v.as_string() + "\"");
        else used[static_cast<size_t>(i)] = true;
        return i;
    }

    int var_ref(const Value& v, const std::string& where) {
        const int i = p.find_var(v.as_string());
        if (i < 0)
            c.err(where, v.as_string().empty() ? "names no variable"
                                               : "there is no variable called \"" + v.as_string() + "\" (add it to vars)");
        return i;
    }

    bool read_light(const Value& a, const std::string& where, LightAction& L) {
        c.unknown_keys(a, {"light", "color", "color2", "leds", "ms", "period_ms", "for_ms", "layer", "value"}, where);
        const std::string fx = a["light"].as_string();
        if (!parse_fx(fx, L.fx)) {
            c.err(where, "unknown light effect \"" + fx + "\"");
            return false;
        }
        const FxInfo& fi = fx_info(L.fx);
        L.top = fi.top;
        parse_color(fi.color, L.color);
        L.ms = fi.ms;
        L.period_ms = fi.period_ms;
        if (const Value* col = a.find("color")) {
            if (!parse_color(col->as_string(), L.color)) c.err(where, "colour \"" + col->as_string() + "\" should be #rrggbb");
        }
        if (const Value* col = a.find("color2")) {
            if (parse_color(col->as_string(), L.color2)) L.has_color2 = true;
            else c.err(where, "colour \"" + col->as_string() + "\" should be #rrggbb");
        }
        if (const Value* l = a.find("leds")) {
            std::string spec = l->is_number() ? num_str(l->as_number()) : l->as_string();
            if (!l->is_string() && !l->is_number()) c.err(where, "leds should be text such as \"0-2\" or a group name");
            else if (!leds_spec_ok(spec))
                c.err(where, "LEDs \"" + spec + "\" should look like all, 3, 0-2,7 or a group name such as muzzle");
            else L.leds = spec;
        }
        c.number(a, "ms", L.ms, 0, 600000, where);
        c.number(a, "period_ms", L.period_ms, 50, 600000, where);
        c.number(a, "for_ms", L.for_ms, 0, 3600000, where);
        if (const Value* ly = a.find("layer")) {
            if (ly->as_string() == "top") L.top = true;
            else if (ly->as_string() == "base") L.top = false;
            else c.err(where, "layer \"" + ly->as_string() + "\" should be base or top");
        }
        L.value = static_cast<int16_t>(p.find_var("ammo"));
        if (const Value* val = a.find("value")) {
            if (val->as_string() == "battery") L.value = -1;
            else {
                const int vi = p.find_var(val->as_string());
                if (vi < 0) c.err(where, "value should be battery or a variable, not \"" + val->as_string() + "\"");
                else L.value = static_cast<int16_t>(vi);
            }
        } else if (L.fx == Fx::Bar && L.value < 0) {
            c.warn(where, "a bar with no value shows the battery");
        }
        return true;
    }

    void read_blocks(const Value& list, const std::string& where, int depth, std::vector<Block>& out) {
        if (!list.is_array()) {
            if (!list.is_null()) c.err(where, "should be a list of blocks [ ... ]");
            return;
        }
        if (depth > kMaxNesting) {
            c.err(where, "blocks are nested more than " + std::to_string(kMaxNesting) + " deep");
            return;
        }
        int i = 0;
        for (const auto& b : list.items()) {
            ++i;
            Block blk;
            blk.src = static_cast<uint16_t>(i - 1);
            const std::string w = where + "." + std::to_string(i);
            if (read_block(b, w, depth, blk)) out.push_back(std::move(blk));
        }
    }

    // where is "Page Fire, block 2" or "Page Fire, block 2.1" (the first block inside block 2).
    bool read_block(const Value& a, const std::string& where, int depth, Block& out) {
        if (!a.is_object()) {
            c.err(where, "should be an object such as { \"sound\": \"fire.wav\" }");
            return false;
        }
        int kind = -1;
        for (int k = 0; k < static_cast<int>(sizeof kBlockKeys / sizeof kBlockKeys[0]); ++k)
            if (a.find(kBlockKeys[k])) {
                kind = k;
                break;
            }
        if (kind < 0) {
            c.err(where, "unknown block (use sound, stop, light, wait, wait_for, wait_until, set, change, if, repeat, "
                         "repeat_while, together, goto, start, end or power)");
            return false;
        }
        out.kind = kBlockKinds[kind];
        const Value& v = a[kBlockKeys[kind]];
        switch (out.kind) {
            case BlockKind::Sound: {
                c.unknown_keys(a, {"sound", "gain", "loop", "channel", "wait"}, where);
                if (v.is_string() && !v.as_string().empty()) out.files.push_back(v.as_string());
                for (const auto& f : v.items())
                    if (f.is_string() && !f.as_string().empty()) out.files.push_back(f.as_string());
                if (out.files.empty()) {
                    c.err(where, "names no sound file");
                    return false;
                }
                for (const auto& f : out.files) {
                    std::string lf = lower(f);
                    if (lf.size() < 4 || lf.compare(lf.size() - 4, 4, ".wav") != 0)
                        c.warn(where, "\"" + f + "\": the board plays .wav files");
                }
                c.number(a, "gain", out.gain, 0, 1, where);
                c.flag(a, "loop", out.loop, where);
                c.text(a, "channel", out.channel, where);
                c.flag(a, "wait", out.wait, where);
                if (out.wait && out.loop) c.warn(where, "waits for a loop: it waits until the loop is stopped");
                return true;
            }
            case BlockKind::Stop:
                c.unknown_keys(a, {"stop"}, where);
                out.stop = v.is_string() && !v.as_string().empty() ? v.as_string() : "all";
                return true;
            case BlockKind::Light: return read_light(a, where, out.light);
            case BlockKind::Wait:
                c.unknown_keys(a, {"wait"}, where);
                if (v.is_number() && v.as_number() < 0) {
                    c.err(where, "wait needs a time in ms");
                    return false;
                }
                return expr(&v, out.value, where, "a time in ms");
            case BlockKind::WaitFor: {
                c.unknown_keys(a, {"wait_for", "ms"}, where);
                if (!parse_event(p, v.as_string(), out.event)) {
                    c.err(where, v.as_string().empty() ? "names no event" : "unknown event \"" + v.as_string() + "\"");
                    return false;
                }
                const Ev e = out.event.ev;
                if (e == Ev::Held || e == Ev::Idle || e == Ev::Boot || e == Ev::Shutdown || e == Ev::Becomes) {
                    c.err(where, "cannot wait for \"" + v.as_string() + "\" (for a button held, wait until "
                                 "trigger.held_ms >= the time)");
                    return false;
                }
                c.number(a, "ms", out.ms, 0, 3600000, where);
                return true;
            }
            case BlockKind::WaitUntil:
                c.unknown_keys(a, {"wait_until", "ms"}, where);
                c.number(a, "ms", out.ms, 0, 3600000, where);
                return expr(&v, out.value, where, "a condition");
            case BlockKind::Set:
                c.unknown_keys(a, {"set", "to"}, where);
                out.var = static_cast<int16_t>(var_ref(v, where));
                return expr(a.find("to"), out.value, where, "\"to\": a value") && out.var >= 0;
            case BlockKind::Change: {
                c.unknown_keys(a, {"change", "by", "wrap"}, where);
                out.var = static_cast<int16_t>(var_ref(v, where));
                out.value.num = 1;
                if (const Value* by = a.find("by"))
                    if (!expr(by, out.value, where, "\"by\"")) return false;
                c.flag(a, "wrap", out.wrap, where);
                if (out.var >= 0 && out.wrap) {
                    const VarDef& d = p.vars[static_cast<size_t>(out.var)];
                    if (!d.has_min || !d.has_max) c.warn(where, "wraps, but " + d.name + " has no min and max");
                }
                return out.var >= 0;
            }
            case BlockKind::If:
                c.unknown_keys(a, {"if", "then", "else"}, where);
                if (!expr(&v, out.value, where, "a condition")) return false;
                read_blocks(a["then"], where, depth + 1, out.body);
                if (const Value* e = a.find("else")) read_blocks(*e, where + ".else", depth + 1, out.other);
                return true;
            case BlockKind::Repeat:
                c.unknown_keys(a, {"repeat", "do"}, where);
                if (!expr(&v, out.value, where, "a count")) return false;
                read_blocks(a["do"], where, depth + 1, out.body);
                return true;
            case BlockKind::RepeatWhile:
                c.unknown_keys(a, {"repeat_while", "do"}, where);
                if (!expr(&v, out.value, where, "a condition")) return false;
                read_blocks(a["do"], where, depth + 1, out.body);
                return true;
            case BlockKind::Together: {
                c.unknown_keys(a, {"together", "until"}, where);
                if (!v.is_array() || v.items().empty()) {
                    c.err(where, "together should be a list of branches [[ ... ], [ ... ]]");
                    return false;
                }
                int i = 0;
                for (const auto& br : v.items()) {
                    out.branches.emplace_back();
                    read_blocks(br, where + ".branch" + std::to_string(++i), depth + 1, out.branches.back());
                }
                const std::string until = a["until"].as_string();
                if (until == "any") out.any = true;
                else if (!until.empty() && until != "all") c.err(where, "until should be all or any");
                return true;
            }
            case BlockKind::Goto:
                c.unknown_keys(a, {"goto"}, where);
                out.page = static_cast<int16_t>(page_ref(v, where));
                return out.page >= 0;
            case BlockKind::Start:
                c.unknown_keys(a, {"start", "restart"}, where);
                out.page = static_cast<int16_t>(page_ref(v, where));
                c.flag(a, "restart", out.restart, where);
                return out.page >= 0;
            case BlockKind::End: c.unknown_keys(a, {"end"}, where); return true;
            case BlockKind::Power:
                c.unknown_keys(a, {"power"}, where);
                if (v.as_string() != "off") {
                    c.err(where, "power should be \"off\"");
                    return false;
                }
                return true;
        }
        return false;
    }

    void read_motion(const std::string& name, const Value& d) {
        const std::string w = "Motion " + name;
        if (!is_name(name)) c.warn(w, "use lower-case letters, digits and _ in the name");
        if (!d.is_object()) {
            c.err(w, "should be an object such as { \"type\": \"spike\", \"axis\": \"-x\", \"g\": 2.5 }");
            return;
        }
        MotionDef m;
        m.name = name;
        const std::string type = d["type"].as_string();
        auto axis = [&](bool signed_ok, bool unsigned_ok) -> bool {
            std::string s = lower(trim(d["axis"].as_string()));
            if (s.empty()) s = "x";
            int sign = 0;
            if (s[0] == '+' || s[0] == '-') {
                sign = s[0] == '-' ? -1 : 1;
                s = s.substr(1);
            }
            if (s != "x" && s != "y" && s != "z") {
                c.err(w, "axis \"" + d["axis"].as_string() + "\" should be x, y or z, with + or - in front where it matters");
                return false;
            }
            m.axis = s[0] - 'x';
            if (sign != 0 && !signed_ok) sign = 0;
            if (sign == 0 && !unsigned_ok) sign = 1;
            m.sign = sign;
            return true;
        };
        bool ok = true;
        if (type == "spike") {
            m.type = MotionType::Spike;
            c.unknown_keys(d, {"type", "axis", "g", "cooldown_ms"}, w);
            ok = axis(true, false);
            c.number(d, "g", m.g, 0.1, 16, w);
        } else if (type == "rack") {
            m.type = MotionType::Rack;
            m.g = 1.2f;
            c.unknown_keys(d, {"type", "axis", "g", "within_ms", "cooldown_ms"}, w);
            ok = axis(false, true);
            c.number(d, "g", m.g, 0.1, 16, w);
            c.number(d, "within_ms", m.within_ms, 20, 5000, w);
        } else if (type == "turn") {
            m.type = MotionType::Turn;
            c.unknown_keys(d, {"type", "axis", "dps", "min_ms", "cooldown_ms"}, w);
            ok = axis(true, true);
            c.number(d, "dps", m.dps, 10, 2000, w);
            c.number(d, "min_ms", m.min_ms, 0, 5000, w);
        } else if (type == "tilt") {
            m.type = MotionType::Tilt;
            c.unknown_keys(d, {"type", "angle", "op", "deg", "hold_ms"}, w);
            std::string ang = d["angle"].as_string(), op = d["op"].as_string();
            if (!ang.empty() && ang != "pitch" && ang != "roll") c.err(w, "angle should be pitch or roll");
            if (!op.empty() && op != "above" && op != "below") c.err(w, "op should be above or below");
            m.pitch = ang != "roll";
            m.above = op != "below";
            c.number(d, "deg", m.deg, -180, 180, w);
            c.number(d, "hold_ms", m.hold_ms, 0, 60000, w);
        } else if (type == "shake") {
            m.type = MotionType::Shake;
            m.g = 1.5f;
            m.within_ms = 800;
            c.unknown_keys(d, {"type", "g", "count", "within_ms", "cooldown_ms"}, w);
            c.number(d, "g", m.g, 0.1, 16, w);
            c.number(d, "count", m.count, 1, 20, w);
            c.number(d, "within_ms", m.within_ms, 50, 10000, w);
        } else {
            c.err(w, "unknown type \"" + type + "\" (use spike, rack, turn, tilt or shake)");
            return;
        }
        c.number(d, "cooldown_ms", m.cooldown_ms, 0, 60000, w);
        if (ok) p.motions.push_back(m);
    }

    static bool skipped_when_stopped(const std::vector<Block>& list) {
        for (const auto& b : list) {
            switch (b.kind) {
                case BlockKind::Wait:
                case BlockKind::WaitFor:
                case BlockKind::WaitUntil:
                case BlockKind::Goto:
                case BlockKind::Start:
                case BlockKind::End:
                case BlockKind::Power: return true;
                case BlockKind::Sound:
                    if (b.wait) return true;
                    break;
                default: break;
            }
            if (skipped_when_stopped(b.body) || skipped_when_stopped(b.other)) return true;
            for (const auto& br : b.branches)
                if (skipped_when_stopped(br)) return true;
        }
        return false;
    }

    void read_vars(const Value& vars) {
        if (!vars.is_null() && !vars.is_object()) c.err("Profile", "vars should be an object { \"ammo\": { ... } }");
        for (const auto& m : vars.members()) {
            const std::string w = "Variable " + m.first;
            bool clash = button_id(m.first) >= 0;
            for (const char* r : kReadings) clash = clash || m.first == r;
            if (!is_name(m.first)) {
                c.err(w, "use lower-case letters, digits and _ in a variable's name");
                continue;
            }
            if (clash) {
                c.err(w, "\"" + m.first + "\" is a reading or a button; choose another name");
                continue;
            }
            VarDef d;
            d.name = m.first;
            const Value& o = m.second;
            if (o.is_number()) {
                d.init = static_cast<int32_t>(std::llround(o.as_number()));
            } else if (o.is_object()) {
                c.unknown_keys(o, {"init", "min", "max"}, w);
                c.number(o, "min", d.min, -1e9, 1e9, w);
                c.number(o, "max", d.max, -1e9, 1e9, w);
                d.has_min = o.find("min") != nullptr;
                d.has_max = o.find("max") != nullptr;
                if (d.min > d.max) {
                    c.err(w, "min is above max");
                    d.max = d.min;
                }
                d.init = d.has_min ? d.min : 0;
                c.number(o, "init", d.init, -1e9, 1e9, w);
                if (d.init < d.min || d.init > d.max) {
                    c.warn(w, "init " + std::to_string(d.init) + " is outside min to max, so it is kept inside");
                    d.init = std::max(d.min, std::min(d.max, d.init));
                }
            } else {
                c.err(w, "should be an object such as { \"init\": 30, \"min\": 0, \"max\": 30 }");
                continue;
            }
            p.vars.push_back(d);
        }
    }

    void read_starts(const Value& list) {
        if (!list.is_array()) {
            if (!list.is_null()) c.err("Main", "starts should be a list [ ... ]");
            return;
        }
        int i = 0;
        for (const auto& s : list.items()) {
            const std::string w = "Main, start " + std::to_string(++i);
            if (!s.is_object()) {
                c.err(w, "should be an object such as { \"on\": \"trigger.press\", \"page\": \"Fire\" }");
                continue;
            }
            c.unknown_keys(s, {"on", "ms", "s", "if", "page", "restart"}, w);
            Start st;
            st.index = i - 1;
            const std::string on = s["on"].as_string();
            bool ok = true;
            if (!parse_event(p, on, st.event)) {
                c.err(w, on.empty() ? "has no \"on\" event" : "unknown event \"" + on + "\"");
                ok = false;
            }
            if (st.event.ev == Ev::Held) {
                st.event.ms = p.timing.hold_ms;
                c.number(s, "ms", st.event.ms, 50, 60000, w);
            } else if (s.find("ms")) {
                c.warn(w, "ms is only for held buttons");
            }
            if (st.event.ev == Ev::Idle) {
                double sec = 30;
                c.number(s, "s", sec, 1, 86400, w);
                st.event.ms = static_cast<uint32_t>(sec * 1000.0);
            } else if (s.find("s")) {
                c.warn(w, "s is only for idle");
            }
            if (const Value* cond = s.find("if")) {
                std::string e;
                if (parse_expr(*cond, p, st.cond, &e)) st.has_cond = true;
                else {
                    c.err(w, "condition: " + e);
                    ok = false;
                }
            }
            if (st.event.ev == Ev::Becomes && !st.has_cond && ok) {
                c.err(w, "becomes needs a condition (\"if\")");
                ok = false;
            }
            st.page = static_cast<int16_t>(page_ref(s["page"], w));
            if (st.page < 0) ok = false;
            c.flag(s, "restart", st.restart, w);
            if (ok) p.starts.push_back(std::move(st));
        }
    }

    void run() {
        c.unknown_keys(root, {"format", "name", "author", "description", "version", "buttons", "timing", "vars",
                              "motions", "main", "pages"},
                       "Profile");
        const std::string fmt = root["format"].as_string();
        if (fmt == "blaster-fx-profile/1")
            c.err("Profile", "this is format 1 (modes and rules), which is no longer read; see docs/blocks.md");
        else if (!fmt.empty() && fmt != kProfileFormat)
            c.warn("Profile", "format \"" + fmt + "\" is not " + kProfileFormat + "; it is read as that");
        c.text(root, "name", p.name, "Profile");
        c.text(root, "author", p.author, "Profile");
        c.text(root, "description", p.description, "Profile");
        if (p.name.empty()) c.warn("Profile", "has no name");

        if (const Value* bt = root.find("buttons")) {
            c.unknown_keys(*bt, {"trigger", "side"}, "Buttons");
            c.text(*bt, "trigger", p.buttons[0], "Buttons");
            c.text(*bt, "side", p.buttons[1], "Buttons");
        }
        if (const Value* tm = root.find("timing")) {
            c.unknown_keys(*tm, {"hold_ms", "double_ms", "repeat_ms"}, "Timing");
            c.number(*tm, "hold_ms", p.timing.hold_ms, 100, 10000, "Timing");
            c.number(*tm, "double_ms", p.timing.double_ms, 50, 2000, "Timing");
            c.number(*tm, "repeat_ms", p.timing.repeat_ms, 30, 10000, "Timing");
        }
        read_vars(root["vars"]);
        const Value& motions = root["motions"];
        if (!motions.is_null() && !motions.is_object()) c.err("Profile", "motions should be an object { \"name\": { ... } }");
        for (const auto& m : motions.members()) read_motion(m.first, m.second);

        // Pages: names first, so blocks can name any page.
        const Value& pages = root["pages"];
        if (!pages.is_object() || pages.members().empty()) c.err("Profile", "needs at least one page");
        for (const auto& m : pages.members()) {
            Page pg;
            pg.name = m.first;
            if (pg.name.empty()) c.err("Profile", "a page has no name");
            p.pages.push_back(pg);
        }
        used.assign(p.pages.size(), false);

        const Value& main = root["main"];
        if (!main.is_object()) c.err("Profile", "needs a main page { \"idle\": \"Ready\", \"starts\": [ ... ] }");
        c.unknown_keys(main, {"idle", "starts"}, "Main");
        if (const Value* idle = main.find("idle")) p.idle_page = page_ref(*idle, "Main");
        else if (main.is_object()) c.err("Main", "names no idle page (\"idle\": \"Ready\")");
        read_starts(main["starts"]);

        for (size_t i = 0; i < pages.members().size(); ++i) {
            const Value& d = pages.members()[i].second;
            Page& pg = p.pages[i];
            const std::string w = "Page " + pg.name;
            if (!d.is_object()) {
                c.err(w, "should be an object such as { \"kind\": \"state\", \"priority\": 1, \"do\": [ ... ] }");
                continue;
            }
            c.unknown_keys(d, {"kind", "priority", "do", "stopped"}, w);
            const std::string kind = d["kind"].as_string();
            if (kind == "background") pg.state = false;
            else if (!kind.empty() && kind != "state") c.err(w, "kind should be state or background");
            c.number(d, "priority", pg.priority, 1, 5, w);
            read_blocks(d["do"], w + ", block", 1, pg.blocks);
            read_blocks(d["stopped"], w + ", when stopped, block", 1, pg.stopped);
            if (skipped_when_stopped(pg.stopped))
                c.warn(w + ", when stopped", "runs all at once: its waits, and blocks that start, end or leave a page, "
                                             "or turn off, are skipped");
        }
        // "block.3" reads better as "block 3".
        for (auto& is : c.out) {
            size_t k = is.where.find("block.");
            if (k != std::string::npos) is.where[k + 5] = ' ';
        }
        if (p.idle_page >= 0 && !p.pages[static_cast<size_t>(p.idle_page)].state)
            c.err("Main", "the idle page \"" + p.pages[static_cast<size_t>(p.idle_page)].name + "\" should be a state page");
        for (size_t i = 0; i < p.pages.size(); ++i)
            if (!used[i]) c.warn("Page " + p.pages[i].name, "nothing starts this page");
    }
};

void check_blocks(const std::vector<Block>& list, const BoardConfig& board, const std::string& where,
                  std::vector<Issue>& issues) {
    int i = 0;
    for (const auto& b : list) {
        const std::string w = where + std::to_string(++i);
        if (b.kind == BlockKind::Light && !b.light.leds.empty()) {
            std::string unknown;
            auto idx = resolve_leds(b.light.leds, board, &unknown);
            if (!unknown.empty())
                issues.push_back({Level::Warning, w,
                                  "this board has no LED group \"" + unknown + "\", so every LED is used. Add it to " +
                                      "config.json leds.groups"});
            else if (idx.empty())
                issues.push_back({Level::Warning, w,
                                  "LEDs \"" + b.light.leds + "\" are past the end of this board's " +
                                      std::to_string(board.led_count) + " LEDs"});
        }
        check_blocks(b.body, board, w + ".", issues);
        check_blocks(b.other, board, w + ".else.", issues);
        int k = 0;
        for (const auto& br : b.branches) check_blocks(br, board, w + ".branch" + std::to_string(++k) + ".", issues);
    }
}

}  // namespace

bool load_profile(const Value& v, Profile& out, std::vector<Issue>& issues) {
    out = Profile();
    if (!v.is_object()) {
        issues.push_back({Level::Error, "Profile", "should be an object { ... }"});
        return false;
    }
    Loader l{Ctx{issues}, out, v, {}};
    l.run();
    return true;
}

bool load_profile(const std::string& text, Profile& out, std::vector<Issue>& issues) {
    Value v;
    ParseError e;
    if (!parse_json(text, v, &e)) {
        out = Profile();
        issues.push_back({Level::Error, "profile.json", e.to_string()});
        return false;
    }
    return load_profile(v, out, issues);
}

void check_profile_on_board(const Profile& p, const BoardConfig& board, std::vector<Issue>& issues) {
    for (const auto& pg : p.pages) {
        check_blocks(pg.blocks, board, "Page " + pg.name + ", block ", issues);
        check_blocks(pg.stopped, board, "Page " + pg.name + ", when stopped, block ", issues);
    }
}

Value issues_to_json(const std::vector<Issue>& issues) {
    Value a = Value::array();
    for (const auto& i : issues) {
        Value o = Value::object();
        o.set("level", Value::string(i.level == Level::Error ? "error" : "warning"));
        o.set("where", Value::string(i.where));
        o.set("msg", Value::string(i.msg));
        a.push(o);
    }
    return a;
}

int count_errors(const std::vector<Issue>& issues) {
    int n = 0;
    for (const auto& i : issues)
        if (i.level == Level::Error) ++n;
    return n;
}

}  // namespace engine
