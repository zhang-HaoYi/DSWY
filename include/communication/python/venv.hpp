#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


/**
 * @file venv.hpp
 * @brief Python 虚拟环境管理
 * @details 提供 Python 虚拟环境的创建、删除、检测功能
 *
 * 两套 API：
 *   - 旧 API（set_venv/venv_exist/delete_venv）：全局单例，同时只管理一个环境
 *   - 新 API（venv_check/venv_create/venv_install_deps/venv_run）：无状态，支持多环境并存
 *
 * 新 API 示例：
 * @code
 *   auto env = python::venv_create("/path/to/myenv", "python3.12");
 *   if (env.valid()) {
 *       python::venv_install_deps(env, {"numpy", "pandas"});
 *       std::string out = python::venv_run(env, "script.py --arg");
 *   }
 * @endcode
 */

#include "../communication_error.hpp"
#include <string>
#include <vector>
#include <filesystem>

namespace python {

template<typename T>
using python_result = comm::comm_result<T>;

// ==============================================================================
// 旧 API（全局单例，向后兼容）
// ==============================================================================

DSWY_API std::filesystem::path& get_venv_path();
DSWY_API std::filesystem::path get_venv_python_path();
DSWY_API bool venv_exist(std::filesystem::path path = "");
DSWY_API python_result<void> set_venv(std::filesystem::path venv_path, std::filesystem::path python_path = "");
DSWY_API python_result<void> delete_venv();

// ==============================================================================
// 新 API（无状态，多环境支持）
// ==============================================================================

/// 虚拟环境句柄
struct venv_env {
    std::filesystem::path path;        ///< 环境根目录
    std::filesystem::path python_path; ///< 环境中 python 可执行文件路径
    bool valid() const { return !python_path.empty(); }
};

/// 检测指定路径是否为有效虚拟环境（不修改全局状态）
DSWY_API bool venv_check(const std::filesystem::path& path);

/// 创建虚拟环境（不修改全局状态）
/// @param path 环境根目录
/// @param python_version python 版本字符串（如 "python3.12"），空则用系统默认
/// @return 环境句柄，valid() 为 false 表示失败
DSWY_API venv_env venv_create(
    const std::filesystem::path& path,
    const std::string& python_version = "");

/// 在指定环境中安装依赖包
DSWY_API bool venv_install_deps(
    const venv_env& env,
    const std::vector<std::string>& dependencies);

/// 在指定环境中执行命令，返回 stdout
DSWY_API std::string venv_run(
    const venv_env& env,
    const std::string& script_path,
    const std::vector<std::string>& args = {});

} // namespace python
