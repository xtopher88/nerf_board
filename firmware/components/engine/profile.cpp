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

const char* const kActions[] = {"sound", "stop", "light", "ammo", "mode", "wait", "run", "power"};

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

const char* const kVarNames[] = {"ammo", "capacity", "held_ms", "repeat", "pitch", "roll", "battery"};

const char* const kButtonEvents[] = {"press", "release", "click", "double", "hold", "repeat"};
const char* const kOtherEvents[] = {"boot",   "shutdown", "mode.enter", "idle",       "wake",     "battery.low",
                                    "usb.in", "usb.out",  "ammo.empty", "ammo.low",   "ammo.full"};

// Splits s on a word (" and ", " or "), case-insensitive, with whitespace around it.
std::vector<std::string> split_word(const std::string& s, const char* word) {
    std::vector<std::string> parts;
    std::string ls = lower(s);
    size_t wl = std::strlen(word);
    size_t start = 0, i = 0;
    while (i + wl <= ls.size()) {
        bool before = i > 0 && std::isspace(static_cast<unsigned char>(ls[i - 1]));
        bool after = i + wl < ls.size() && std::isspace(static_cast<unsigned char>(ls[i + wl]));
        if (before && after && ls.compare(i, wl, word) == 0) {
            parts.push_back(s.substr(start, i - start));
            start = i + wl;
            i = start;
        } else {
            ++i;
        }
    }
    parts.push_back(s.substr(start));
    return parts;
}

}  // namespace

// ---- Colours, conditions, effects ----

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

bool Condition::parse(const std::string& src, std::string* err) {
    any.clear();
    if (trim(src).empty()) return true;
    for (const auto& part : split_word(trim(src), "or")) {
        std::vector<Term> group;
        for (const auto& t0 : split_word(part, "and")) {
            std::string t = trim(t0);
            size_t i = 0;
            while (i < t.size() && (std::isalpha(static_cast<unsigned char>(t[i])) || t[i] == '_')) ++i;
            std::string name = lower(t.substr(0, i));
            while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i;
            std::string op;
            for (const char* o : {"==", "!=", ">=", "<=", ">", "<"})
                if (t.compare(i, std::strlen(o), o) == 0) {
                    op = o;
                    break;
                }
            if (name.empty() || op.empty()) {
                if (err) *err = "can't read \"" + t + "\": write it like ammo > 0";
                return false;
            }
            i += op.size();
            std::string num = trim(t.substr(i));
            char* end = nullptr;
            double val = num.empty() ? 0.0 : std::strtod(num.c_str(), &end);
            bool num_ok = !num.empty() && end && *end == '\0' &&
                          (std::isdigit(static_cast<unsigned char>(num[0])) ||
                           (num[0] == '-' && num.size() > 1 && std::isdigit(static_cast<unsigned char>(num[1]))));
            if (!num_ok) {
                if (err) *err = "can't read \"" + t + "\": write it like ammo > 0";
                return false;
            }
            int var = -1;
            for (int k = 0; k < 7; ++k)
                if (name == kVarNames[k]) var = k;
            if (var < 0) {
                if (err) *err = "\"" + name + "\" is not a value (use ammo, capacity, held_ms, repeat, pitch, roll, battery)";
                return false;
            }
            CmpOp cop = op == "==" ? CmpOp::Eq : op == "!=" ? CmpOp::Ne : op == ">=" ? CmpOp::Ge
                      : op == "<=" ? CmpOp::Le : op == ">" ? CmpOp::Gt : CmpOp::Lt;
            group.push_back({static_cast<Var>(var), cop, val});
        }
        any.push_back(std::move(group));
    }
    return true;
}

bool Condition::eval(const Vars& v) const {
    if (any.empty()) return true;
    for (const auto& g : any) {
        bool all = true;
        for (const auto& t : g) {
            double a = v[t.var];
            bool r = false;
            switch (t.op) {
                case CmpOp::Eq: r = a == t.value; break;
                case CmpOp::Ne: r = a != t.value; break;
                case CmpOp::Gt: r = a > t.value; break;
                case CmpOp::Lt: r = a < t.value; break;
                case CmpOp::Ge: r = a >= t.value; break;
                case CmpOp::Le: r = a <= t.value; break;
            }
            if (!r) {
                all = false;
                break;
            }
        }
        if (all) return true;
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

void load_board_config(const Value& v, BoardConfig& out, std::vector<Issue>& issues) {
    Ctx c{issues};
    out = BoardConfig();
    if (!v.is_object()) {
        c.err("config.json", "should be an object { ... }");
        return;
    }
    if (const Value* leds = v.find("leds")) {
        const std::string w = "config.json leds";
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

// ---- Profile ----

namespace {

struct Loader {
    Ctx c;
    Profile& p;
    const Value& root;

    std::string mode_where(int i) const {
        const auto& modes = root["modes"].items();
        std::string n = i < static_cast<int>(modes.size()) ? modes[static_cast<size_t>(i)]["name"].as_string() : "";
        return n.empty() ? "Mode " + std::to_string(i + 1) : n;
    }

    bool read_action(const Value& a, const std::string& where, Action& out) {
        if (!a.is_object()) {
            c.err(where, "should be an object such as { \"sound\": \"fire.wav\" }");
            return false;
        }
        const char* kind = nullptr;
        for (const char* k : kActions)
            if (a.find(k)) {
                if (kind) {
                    c.warn(where, std::string("has both \"") + kind + "\" and \"" + k + "\"; only \"" + kind + "\" is used");
                    break;
                }
                kind = k;
            }
        if (!kind) {
            c.err(where, "unknown action (use sound, stop, light, ammo, mode, wait, run or power)");
            return false;
        }
        std::string k = kind;
        const Value& v = a[kind];
        if (k == "sound") {
            out.kind = ActionKind::Sound;
            c.unknown_keys(a, {"sound", "gain", "loop", "channel"}, where);
            if (v.is_string()) out.files.push_back(v.as_string());
            for (const auto& f : v.items())
                if (f.is_string() && !f.as_string().empty()) out.files.push_back(f.as_string());
            out.files.erase(std::remove(out.files.begin(), out.files.end(), std::string()), out.files.end());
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
        } else if (k == "stop") {
            out.kind = ActionKind::Stop;
            c.unknown_keys(a, {"stop"}, where);
            out.stop = v.is_string() && !v.as_string().empty() ? v.as_string() : "all";
        } else if (k == "light") {
            out.kind = ActionKind::Light;
            c.unknown_keys(a, {"light", "color", "color2", "leds", "ms", "period_ms", "layer", "value"}, where);
            LightAction& L = out.light;
            if (!parse_fx(v.as_string(), L.fx)) {
                c.err(where, "unknown light effect \"" + v.as_string() + "\"");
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
            if (const Value* ly = a.find("layer")) {
                if (ly->as_string() == "top") L.top = true;
                else if (ly->as_string() == "base") L.top = false;
                else c.err(where, "layer \"" + ly->as_string() + "\" should be base or top");
            }
            if (const Value* val = a.find("value")) {
                if (val->as_string() == "battery") L.value = BarSource::Battery;
                else if (val->as_string() != "ammo") c.err(where, "value should be ammo or battery");
            }
        } else if (k == "ammo") {
            out.kind = ActionKind::Ammo;
            c.unknown_keys(a, {"ammo"}, where);
            if (v.is_string() && v.as_string() == "refill") out.refill = true;
            else if (v.is_number()) out.delta = static_cast<int>(std::lround(v.as_number()));
            else {
                c.err(where, "ammo should be a number such as -1, or refill");
                return false;
            }
        } else if (k == "mode") {
            out.kind = ActionKind::Mode;
            c.unknown_keys(a, {"mode"}, where);
            std::string m = v.is_number() ? num_str(v.as_number()) : v.as_string();
            if (m == "next") out.mode_to = ModeTo::Next;
            else if (m == "prev") out.mode_to = ModeTo::Prev;
            else {
                out.mode_to = ModeTo::Index;
                const auto& modes = root["modes"].items();
                for (size_t i = 0; i < modes.size(); ++i)
                    if (modes[i]["name"].as_string() == m) {
                        out.mode_index = static_cast<int>(i);
                        break;
                    }
                if (out.mode_index < 0) {
                    c.err(where, "there is no mode called \"" + m + "\"");
                    return false;
                }
            }
        } else if (k == "wait") {
            out.kind = ActionKind::Wait;
            c.unknown_keys(a, {"wait"}, where);
            if (!v.is_number() || v.as_number() < 0) {
                c.err(where, "wait needs a time in ms");
                return false;
            }
            out.wait_ms = static_cast<uint32_t>(std::min(v.as_number(), 3600000.0));
        } else if (k == "run") {
            out.kind = ActionKind::Run;
            c.unknown_keys(a, {"run"}, where);
            for (size_t i = 0; i < p.sequences.size(); ++i)
                if (p.sequences[i].name == v.as_string()) out.sequence = static_cast<int>(i);
            if (out.sequence < 0) {
                c.err(where, "there is no sequence called \"" + v.as_string() + "\"");
                return false;
            }
        } else if (k == "power") {
            out.kind = ActionKind::Power;
            c.unknown_keys(a, {"power"}, where);
            if (v.as_string() != "off") {
                c.err(where, "power should be \"off\"");
                return false;
            }
        }
        return true;
    }

    void read_actions(const Value& list, const std::string& where, std::vector<Action>& out) {
        if (!list.is_array()) {
            if (!list.is_null()) c.err(where, "should be a list of actions [ ... ]");
            return;
        }
        int i = 0;
        for (const auto& a : list.items()) {
            Action act;
            act.source_index = i;
            if (read_action(a, where + ", action " + std::to_string(i + 1), act)) out.push_back(std::move(act));
            ++i;
        }
    }

    void read_rules(const Value& list, const std::string& scope, std::vector<Rule>& out) {
        if (!list.is_array()) {
            if (!list.is_null()) c.err(scope, "rules should be a list [ ... ]");
            return;
        }
        int i = 0;
        for (const auto& r : list.items()) {
            const std::string w = scope + ", rule " + std::to_string(i + 1);
            Rule rule;
            rule.source_index = i++;
            if (!r.is_object()) {
                c.err(w, "should be an object such as { \"when\": \"trigger.press\", \"do\": [ ... ] }");
                continue;
            }
            c.unknown_keys(r, {"when", "if", "repeat", "do"}, w);
            rule.when = r["when"].as_string();
            bool ok = true;
            if (!event_known(p, rule.when)) {
                c.err(w, rule.when.empty() ? "has no \"when\" event" : "unknown event \"" + rule.when + "\"");
                ok = false;
            }
            std::string e;
            if (const Value* cond = r.find("if")) {
                if (!cond->is_string()) {
                    c.err(w, "\"if\" should be text such as \"ammo > 0\"");
                    ok = false;
                } else if (!rule.cond.parse(cond->as_string(), &e)) {
                    c.err(w, e);
                    ok = false;
                }
            }
            if (const Value* rep = r.find("repeat")) {
                if (!rep->is_object()) {
                    c.err(w, "repeat should be an object such as { \"times\": 3, \"every_ms\": 90 }");
                } else {
                    c.unknown_keys(*rep, {"times", "every_ms", "while_held"}, w + ", repeat");
                    rule.repeat.times = 0;
                    c.number(*rep, "times", rule.repeat.times, 0, 1000, w);
                    c.number(*rep, "every_ms", rule.repeat.every_ms, 20, 600000, w);
                    c.flag(*rep, "while_held", rule.repeat.while_held, w);
                    if (rule.repeat.times <= 0 && !rule.repeat.while_held) rule.repeat.times = 1;
                    if (rule.repeat.while_held && rule.when.compare(0, 8, "trigger.") != 0 &&
                        rule.when.compare(0, 5, "mode.") != 0)
                        c.warn(w, "\"while held\" only works with trigger and mode events");
                }
            }
            read_actions(r["do"], w, rule.actions);
            if (r["do"].items().empty()) c.warn(w, "does nothing");
            if (ok) out.push_back(std::move(rule));
        }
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

    void run() {
        c.unknown_keys(root, {"format", "name", "author", "description", "version", "ammo", "timing", "motions",
                              "sequences", "rules", "modes"},
                       "Profile");
        const std::string fmt = root["format"].as_string();
        if (!fmt.empty() && fmt != kProfileFormat)
            c.warn("Profile", "format \"" + fmt + "\" is not " + kProfileFormat + "; it is read as that");
        c.text(root, "name", p.name, "Profile");
        c.text(root, "author", p.author, "Profile");
        c.text(root, "description", p.description, "Profile");
        if (p.name.empty()) c.warn("Profile", "has no name");

        if (const Value* am = root.find("ammo")) {
            c.unknown_keys(*am, {"capacity", "low"}, "Ammo");
            c.number(*am, "capacity", p.capacity, 0, 9999, "Ammo");
            c.number(*am, "low", p.low, 0, 9999, "Ammo");
        }
        if (const Value* tm = root.find("timing")) {
            c.unknown_keys(*tm, {"hold_ms", "double_ms", "repeat_ms"}, "Timing");
            c.number(*tm, "hold_ms", p.timing.hold_ms, 100, 10000, "Timing");
            c.number(*tm, "double_ms", p.timing.double_ms, 50, 2000, "Timing");
            c.number(*tm, "repeat_ms", p.timing.repeat_ms, 30, 10000, "Timing");
        }
        const Value& motions = root["motions"];
        if (!motions.is_null() && !motions.is_object()) c.err("Profile", "motions should be an object { \"name\": { ... } }");
        for (const auto& m : motions.members()) read_motion(m.first, m.second);

        // Sequences: names first, so a sequence can run another.
        const Value& seqs = root["sequences"];
        if (!seqs.is_null() && !seqs.is_object()) c.err("Profile", "sequences should be an object { \"name\": [ ... ] }");
        for (const auto& s : seqs.members()) p.sequences.push_back({s.first, {}});
        for (size_t i = 0; i < seqs.members().size(); ++i)
            read_actions(seqs.members()[i].second, "Sequence " + seqs.members()[i].first, p.sequences[i].actions);

        read_rules(root["rules"], "Every mode", p.rules);

        const Value& modes = root["modes"];
        if (!modes.is_array() || modes.items().empty()) c.err("Profile", "needs at least one mode");
        std::vector<std::string> names;
        for (size_t i = 0; i < modes.items().size(); ++i) {
            const Value& m = modes.items()[i];
            const std::string w = mode_where(static_cast<int>(i));
            Mode mode;
            if (!m.is_object()) {
                c.err("Mode " + std::to_string(i + 1), "should be an object such as { \"name\": \"Single\", \"rules\": [ ... ] }");
                p.modes.push_back(mode);
                continue;
            }
            c.unknown_keys(m, {"name", "idle_after_s", "rules"}, w);
            c.text(m, "name", mode.name, w);
            if (std::find(names.begin(), names.end(), mode.name) != names.end())
                c.warn("Mode " + std::to_string(i + 1), "the name \"" + mode.name + "\" is used twice");
            names.push_back(mode.name);
            c.number(m, "idle_after_s", mode.idle_after_s, 0, 86400, w);
            read_rules(m["rules"], w, mode.rules);
            p.modes.push_back(std::move(mode));
        }
    }
};

}  // namespace

bool event_known(const Profile& p, const std::string& name) {
    for (const char* b : {"trigger.", "mode."})
        for (const char* e : kButtonEvents)
            if (name == std::string(b) + e) return true;
    for (const char* e : kOtherEvents)
        if (name == e) return true;
    if (name.compare(0, 7, "motion.") == 0) {
        std::string rest = name.substr(7);
        for (const auto& m : p.motions) {
            if (rest == m.name) return true;
            if (m.type == MotionType::Tilt && rest == m.name + ".end") return true;
        }
    }
    return false;
}

bool load_profile(const Value& v, Profile& out, std::vector<Issue>& issues) {
    out = Profile();
    if (!v.is_object()) {
        issues.push_back({Level::Error, "Profile", "should be an object { ... }"});
        return false;
    }
    Loader l{Ctx{issues}, out, v};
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
    auto check = [&](const std::vector<Action>& list, const std::string& where) {
        for (const auto& a : list) {
            if (a.kind != ActionKind::Light || a.light.leds.empty()) continue;
            const std::string w = where + ", action " + std::to_string(a.source_index + 1);
            std::string unknown;
            auto idx = resolve_leds(a.light.leds, board, &unknown);
            if (!unknown.empty())
                issues.push_back({Level::Warning, w,
                                  "this board has no LED group \"" + unknown + "\", so every LED is used. Add it to " +
                                      "config.json leds.groups"});
            else if (idx.empty())
                issues.push_back({Level::Warning, w,
                                  "LEDs \"" + a.light.leds + "\" are past the end of this board's " +
                                      std::to_string(board.led_count) + " LEDs"});
        }
    };
    for (const auto& r : p.rules) check(r.actions, "Every mode, rule " + std::to_string(r.source_index + 1));
    for (size_t i = 0; i < p.modes.size(); ++i) {
        std::string n = p.modes[i].name.empty() ? "Mode " + std::to_string(i + 1) : p.modes[i].name;
        for (const auto& r : p.modes[i].rules) check(r.actions, n + ", rule " + std::to_string(r.source_index + 1));
    }
    for (const auto& s : p.sequences) check(s.actions, "Sequence " + s.name);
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
