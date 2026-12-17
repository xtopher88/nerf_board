// The web page's view of a profile running (docs/blocks.md "Watching it run"): what happened, as records, and where
// every thread is, as snapshots. The board sends both as the link's trace events (trace.stream); the simulator gets
// the same from wasm_api.cpp, so the page shows one view from either.
//
// Records: {"k": kind, "t": ms, ...}
//   event  name                        an event happened (button, motion, idle ...)
//   start  i, page, ok                 a start block fired (i indexes main.starts); ok false: refused or no room
//   page   page, what                  a page "start", "end", "stop", "refused" or "no room"
//   sound  file, id                    a sound started (id 0: it could not play)
//   done   id                          a sound ended
//   var    name, v                     a variable changed
//
// Plain C++17, no ESP-IDF. Not thread-safe.
#pragma once

#include <cstdint>
#include <deque>
#include <string>

#include "engine/engine.h"
#include "engine/value.h"

namespace engine {

class Trace {
public:
    explicit Trace(size_t max_records = 64) : max_(max_records) {}
    void clear();

    void event(int64_t t, const std::string& name);
    void start(int64_t t, const Profile& p, int start, bool ok);
    void page(int64_t t, const Profile& p, int page, PageEvent e);
    void sound(int64_t t, const std::string& file, uint32_t id);
    void done(int64_t t, uint32_t id);
    void var(int64_t t, const Profile& p, int var, int32_t value);

    size_t pending() const { return q_.size(); }
    // Records lost because nobody took them in time (the oldest go first). Counts up from clear().
    uint32_t dropped() const { return dropped_; }
    // Up to max records, oldest first, as a list. They leave the queue.
    Value take(size_t max);

    // Where everything is: {"threads": [...], "state": page or null, "vars": {name: value}, "leds": "rrggbb..."}.
    // Each thread: {"n": slot, "page", "path", "wait", "left": ms, "sound": id, "event": name, "parent": slot}, the
    // last four only when they apply. Paths as in ThreadView (engine.h).
    static Value snapshot(const Engine& e, int64_t now, const uint8_t* rgb, int leds);
    // True if s differs from the last snapshot given here, leaving out the time left on waits.
    bool changed(const Value& s);

private:
    void push(Value v);
    size_t max_;
    std::deque<Value> q_;
    uint32_t dropped_ = 0;
    std::string last_;
};

}  // namespace engine
