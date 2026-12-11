// A small JSON document: parse (with // and /* */ comments), read and write.
//
// Profiles and config.json are edited by hand, so a parse error reports its line and column. Trailing commas are not
// accepted (most other JSON tools reject them too). Objects keep their keys in file order.
//
// Plain C++17, no ESP-IDF: it builds on the board, in the host tests and in the web page (WebAssembly).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace engine {

class Value {
public:
    enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };
    using Member = std::pair<std::string, Value>;

    Value() = default;
    static Value boolean(bool b);
    static Value number(double n);
    static Value string(std::string s);
    static Value array();
    static Value object();

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    // The value, or def if it is another type.
    bool as_bool(bool def = false) const { return type_ == Type::Bool ? bool_ : def; }
    double as_number(double def = 0.0) const { return type_ == Type::Number ? num_ : def; }
    const std::string& as_string() const;  // empty unless a string
    const std::vector<Value>& items() const;     // empty unless an array
    const std::vector<Member>& members() const;  // empty unless an object

    // Object member by key, or nullptr if absent (or this is not an object).
    const Value* find(const char* key) const;
    // Object member by key, or a null value.
    const Value& operator[](const char* key) const;

    // Building.
    Value& push(Value v);                         // array
    Value& set(const std::string& key, Value v);  // object: replaces an existing key

    // Line (1-based) where this value starts in the parsed text; 0 if built in code.
    int line() const { return line_; }

    // Short name of the type, for messages: "a number", "a list" and so on.
    const char* type_name() const;

private:
    friend class Parser;
    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0.0;
    int line_ = 0;
    std::string str_;
    std::vector<Value> arr_;
    std::vector<Member> obj_;
};

struct ParseError {
    int line = 0;
    int col = 0;
    std::string msg;
    std::string to_string() const;  // "line 3, column 7: expected ','"
};

// Parses text into out. Returns false and fills err (if given) on a syntax error. Nesting deeper than 64 is an error.
bool parse_json(const std::string& text, Value& out, ParseError* err = nullptr);

// Writes v as JSON. pretty: two-space indent and a newline at the end.
void write_json(const Value& v, std::string& out, bool pretty = false);
// Appends s as a quoted, escaped JSON string.
void write_json_string(const std::string& s, std::string& out);

}  // namespace engine
