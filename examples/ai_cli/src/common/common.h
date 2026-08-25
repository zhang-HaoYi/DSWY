/**
 * @file common.h
 * @brief ai-cli 前端/后端共享的通用类型与平台工具
 *
 * 承担职责（仅通用基础，不含业务逻辑）：
 *   - JSON 类型别名、文件系统别名
 *   - 全局运行标志 g_running
 *   - 可执行目录 / 资源目录 / PID / 时间格式化等平台无关工具
 *
 * 拆分依据：main.cpp 瘦身后仅保留前后端区分逻辑，其余工具函数上移至本文件，
 * 供 server / frontend 各模块复用。
 */

#pragma once

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <atomic>

#include "parser/json/json_value.h"

namespace fs = std::filesystem;

/// 库内 JSON 类型别名（与既有代码一致）
using json = parser::json::json_value;

/// 全局运行标志：由 main.cpp 的信号处理置 false 触发优雅退出，server/frontend 共享
extern std::atomic<bool> g_running;

namespace app {

/// 获取当前可执行文件所在目录
std::filesystem::path get_exe_dir();

/// 拼接资源文件绝对路径（get_exe_dir()/res/<relative>）
std::filesystem::path get_resource_path(const std::string& relative);

/// 获取当前进程 PID
int get_current_pid();

/// 平台可执行文件后缀（Windows 为 ".exe"，其余为空）
std::string exe_suffix();

/// 去除首尾空白字符
std::string trim_text(const std::string& s);

/// 将 time_point 格式化为 ISO 8601 字符串（UTC，带毫秒）
std::string format_iso_time(std::chrono::system_clock::time_point tp);

/// 将 time_point 格式化为本地可读字符串（日志展示用）
std::string format_local_time(std::chrono::system_clock::time_point tp);

}  // namespace app