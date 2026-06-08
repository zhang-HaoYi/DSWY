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
 * #include <mylib/python/venv.hpp>
 * 
 * // 使用虚拟环境
 * python::set_venv(".venv");
 * python::set_venv_python();
 * 
 * // 或直接设置 Python 路径
 * python::set_python("python3");
 * 
 * // 执行脚本
 * std::string output = python::python_run("script.py");
 * @endcode
 */

#include "../../config.hpp"
#include <string>
#include <filesystem>

namespace python {

/**
 * @brief 获取 Python 路径
 * @return Python 可执行文件路径的引用
 * 
 * 可用于检查当前设置的 Python 路径
 */
MYLIB_API std::filesystem::path& get_python_path();

/**
 * @brief 使用虚拟环境
 * @return 是否成功
 * 
 * 将 Python 路径设置为当前虚拟环境中的 Python
 * 需要先通过 set_venv() 创建或设置虚拟环境
 * 
 * @code
 * python::set_venv(".venv");
 * python::set_venv_python();  // 切换到虚拟环境
 * @endcode
 */
MYLIB_API bool set_venv_python();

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
MYLIB_API bool set_python(std::filesystem::path python_path);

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
