// Request handling for the config protocol. See include/link/server.h.
#include "link/server.h"

namespace nerf_link {

Writer& Reply::key(const char* k) {
    ++count_;
    w_.str(k);
    return w_;
}

void Reply::fail(std::string msg) {
    failed_ = true;
    error_ = std::move(msg);
}

std::string Reply::finish(bool with_ok) const {
    std::string body;
    Writer w(body);
    if (failed_) {
        w.map(2).str("ok").boolean(false).str("error").str(error_);
        return body;
    }
    if (with_ok)
        w.map(count_ + 1).str("ok").boolean(true);
    else
        w.map(count_);
    body += members_;
    return body;
}

Server::Server(Send send)
    : send_(std::move(send)),
      reader_([this](FrameType t, uint8_t seq, const uint8_t* b, size_t n) { on_frame(t, seq, b, n); },
              [this](FrameReader::Error e) {
                  ++stats_.bad_frames;
                  last_bad_ = to_string(e);
              }) {}

void Server::add(const char* op, Handler fn) {
    for (auto& c : commands_) {
        if (c.op == op) {
            c.fn = std::move(fn);
            return;
        }
    }
    commands_.push_back({op, std::move(fn)});
}

void Server::feed(const uint8_t* p, size_t n) { reader_.feed(p, n); }

void Server::reset() { reader_.reset(); }

void Server::reply(uint8_t seq, const Reply& r) {
    if (r.failed()) ++stats_.errors;
    std::string body = r.finish();
    if (body.size() + 4 > kMaxFrame) {
        Reply too_big;
        too_big.fail("reply too large");
        ++stats_.errors;
        body = too_big.finish();
    }
    std::string frame;
    frame_encode(FrameType::Reply, seq, body, frame);
    send_(frame);
}

void Server::on_frame(FrameType type, uint8_t seq, const uint8_t* body, size_t len) {
    if (type != FrameType::Request) return;  // a client sends only requests
    ++stats_.requests;
    Reply r;
    engine::Value req;
    std::string err;
    if (!msgpack_decode(body, len, req, &err)) {
        r.fail("bad request: " + err);
    } else if (!req.is_object() || !req["op"].is_string()) {
        r.fail("bad request: no op");
    } else {
        const std::string& op = req["op"].as_string();
        const Command* cmd = nullptr;
        for (const auto& c : commands_) {
            if (c.op == op) {
                cmd = &c;
                break;
            }
        }
        if (cmd)
            cmd->fn(req, r);
        else
            r.fail("unknown op: " + op);
    }
    reply(seq, r);
}

void Server::event(const char* ev, const std::function<void(Reply&)>& fill) {
    Reply r;
    r.key("ev").str(ev);
    if (fill) fill(r);
    std::string body = r.finish(false);
    std::string frame;
    frame_encode(FrameType::Event, 0, body, frame);
    ++stats_.events;
    send_(frame);
}

}  // namespace nerf_link
