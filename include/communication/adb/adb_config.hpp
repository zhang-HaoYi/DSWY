/**
 * @file adb_config.hpp
 * @brief adb 可执行路径绑定与序列号安全校验
 * @details 路径解析优先级：显式路径 > 环境变量 DSWY_ADB_PATH > PATH 搜索。
 *          路径必须存在且为普通文件；序列号必须通过白名单正则。
 */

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


#include "adb_error.hpp"
#include <string>

namespace comm::adb {

/// adb 可执行文件路径覆盖环境变量名
inline constexpr const char* k_adb_path_env_var = "DSWY_ADB_PATH";

/**
 * @brief 校验 adb 可执行文件路径
 * @param path UTF-8 路径
 * @return 成功或 adb_path_invalid
 */
DSWY_API adb_result<void> validate_adb_executable(const std::string& path);

/**
 * @brief 解析 adb 可执行文件路径
 * @param explicit_path 显式指定路径（可为空）
 * @return 解析到的路径；显式路径非法时直接失败，不回退到环境变量/PATH
 *
 * 解析顺序：
 * 1. explicit_path 非空：必须存在且为普通文件，否则返回 adb_path_invalid；
 * 2. 环境变量 DSWY_ADB_PATH 非空：同样必须有效，否则返回 adb_path_invalid；
 * 3. 遍历 PATH（Windows 下为 ';' 分隔，查找 adb.exe；POSIX 下查找 adb），
 *    返回第一个普通文件；
 * 4. 全部失败返回 adb_not_found。
 */
DSWY_API adb_result<std::string> resolve_adb_path(const std::string& explicit_path = "");

/**
 * @brief 校验设备序列号
 * @param serial 待校验序列号
 * @return 成功或 serial_invalid
 *
 * 白名单：首字符为 ASCII 字母/数字，其后仅允许 [A-Za-z0-9._:-]，总长 1..64。
 * 覆盖 adb 常见形态：emulator-5554、127.0.0.1:7555、16 位十六进制序列号。
 * 拒绝空串、前导 '-'（避免被 adb 当成选项）、空格、shell 元字符与控制字符。
 */
DSWY_API adb_result<void> validate_serial(const std::string& serial);

} // namespace comm::adb
