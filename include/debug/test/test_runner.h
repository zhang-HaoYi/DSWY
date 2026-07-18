#pragma once

/// @file test_runner.h
/// @brief 测试运行器：init、run_all_tests、命令行参数

#include <string>
#include <vector>

namespace debug::test {

/// @brief 运行器配置
struct runner_config {
    std::string filter;          ///< 测试名过滤通配符，空表示不过滤
    bool list_tests = false;     ///< 仅列出测试名
    bool no_stacktrace = false;  ///< 禁用失败堆栈输出
};

/// @brief 解析命令行参数，支持 --debug_filter/--debug_list_tests/--debug_no_stacktrace
/// @param argc main 传入的 argc 引用，框架会移除已识别参数
/// @param argv main 传入的 argv
/// @return 解析后的运行器配置
runner_config init(int* argc, char** argv);

/// @brief 运行所有已注册测试
/// @return 0 表示全部通过，1 表示存在失败或崩溃
int run_all_tests();

/// @brief 使用指定配置运行测试（方便程序化调用）
int run_all_tests(const runner_config& config);

} // namespace debug::test
