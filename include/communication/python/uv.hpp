#pragma once

/**
 * @file uv.hpp
 * @brief uv 包管理器封装
 * @details 提供 uv Python 包管理器的命令行封装
 * 
 * uv 是一个极快的 Python 包管理器，用于：
 * - 创建虚拟环境
 * - 安装/卸载包
 * - 管理依赖
 * 
 * 安装 uv：
 * - Windows: pip install uv 或从 GitHub 下载
 * - Linux: curl --proto '=https' --tlsv1.2 -LsSf https://astral.sh/uv/install.sh | sh
 * 
 * 使用示例：
 * @code
 * #include <mylib/python/uv.hpp>
 * 
 * // 设置 uv 路径
 * python::set_uv_path("uv");  // 或 "uv.exe"
 * 
 * // 执行 uv 命令
 * std::string output = python::uv("pip install numpy");
 * std::string output = python::uv("venv .venv");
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
 * @brief 获取 uv 路径
 * @return uv 可执行文件路径的引用
 */
MYLIB_API std::filesystem::path& get_uv_path();

/**
 * @brief 设置 uv 路径
 * @param path uv 可执行文件路径
 * @return 是否成功
 * 
 * 设置后会自动验证 uv 是否可用
 * 
 * @code
 * python::set_uv_path("uv");  // 从 PATH 查找
 * // 或
 * python::set_uv_path("C:/tools/uv.exe");  // 指定路径
 * @endcode
 */
MYLIB_API python_result<void> set_uv_path(std::filesystem::path path);

/**
 * @brief 执行 uv 命令
 * @param cmd 命令参数（不包含 uv 本身）
 * @return 命令输出
 * 
 * 常用命令：
 * - "venv .venv" - 创建虚拟环境
 * - "pip install package" - 安装包
 * - "pip list" - 列出已安装包
 * - "pip uninstall package" - 卸载包
 * 
 * @code
 * python::uv("venv .venv --python 3.11");
 * python::uv("pip install numpy pandas");
 * @endcode
 */
MYLIB_API std::string uv(std::string cmd);

} // namespace python
