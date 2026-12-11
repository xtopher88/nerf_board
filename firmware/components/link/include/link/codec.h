// The config protocol's byte-level pieces (firmware-plan.md section 10): COBS, CRC-16, CRC-32, MessagePack and frames.
//
//   frame on the wire:  COBS( [type:1][seq:1][MessagePack body][crc16:2, big-endian] ) 0x00
//
// type 1 request, 2 reply, 3 event. The CRC is CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) over type, seq and body.
// The body is one MessagePack map. web/link.js and tools/nerf_link.py implement the same format; the shared test
// vectors are in firmware/test/host/link_vectors.json.
//
// Plain C++17, no ESP-IDF: it builds on the board and in the host tests.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "engine/value.h"

namespace nerf_link {

// ---- checksums ----

// CRC-16/CCITT-FALSE. Check value for "123456789": 0x29B1.
uint16_t crc16(const uint8_t* p, size_t n, uint16_t crc = 0xFFFF);
// CRC-32 (IEEE, as zlib). Check value for "123456789": 0xCBF43926. Pass the previous result to continue.
uint32_t crc32(const uint8_t* p, size_t n, uint32_t crc = 0);

// ---- COBS ----

// Appends the COBS encoding of p[0..n) to out (no trailing 0x00).
void cobs_encode(const uint8_t* p, size_t n, std::string& out);
// Decodes p[0..n) (no 0x00 in it) into out. False if it is not valid COBS.
bool cobs_decode(const uint8_t* p, size_t n, std::string& out);

// ---- MessagePack ----

// Writes MessagePack into a string. The caller gives the count of each array and map before its items.
class Writer {
public:
    explicit Writer(std::string& out) : out_(out) {}
    Writer& nil();
    Writer& boolean(bool b);
    Writer& integer(int64_t v);
    Writer& number(double v);  // an integer if it is one (and fits), else float64
    Writer& str(const char* s);
    Writer& str(const char* s, size_t n);
    Writer& str(const std::string& s) { return str(s.data(), s.size()); }
    Writer& bin(const void* p, size_t n);
    Writer& array(uint32_t n);
    Writer& map(uint32_t n);
    // A whole Value: objects become maps, strings become str.
    Writer& value(const engine::Value& v);
    std::string& out() { return out_; }

private:
    void be(uint64_t v, int bytes);
    std::string& out_;
};

// Reads one MessagePack value that fills p[0..n) exactly. Integers and floats become numbers; str and bin both become
// strings (a bin's bytes are kept as they are); map keys must be strings. Ext types and nesting deeper than 32 are
// errors. On failure returns false and sets err.
bool msgpack_decode(const uint8_t* p, size_t n, engine::Value& out, std::string* err = nullptr);

// ---- frames ----

enum class FrameType : uint8_t { Request = 1, Reply = 2, Event = 3 };

// The largest frame before COBS: type, seq, body and CRC.
constexpr size_t kMaxFrame = 8192;

// Appends a whole frame, ending in 0x00, to out.
void frame_encode(FrameType type, uint8_t seq, const std::string& body, std::string& out);

// Splits a byte stream into frames at 0x00, checks each one and calls on_frame. Bytes may arrive in any pieces.
class FrameReader {
public:
    using OnFrame = std::function<void(FrameType type, uint8_t seq, const uint8_t* body, size_t len)>;
    enum class Error : uint8_t { TooLong, BadCobs, TooShort, BadCrc };
    using OnError = std::function<void(Error e)>;

    FrameReader(OnFrame on_frame, OnError on_error = nullptr, size_t max_frame = kMaxFrame);
    void feed(const uint8_t* p, size_t n);
    void reset();  // drop a part frame (the link went away)

private:
    void end_frame();
    OnFrame on_frame_;
    OnError on_error_;
    size_t max_encoded_;
    std::string buf_;
    std::string dec_;
    bool overflow_ = false;
};

const char* to_string(FrameReader::Error e);

}  // namespace nerf_link
