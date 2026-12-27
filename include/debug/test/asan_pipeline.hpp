#pragma once

/// @file asan_pipeline.hpp
/// @brief ASAN 自拉起管道（仅 DSWY_ENABLE_ASAN=ON 时由 dswy_debug_test_asan 实现）

#include "../../config.hpp"

#include <string>
#include <vector>

namespace debug::test {

/// @brief 检测子进程 stderr 是否含 AddressSanitizer 报告
/// @param stderr_text 子进程标准错误输出
/// @return true 表示检出 ERROR: AddressSanitizer
[[nodiscard]] DSWY_API bool asan_contains_report(const std::string& stderr_text);

/// @brief 独立 ASAN 目标是否已注册父实例拉起钩子
[[nodiscard]] DSWY_API bool asan_pipeline_installed();

/// @brief 父实例经 comm::ProcessPipe 拉起自身并汇总结果
/// @param project 自身测试项目名（生成 ASAN-TEST-<测试项目> 指令）
/// @param args 透传给子实例的参数（不含程序路径）
/// @return 0 表示子实例通过且无 ASAN 报告；检出报告即 1，否则按子实例退出码
DSWY_API int asan_run_parent_pipeline(const std::string& project,
                                      const std::vector<std::string>& args);

} // namespace debug::test