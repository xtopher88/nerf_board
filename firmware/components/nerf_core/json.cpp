#include "nerf_core/json.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>

namespace hwtest {

void json_escape(std::string& out, const char* s) {
    out += '"';
    for (const char* p = s ? s : ""; *p; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
}

void JsonWriter::sep() {
    if (after_key_) {
        after_key_ = false;
        return;
    }
    if (need_comma_) out_ += ',';
}

JsonWriter& JsonWriter::begin_object() {
    sep();
    out_ += '{';
    need_comma_ = false;
    return *this;
}

JsonWriter& JsonWriter::end_object() {
    out_ += '}';
    need_comma_ = true;
    return *this;
}

JsonWriter& JsonWriter::begin_array() {
    sep();
    out_ += '[';
    need_comma_ = false;
    return *this;
}

JsonWriter& JsonWriter::end_array() {
    out_ += ']';
    need_comma_ = true;
    return *this;
}

JsonWriter& JsonWriter::key(const char* k) {
    sep();
    json_escape(out_, k);
    out_ += ':';
    after_key_ = true;
    return *this;
}

JsonWriter& JsonWriter::str(const char* v) {
    sep();
    json_escape(out_, v);
    need_comma_ = true;
    return *this;
}

JsonWriter& JsonWriter::num(int64_t v) {
    sep();
    char buf[24];
    snprintf(buf, sizeof buf, "%" PRId64, v);
    out_ += buf;
    need_comma_ = true;
    return *this;
}

JsonWriter& JsonWriter::num(double v, int decimals) {
    if (!std::isfinite(v)) return null();
    sep();
    char buf[32];
    snprintf(buf, sizeof buf, "%.*f", decimals, v);
    out_ += buf;
    need_comma_ = true;
    return *this;
}

JsonWriter& JsonWriter::boolean(bool v) {
    sep();
    out_ += v ? "true" : "false";
    need_comma_ = true;
    return *this;
}

JsonWriter& JsonWriter::null() {
    sep();
    out_ += "null";
    need_comma_ = true;
    return *this;
}

JsonWriter& JsonWriter::raw(const char* json) {
    sep();
    out_ += json;
    need_comma_ = true;
    return *this;
}

}  // namespace hwtest
