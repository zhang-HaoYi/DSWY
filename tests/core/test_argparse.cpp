/// @file test_argparse.cpp
/// @brief argparse 模块单元测试
///
/// 使用 debug::test 框架测试 argparse 模块的各功能。

#include <debug/test.hpp>
#include "parser/argparse/argparse.hpp"
#include <sstream>

// ═══════════════════════════════════════════════════
// 基础功能测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_basic, create_parser) {
    parser::argparse::ArgumentParser parser("test_program");
    parser.set_description("测试程序");
    // 无参数，仅验证构造成功
    DEBUG_EXPECT_TRUE(true);
}

DEBUG_TEST(argparse_basic, add_positional_argument) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("input").set_required(true).set_help("输入文件");
    
    std::vector<std::string> args = {"file.txt"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_TRUE(result.has("input"));
    DEBUG_EXPECT_EQ(result.get<std::string>("input"), "file.txt");
}

DEBUG_TEST(argparse_basic, add_option_with_short_name) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--output", "-o").set_default(std::string("default.txt")).set_help("输出文件");
    
    std::vector<std::string> args = {"--output", "result.txt"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_TRUE(result.has("--output"));
    DEBUG_EXPECT_EQ(result.get<std::string>("--output"), "result.txt");
}

DEBUG_TEST(argparse_basic, use_short_option) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--output", "-o").set_default(std::string("default.txt"));
    
    std::vector<std::string> args = {"-o", "short.txt"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_TRUE(result.has("--output"));
    DEBUG_EXPECT_EQ(result.get<std::string>("--output"), "short.txt");
}

// ═══════════════════════════════════════════════════
// 类型转换测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_types, integer_type) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--count", "-c").set_type<int>().set_default(1);
    
    std::vector<std::string> args = {"--count", "42"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<int>("--count"), 42);
}

DEBUG_TEST(argparse_types, double_type) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--ratio", "-r").set_type<double>().set_default(0.5);
    
    std::vector<std::string> args = {"--ratio", "3.14159"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_FLOAT_EQ(result.get<double>("--ratio"), 3.14159, 1e-9);
}

DEBUG_TEST(argparse_types, boolean_flag) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--verbose", "-v").set_boolean();
    
    std::vector<std::string> args = {"--verbose"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_TRUE(result.has("--verbose"));
    DEBUG_EXPECT_TRUE(result.get<bool>("--verbose"));
}

DEBUG_TEST(argparse_types, boolean_flag_false_by_default) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--verbose", "-v").set_boolean();
    
    std::vector<std::string> args = {};
    auto result = parser.parse_args(args);
    
    // 不提供参数时，布尔标志不应存在（或为 false）
    DEBUG_EXPECT_FALSE(result.has("--verbose"));
}

// ═══════════════════════════════════════════════════
// 默认值测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_defaults, string_default) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--file", "-f").set_default(std::string("default.txt"));
    
    std::vector<std::string> args = {};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_TRUE(result.has("--file"));
    DEBUG_EXPECT_EQ(result.get<std::string>("--file"), "default.txt");
}

DEBUG_TEST(argparse_defaults, integer_default) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--threads", "-t").set_type<int>().set_default(4);
    
    std::vector<std::string> args = {};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<int>("--threads"), 4);
}

DEBUG_TEST(argparse_defaults, override_default) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--file", "-f").set_default(std::string("default.txt"));
    
    std::vector<std::string> args = {"--file", "custom.txt"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<std::string>("--file"), "custom.txt");
}

// ═══════════════════════════════════════════════════
// 必选参数测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_required, required_positional_present) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("input").set_required(true);
    
    std::vector<std::string> args = {"file.txt"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_TRUE(result.has("input"));
}

DEBUG_TEST(argparse_required, required_positional_missing) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("input").set_required(true);
    
    std::vector<std::string> args = {};
    
    bool exception_thrown = false;
    try {
        auto result = parser.parse_args(args);
    } catch (const std::runtime_error& e) {
        exception_thrown = true;
        // 验证错误信息包含参数名
        std::string msg = e.what();
        DEBUG_EXPECT_TRUE(msg.find("input") != std::string::npos);
    }
    
    DEBUG_EXPECT_TRUE(exception_thrown);
}

DEBUG_TEST(argparse_required, required_option_present) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--config", "-c").set_required(true);
    
    std::vector<std::string> args = {"--config", "config.json"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_TRUE(result.has("--config"));
}

DEBUG_TEST(argparse_required, required_option_missing) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--config", "-c").set_required(true);
    
    std::vector<std::string> args = {};
    
    bool exception_thrown = false;
    try {
        auto result = parser.parse_args(args);
    } catch (const std::runtime_error& e) {
        exception_thrown = true;
    }
    
    DEBUG_EXPECT_TRUE(exception_thrown);
}

// ═══════════════════════════════════════════════════
// 边界条件测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_edge, empty_args) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--optional").set_default(std::string("default"));
    
    std::vector<std::string> args = {};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<std::string>("--optional"), "default");
}

DEBUG_TEST(argparse_edge, option_without_value) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--output", "-o").set_type<std::string>();
    
    std::vector<std::string> args = {"--output"};  // 缺少值
    
    bool exception_thrown = false;
    try {
        auto result = parser.parse_args(args);
    } catch (const std::runtime_error& e) {
        exception_thrown = true;
        std::string msg = e.what();
        DEBUG_EXPECT_TRUE(msg.find("缺少参数值") != std::string::npos);
    }
    
    DEBUG_EXPECT_TRUE(exception_thrown);
}

DEBUG_TEST(argparse_edge, multiple_positional_args) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("input").set_required(true);
    parser.add_argument("output").set_required(true);
    
    std::vector<std::string> args = {"in.txt", "out.txt"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<std::string>("input"), "in.txt");
    DEBUG_EXPECT_EQ(result.get<std::string>("output"), "out.txt");
}

DEBUG_TEST(argparse_edge, double_dash_separator) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--verbose", "-v").set_boolean();
    
    std::vector<std::string> args = {"--verbose", "--", "file1", "file2"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_TRUE(result.get<bool>("--verbose"));
    DEBUG_EXPECT_EQ(result.positional().size(), 2u);
    DEBUG_EXPECT_EQ(result.positional()[0], "file1");
    DEBUG_EXPECT_EQ(result.positional()[1], "file2");
}

DEBUG_TEST(argparse_edge, negative_number) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--value", "-v").set_type<int>();
    
    std::vector<std::string> args = {"--value", "-42"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<int>("--value"), -42);
}

// ═══════════════════════════════════════════════════
// 异常处理测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_exception, invalid_integer) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--count").set_type<int>();
    
    std::vector<std::string> args = {"--count", "not_a_number"};
    
    bool exception_thrown = false;
    try {
        auto result = parser.parse_args(args);
    } catch (const std::runtime_error& e) {
        exception_thrown = true;
    }
    
    DEBUG_EXPECT_TRUE(exception_thrown);
}

DEBUG_TEST(argparse_exception, invalid_double) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--ratio").set_type<double>();
    
    std::vector<std::string> args = {"--ratio", "not_a_number"};
    
    bool exception_thrown = false;
    try {
        auto result = parser.parse_args(args);
    } catch (const std::runtime_error& e) {
        exception_thrown = true;
    }
    
    DEBUG_EXPECT_TRUE(exception_thrown);
}

DEBUG_TEST(argparse_exception, get_nonexistent_param) {
    parser::argparse::ArgumentParser parser("test");
    
    std::vector<std::string> args = {};
    auto result = parser.parse_args(args);
    
    bool exception_thrown = false;
    try {
        auto val = result.get<std::string>("nonexistent");
    } catch (const std::runtime_error& e) {
        exception_thrown = true;
        std::string msg = e.what();
        DEBUG_EXPECT_TRUE(msg.find("不存在") != std::string::npos);
    }
    
    DEBUG_EXPECT_TRUE(exception_thrown);
}

// ═══════════════════════════════════════════════════
// 参数组合测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_combination, mixed_args) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("input").set_required(true);
    parser.add_argument("--output", "-o").set_default(std::string("out.txt"));
    parser.add_argument("--threads", "-t").set_type<int>().set_default(4);
    parser.add_argument("--verbose", "-v").set_boolean();
    
    std::vector<std::string> args = {"input.txt", "-o", "result.txt", "-t", "8", "-v"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<std::string>("input"), "input.txt");
    DEBUG_EXPECT_EQ(result.get<std::string>("--output"), "result.txt");
    DEBUG_EXPECT_EQ(result.get<int>("--threads"), 8);
    DEBUG_EXPECT_TRUE(result.get<bool>("--verbose"));
}

DEBUG_TEST(argparse_combination, all_options_with_defaults) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--opt1").set_default(std::string("default1"));
    parser.add_argument("--opt2").set_type<int>().set_default(10);
    parser.add_argument("--opt3").set_type<double>().set_default(0.5);
    
    std::vector<std::string> args = {};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<std::string>("--opt1"), "default1");
    DEBUG_EXPECT_EQ(result.get<int>("--opt2"), 10);
    DEBUG_EXPECT_FLOAT_EQ(result.get<double>("--opt3"), 0.5, 1e-9);
}

DEBUG_TEST(argparse_combination, partial_override) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--opt1").set_default(std::string("default1"));
    parser.add_argument("--opt2").set_type<int>().set_default(10);
    parser.add_argument("--opt3").set_type<double>().set_default(0.5);
    
    std::vector<std::string> args = {"--opt2", "20"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<std::string>("--opt1"), "default1");
    DEBUG_EXPECT_EQ(result.get<int>("--opt2"), 20);  // 被覆盖
    DEBUG_EXPECT_FLOAT_EQ(result.get<double>("--opt3"), 0.5, 1e-9);
}

// ═══════════════════════════════════════════════════
// 帮助信息测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_help, print_help_output) {
    parser::argparse::ArgumentParser parser("test_program");
    parser.set_description("这是一个测试程序");
    parser.add_argument("input").set_required(true).set_help("输入文件路径");
    parser.add_argument("--output", "-o").set_default(std::string("out.txt")).set_help("输出文件路径");
    parser.add_argument("--verbose", "-v").set_boolean().set_help("启用详细输出");
    
    std::ostringstream oss;
    parser.print_help(oss);
    
    std::string help_text = oss.str();
    
    // 验证帮助信息包含关键内容
    DEBUG_EXPECT_TRUE(help_text.find("test_program") != std::string::npos);
    DEBUG_EXPECT_TRUE(help_text.find("输入文件路径") != std::string::npos);
    DEBUG_EXPECT_TRUE(help_text.find("输出文件路径") != std::string::npos);
    DEBUG_EXPECT_TRUE(help_text.find("启用详细输出") != std::string::npos);
    DEBUG_EXPECT_TRUE(help_text.find("默认") != std::string::npos);
    DEBUG_EXPECT_TRUE(help_text.find("必选") != std::string::npos);
}

// ═══════════════════════════════════════════════════
// 向后兼容性测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_compat, old_namespace) {
    // 测试旧的 argparse 命名空间仍然可用
    argparse::ArgumentParser parser("test");
    parser.add_argument("--value", "-v").set_type<int>().set_default(42);
    
    std::vector<std::string> args = {};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<int>("--value"), 42);
}

// ═══════════════════════════════════════════════════
// 性能测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(argparse_performance, many_arguments) {
    parser::argparse::ArgumentParser parser("test");
    
    // 添加 100 个参数
    for (int i = 0; i < 100; ++i) {
        parser.add_argument("--opt" + std::to_string(i)).set_type<int>().set_default(i);
    }
    
    // 解析空参数列表（使用所有默认值）
    std::vector<std::string> args = {};
    auto result = parser.parse_args(args);
    
    // 验证前几个默认值
    DEBUG_EXPECT_EQ(result.get<int>("--opt0"), 0);
    DEBUG_EXPECT_EQ(result.get<int>("--opt50"), 50);
    DEBUG_EXPECT_EQ(result.get<int>("--opt99"), 99);
}

DEBUG_TEST(argparse_performance, large_value_parsing) {
    parser::argparse::ArgumentParser parser("test");
    parser.add_argument("--value").set_type<int>();
    
    // 解析大整数
    std::vector<std::string> args = {"--value", "2147483647"};
    auto result = parser.parse_args(args);
    
    DEBUG_EXPECT_EQ(result.get<int>("--value"), 2147483647);
}

// ═══════════════════════════════════════════════════
// 入口
// ═══════════════════════════════════════════════════

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}