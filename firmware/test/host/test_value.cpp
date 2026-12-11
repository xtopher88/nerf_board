// JSON reading and writing (engine/value.h).
#include "check.h"
#include "engine/value.h"

using engine::ParseError;
using engine::Value;

TEST(json_reads_values_and_comments) {
    Value v;
    ParseError e;
    const char* text = R"(// a profile
{
  "name": "Rifle", /* block
  comment */ "n": -12.5e1, "ok": true, "none": null,
  "list": [1, 2, "three"], "nested": { "a": { "b": [] } }
})";
    CHECK(engine::parse_json(text, v, &e));
    CHECK_EQ(v["name"].as_string(), std::string("Rifle"));
    CHECK_NEAR(v["n"].as_number(), -125.0, 1e-9);
    CHECK(v["ok"].as_bool());
    CHECK(v["none"].is_null());
    CHECK_EQ(v["list"].items().size(), static_cast<size_t>(3));
    CHECK_EQ(v["list"].items()[2].as_string(), std::string("three"));
    CHECK(v["nested"]["a"]["b"].is_array());
    CHECK(v["missing"].is_null());
    CHECK_EQ(v["list"].line(), 5);
}

TEST(json_keeps_key_order) {
    Value v;
    CHECK(engine::parse_json(R"({"z":1,"a":2,"m":3})", v));
    CHECK_EQ(v.members()[0].first, std::string("z"));
    CHECK_EQ(v.members()[2].first, std::string("m"));
}

TEST(json_errors_give_line_and_column) {
    Value v;
    ParseError e;
    CHECK(!engine::parse_json("{\n  \"a\": 1,\n  \"b\": 2,\n}", v, &e));
    CHECK_EQ(e.line, 4);
    CHECK(e.msg.find("comma") != std::string::npos);

    CHECK(!engine::parse_json("{\n  \"a\": [1, 2\n}", v, &e));
    CHECK_EQ(e.line, 3);

    CHECK(!engine::parse_json("{ 'a': 1 }", v, &e));
    CHECK(e.msg.find("double quotes") != std::string::npos);

    CHECK(!engine::parse_json("{ \"a\": 1 } x", v, &e));
    CHECK(!engine::parse_json("{ \"a\": 01 }", v, &e));
    CHECK(!engine::parse_json("/* open", v, &e));
    CHECK(!engine::parse_json("", v, &e));
}

TEST(json_strings_and_unicode) {
    Value v;
    CHECK(engine::parse_json(R"(["a\"b\\c\n", "é€", "😀"])", v));
    CHECK_EQ(v.items()[0].as_string(), std::string("a\"b\\c\n"));
    CHECK_EQ(v.items()[1].as_string(), std::string("\xC3\xA9\xE2\x82\xAC"));
    CHECK_EQ(v.items()[2].as_string(), std::string("\xF0\x9F\x98\x80"));
}

TEST(json_byte_order_mark) {
    Value v;
    CHECK(engine::parse_json("\xEF\xBB\xBF{\"a\": 1}", v));
    CHECK_NEAR(v["a"].as_number(), 1, 0);
}

TEST(json_round_trip) {
    Value v;
    const std::string text = R"({"a":[1,2.5,"x\ty"],"b":{"c":null,"d":false}})";
    CHECK(engine::parse_json(text, v));
    std::string out;
    engine::write_json(v, out);
    CHECK_EQ(out, text);
    std::string pretty;
    engine::write_json(v, pretty, true);
    Value back;
    CHECK(engine::parse_json(pretty, back));
    std::string again;
    engine::write_json(back, again);
    CHECK_EQ(again, text);
}

TEST(json_deep_nesting_is_refused) {
    std::string s(100, '[');
    s += std::string(100, ']');
    Value v;
    ParseError e;
    CHECK(!engine::parse_json(s, v, &e));
}
