/**
 * @file shell.hpp
 * @brief Shell命令执行
 * 
 * 提供执行Shell命令的便捷功能
 */

#pragma once

#include <string>
#include <stdexcept>
#include "config.hpp"

namespace comm {

/**
 * @brief 执行Shell命令
 * @param cmd 要执行的命令
 * @return 命令输出
 * @throws std::runtime_error 如果命令执行失败
 */
MYLIB_API std::string shell(const std::string& cmd);

}
