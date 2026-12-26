#pragma once

/// @file test_runner.h
/// @brief 测试运行器：init、run_all_tests、命令行参数

#include "../../config.hpp"
#include <debug/debug_config.hpp>

#include <string>
#include <vector>

namespace debug::test {

/// @brief ASAN 子实例指令前缀；命令行形式为 ASAN-TEST-<测试项目>
inline constexpr const char* kAsanTestDirectivePrefix = "ASAN-TEST-";

/// @brief 运行器配置
struct runner_config {
    std::string filter;            ///< 测试名过滤通配符，空表示不过滤
    bool list_tests = false;       ///< 仅列出测试名
    bool no_stacktrace = false;    ///< 禁用失败堆栈输出
    std::string asan_test_target;  ///< ASAN-TEST-<测试项目> 的项目名，空表示非子实例
};

/// @brief 父实例 ASAN 拉起钩子类型；由独立目标 dswy_debug_test_asan 注册
/// @param project 自身测试项目名（用于生成 ASAN-TEST-<测试项目> 指令）
/// @param args 需透传给子实例的参数（不含程序路径）
/// @return 0 表示子实例通过且未检出 ASAN 报告，非 0 表示失败
using asan_launch_handler = int (*)(const std::string& project,
                                    const std::vector<std::string>& args);

/// @brief 注册/注销父实例 ASAN 拉起钩子（仅 DSWY_ASAN_ACTIVE 启用态被调用）
DSWY_API void set_asan_launch_handler(asan_launch_handler handler);

/// @brief 解析命令行参数，支持 --debug_filter/--debug_list_tests/--debug_no_stacktrace
///        与 ASAN-TEST-<测试项目>
/// @param argc main 传入的 argc 引用，框架会移除已识别参数
/// @param argv main 传入的 argv
/// @return 解析后的运行器配置
DSWY_API runner_config init(int* argc, char** argv);

/// @brief 运行所有已注册测试
/// @return 0 表示全部通过，1 表示存在失败或崩溃
DSWY_API int run_all_tests();

/// @brief 使用指定配置运行测试（方便程序化调用）
DSWY_API int run_all_tests(const runner_config& config);

} // namespace debug::test