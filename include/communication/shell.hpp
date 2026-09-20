/**
 * @file shell.hpp
 * @brief Shell命令执行
 *
 * 提供执行Shell命令的便捷功能
 * - shell(): 窄字符版本（UTF-8）
 * - shell_w(): 宽字符版本（Windows 下用 _wpopen，正确处理中文路径）
 */

#pragma once

#include <string>
#include <stdexcept>
#include "config.hpp"

namespace comm {

/**
 * @brief 执行Shell命令（窄字符）
 * @param cmd 要执行的命令
 * @return 命令输出
 * @throws std::runtime_error 如果命令执行失败
 */
MYLIB_API std::string shell(const std::string& cmd);

/**
 * @brief 执行Shell命令（宽字符，Windows 下用 _wpopen）
 * @param cmd 要执行的命令（宽字符串）
 * @return 命令输出（UTF-8）
 * @throws std::runtime_error 如果命令执行失败
 *
 * 用于路径含中文等非 ASCII 字符的场景，避免窄字符编码问题。
 */
MYLIB_API std::string shell_w(const std::wstring& cmd);

}
