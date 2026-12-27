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
 * #include <communication/python/uv.hpp>
 * 
 * // 设置 uv 路径
 * python::set_uv_path("uv");  // 或 "uv.exe"
 * 
 * // 执行 uv 命令
 * std::string output = python::uv("pip install numpy");
 * std::string output = python::uv("venv .venv");
 * @endcode
 */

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
DSWY_API std::filesystem::path& get_uv_path();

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
DSWY_API python_result<void> set_uv_path(std::filesystem::path path);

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
DSWY_API std::string uv(std::string cmd);

/**
 * @brief uv 命令捕获结果（stdout / stderr / 退出码）
 * @details 2026-12-25 T2 新增：供依赖安装与探测失败时输出明确原因与退出码。
 */
struct UvCommandResult {
    std::string stdout_text;   ///< 标准输出原文
    std::string stderr_text;   ///< 标准错误原文
    long exit_code = -1;       ///< 进程退出码；启动失败为 -1
};

/**
 * @brief 执行 uv 命令并捕获 stdout、stderr 与真实退出码
 * @param cmd 命令参数（不包含 uv 本身）
 * @return 含 stdout、stderr 与退出码的结果；uv 不可用时 exit_code=-1
 *
 * Windows 下经绝对路径 powershell.exe -EncodedCommand 执行，并显式
 * exit $LASTEXITCODE 把 uv 的真实退出码带回 ProcessPipe；stderr 由
 * ProcessPipe 的独立错误管道捕获，避免 uv 报错信息丢失。
 */
DSWY_API UvCommandResult uv_run(std::string cmd);

} // namespace python
