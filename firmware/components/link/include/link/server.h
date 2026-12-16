// The config protocol's request handling, apart from any link: a command table, and the reply each request gets.
//
//   request {"op": "file.read", "path": "config.json", "at": 0, "len": 4096}
//   reply   {"ok": true, "data": <bytes>, "eof": true}     or     {"ok": false, "error": "no such file"}
//
// A reply has the request's seq. Requests are handled one at a time, in the order they arrive. Plain C++17: the
// board's commands are added in link.cpp, and the host tests add their own.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "engine/value.h"
#include "link/codec.h"

namespace nerf_link {

// The reply a handler fills. "ok" is added for it.
class Reply {
public:
    Reply() = default;
    Reply(const Reply&) = delete;  // its writer points into its own buffer
    Reply& operator=(const Reply&) = delete;

    // Adds a member to the reply: write exactly one value to the returned writer.
    Writer& key(const char* k);
    // The request failed: the reply becomes {"ok": false, "error": msg}, and members added so far are dropped.
    void fail(std::string msg);

    bool failed() const { return failed_; }
    const std::string& error() const { return error_; }
    // The MessagePack body. An event has no "ok" (with_ok false).
    std::string finish(bool with_ok = true) const;

private:
    std::string members_;
    Writer w_{members_};
    uint32_t count_ = 0;
    bool failed_ = false;
    std::string error_;
};

class Server {
public:
    using Handler = std::function<void(const engine::Value& req, Reply& reply)>;
    using Send = std::function<void(const std::string& bytes)>;

    // Bytes for the link to send. Set before feed().
    explicit Server(Send send);

    // Adds a command. A later add with the same op replaces it.
    void add(const char* op, Handler fn);

    // Bytes received from the link, in any pieces.
    void feed(const uint8_t* p, size_t n);
    // The link went away: drop a part frame.
    void reset();

    // Sends an event: {"ev": ev, ...members}. fill may be null.
    void event(const char* ev, const std::function<void(Reply&)>& fill);

    struct Stats {
        uint32_t requests = 0;
        uint32_t errors = 0;      // replies with ok false
        uint32_t bad_frames = 0;  // COBS, CRC, length
        uint32_t events = 0;
    };
    const Stats& stats() const { return stats_; }
    // The last bad frame's reason, for status.
    const char* last_bad() const { return last_bad_; }

private:
    void on_frame(FrameType type, uint8_t seq, const uint8_t* body, size_t len);
    void reply(uint8_t seq, const Reply& r);

    struct Command {
        std::string op;
        Handler fn;
    };
    Send send_;
    FrameReader reader_;
    std::vector<Command> commands_;
    Stats stats_;
    const char* last_bad_ = "";
};

}  // namespace nerf_link
