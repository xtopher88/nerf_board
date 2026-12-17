// The web page's view of a profile running. See trace.h.
#include "engine/trace.h"

namespace engine {

namespace {

Value rec(const char* kind, int64_t t) {
    Value o = Value::object();
    o.set("k", Value::string(kind));
    o.set("t", Value::number(static_cast<double>(t)));
    return o;
}

Value page_name(const Profile& p, int i) {
    if (i >= 0 && i < static_cast<int>(p.pages.size())) return Value::string(p.pages[static_cast<size_t>(i)].name);
    return Value::number(i);
}

}  // namespace

void Trace::clear() {
    q_.clear();
    dropped_ = 0;
    last_.clear();
}

void Trace::push(Value v) {
    if (q_.size() >= max_) {
        q_.pop_front();
        ++dropped_;
    }
    q_.push_back(std::move(v));
}

void Trace::event(int64_t t, const std::string& name) {
    Value o = rec("event", t);
    o.set("name", Value::string(name));
    push(std::move(o));
}

void Trace::start(int64_t t, const Profile& p, int start, bool ok) {
    Value o = rec("start", t);
    // i: the start block's place in the file's main.starts (the web page's start blocks in that order)
    if (start >= 0 && start < static_cast<int>(p.starts.size())) {
        o.set("i", Value::number(p.starts[static_cast<size_t>(start)].index));
        o.set("page", page_name(p, p.starts[static_cast<size_t>(start)].page));
    } else {
        o.set("i", Value::number(start));
    }
    o.set("ok", Value::boolean(ok));
    push(std::move(o));
}

void Trace::page(int64_t t, const Profile& p, int page, PageEvent e) {
    Value o = rec("page", t);
    o.set("page", page_name(p, page));
    o.set("what", Value::string(name(e)));
    push(std::move(o));
}

void Trace::sound(int64_t t, const std::string& file, uint32_t id) {
    Value o = rec("sound", t);
    o.set("file", Value::string(file));
    o.set("id", Value::number(id));
    push(std::move(o));
}

void Trace::done(int64_t t, uint32_t id) {
    Value o = rec("done", t);
    o.set("id", Value::number(id));
    push(std::move(o));
}

void Trace::var(int64_t t, const Profile& p, int var, int32_t value) {
    Value o = rec("var", t);
    if (var >= 0 && var < static_cast<int>(p.vars.size())) o.set("name", Value::string(p.vars[static_cast<size_t>(var)].name));
    o.set("v", Value::number(value));
    push(std::move(o));
}

Value Trace::take(size_t max) {
    Value out = Value::array();
    while (max-- && !q_.empty()) {
        out.push(std::move(q_.front()));
        q_.pop_front();
    }
    return out;
}

Value Trace::snapshot(const Engine& e, int64_t now, const uint8_t* rgb, int leds) {
    const Profile& p = e.profile();
    Value o = Value::object();
    Value th = Value::array();
    for (const ThreadView& v : e.snapshot(now)) {
        Value x = Value::object();
        x.set("n", Value::number(v.thread));
        x.set("page", page_name(p, v.page));
        x.set("path", Value::string(v.path));
        x.set("wait", Value::string(v.wait));
        if (v.left_ms >= 0) x.set("left", Value::number(static_cast<double>(v.left_ms)));
        if (v.sound) x.set("sound", Value::number(v.sound));
        if (!v.event.empty()) x.set("event", Value::string(v.event));
        if (v.parent >= 0) x.set("parent", Value::number(v.parent));
        th.push(std::move(x));
    }
    o.set("threads", std::move(th));
    const int sp = e.state_page();
    o.set("state", sp >= 0 ? page_name(p, sp) : Value());
    Value vars = Value::object();
    for (size_t i = 0; i < p.vars.size(); ++i) vars.set(p.vars[i].name, Value::number(e.var(static_cast<int>(i))));
    o.set("vars", std::move(vars));
    if (rgb && leds > 0) {
        static const char* hex = "0123456789abcdef";
        std::string s(static_cast<size_t>(leds) * 6, '0');
        for (int i = 0; i < leds * 3; ++i) {
            s[static_cast<size_t>(i) * 2] = hex[rgb[i] >> 4];
            s[static_cast<size_t>(i) * 2 + 1] = hex[rgb[i] & 15];
        }
        o.set("leds", Value::string(std::move(s)));
    }
    return o;
}

bool Trace::changed(const Value& s) {
    Value k = Value::object();
    for (const auto& m : s.members()) {
        if (m.first != "threads") {
            k.set(m.first, m.second);
            continue;
        }
        Value th = Value::array();
        for (const auto& t : m.second.items()) {
            Value x = Value::object();
            for (const auto& f : t.members())
                if (f.first != "left") x.set(f.first, f.second);
            th.push(std::move(x));
        }
        k.set("threads", std::move(th));
    }
    std::string key;
    write_json(k, key);
    if (key == last_) return false;
    last_ = std::move(key);
    return true;
}

}  // namespace engine
