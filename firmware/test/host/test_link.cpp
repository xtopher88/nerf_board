// The config protocol's codec and request handling (components/link). The shared vectors in link_vectors.json are
// also checked by web/test/link_test.js and tools/nerf_link.py --selftest, so all three agree on the bytes.
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "engine/value.h"
#include "link/codec.h"
#include "link/sense.h"
#include "link/server.h"

using engine::Value;

namespace {

const uint8_t* u8(const std::string& s) { return reinterpret_cast<const uint8_t*>(s.data()); }

std::string hex(const std::string& s) {
    static const char* d = "0123456789abcdef";
    std::string o;
    for (unsigned char c : s) {
        o.push_back(d[c >> 4]);
        o.push_back(d[c & 15]);
    }
    return o;
}

std::string unhex(const std::string& h) {
    std::string o;
    for (size_t i = 0; i + 1 < h.size(); i += 2) o.push_back(static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16)));
    return o;
}

std::string pack(const Value& v) {
    std::string s;
    nerf_link::Writer(s).value(v);
    return s;
}

Value json(const std::string& text) {
    Value v;
    engine::parse_json(text, v);
    return v;
}

std::string cobs(const std::string& in) {
    std::string out;
    nerf_link::cobs_encode(u8(in), in.size(), out);
    return out;
}

}  // namespace

TEST(link_crc_check_values) {
    const std::string s = "123456789";
    CHECK_EQ(nerf_link::crc16(u8(s), s.size()), static_cast<uint16_t>(0x29B1));
    CHECK_EQ(nerf_link::crc32(u8(s), s.size()), 0xCBF43926u);
    // CRC-32 continues across pieces.
    uint32_t c = nerf_link::crc32(u8(s), 4);
    c = nerf_link::crc32(u8(s) + 4, 5, c);
    CHECK_EQ(c, 0xCBF43926u);
}

TEST(link_cobs_known_cases) {
    // The examples from the COBS paper (and Wikipedia).
    CHECK_EQ(hex(cobs(unhex("00"))), std::string("0101"));
    CHECK_EQ(hex(cobs(unhex("0000"))), std::string("010101"));
    CHECK_EQ(hex(cobs(unhex("001100"))), std::string("01021101"));
    CHECK_EQ(hex(cobs(unhex("11220033"))), std::string("0311220233"));
    CHECK_EQ(hex(cobs(unhex("11223344"))), std::string("0511223344"));
    CHECK_EQ(hex(cobs(unhex("11000000"))), std::string("0211010101"));
    CHECK_EQ(hex(cobs(std::string())), std::string("01"));
}

TEST(link_cobs_round_trips_every_length) {
    // Lengths around the 254-byte block edge, with and without zeros.
    for (size_t n : {1u, 2u, 253u, 254u, 255u, 256u, 508u, 509u, 1000u}) {
        for (int pattern = 0; pattern < 3; ++pattern) {
            std::string in(n, '\0');
            for (size_t i = 0; i < n; ++i) in[i] = static_cast<char>(pattern == 0 ? 0x55 : pattern == 1 ? i : (i % 7 ? 1 : 0));
            std::string enc = cobs(in);
            CHECK(enc.find('\0') == std::string::npos);
            std::string dec;
            CHECK(nerf_link::cobs_decode(u8(enc), enc.size(), dec));
            CHECK_EQ(dec.size(), in.size());
            CHECK(dec == in);
        }
    }
    std::string dec;
    const std::string bad = unhex("05112233");  // says 4 bytes follow, only 3 do
    CHECK(!nerf_link::cobs_decode(u8(bad), bad.size(), dec));
}

TEST(link_msgpack_round_trip) {
    const char* text = R"({"op":"file.read","path":"profiles/rifle/profile.json","at":0,"len":4096,
        "neg":-1,"neg2":-200,"big":70000,"huge":5000000000,"half":0.5,"t":true,"f":false,"n":null,
        "list":[1,"two",[3]],"empty":{}})";
    Value v = json(text);
    std::string bytes = pack(v);
    Value back;
    std::string err;
    CHECK(nerf_link::msgpack_decode(u8(bytes), bytes.size(), back, &err));
    std::string a, b;
    engine::write_json(v, a);
    engine::write_json(back, b);
    CHECK_EQ(b, a);
    // Known encodings.
    CHECK_EQ(hex(pack(json("{\"a\":1}"))), std::string("81a16101"));
    CHECK_EQ(hex(pack(json("[-1,-33,128,0.5]"))), std::string("94ffd0dfcc80cb3fe0000000000000"));
}

TEST(link_msgpack_bin_and_errors) {
    std::string s;
    nerf_link::Writer w(s);
    const char data[] = {0, 1, 2, static_cast<char>(0xFF)};
    w.map(1).str("data").bin(data, 4);
    Value v;
    CHECK(nerf_link::msgpack_decode(u8(s), s.size(), v));
    CHECK_EQ(v["data"].as_string(), std::string(data, 4));

    std::string err;
    const std::string cut = s.substr(0, s.size() - 1);
    CHECK(!nerf_link::msgpack_decode(u8(cut), cut.size(), v, &err));
    CHECK(err.find("early") != std::string::npos);
    const std::string extra = s + "x";
    CHECK(!nerf_link::msgpack_decode(u8(extra), extra.size(), v, &err));
    const std::string intkey = unhex("810102");  // {1: 2}
    CHECK(!nerf_link::msgpack_decode(u8(intkey), intkey.size(), v, &err));
    const std::string ext = unhex("d40100");
    CHECK(!nerf_link::msgpack_decode(u8(ext), ext.size(), v, &err));
    std::string deep(40, static_cast<char>(0x91));
    deep.push_back(static_cast<char>(0xC0));
    CHECK(!nerf_link::msgpack_decode(u8(deep), deep.size(), v, &err));
    const std::string lie = unhex("dd7fffffff");  // array of 2^31 items, 0 bytes follow
    CHECK(!nerf_link::msgpack_decode(u8(lie), lie.size(), v, &err));
}

TEST(link_frames_cut_at_every_byte) {
    std::vector<std::string> bodies = {pack(json("{\"op\":\"hello\"}")), std::string(300, '\0'),
                                       pack(json("{\"op\":\"x\",\"pad\":\"" + std::string(600, 'a') + "\"}"))};
    std::string stream;
    for (size_t i = 0; i < bodies.size(); ++i)
        nerf_link::frame_encode(nerf_link::FrameType::Request, static_cast<uint8_t>(i + 7), bodies[i], stream);

    for (size_t cut = 1; cut <= stream.size(); ++cut) {
        std::vector<std::string> got;
        std::vector<int> seqs;
        int errors = 0;
        nerf_link::FrameReader r(
            [&](nerf_link::FrameType t, uint8_t seq, const uint8_t* b, size_t n) {
                CHECK(t == nerf_link::FrameType::Request);
                seqs.push_back(seq);
                got.emplace_back(reinterpret_cast<const char*>(b), n);
            },
            [&](nerf_link::FrameReader::Error) { ++errors; });
        for (size_t at = 0; at < stream.size(); at += cut) r.feed(u8(stream) + at, std::min(cut, stream.size() - at));
        CHECK_EQ(errors, 0);
        CHECK_EQ(got.size(), bodies.size());
        for (size_t i = 0; i < got.size() && i < bodies.size(); ++i) {
            CHECK(got[i] == bodies[i]);
            CHECK_EQ(seqs[i], static_cast<int>(i + 7));
        }
    }
}

TEST(link_frames_reject_damage_and_recover) {
    std::string a, b;
    nerf_link::frame_encode(nerf_link::FrameType::Request, 1, pack(json("{\"op\":\"a\"}")), a);
    nerf_link::frame_encode(nerf_link::FrameType::Request, 2, pack(json("{\"op\":\"b\"}")), b);
    std::string damaged = a;
    damaged[3] ^= 0x01;
    // A port opened mid-frame: the tail of a frame, then a good one.
    std::string stream = damaged + a.substr(a.size() / 2) + b;
    int good = 0, crc = 0, other = 0;
    nerf_link::FrameReader r([&](nerf_link::FrameType, uint8_t seq, const uint8_t*, size_t) { good += seq == 2 ? 1 : 100; },
                        [&](nerf_link::FrameReader::Error e) {
                            if (e == nerf_link::FrameReader::Error::BadCrc)
                                ++crc;
                            else
                                ++other;
                        });
    r.feed(u8(stream), stream.size());
    CHECK_EQ(good, 1);
    CHECK(crc + other >= 2);

    // Too long: dropped up to the next 0x00, then frames work again.
    nerf_link::FrameReader small([&](nerf_link::FrameType, uint8_t, const uint8_t*, size_t) { ++good; }, nullptr, 64);
    std::string big;
    nerf_link::frame_encode(nerf_link::FrameType::Request, 3, std::string(200, 'x'), big);
    good = 0;
    std::string both = big + b;
    small.feed(u8(both), both.size());
    CHECK_EQ(good, 1);
}

TEST(link_server_replies) {
    std::vector<std::string> sent;
    nerf_link::Server s([&](const std::string& bytes) { sent.push_back(bytes); });
    s.add("echo", [](const Value& req, nerf_link::Reply& r) { r.key("text").str(req["text"].as_string()); });
    s.add("boom", [](const Value&, nerf_link::Reply& r) {
        r.key("half").integer(1);
        r.fail("it broke");
    });

    auto request = [&](uint8_t seq, const char* text) {
        std::string f;
        nerf_link::frame_encode(nerf_link::FrameType::Request, seq, pack(json(text)), f);
        s.feed(u8(f), f.size());
    };
    auto last_reply = [&](uint8_t& seq) {
        Value v;
        nerf_link::FrameReader r([&](nerf_link::FrameType t, uint8_t sq, const uint8_t* b, size_t n) {
            CHECK(t == nerf_link::FrameType::Reply);
            seq = sq;
            CHECK(nerf_link::msgpack_decode(b, n, v));
        });
        r.feed(u8(sent.back()), sent.back().size());
        return v;
    };

    uint8_t seq = 0;
    request(42, "{\"op\":\"echo\",\"text\":\"hi\"}");
    Value v = last_reply(seq);
    CHECK_EQ(static_cast<int>(seq), 42);
    CHECK(v["ok"].as_bool());
    CHECK_EQ(v["text"].as_string(), std::string("hi"));

    request(43, "{\"op\":\"boom\"}");
    v = last_reply(seq);
    CHECK(!v["ok"].as_bool(true));
    CHECK_EQ(v["error"].as_string(), std::string("it broke"));
    CHECK(v.find("half") == nullptr);

    request(44, "{\"op\":\"nope\"}");
    v = last_reply(seq);
    CHECK(v["error"].as_string().find("unknown op") != std::string::npos);

    request(45, "[1,2]");
    v = last_reply(seq);
    CHECK(v["error"].as_string().find("no op") != std::string::npos);

    // Replies and events are not requests: ignored.
    std::string f;
    nerf_link::frame_encode(nerf_link::FrameType::Reply, 9, pack(json("{\"op\":\"echo\"}")), f);
    const size_t before = sent.size();
    s.feed(u8(f), f.size());
    CHECK_EQ(sent.size(), before);
    CHECK_EQ(s.stats().requests, 4u);
    CHECK_EQ(s.stats().errors, 3u);

    s.event("input", [](nerf_link::Reply& r) { r.key("src").str("trigger"); });
    Value ev;
    nerf_link::FrameReader er([&](nerf_link::FrameType t, uint8_t, const uint8_t* b, size_t n) {
        CHECK(t == nerf_link::FrameType::Event);
        CHECK(nerf_link::msgpack_decode(b, n, ev));
    });
    er.feed(u8(sent.back()), sent.back().size());
    CHECK_EQ(ev["ev"].as_string(), std::string("input"));
    CHECK_EQ(ev["src"].as_string(), std::string("trigger"));
}

// link_vectors.json: {"vectors": [{"name", "json", "seq", "msgpack", "frame", "type"}]}. type 1 (a request) when left
// out, 3 for an event.
TEST(link_shared_vectors) {
    std::ifstream f(LINK_VECTORS);
    CHECK(f.good());
    if (!f.good()) return;
    std::stringstream ss;
    ss << f.rdbuf();
    Value doc;
    engine::ParseError pe;
    CHECK(engine::parse_json(ss.str(), doc, &pe));
    int n = 0;
    for (const auto& vec : doc["vectors"].items()) {
        ++n;
        Value v;
        CHECK(engine::parse_json(vec["json"].as_string(), v));
        const std::string mp = pack(v);
        CHECK_EQ(hex(mp), vec["msgpack"].as_string());
        std::string frame;
        const auto type = static_cast<nerf_link::FrameType>(static_cast<int>(vec["type"].as_number(1)));
        nerf_link::frame_encode(type, static_cast<uint8_t>(vec["seq"].as_number()), mp, frame);
        CHECK_EQ(hex(frame), vec["frame"].as_string());
    }
    CHECK(n >= 4);
}

TEST(link_sense_percent_and_changes) {
    CHECK_EQ(nerf_link::battery_percent(0), 0);
    CHECK_EQ(nerf_link::battery_percent(3300), 0);
    CHECK_EQ(nerf_link::battery_percent(3880), 68);
    CHECK_EQ(nerf_link::battery_percent(4150), 100);
    CHECK_EQ(nerf_link::battery_percent(4300), 100);

    nerf_link::SenseTracker tr;
    nerf_link::SenseState s;
    s.mv = 3900;
    CHECK(tr.update(s, 0));    // the first always sends
    CHECK(!tr.update(s, 10));  // nothing changed
    s.trigger = true;
    CHECK(tr.update(s, 20));   // a button: at once
    s.trigger = false;
    CHECK(tr.update(s, 40));   // and its release, 20 ms later
    s.side = true;
    CHECK(tr.update(s, 50));
    s.usb = true;
    CHECK(tr.update(s, 60));
    s.charge = "charging";
    CHECK(tr.update(s, 70));
    s.mv = 3905;
    CHECK(!tr.update(s, 2000));  // under 10 mV: no
    s.mv = 3912;
    CHECK(tr.update(s, 2000));   // 12 mV since the last send, over a second later
    s.mv = 3930;
    CHECK(!tr.update(s, 2500));  // moved, but within a second of the last send
    CHECK(tr.update(s, 3000));
    tr.reset();
    CHECK(tr.update(s, 3010));   // reset: the next one sends
}

// The event as Server::event and write_sense build it is the shared vector's bytes ("sense_event").
TEST(link_sense_event_matches_vector) {
    std::vector<std::string> sent;
    nerf_link::Server srv([&](const std::string& bytes) { sent.push_back(bytes); });
    nerf_link::SenseState s;
    s.trigger = true;
    s.side = false;
    s.mv = 3880;
    s.usb = true;
    s.charge = "charging";
    srv.event("sense", [&](nerf_link::Reply& r) { nerf_link::write_sense(r, s, 123456); });
    CHECK_EQ(sent.size(), static_cast<size_t>(1));
    std::ifstream f(LINK_VECTORS);
    std::stringstream ss;
    ss << f.rdbuf();
    Value doc;
    CHECK(engine::parse_json(ss.str(), doc));
    bool found = false;
    for (const auto& vec : doc["vectors"].items()) {
        if (vec["name"].as_string() != "sense_event") continue;
        found = true;
        CHECK_EQ(hex(sent.empty() ? std::string() : sent[0]), vec["frame"].as_string());
    }
    CHECK(found);
}
