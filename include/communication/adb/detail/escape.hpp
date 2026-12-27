/**
 * @file escape.hpp
 * @brief adb 命令的设备侧安全转义与参数校验（实现细节）
 * @details adb 客户端不会替调用方转义发送给设备 shell 的命令（与 ssh 一致），
 *          因此所有进入设备 shell 的参数都必须在此做 POSIX 单引号转义；
 *          控制字符/NUL/CR/LF 默认拒绝。raw 单字符串入口必须显式 allow_unsafe。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "../adb_error.hpp"
#include "../adb_types.hpp"
#include <string>
#include <vector>

namespace comm::adb::detail {

/**
 * @brief 设备侧 POSIX 单引号转义
 * @param token 单个原始参数
 * @return 转义后的字面量（含首尾单引号；空串返回 "''"）
 *
 * 规则：把每个 ' 替换为 '\''（结束引用、转义单引号、重新引用），
 * 使 ; | && $() 反引号 换行 等一切 shell 元字符都失去语义。
 * 不拒绝任何字符（拒绝策略由 validate_argv_token 负责）。
 */
DSWY_API std::string shell_quote(const std::string& token);

/**
 * @brief 校验单个 argv token
 * @param token 待校验参数
 * @return 成功或 invalid_argument
 *
 * 拒绝：空串、NUL、CR、LF 及其他控制字符（< 0x20、0x7F）。
 * 允许：UTF-8 高位字节、空格、shell 元字符（由转义负责消除语义）。
 */
DSWY_API adb_result<void> validate_argv_token(const std::string& token);

/**
 * @brief 校验并转义单个参数
 * @param token 待校验参数
 * @return 校验通过时返回 shell_quote(token)，否则返回错误
 */
DSWY_API adb_result<std::string> quote_for_device(const std::string& token);

/**
 * @brief 把 argv 拼成设备侧单行命令
 * @param argv 参数列表（按顺序以空格连接，每个参数单独转义）
 * @return 可安全交给设备 shell 的命令行，或参数错误
 */
DSWY_API adb_result<std::string> build_device_command(const std::vector<std::string>& argv);

/**
 * @brief raw 字符串命令入口（必须显式 allow_unsafe）
 * @param raw 调用方自行拼接的命令字符串
 * @param auth 授权信息
 * @return 通过校验时原样返回 raw（追加换行由调用方负责）
 *
 * 未开启 auth.allow_unsafe_raw 时返回 unsafe_raw_forbidden；
 * 仍拒绝 NUL/CR/LF/控制字符；通过时写一条审计日志（MES::_log）。
 */
DSWY_API adb_result<std::string> make_raw_command(const std::string& raw, const adb_auth& auth);

} // namespace comm::adb::detail
