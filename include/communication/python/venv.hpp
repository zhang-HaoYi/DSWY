#pragma once

/**
 * @file venv.hpp
 * @brief Python 虚拟环境管理
 * @details 提供 Python 虚拟环境的创建、删除、检测功能
 * 
 * 功能特点：
 * - 跨平台支持（Windows/Linux）
 * - 基于 uv 包管理器
 * - 虚拟环境生命周期管理
 * 
 * 使用示例：
 * @code
 * #include <mylib/python/venv.hpp>
 * #include <mylib/python/uv.hpp>
 * 
 * // 设置 uv 路径
 * python::set_uv_path("uv");  // 或 "uv.exe"
 * 
 * // 创建虚拟环境
 * python::set_venv(".venv");
 * 
 * // 检测虚拟环境
 * if (python::venv_exist(".venv")) {
 *     print(MES::_inf, "虚拟环境存在");
 * }
 * 
 * // 删除虚拟环境
 * python::delete_venv();
 * @endcode
 */

#include "../../config.hpp"
#include "../communication_error.hpp"
#include <string>
#include <filesystem>

namespace python {

/**
 * @brief Python 模块统一返回值别名
 */
template<typename T>
using python_result = comm::comm_result<T>;

/**
 * @brief 获取虚拟环境路径
 * @return 虚拟环境路径的引用
 */
MYLIB_API std::filesystem::path& get_venv_path();

/**
 * @brief 获取虚拟环境中的 Python 路径
 * @return Python 可执行文件路径
 * 
 * 返回格式：
 * - Windows: venv_path/Scripts/python.exe
 * - Linux: venv_path/bin/python
 */
MYLIB_API std::filesystem::path get_venv_python_path();

/**
 * @brief 检测虚拟环境是否存在
 * @param path 要检测的路径（为空则使用当前设置的路径）
 * @return 虚拟环境是否存在
 * 
 * 通过执行虚拟环境中的 python -h 命令验证
 * 
 * @code
 * if (python::venv_exist(".venv")) {
 *     print(MES::_inf, "虚拟环境有效");
 * }
 * @endcode
 */
MYLIB_API bool venv_exist(std::filesystem::path path = "");

/**
 * @brief 创建虚拟环境
 * @param venv_path 虚拟环境路径（默认 ".venv"）
 * @param python_path Python 可执行文件路径（可选，用于指定基础 Python 版本）
 * @return 是否成功
 * 
 * 使用 uv 工具创建虚拟环境
 * 
 * @code
 * // 使用默认 Python 创建
 * python::set_venv(".venv");
 * 
 * // 指定 Python 版本
 * python::set_venv(".venv", "python3.11");
 * @endcode
 */
MYLIB_API python_result<void> set_venv(std::filesystem::path venv_path, std::filesystem::path python_path = "");

/**
 * @brief 删除虚拟环境
 * @return 删除结果
 * 
 * 删除虚拟环境目录及其所有内容
 */
MYLIB_API python_result<void> delete_venv();

} // namespace python
