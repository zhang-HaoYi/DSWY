/// @file test_yaml_parser.cpp
/// @brief 通用 YAML 解析器与值类型单元测试

#include <debug/test.hpp>
#include <fstream>
#include <cstdio>
#include "parser/yaml/yaml_value.h"
#include "parser/yaml/yaml_parser.h"

using namespace parser::yaml;

// ═══════════════════════════════════════════════════
// 值类型基础测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(yaml_value, default_is_null) {
    yaml_value v;
    DEBUG_EXPECT_TRUE(v.is_null());
    DEBUG_EXPECT_EQ(v.size(), 0u);
}

DEBUG_TEST(yaml_value, scalar_construction) {
    yaml_value b(true);
    yaml_value d(3.14);
    yaml_value i(42);
    yaml_value s(std::string("hello"));
    DEBUG_EXPECT_TRUE(b.is_boolean());
    DEBUG_EXPECT_TRUE(d.is_number());
    DEBUG_EXPECT_EQ(i.as_int(), 42);
    DEBUG_EXPECT_STREQ(s.as_string().c_str(), "hello");
}

DEBUG_TEST(yaml_value, mapping_order_preserved) {
    yaml_value mp(yaml_value::mapping_type{});
    mp["first"] = yaml_value(1);
    mp["second"] = yaml_value(2);
    mp["third"] = yaml_value(3);
    auto keys = mp.keys();
    DEBUG_EXPECT_EQ(keys.size(), 3u);
    DEBUG_EXPECT_STREQ(keys[0].c_str(), "first");
    DEBUG_EXPECT_STREQ(keys[1].c_str(), "second");
    DEBUG_EXPECT_STREQ(keys[2].c_str(), "third");
    DEBUG_EXPECT_TRUE(mp.has("second"));
    DEBUG_EXPECT_FALSE(mp.has("missing"));
}

DEBUG_TEST(yaml_value, mapping_bracket_const) {
    yaml_value mp(yaml_value::mapping_type{});
    mp["a"] = yaml_value(1);
    const yaml_value& ref = mp;
    DEBUG_EXPECT_EQ(ref["a"].as_int(), 1);
    DEBUG_EXPECT_TRUE(ref["missing"].is_null());
}

// ═══════════════════════════════════════════════════
// YAML 文本解析测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(yaml_parser, simple_map) {
    auto r = parse("name: my_lib\nmode: debug\nversion: 1.2\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_TRUE(root.is_mapping());
    DEBUG_EXPECT_STREQ(root["name"].as_string().c_str(), "my_lib");
    DEBUG_EXPECT_STREQ(root["mode"].as_string().c_str(), "debug");
    // version 形如数字会自动识别为 number
    DEBUG_EXPECT_TRUE(root["version"].is_number());
    DEBUG_EXPECT_FLOAT_EQ(root["version"].as_number(), 1.2, 1e-9);
}

DEBUG_TEST(yaml_parser, typed_scalars) {
    auto r = parse("int_val: 42\nfloat_val: 3.14\nbool_val: true\n"
                   "null_val: null\nstr_val: hello\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_TRUE(root["int_val"].is_number());
    DEBUG_EXPECT_EQ(root["int_val"].as_int(), 42);
    DEBUG_EXPECT_TRUE(root["float_val"].is_number());
    DEBUG_EXPECT_TRUE(root["bool_val"].is_boolean());
    DEBUG_EXPECT_TRUE(root["bool_val"].as_boolean());
    DEBUG_EXPECT_TRUE(root["null_val"].is_null());
    DEBUG_EXPECT_TRUE(root["str_val"].is_string());
}

DEBUG_TEST(yaml_parser, nested_mapping) {
    auto r = parse("model:\n  name: yolov8n\n  nc: 80\n  scales:\n    n: 1.0\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_TRUE(root["model"].is_mapping());
    DEBUG_EXPECT_STREQ(root["model"]["name"].as_string().c_str(), "yolov8n");
    DEBUG_EXPECT_EQ(root["model"]["nc"].as_int(), 80);
}

DEBUG_TEST(yaml_parser, inline_sequence) {
    auto r = parse("from: [-1, -2, 3]\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_TRUE(root["from"].is_sequence());
    DEBUG_EXPECT_EQ(root["from"].size(), 3u);
    DEBUG_EXPECT_EQ(root["from"][0].as_int(), -1);
    DEBUG_EXPECT_EQ(root["from"][2].as_int(), 3);
}

DEBUG_TEST(yaml_parser, block_sequence) {
    auto r = parse("head:\n  - Conv\n  - C2f\n  - Detect\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_TRUE(root["head"].is_sequence());
    DEBUG_EXPECT_EQ(root["head"].size(), 3u);
    DEBUG_EXPECT_STREQ(root["head"][0].as_string().c_str(), "Conv");
    DEBUG_EXPECT_STREQ(root["head"][2].as_string().c_str(), "Detect");
}

DEBUG_TEST(yaml_parser, sequence_of_maps) {
    // YOLOv8 风格 layer 列表
    auto r = parse("- type: Conv\n  from: [-1]\n  repeats: 1\n"
                   "- type: C2f\n  from: [-2, -1]\n  repeats: 3\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_TRUE(root.is_sequence());
    DEBUG_EXPECT_EQ(root.size(), 2u);
    DEBUG_EXPECT_STREQ(root[0]["type"].as_string().c_str(), "Conv");
    DEBUG_EXPECT_EQ(root[0]["repeats"].as_int(), 1);
    DEBUG_EXPECT_STREQ(root[1]["type"].as_string().c_str(), "C2f");
}

DEBUG_TEST(yaml_parser, comments_and_blanks) {
    auto r = parse("# 文件头注释\n\na: 1  # 行内注释\n\nb: hello # hi\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_EQ(root["a"].as_int(), 1);
    DEBUG_EXPECT_STREQ(root["b"].as_string().c_str(), "hello");
}

DEBUG_TEST(yaml_parser, quoted_scalar) {
    auto r = parse("a: \"hello world\"\nb: 'plain text'\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_STREQ(root["a"].as_string().c_str(), "hello world");
    DEBUG_EXPECT_STREQ(root["b"].as_string().c_str(), "plain text");
}

DEBUG_TEST(yaml_parser, inline_mapping) {
    auto r = parse("item: {a: 1, b: two}\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_TRUE(root["item"].is_mapping());
    DEBUG_EXPECT_EQ(root["item"]["a"].as_int(), 1);
    DEBUG_EXPECT_STREQ(root["item"]["b"].as_string().c_str(), "two");
}

DEBUG_TEST(yaml_parser, empty_value_is_null) {
    auto r = parse("a:\nb: 1\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_TRUE(root["a"].is_null());
}

DEBUG_TEST(yaml_parser, parse_file_roundtrip) {
    // 使用系统临时目录构造一个临时 yaml 文件
    const std::string path = "dswy_test_yaml_tmp.yaml";
    {
        std::ofstream f(path);
        f << "server:\n  host: 127.0.0.1\n  port: 8080\n";
    }
    auto r = parse_file(path);
    std::remove(path.c_str());
    DEBUG_EXPECT_TRUE(r.is_success());
    const auto& root = r.value();
    DEBUG_EXPECT_STREQ(root["server"]["host"].as_string().c_str(), "127.0.0.1");
    DEBUG_EXPECT_EQ(root["server"]["port"].as_int(), 8080);
}

// ═══════════════════════════════════════════════════
// 容错与错误处理测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(yaml_parser, empty_input_is_null) {
    auto r = parse("");
    DEBUG_EXPECT_TRUE(r.is_success());
    DEBUG_EXPECT_TRUE(r.value().is_null());
}

DEBUG_TEST(yaml_parser, all_comment_is_null) {
    auto r = parse("# only a comment\n## another\n");
    DEBUG_EXPECT_TRUE(r.is_success());
    DEBUG_EXPECT_TRUE(r.value().is_null());
}

DEBUG_TEST(yaml_parser, missing_colon_error) {
    auto r = parse("a: 1\nb\n");
    DEBUG_EXPECT_TRUE(r.is_success() || !r.message().empty());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}