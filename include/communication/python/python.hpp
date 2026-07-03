#pragma once

/**
 * @file python.hpp
 * @brief Python 环境管理
 * @details 提供 Python 环境检测、设置和脚本执行功能
 * 
 * 主要功能：
 * - Python 环境检测与设置
 * - 虚拟环境支持
 * - Python 脚本执行
 * 
 * 使用示例：
 * @code
 * #include <mylib/python/python.hpp>
 * 
 * // 设置 Python 路径
 * python::set_python("python3");
 * 
 * // 执行脚本
 * std::string output = python::python_run("script.py");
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
 * @brief 获取 Python 路径
 * @return Python 可执行文件路径
 * 
 * 可用于检查当前设置的 Python 路径
 */
MYLIB_API std::filesystem::path get_python_path();

/**
 * @brief 检测 Python 环境
 * @return 环境是否正常
 * 
 * 通过执行 python -h 命令检测环境是否可用
 */
MYLIB_API bool check_python();

/**
 * @brief 设置 Python 环境
 * @param python_path Python 可执行文件路径
 * @return 是否成功
 * 
 * 设置并验证 Python 环境
 * 
 * @code
 * python::set_python("C:/Python39/python.exe");
 * // 或
 * python::set_python("python3");  // 使用系统 PATH 中的 Python
 * @endcode
 */
MYLIB_API python_result<void> set_python(std::filesystem::path python_path);

/**
 * @brief 执行 Python 脚本
 * @param py_path 脚本路径
 * @return 脚本输出（stdout）
 * 
 * 单次执行，无交互
 * 
 * @code
 * std::string output = python::python_run("test.py");
 * print(MES::_inf, "输出: " + output);
 * @endcode
 */
MYLIB_API std::string python_run(std::filesystem::path py_path);

} // namespace python
