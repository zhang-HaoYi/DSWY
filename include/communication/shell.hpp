/**
 * @file shell.hpp
 * @brief Shell命令执行
 *
 * 提供执行Shell命令的便捷功能
 * - shell(): 窄字符版本（UTF-8）
 * - shell_w(): 宽字符版本（Windows 下用 _wpopen，正确处理中文路径）
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include <string>
#include <stdexcept>

namespace comm {

/**
 * @brief 执行Shell命令（窄字符）
 * @param cmd 要执行的命令
 * @param fail_on_empty_output 为 true 时，退出码为 0 但标准输出为空也按失败处理
 * @return 命令输出
 * @throws std::runtime_error 命令以非零退出码结束、popen/pclose 失败，
 *         或 fail_on_empty_output 为 true 且标准输出为空
 *
 * 退出码语义：非零退出码一律上抛，不再把失败命令记成执行成功；
 * 探测类调用方（GPU 显存探测）靠它拿到可观测的失败信号。
 */
DSWY_API std::string shell(const std::string& cmd, bool fail_on_empty_output = false);

/**
 * @brief 执行Shell命令（宽字符，Windows 下用 _wpopen）
 * @param cmd 要执行的命令（宽字符串）
 * @return 命令输出（UTF-8）
 * @throws std::runtime_error 命令以非零退出码结束，或 _wpopen/_pclose 失败
 *
 * 用于路径含中文等非 ASCII 字符的场景，避免窄字符编码问题。
 * 退出码语义与 shell() 一致：非零退出码一律上抛。
 */
DSWY_API std::string shell_w(const std::wstring& cmd);

}
