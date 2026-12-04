// A small streaming JSON writer for status and HTTP replies. Commas and escaping are handled; nesting is the caller's.
//
//   std::string s; hwtest::JsonWriter w(s);
//   w.begin_object().kv("volts", 3.91, 3).kv("charging", true).end_object();
#pragma once

#include <cstdint>
#include <string>

namespace hwtest {

class JsonWriter {
public:
    explicit JsonWriter(std::string& out) : out_(out) {}

    JsonWriter& begin_object();
    JsonWriter& end_object();
    JsonWriter& begin_array();
    JsonWriter& end_array();
    JsonWriter& key(const char* k);

    JsonWriter& str(const char* v);
    JsonWriter& num(int64_t v);
    JsonWriter& num(double v, int decimals = 3);
    JsonWriter& boolean(bool v);
    JsonWriter& null();
    JsonWriter& raw(const char* json);  // an already-encoded JSON value

    // key + value
    JsonWriter& kv(const char* k, const char* v) { return key(k).str(v); }
    JsonWriter& kv(const char* k, bool v) { return key(k).boolean(v); }
    JsonWriter& kv(const char* k, int v) { return key(k).num(static_cast<int64_t>(v)); }
    JsonWriter& kv(const char* k, unsigned v) { return key(k).num(static_cast<int64_t>(v)); }
    JsonWriter& kv(const char* k, long v) { return key(k).num(static_cast<int64_t>(v)); }
    JsonWriter& kv(const char* k, unsigned long v) { return key(k).num(static_cast<int64_t>(v)); }
    JsonWriter& kv(const char* k, long long v) { return key(k).num(static_cast<int64_t>(v)); }
    JsonWriter& kv(const char* k, unsigned long long v) { return key(k).num(static_cast<int64_t>(v)); }
    JsonWriter& kv(const char* k, double v, int decimals = 3) { return key(k).num(v, decimals); }

    std::string& out() { return out_; }

private:
    void sep();
    std::string& out_;
    bool need_comma_ = false;
    bool after_key_ = false;
};

// Appends s to out as a quoted, escaped JSON string.
void json_escape(std::string& out, const char* s);

}  // namespace hwtest
