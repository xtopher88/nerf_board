#include "engine/value.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace engine {

namespace {
const std::string kEmptyString;
const std::vector<Value> kEmptyArray;
const std::vector<Value::Member> kEmptyObject;
const Value kNull;
}  // namespace

Value Value::boolean(bool b) {
    Value v;
    v.type_ = Type::Bool;
    v.bool_ = b;
    return v;
}

Value Value::number(double n) {
    Value v;
    v.type_ = Type::Number;
    v.num_ = n;
    return v;
}

Value Value::string(std::string s) {
    Value v;
    v.type_ = Type::String;
    v.str_ = std::move(s);
    return v;
}

Value Value::array() {
    Value v;
    v.type_ = Type::Array;
    return v;
}

Value Value::object() {
    Value v;
    v.type_ = Type::Object;
    return v;
}

const std::string& Value::as_string() const { return type_ == Type::String ? str_ : kEmptyString; }
const std::vector<Value>& Value::items() const { return type_ == Type::Array ? arr_ : kEmptyArray; }
const std::vector<Value::Member>& Value::members() const { return type_ == Type::Object ? obj_ : kEmptyObject; }

const Value* Value::find(const char* key) const {
    if (type_ != Type::Object) return nullptr;
    for (const auto& m : obj_)
        if (m.first == key) return &m.second;
    return nullptr;
}

const Value& Value::operator[](const char* key) const {
    const Value* v = find(key);
    return v ? *v : kNull;
}

Value& Value::push(Value v) {
    if (type_ != Type::Array) {
        *this = array();
    }
    arr_.push_back(std::move(v));
    return arr_.back();
}

Value& Value::set(const std::string& key, Value v) {
    if (type_ != Type::Object) {
        *this = object();
    }
    for (auto& m : obj_)
        if (m.first == key) {
            m.second = std::move(v);
            return m.second;
        }
    obj_.emplace_back(key, std::move(v));
    return obj_.back().second;
}

const char* Value::type_name() const {
    switch (type_) {
        case Type::Null: return "null";
        case Type::Bool: return "true or false";
        case Type::Number: return "a number";
        case Type::String: return "text";
        case Type::Array: return "a list";
        case Type::Object: return "an object";
    }
    return "?";
}

std::string ParseError::to_string() const {
    char buf[48];
    std::snprintf(buf, sizeof buf, "line %d, column %d: ", line, col);
    return buf + msg;
}

// ---- Parser ----

class Parser {
public:
    Parser(const std::string& s, ParseError* err) : s_(s), err_(err) {}

    bool parse(Value& out) {
        skip();
        if (!value(out, 0)) return false;
        skip();
        if (failed_) return false;
        if (p_ < s_.size()) return fail("unexpected text after the end");
        return true;
    }

private:
    const std::string& s_;
    ParseError* err_;
    size_t p_ = 0;
    int line_ = 1;
    size_t line_start_ = 0;
    bool failed_ = false;

    bool fail(const std::string& msg) {
        if (!failed_ && err_) {
            err_->line = line_;
            err_->col = static_cast<int>(p_ - line_start_) + 1;
            err_->msg = msg;
        }
        failed_ = true;
        return false;
    }

    void newline_at(size_t i) {
        ++line_;
        line_start_ = i + 1;
    }

    // Whitespace and comments.
    void skip() {
        while (p_ < s_.size()) {
            char c = s_[p_];
            if (c == '\n') {
                newline_at(p_);
                ++p_;
            } else if (c == ' ' || c == '\t' || c == '\r') {
                ++p_;
            } else if (c == '/' && p_ + 1 < s_.size() && s_[p_ + 1] == '/') {
                while (p_ < s_.size() && s_[p_] != '\n') ++p_;
            } else if (c == '/' && p_ + 1 < s_.size() && s_[p_ + 1] == '*') {
                size_t q = p_ + 2;
                bool closed = false;
                while (q + 1 < s_.size()) {
                    if (s_[q] == '*' && s_[q + 1] == '/') {
                        closed = true;
                        break;
                    }
                    if (s_[q] == '\n') newline_at(q);
                    ++q;
                }
                if (!closed) {
                    fail("a /* comment is not closed");
                    p_ = s_.size();
                    return;
                }
                p_ = q + 2;
            } else if (static_cast<unsigned char>(c) == 0xEF && s_.compare(p_, 3, "\xEF\xBB\xBF") == 0 && p_ == 0) {
                p_ += 3;  // UTF-8 byte order mark, as Windows Notepad writes
                line_start_ = p_;
            } else {
                break;
            }
        }
    }

    bool value(Value& out, int depth) {
        if (failed_) return false;
        if (depth > 64) return fail("nested too deeply");
        if (p_ >= s_.size()) return fail("unexpected end of the file");
        out.line_ = line_;
        char c = s_[p_];
        if (c == '{') return object(out, depth);
        if (c == '[') return array(out, depth);
        if (c == '"') {
            out.type_ = Value::Type::String;
            return string(out.str_);
        }
        if (c == '-' || (c >= '0' && c <= '9')) return number(out);
        if (word("true")) {
            out.type_ = Value::Type::Bool;
            out.bool_ = true;
            return true;
        }
        if (word("false")) {
            out.type_ = Value::Type::Bool;
            out.bool_ = false;
            return true;
        }
        if (word("null")) {
            out.type_ = Value::Type::Null;
            return true;
        }
        if (c == '\'') return fail("use double quotes \" for text, not single quotes");
        return fail(std::string("unexpected '") + c + "'");
    }

    bool word(const char* w) {
        size_t n = std::strlen(w);
        if (s_.compare(p_, n, w) != 0) return false;
        char next = p_ + n < s_.size() ? s_[p_ + n] : ' ';
        if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z') || (next >= '0' && next <= '9') || next == '_')
            return false;
        p_ += n;
        return true;
    }

    bool object(Value& out, int depth) {
        out.type_ = Value::Type::Object;
        ++p_;  // {
        skip();
        if (p_ < s_.size() && s_[p_] == '}') {
            ++p_;
            return true;
        }
        for (;;) {
            skip();
            if (failed_) return false;
            if (p_ >= s_.size()) return fail("unexpected end of the file: an object is not closed with }");
            if (s_[p_] == '}') return fail("a comma before } is not allowed");
            if (s_[p_] != '"') return fail("expected a key in double quotes");
            std::string key;
            if (!string(key)) return false;
            skip();
            if (p_ >= s_.size() || s_[p_] != ':') return fail("expected ':' after the key \"" + key + "\"");
            ++p_;
            skip();
            Value v;
            if (!value(v, depth + 1)) return false;
            bool dup = false;
            for (auto& m : out.obj_)
                if (m.first == key) {
                    m.second = std::move(v);
                    dup = true;
                    break;
                }
            if (!dup) out.obj_.emplace_back(std::move(key), std::move(v));
            skip();
            if (p_ >= s_.size()) return fail("unexpected end of the file: an object is not closed with }");
            if (s_[p_] == ',') {
                ++p_;
                continue;
            }
            if (s_[p_] == '}') {
                ++p_;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    bool array(Value& out, int depth) {
        out.type_ = Value::Type::Array;
        ++p_;  // [
        skip();
        if (p_ < s_.size() && s_[p_] == ']') {
            ++p_;
            return true;
        }
        for (;;) {
            skip();
            if (failed_) return false;
            if (p_ >= s_.size()) return fail("unexpected end of the file: a list is not closed with ]");
            if (s_[p_] == ']') return fail("a comma before ] is not allowed");
            Value v;
            if (!value(v, depth + 1)) return false;
            out.arr_.push_back(std::move(v));
            skip();
            if (p_ >= s_.size()) return fail("unexpected end of the file: a list is not closed with ]");
            if (s_[p_] == ',') {
                ++p_;
                continue;
            }
            if (s_[p_] == ']') {
                ++p_;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    static void put_utf8(std::string& o, uint32_t cp) {
        if (cp < 0x80) {
            o += static_cast<char>(cp);
        } else if (cp < 0x800) {
            o += static_cast<char>(0xC0 | (cp >> 6));
            o += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            o += static_cast<char>(0xE0 | (cp >> 12));
            o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            o += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            o += static_cast<char>(0xF0 | (cp >> 18));
            o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            o += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(uint32_t& v) {
        if (p_ + 4 > s_.size()) return fail("\\u needs four hex digits");
        v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[p_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return fail("\\u needs four hex digits");
        }
        return true;
    }

    bool string(std::string& o) {
        ++p_;  // "
        for (;;) {
            if (p_ >= s_.size()) return fail("text is not closed with \"");
            char c = s_[p_++];
            if (c == '"') return true;
            if (c == '\n') return fail("text is not closed with \" before the end of the line");
            if (static_cast<unsigned char>(c) < 0x20) return fail("a control character in text");
            if (c != '\\') {
                o += c;
                continue;
            }
            if (p_ >= s_.size()) return fail("text is not closed with \"");
            char e = s_[p_++];
            switch (e) {
                case '"': o += '"'; break;
                case '\\': o += '\\'; break;
                case '/': o += '/'; break;
                case 'b': o += '\b'; break;
                case 'f': o += '\f'; break;
                case 'n': o += '\n'; break;
                case 'r': o += '\r'; break;
                case 't': o += '\t'; break;
                case 'u': {
                    uint32_t cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp < 0xDC00 && p_ + 1 < s_.size() && s_[p_] == '\\' && s_[p_ + 1] == 'u') {
                        p_ += 2;
                        uint32_t lo;
                        if (!hex4(lo)) return false;
                        if (lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    put_utf8(o, cp);
                    break;
                }
                default: return fail(std::string("unknown escape \\") + e);
            }
        }
    }

    bool number(Value& out) {
        size_t start = p_;
        if (s_[p_] == '-') ++p_;
        if (p_ >= s_.size() || !(s_[p_] >= '0' && s_[p_] <= '9')) return fail("expected a digit");
        if (s_[p_] == '0' && p_ + 1 < s_.size() && s_[p_ + 1] >= '0' && s_[p_ + 1] <= '9')
            return fail("a number cannot start with 0");
        while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        if (p_ < s_.size() && s_[p_] == '.') {
            ++p_;
            if (p_ >= s_.size() || !(s_[p_] >= '0' && s_[p_] <= '9')) return fail("expected a digit after '.'");
            while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        }
        if (p_ < s_.size() && (s_[p_] == 'e' || s_[p_] == 'E')) {
            ++p_;
            if (p_ < s_.size() && (s_[p_] == '+' || s_[p_] == '-')) ++p_;
            if (p_ >= s_.size() || !(s_[p_] >= '0' && s_[p_] <= '9')) return fail("expected a digit in the exponent");
            while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
        }
        out.type_ = Value::Type::Number;
        out.num_ = std::strtod(s_.substr(start, p_ - start).c_str(), nullptr);
        return true;
    }
};

bool parse_json(const std::string& text, Value& out, ParseError* err) {
    out = Value();
    Parser p(text, err);
    if (!p.parse(out)) {
        out = Value();
        return false;
    }
    return true;
}

// ---- Writer ----

void write_json_string(const std::string& s, std::string& out) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
}

namespace {

void write_number(double n, std::string& out) {
    if (!std::isfinite(n)) {
        out += "null";
        return;
    }
    char buf[32];
    if (n == std::floor(n) && std::fabs(n) < 1e15) {
        std::snprintf(buf, sizeof buf, "%.0f", n);
    } else {
        std::snprintf(buf, sizeof buf, "%.10g", n);
    }
    out += buf;
}

void indent(std::string& out, int level) {
    out += '\n';
    out.append(static_cast<size_t>(level) * 2, ' ');
}

void write(const Value& v, std::string& out, bool pretty, int level) {
    switch (v.type()) {
        case Value::Type::Null: out += "null"; break;
        case Value::Type::Bool: out += v.as_bool() ? "true" : "false"; break;
        case Value::Type::Number: write_number(v.as_number(), out); break;
        case Value::Type::String: write_json_string(v.as_string(), out); break;
        case Value::Type::Array: {
            out += '[';
            bool first = true;
            for (const auto& x : v.items()) {
                if (!first) out += ',';
                first = false;
                if (pretty) indent(out, level + 1);
                write(x, out, pretty, level + 1);
            }
            if (pretty && !v.items().empty()) indent(out, level);
            out += ']';
            break;
        }
        case Value::Type::Object: {
            out += '{';
            bool first = true;
            for (const auto& m : v.members()) {
                if (!first) out += ',';
                first = false;
                if (pretty) indent(out, level + 1);
                write_json_string(m.first, out);
                out += pretty ? ": " : ":";
                write(m.second, out, pretty, level + 1);
            }
            if (pretty && !v.members().empty()) indent(out, level);
            out += '}';
            break;
        }
    }
}

}  // namespace

void write_json(const Value& v, std::string& out, bool pretty) {
    write(v, out, pretty, 0);
    if (pretty) out += '\n';
}

}  // namespace engine
