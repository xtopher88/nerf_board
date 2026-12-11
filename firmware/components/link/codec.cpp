// COBS, CRC-16, CRC-32, MessagePack and frames. See include/link/codec.h.
#include "link/codec.h"

#include <cmath>
#include <cstring>

namespace nerf_link {

// ---- checksums ----

uint16_t crc16(const uint8_t* p, size_t n, uint16_t crc) {
    for (size_t i = 0; i < n; ++i) {
        crc ^= static_cast<uint16_t>(p[i]) << 8;
        for (int b = 0; b < 8; ++b) crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021) : static_cast<uint16_t>(crc << 1);
    }
    return crc;
}

uint32_t crc32(const uint8_t* p, size_t n, uint32_t crc) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// ---- COBS ----

void cobs_encode(const uint8_t* p, size_t n, std::string& out) {
    size_t code_at = out.size();
    out.push_back(0);
    uint8_t code = 1;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] == 0) {
            out[code_at] = static_cast<char>(code);
            code_at = out.size();
            out.push_back(0);
            code = 1;
            continue;
        }
        out.push_back(static_cast<char>(p[i]));
        if (++code == 0xFF) {
            out[code_at] = static_cast<char>(code);
            code_at = out.size();
            out.push_back(0);
            code = 1;
        }
    }
    out[code_at] = static_cast<char>(code);
}

bool cobs_decode(const uint8_t* p, size_t n, std::string& out) {
    size_t i = 0;
    while (i < n) {
        const uint8_t code = p[i++];
        if (code == 0) return false;
        for (uint8_t k = 1; k < code; ++k) {
            if (i >= n || p[i] == 0) return false;
            out.push_back(static_cast<char>(p[i++]));
        }
        if (code != 0xFF && i < n) out.push_back(0);
    }
    return true;
}

// ---- MessagePack writer ----

void Writer::be(uint64_t v, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) out_.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

Writer& Writer::nil() {
    out_.push_back(static_cast<char>(0xC0));
    return *this;
}

Writer& Writer::boolean(bool b) {
    out_.push_back(static_cast<char>(b ? 0xC3 : 0xC2));
    return *this;
}

Writer& Writer::integer(int64_t v) {
    if (v >= 0) {
        if (v < 128) {
            out_.push_back(static_cast<char>(v));
        } else if (v <= 0xFF) {
            out_.push_back(static_cast<char>(0xCC));
            be(static_cast<uint64_t>(v), 1);
        } else if (v <= 0xFFFF) {
            out_.push_back(static_cast<char>(0xCD));
            be(static_cast<uint64_t>(v), 2);
        } else if (v <= 0xFFFFFFFFLL) {
            out_.push_back(static_cast<char>(0xCE));
            be(static_cast<uint64_t>(v), 4);
        } else {
            out_.push_back(static_cast<char>(0xCF));
            be(static_cast<uint64_t>(v), 8);
        }
    } else if (v >= -32) {
        out_.push_back(static_cast<char>(static_cast<int8_t>(v)));
    } else if (v >= -128) {
        out_.push_back(static_cast<char>(0xD0));
        be(static_cast<uint64_t>(v), 1);
    } else if (v >= -32768) {
        out_.push_back(static_cast<char>(0xD1));
        be(static_cast<uint64_t>(v), 2);
    } else if (v >= -2147483648LL) {
        out_.push_back(static_cast<char>(0xD2));
        be(static_cast<uint64_t>(v), 4);
    } else {
        out_.push_back(static_cast<char>(0xD3));
        be(static_cast<uint64_t>(v), 8);
    }
    return *this;
}

Writer& Writer::number(double v) {
    // Integers within +-2^53 go as integers, so 12 is 0x0C on every side (JavaScript numbers are doubles).
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) <= 9007199254740992.0)
        return integer(static_cast<int64_t>(v));
    uint64_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    out_.push_back(static_cast<char>(0xCB));
    be(bits, 8);
    return *this;
}

Writer& Writer::str(const char* s) { return str(s, std::strlen(s)); }

Writer& Writer::str(const char* s, size_t n) {
    if (n < 32) {
        out_.push_back(static_cast<char>(0xA0 | n));
    } else if (n <= 0xFF) {
        out_.push_back(static_cast<char>(0xD9));
        be(n, 1);
    } else if (n <= 0xFFFF) {
        out_.push_back(static_cast<char>(0xDA));
        be(n, 2);
    } else {
        out_.push_back(static_cast<char>(0xDB));
        be(n, 4);
    }
    out_.append(s, n);
    return *this;
}

Writer& Writer::bin(const void* p, size_t n) {
    if (n <= 0xFF) {
        out_.push_back(static_cast<char>(0xC4));
        be(n, 1);
    } else if (n <= 0xFFFF) {
        out_.push_back(static_cast<char>(0xC5));
        be(n, 2);
    } else {
        out_.push_back(static_cast<char>(0xC6));
        be(n, 4);
    }
    out_.append(static_cast<const char*>(p), n);
    return *this;
}

Writer& Writer::array(uint32_t n) {
    if (n < 16) {
        out_.push_back(static_cast<char>(0x90 | n));
    } else if (n <= 0xFFFF) {
        out_.push_back(static_cast<char>(0xDC));
        be(n, 2);
    } else {
        out_.push_back(static_cast<char>(0xDD));
        be(n, 4);
    }
    return *this;
}

Writer& Writer::map(uint32_t n) {
    if (n < 16) {
        out_.push_back(static_cast<char>(0x80 | n));
    } else if (n <= 0xFFFF) {
        out_.push_back(static_cast<char>(0xDE));
        be(n, 2);
    } else {
        out_.push_back(static_cast<char>(0xDF));
        be(n, 4);
    }
    return *this;
}

Writer& Writer::value(const engine::Value& v) {
    using T = engine::Value::Type;
    switch (v.type()) {
        case T::Null: return nil();
        case T::Bool: return boolean(v.as_bool());
        case T::Number: return number(v.as_number());
        case T::String: return str(v.as_string());
        case T::Array:
            array(static_cast<uint32_t>(v.items().size()));
            for (const auto& it : v.items()) value(it);
            return *this;
        case T::Object:
            map(static_cast<uint32_t>(v.members().size()));
            for (const auto& m : v.members()) {
                str(m.first);
                value(m.second);
            }
            return *this;
    }
    return nil();
}

// ---- MessagePack reader ----

namespace {

class Reader {
public:
    Reader(const uint8_t* p, size_t n) : p_(p), n_(n) {}

    bool read(engine::Value& out, int depth) {
        if (depth > 32) return fail("nested too deep");
        uint8_t t;
        if (!byte(t)) return false;
        if (t <= 0x7F) return set(out, engine::Value::number(t));
        if (t >= 0xE0) return set(out, engine::Value::number(static_cast<int8_t>(t)));
        if ((t & 0xF0) == 0x80) return read_map(out, t & 0x0F, depth);
        if ((t & 0xF0) == 0x90) return read_array(out, t & 0x0F, depth);
        if ((t & 0xE0) == 0xA0) return read_str(out, t & 0x1F);
        uint64_t u;
        switch (t) {
            case 0xC0: out = engine::Value(); return true;
            case 0xC2: return set(out, engine::Value::boolean(false));
            case 0xC3: return set(out, engine::Value::boolean(true));
            case 0xC4: return uint(1, u) && read_str(out, u);
            case 0xC5: return uint(2, u) && read_str(out, u);
            case 0xC6: return uint(4, u) && read_str(out, u);
            case 0xCA: {
                if (!uint(4, u)) return false;
                uint32_t b = static_cast<uint32_t>(u);
                float f;
                std::memcpy(&f, &b, sizeof f);
                return set(out, engine::Value::number(f));
            }
            case 0xCB: {
                if (!uint(8, u)) return false;
                double d;
                std::memcpy(&d, &u, sizeof d);
                return set(out, engine::Value::number(d));
            }
            case 0xCC: return uint(1, u) && set(out, engine::Value::number(static_cast<double>(u)));
            case 0xCD: return uint(2, u) && set(out, engine::Value::number(static_cast<double>(u)));
            case 0xCE: return uint(4, u) && set(out, engine::Value::number(static_cast<double>(u)));
            case 0xCF: return uint(8, u) && set(out, engine::Value::number(static_cast<double>(u)));
            case 0xD0: return uint(1, u) && set(out, engine::Value::number(static_cast<int8_t>(u)));
            case 0xD1: return uint(2, u) && set(out, engine::Value::number(static_cast<int16_t>(u)));
            case 0xD2: return uint(4, u) && set(out, engine::Value::number(static_cast<int32_t>(u)));
            case 0xD3: return uint(8, u) && set(out, engine::Value::number(static_cast<double>(static_cast<int64_t>(u))));
            case 0xD9: return uint(1, u) && read_str(out, u);
            case 0xDA: return uint(2, u) && read_str(out, u);
            case 0xDB: return uint(4, u) && read_str(out, u);
            case 0xDC: return uint(2, u) && read_array(out, u, depth);
            case 0xDD: return uint(4, u) && read_array(out, u, depth);
            case 0xDE: return uint(2, u) && read_map(out, u, depth);
            case 0xDF: return uint(4, u) && read_map(out, u, depth);
            default: return fail("unsupported MessagePack type");
        }
    }

    bool done() const { return i_ == n_; }
    std::string err;

private:
    bool fail(const char* m) {
        if (err.empty()) err = m;
        return false;
    }
    static bool set(engine::Value& out, engine::Value v) {
        out = std::move(v);
        return true;
    }
    bool byte(uint8_t& b) {
        if (i_ >= n_) return fail("ends early");
        b = p_[i_++];
        return true;
    }
    bool uint(int bytes, uint64_t& v) {
        if (n_ - i_ < static_cast<size_t>(bytes)) return fail("ends early");
        v = 0;
        for (int k = 0; k < bytes; ++k) v = (v << 8) | p_[i_++];
        return true;
    }
    bool read_str(engine::Value& out, uint64_t len) {
        if (n_ - i_ < len) return fail("ends early");
        out = engine::Value::string(std::string(reinterpret_cast<const char*>(p_ + i_), static_cast<size_t>(len)));
        i_ += static_cast<size_t>(len);
        return true;
    }
    bool read_array(engine::Value& out, uint64_t count, int depth) {
        if (count > n_ - i_) return fail("ends early");  // each item takes at least one byte
        out = engine::Value::array();
        for (uint64_t k = 0; k < count; ++k) {
            engine::Value item;
            if (!read(item, depth + 1)) return false;
            out.push(std::move(item));
        }
        return true;
    }
    bool read_map(engine::Value& out, uint64_t count, int depth) {
        if (count > (n_ - i_) / 2) return fail("ends early");
        out = engine::Value::object();
        for (uint64_t k = 0; k < count; ++k) {
            engine::Value key, val;
            if (!read(key, depth + 1)) return false;
            if (!key.is_string()) return fail("map key is not a string");
            if (!read(val, depth + 1)) return false;
            out.set(key.as_string(), std::move(val));
        }
        return true;
    }

    const uint8_t* p_;
    size_t n_;
    size_t i_ = 0;
};

}  // namespace

bool msgpack_decode(const uint8_t* p, size_t n, engine::Value& out, std::string* err) {
    Reader r(p, n);
    engine::Value v;
    bool ok = r.read(v, 0);
    if (ok && !r.done()) {
        ok = false;
        r.err = "extra bytes after the value";
    }
    if (!ok) {
        if (err) *err = r.err;
        return false;
    }
    out = std::move(v);
    return true;
}

// ---- frames ----

void frame_encode(FrameType type, uint8_t seq, const std::string& body, std::string& out) {
    std::string raw;
    raw.reserve(body.size() + 4);
    raw.push_back(static_cast<char>(type));
    raw.push_back(static_cast<char>(seq));
    raw += body;
    const uint16_t crc = crc16(reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
    raw.push_back(static_cast<char>(crc >> 8));
    raw.push_back(static_cast<char>(crc & 0xFF));
    cobs_encode(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), out);
    out.push_back(0);
}

FrameReader::FrameReader(OnFrame on_frame, OnError on_error, size_t max_frame)
    : on_frame_(std::move(on_frame)), on_error_(std::move(on_error)), max_encoded_(max_frame + max_frame / 254 + 2) {}

void FrameReader::reset() {
    buf_.clear();
    overflow_ = false;
}

void FrameReader::feed(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (p[i] == 0) {
            end_frame();
            continue;
        }
        if (overflow_) continue;
        if (buf_.size() >= max_encoded_) {
            overflow_ = true;
            buf_.clear();
            if (on_error_) on_error_(Error::TooLong);
            continue;
        }
        buf_.push_back(static_cast<char>(p[i]));
    }
}

void FrameReader::end_frame() {
    if (overflow_) {
        overflow_ = false;
        return;
    }
    if (buf_.empty()) return;  // 0x00 between frames, or a sender flushing a part frame
    dec_.clear();
    const bool cobs_ok = cobs_decode(reinterpret_cast<const uint8_t*>(buf_.data()), buf_.size(), dec_);
    buf_.clear();
    if (!cobs_ok) {
        if (on_error_) on_error_(Error::BadCobs);
        return;
    }
    if (dec_.size() < 4) {
        if (on_error_) on_error_(Error::TooShort);
        return;
    }
    const auto* d = reinterpret_cast<const uint8_t*>(dec_.data());
    const size_t n = dec_.size();
    const uint16_t want = static_cast<uint16_t>((d[n - 2] << 8) | d[n - 1]);
    if (crc16(d, n - 2) != want) {
        if (on_error_) on_error_(Error::BadCrc);
        return;
    }
    on_frame_(static_cast<FrameType>(d[0]), d[1], d + 2, n - 4);
}

const char* to_string(FrameReader::Error e) {
    switch (e) {
        case FrameReader::Error::TooLong: return "too long";
        case FrameReader::Error::BadCobs: return "bad COBS";
        case FrameReader::Error::TooShort: return "too short";
        case FrameReader::Error::BadCrc: return "bad CRC";
    }
    return "?";
}

}  // namespace nerf_link
