/// @file test_json_parser.cpp
/// @brief JSON 解析器与值类型单元测试
///
/// 使用 debug::test 框架测试 json_value 的解析、序列化、访问器功能。

#include <debug/test.hpp>
#include "parser/json/json_value.h"

using namespace parser::json;

// ═══════════════════════════════════════════════════
// 构造与类型测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_value, default_is_null) {
    json_value v;
    DEBUG_EXPECT_TRUE(v.is_null());
    DEBUG_EXPECT_EQ(v.size(), 0u);
}

DEBUG_TEST(json_value, bool_construction) {
    json_value t(true);
    json_value f(false);
    DEBUG_EXPECT_TRUE(t.is_boolean());
    DEBUG_EXPECT_TRUE(t.as_bool());
    DEBUG_EXPECT_FALSE(f.as_bool());
}

DEBUG_TEST(json_value, number_construction) {
    json_value d(3.14);
    json_value i(42);
    DEBUG_EXPECT_TRUE(d.is_number());
    DEBUG_EXPECT_FLOAT_EQ(d.as_number(), 3.14, 1e-9);
    DEBUG_EXPECT_EQ(i.as_int(), 42);
}

DEBUG_TEST(json_value, string_construction) {
    json_value s1(std::string("hello"));
    json_value s2("world");
    DEBUG_EXPECT_TRUE(s1.is_string());
    DEBUG_EXPECT_STREQ(s1.as_string().c_str(), "hello");
    DEBUG_EXPECT_STREQ(s2.as_string().c_str(), "world");
}

DEBUG_TEST(json_value, array_construction) {
    json_value arr(json_value::array_type{});
    arr[0] = json_value(1);
    arr[1] = json_value(2);
    DEBUG_EXPECT_TRUE(arr.is_array());
    DEBUG_EXPECT_EQ(arr.size(), 2u);
}

DEBUG_TEST(json_value, object_construction) {
    json_value obj(json_value::object_type{});
    obj["key"] = json_value(std::string("value"));
    DEBUG_EXPECT_TRUE(obj.is_object());
    DEBUG_EXPECT_EQ(obj.size(), 1u);
}

// ═══════════════════════════════════════════════════
// operator[] 访问测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_value, object_bracket_const) {
    json_value obj(json_value::object_type{});
    obj["a"] = json_value(1);
    const json_value& ref = obj;
    DEBUG_EXPECT_TRUE(ref["a"].is_number());
    DEBUG_EXPECT_EQ(ref["a"].as_int(), 1);
    // 键不存在时返回静态 null
    DEBUG_EXPECT_TRUE(ref["missing"].is_null());
}

DEBUG_TEST(json_value, object_bracket_mutable) {
    json_value obj(json_value::object_type{});
    obj["x"] = json_value(10);
    DEBUG_EXPECT_EQ(obj["x"].as_int(), 10);
    obj["x"] = json_value(20);
    DEBUG_EXPECT_EQ(obj["x"].as_int(), 20);
}

DEBUG_TEST(json_value, array_bracket_const) {
    json_value arr(json_value::array_type{json_value(10), json_value(20)});
    const json_value& ref = arr;
    DEBUG_EXPECT_EQ(ref[0].as_int(), 10);
    DEBUG_EXPECT_EQ(ref[1].as_int(), 20);
}

DEBUG_TEST(json_value, array_bracket_out_of_range) {
    json_value arr(json_value::array_type{json_value(1)});
    const json_value& ref = arr;
    bool threw = false;
    try { ref[5]; } catch (const std::out_of_range&) { threw = true; }
    DEBUG_EXPECT_TRUE(threw);
}

DEBUG_TEST(json_value, array_bracket_auto_resize) {
    json_value arr(json_value::array_type{});
    arr[3] = json_value(99);
    DEBUG_EXPECT_EQ(arr.size(), 4u);
    DEBUG_EXPECT_EQ(arr[3].as_int(), 99);
    // 中间元素为 null
    DEBUG_EXPECT_TRUE(arr[0].is_null());
}

// ═══════════════════════════════════════════════════
// 类型不匹配异常测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_value, type_mismatch_throws) {
    json_value v(std::string("text"));
    bool threw = false;
    try { v.as_bool(); } catch (const std::runtime_error&) { threw = true; }
    DEBUG_EXPECT_TRUE(threw);

    threw = false;
    try { v.as_number(); } catch (const std::runtime_error&) { threw = true; }
    DEBUG_EXPECT_TRUE(threw);

    threw = false;
    try { v.as_array(); } catch (const std::runtime_error&) { threw = true; }
    DEBUG_EXPECT_TRUE(threw);

    threw = false;
    try { v.as_object(); } catch (const std::runtime_error&) { threw = true; }
    DEBUG_EXPECT_TRUE(threw);
}

// ═══════════════════════════════════════════════════
// 相等比较测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_value, equality) {
    json_value a(std::string("hello"));
    json_value b(std::string("hello"));
    json_value c(std::string("world"));
    DEBUG_EXPECT_TRUE(a == b);
    DEBUG_EXPECT_FALSE(a == c);
    DEBUG_EXPECT_TRUE(a != c);

    json_value n1;
    json_value n2;
    DEBUG_EXPECT_TRUE(n1 == n2);
}

// ═══════════════════════════════════════════════════
// parse() 基本类型测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_parse, null_literal) {
    auto v = json_value::parse("null");
    DEBUG_EXPECT_TRUE(v.is_null());
}

DEBUG_TEST(json_parse, true_literal) {
    auto v = json_value::parse("true");
    DEBUG_EXPECT_TRUE(v.is_boolean());
    DEBUG_EXPECT_TRUE(v.as_bool());
}

DEBUG_TEST(json_parse, false_literal) {
    auto v = json_value::parse("false");
    DEBUG_EXPECT_TRUE(v.is_boolean());
    DEBUG_EXPECT_FALSE(v.as_bool());
}

DEBUG_TEST(json_parse, integer) {
    auto v = json_value::parse("42");
    DEBUG_EXPECT_TRUE(v.is_number());
    DEBUG_EXPECT_EQ(v.as_int(), 42);
}

DEBUG_TEST(json_parse, negative_number) {
    auto v = json_value::parse("-7");
    DEBUG_EXPECT_EQ(v.as_int(), -7);
}

DEBUG_TEST(json_parse, float_number) {
    auto v = json_value::parse("3.14");
    DEBUG_EXPECT_FLOAT_EQ(v.as_number(), 3.14, 1e-9);
}

DEBUG_TEST(json_parse, exponent_number) {
    auto v = json_value::parse("1e2");
    DEBUG_EXPECT_FLOAT_EQ(v.as_number(), 100.0, 1e-9);
}

DEBUG_TEST(json_parse, negative_exponent) {
    auto v = json_value::parse("5e-1");
    DEBUG_EXPECT_FLOAT_EQ(v.as_number(), 0.5, 1e-9);
}

DEBUG_TEST(json_parse, simple_string) {
    auto v = json_value::parse("\"hello\"");
    DEBUG_EXPECT_TRUE(v.is_string());
    DEBUG_EXPECT_STREQ(v.as_string().c_str(), "hello");
}

DEBUG_TEST(json_parse, empty_string) {
    auto v = json_value::parse("\"\"");
    DEBUG_EXPECT_TRUE(v.is_string());
    DEBUG_EXPECT_STREQ(v.as_string().c_str(), "");
}

DEBUG_TEST(json_parse, string_escapes) {
    auto v = json_value::parse(R"("line1\nline2\ttab")");
    DEBUG_EXPECT_STREQ(v.as_string().c_str(), "line1\nline2\ttab");
}

DEBUG_TEST(json_parse, string_unicode_escape) {
    auto v = json_value::parse(R"("\u0041")");
    DEBUG_EXPECT_STREQ(v.as_string().c_str(), "A");
}

// ═══════════════════════════════════════════════════
// parse() 数组测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_parse, empty_array) {
    auto v = json_value::parse("[]");
    DEBUG_EXPECT_TRUE(v.is_array());
    DEBUG_EXPECT_EQ(v.size(), 0u);
}

DEBUG_TEST(json_parse, simple_array) {
    auto v = json_value::parse("[1, 2, 3]");
    DEBUG_EXPECT_TRUE(v.is_array());
    DEBUG_EXPECT_EQ(v.size(), 3u);
    DEBUG_EXPECT_EQ(v[0].as_int(), 1);
    DEBUG_EXPECT_EQ(v[1].as_int(), 2);
    DEBUG_EXPECT_EQ(v[2].as_int(), 3);
}

DEBUG_TEST(json_parse, nested_array) {
    auto v = json_value::parse("[[1, 2], [3, 4]]");
    DEBUG_EXPECT_TRUE(v.is_array());
    DEBUG_EXPECT_EQ(v.size(), 2u);
    DEBUG_EXPECT_EQ(v[0][0].as_int(), 1);
    DEBUG_EXPECT_EQ(v[1][1].as_int(), 4);
}

DEBUG_TEST(json_parse, mixed_array) {
    auto v = json_value::parse(R"([1, "two", true, null])");
    DEBUG_EXPECT_TRUE(v[0].is_number());
    DEBUG_EXPECT_TRUE(v[1].is_string());
    DEBUG_EXPECT_TRUE(v[2].is_boolean());
    DEBUG_EXPECT_TRUE(v[3].is_null());
}

// ═══════════════════════════════════════════════════
// parse() 对象测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_parse, empty_object) {
    auto v = json_value::parse("{}");
    DEBUG_EXPECT_TRUE(v.is_object());
    DEBUG_EXPECT_EQ(v.size(), 0u);
}

DEBUG_TEST(json_parse, simple_object) {
    auto v = json_value::parse(R"({"name": "test", "value": 42})");
    DEBUG_EXPECT_TRUE(v.is_object());
    DEBUG_EXPECT_STREQ(v["name"].as_string().c_str(), "test");
    DEBUG_EXPECT_EQ(v["value"].as_int(), 42);
}

DEBUG_TEST(json_parse, nested_object) {
    auto v = json_value::parse(R"({"a": {"b": {"c": 1}}})");
    DEBUG_EXPECT_EQ(v["a"]["b"]["c"].as_int(), 1);
}

DEBUG_TEST(json_parse, object_with_array) {
    auto v = json_value::parse(R"({"items": [1, 2, 3]})");
    DEBUG_EXPECT_TRUE(v["items"].is_array());
    DEBUG_EXPECT_EQ(v["items"].size(), 3u);
}

// ═══════════════════════════════════════════════════
// parse() 复杂结构测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_parse, complex_nested) {
    const char* json = R"({
        "name": "MiMo",
        "version": 2,
        "features": ["AI", "GPU"],
        "config": {
            "debug": false,
            "threshold": 0.95
        }
    })";
    auto v = json_value::parse(json);
    DEBUG_EXPECT_STREQ(v["name"].as_string().c_str(), "MiMo");
    DEBUG_EXPECT_EQ(v["version"].as_int(), 2);
    DEBUG_EXPECT_EQ(v["features"][0].as_string(), "AI");
    DEBUG_EXPECT_EQ(v["features"][1].as_string(), "GPU");
    DEBUG_EXPECT_FALSE(v["config"]["debug"].as_bool());
    DEBUG_EXPECT_FLOAT_EQ(v["config"]["threshold"].as_number(), 0.95, 1e-9);
}

DEBUG_TEST(json_parse, whitespace_handling) {
    auto v = json_value::parse("  {  \"a\"  :  1  }  ");
    DEBUG_EXPECT_EQ(v["a"].as_int(), 1);
}

// ═══════════════════════════════════════════════════
// parse() 错误处理测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_parse, invalid_input_throws) {
    bool threw = false;
    try { json_value::parse("{invalid}"); } catch (const std::runtime_error&) { threw = true; }
    DEBUG_EXPECT_TRUE(threw);
}

DEBUG_TEST(json_parse, unclosed_array_throws) {
    bool threw = false;
    try { json_value::parse("[1, 2"); } catch (const std::runtime_error&) { threw = true; }
    DEBUG_EXPECT_TRUE(threw);
}

DEBUG_TEST(json_parse, unclosed_string_throws) {
    bool threw = false;
    try { json_value::parse("\"hello"); } catch (const std::runtime_error&) { threw = true; }
    DEBUG_EXPECT_TRUE(threw);
}

// ═══════════════════════════════════════════════════
// serialize() 测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_serialize, null_literal) {
    DEBUG_EXPECT_STREQ(json_value().serialize().c_str(), "null");
}

DEBUG_TEST(json_serialize, bool_values) {
    DEBUG_EXPECT_STREQ(json_value(true).serialize().c_str(), "true");
    DEBUG_EXPECT_STREQ(json_value(false).serialize().c_str(), "false");
}

DEBUG_TEST(json_serialize, number_values) {
    DEBUG_EXPECT_STREQ(json_value(42).serialize().c_str(), "42");
    DEBUG_EXPECT_STREQ(json_value(3.14).serialize().c_str(), "3.14");
}

DEBUG_TEST(json_serialize, string_value) {
    json_value s(std::string("hello"));
    DEBUG_EXPECT_STREQ(s.serialize().c_str(), "\"hello\"");
}

DEBUG_TEST(json_serialize, string_with_escapes) {
    json_value s(std::string("line\nwith\ttabs"));
    std::string out = s.serialize();
    DEBUG_EXPECT_TRUE(out.find("\\n") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("\\t") != std::string::npos);
}

DEBUG_TEST(json_serialize, array) {
    json_value arr(json_value::array_type{json_value(1), json_value(2), json_value(3)});
    DEBUG_EXPECT_STREQ(arr.serialize().c_str(), "[1,2,3]");
}

DEBUG_TEST(json_serialize, empty_array) {
    json_value arr(json_value::array_type{});
    DEBUG_EXPECT_STREQ(arr.serialize().c_str(), "[]");
}

DEBUG_TEST(json_serialize, object) {
    json_value obj(json_value::object_type{});
    obj["a"] = json_value(1);
    std::string out = obj.serialize();
    DEBUG_EXPECT_TRUE(out.find("\"a\":1") != std::string::npos);
}

DEBUG_TEST(json_serialize, empty_object) {
    json_value obj(json_value::object_type{});
    DEBUG_EXPECT_STREQ(obj.serialize().c_str(), "{}");
}

// ═══════════════════════════════════════════════════
// 序列化往返测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_roundtrip, simple_object) {
    const char* json = R"({"name":"test","value":42,"flag":true,"data":null})";
    auto v = json_value::parse(json);
    std::string out = v.serialize();
    auto v2 = json_value::parse(out);
    DEBUG_EXPECT_TRUE(v == v2);
}

DEBUG_TEST(json_roundtrip, nested_structure) {
    const char* json = R"({"a":[1,2,{"b":"c"}],"d":false})";
    auto v = json_value::parse(json);
    std::string out = v.serialize();
    auto v2 = json_value::parse(out);
    DEBUG_EXPECT_TRUE(v == v2);
}

DEBUG_TEST(json_roundtrip, string_escapes) {
    const char* json = R"({"text":"hello\nworld"})";
    auto v = json_value::parse(json);
    std::string out = v.serialize();
    auto v2 = json_value::parse(out);
    DEBUG_EXPECT_TRUE(v == v2);
}

// ═══════════════════════════════════════════════════
// 入口
// ═══════════════════════════════════════════════════

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
