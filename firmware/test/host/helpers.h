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

// Records every output as a line, such as "1000 play fire1.wav", "1000 event trigger.press [Fire]" or
// "1000 page Fire start". play() returns ids 1, 2, 3 ... and ids lists them in order.
struct Recorder : engine::Sink {
    std::vector<std::string> lines;
    std::vector<std::string> sounds;  // file names played, in order
    std::vector<uint32_t> ids;        // the id given to each
    const engine::Profile* prof = nullptr;  // for page names
    uint32_t next_id = 0;
    bool silent = false;  // play() returns 0: no sound plays
    int offs = 0;

    std::string page_name(int i) const {
        if (prof && i >= 0 && i < static_cast<int>(prof->pages.size())) return prof->pages[static_cast<size_t>(i)].name;
        return "#" + std::to_string(i);
    }
    uint32_t play(int64_t t, const engine::SoundCmd& c) override {
        std::string s = std::to_string(t) + " play " + c.file;
        if (c.loop) s += " loop";
        if (!c.channel.empty()) s += " ch=" + c.channel;
        lines.push_back(s);
        sounds.push_back(c.file);
        const uint32_t id = silent ? 0 : ++next_id;
        ids.push_back(id);
        return id;
    }
    void stop(int64_t t, const std::string& target) override { lines.push_back(std::to_string(t) + " stop " + target); }
    void power_off(int64_t t) override {
        lines.push_back(std::to_string(t) + " off");
        ++offs;
    }
    void event(int64_t t, const std::string& name, const std::vector<int>& started) override {
        std::string s = std::to_string(t) + " event " + name + " [";
        for (size_t i = 0; i < started.size(); ++i) s += (i ? "," : "") + page_name(started[i]);
        lines.push_back(s + "]");
    }
    void page(int64_t t, int page, engine::PageEvent e) override {
        lines.push_back(std::to_string(t) + " page " + page_name(page) + " " + engine::name(e));
    }
    void motion(int64_t t, const std::string& name) override { lines.push_back(std::to_string(t) + " motion " + name); }
    // Kept apart from lines, which the older tests compare: "t start 3 ok" / "t start 3 refused", "t var 0 29".
    std::vector<std::string> starts, vars;
    void start(int64_t t, int i, bool ok) override {
        starts.push_back(std::to_string(t) + " start " + std::to_string(i) + (ok ? " ok" : " refused"));
    }
    void var(int64_t t, int i, int32_t v) override {
        vars.push_back(std::to_string(t) + " var " + std::to_string(i) + " " + std::to_string(v));
    }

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
        ids.clear();
    }
};
