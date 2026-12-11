// Shared test helpers: example files and a Sink that records what the engine asks for.
#pragma once

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "engine/engine.h"

inline std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// EXAMPLES_DIR is firmware/examples, set by CMakeLists.txt.
inline std::string read_example(const std::string& rel) { return read_file(std::string(EXAMPLES_DIR) + "/" + rel); }

inline engine::Profile load_example_profile(const std::string& name) {
    engine::Profile p;
    std::vector<engine::Issue> issues;
    engine::load_profile(read_example("profiles/" + name + "/profile.json"), p, issues);
    return p;
}

inline engine::BoardConfig example_board() {
    engine::Value v;
    engine::parse_json(read_example("config.json"), v);
    engine::BoardConfig b;
    std::vector<engine::Issue> issues;
    engine::load_board_config(v, b, issues);
    return b;
}

// Records every output as a line, such as "1000 play fire1.wav" or "1000 event trigger.press [M0#0]".
struct Recorder : engine::Sink {
    std::vector<std::string> lines;
    std::vector<std::string> sounds;  // file names played, in order
    int offs = 0;

    void play(int64_t t, const engine::SoundCmd& c) override {
        std::string s = std::to_string(t) + " play " + c.file;
        if (c.loop) s += " loop";
        if (!c.channel.empty()) s += " ch=" + c.channel;
        lines.push_back(s);
        sounds.push_back(c.file);
    }
    void stop(int64_t t, const std::string& target) override { lines.push_back(std::to_string(t) + " stop " + target); }
    void power_off(int64_t t) override {
        lines.push_back(std::to_string(t) + " off");
        ++offs;
    }
    void event(int64_t t, const std::string& name, const engine::EventInfo&,
               const std::vector<engine::RuleRef>& fired) override {
        std::string s = std::to_string(t) + " event " + name + " [";
        for (size_t i = 0; i < fired.size(); ++i) {
            if (i) s += ",";
            s += (fired[i].scope < 0 ? std::string("P") : "M" + std::to_string(fired[i].scope)) + "#" +
                 std::to_string(fired[i].index);
        }
        lines.push_back(s + "]");
    }
    void motion(int64_t t, const std::string& name) override { lines.push_back(std::to_string(t) + " motion " + name); }

    bool has(const std::string& line) const {
        for (const auto& l : lines)
            if (l == line) return true;
        return false;
    }
    int count_prefix(const std::string& part) const {
        int n = 0;
        for (const auto& l : lines)
            if (l.find(part) != std::string::npos) ++n;
        return n;
    }
    std::string dump() const {
        std::string s;
        for (const auto& l : lines) s += "    " + l + "\n";
        return s;
    }
    void clear() {
        lines.clear();
        sounds.clear();
    }
};
