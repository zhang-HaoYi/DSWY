/**
 * @file adb_error.hpp
 * @brief adb 子模块统一错误类型
 * @details 定义 comm::adb 领域错误枚举，并提供 ADL 可用的 error_message 重载，
 *          使 adb 的公共 API 统一使用 dswy::result<T, adb_error> 作为返回值。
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


#include "../../dswy/result.hpp"
#include <ostream>
#include <string>

namespace comm::adb {

/**
 * @brief adb 子模块领域错误枚举
 * @details 第一项必须为 success = 0，以符合 dswy::result<T, E> 的成功判定约定。
 */
enum class adb_error {
    success = 0,              ///< 成功
    adb_not_found,            ///< 未解析到 adb 可执行文件
    adb_path_invalid,         ///< adb 路径不存在或不是普通文件
    serial_invalid,           ///< 设备序列号未通过白名单校验
    invalid_argument,         ///< 参数非法（空参数、控制字符等）
    process_start_failed,     ///< 子进程创建失败
    process_io_failed,        ///< 管道读写失败
    timeout,                  ///< 命令执行超时
    nonzero_exit,             ///< 子进程返回非零退出码
    output_limit_exceeded,    ///< 输出超过上限，已中止并清理进程
    unsafe_raw_forbidden,     ///< 未显式开启 allow_unsafe 的 raw 字符串入口
    shell_not_running,        ///< 持久 shell 会话未运行或进程已退出
    shell_ack_timeout,        ///< 持久 shell 等待 ack 哨兵超时
    shell_restart_failed,     ///< 持久 shell 自动重启失败
    device_not_found,         ///< 设备不存在/未连接（上层解析 devices 时使用）
    internal_error,           ///< 内部错误
    invalid_state,            ///< 当前状态不允许该操作（状态机非法转移）
    capability_unsupported,   ///< 设备能力探测后无可用采集路径（H.265/H.264/PNG 均不可用）
    /// 以下三项为 T5（UI 布局树）尾部追加，保持既有取值不变：
    ui_dump_failed,           ///< UI 采集失败（uiautomator 无输出/空输出/非 XML/命令失败）
    parse_error,              ///< 内容无法解析为合法 XML 或布局树（含 bounds 等属性非法）
    node_not_found,           ///< UI 节点查询未命中（find_by_text/resource_id/class 无匹配）
    /// 以下两项为 T6（上层门面）尾部追加，保持既有取值不变：
    device_offline,           ///< 设备存在但处于 offline（未就绪/连接中断）
    device_unauthorized       ///< 设备存在但未授权（需在设备上确认 adb 调试授权）
};

/**
 * @brief adb 子模块统一结果类型别名
 */
template<typename T>
using adb_result = dswy::result<T, adb_error>;

/**
 * @brief adb_error 的中文描述（ADL）
 * @details 该重载位于 comm::adb 命名空间内，dswy::result 的 error_string() 会通过 ADL
 *          优先找到此函数，从而输出模块级精确错误描述。
 */
inline std::string error_message(adb_error e) {
    switch (e) {
        case adb_error::success: return "成功";
        case adb_error::adb_not_found: return "未找到 adb 可执行文件";
        case adb_error::adb_path_invalid: return "adb 路径无效（不存在或不是文件）";
        case adb_error::serial_invalid: return "设备序列号非法";
        case adb_error::invalid_argument: return "参数非法";
        case adb_error::process_start_failed: return "子进程创建失败";
        case adb_error::process_io_failed: return "管道读写失败";
        case adb_error::timeout: return "命令执行超时";
        case adb_error::nonzero_exit: return "子进程返回非零退出码";
        case adb_error::output_limit_exceeded: return "输出超过上限";
        case adb_error::unsafe_raw_forbidden: return "raw 字符串入口未开启 allow_unsafe";
        case adb_error::shell_not_running: return "持久 shell 会话未运行";
        case adb_error::shell_ack_timeout: return "持久 shell 等待 ack 超时";
        case adb_error::shell_restart_failed: return "持久 shell 自动重启失败";
        case adb_error::device_not_found: return "设备未找到";
        case adb_error::internal_error: return "内部错误";
        case adb_error::invalid_state: return "当前状态不允许该操作";
        case adb_error::capability_unsupported: return "设备无可用屏幕采集能力";
        case adb_error::ui_dump_failed: return "UI 布局树采集失败";
        case adb_error::parse_error: return "内容解析失败（非法 XML/布局树属性）";
        case adb_error::node_not_found: return "未找到匹配的 UI 节点";
        case adb_error::device_offline: return "设备离线（offline）";
        case adb_error::device_unauthorized: return "设备未授权（unauthorized，需在设备上确认调试授权）";
        default: return "未知 adb 错误";
    }
}

/**
 * @brief adb_error 的流输出重载
 * @details 使 enum class 可直接用于日志、测试断言等需要 << 运算符的场景。
 */
inline std::ostream& operator<<(std::ostream& os, adb_error e) {
    os << error_message(e) << " (" << static_cast<int>(e) << ")";
    return os;
}

/**
 * @brief 将 adb_error 映射为项目级 dswy::error_code
 * @details 便于跨模块调用方做通用错误处理。
 */
inline dswy::error_code to_dswy_error(adb_error e) noexcept {
    switch (e) {
        case adb_error::success: return dswy::error_code::success;
        case adb_error::adb_not_found:
        case adb_error::device_not_found: return dswy::error_code::not_found;
        case adb_error::adb_path_invalid:
        case adb_error::serial_invalid:
        case adb_error::invalid_argument:
        case adb_error::unsafe_raw_forbidden: return dswy::error_code::invalid_argument;
        case adb_error::process_start_failed:
        case adb_error::process_io_failed:
        case adb_error::nonzero_exit:
        case adb_error::output_limit_exceeded:
        case adb_error::shell_restart_failed: return dswy::error_code::io_error;
        case adb_error::timeout:
        case adb_error::shell_ack_timeout: return dswy::error_code::timeout;
        case adb_error::shell_not_running: return dswy::error_code::unavailable;
        case adb_error::invalid_state: return dswy::error_code::unavailable;
        case adb_error::capability_unsupported: return dswy::error_code::unsupported;
        case adb_error::ui_dump_failed: return dswy::error_code::io_error;
        case adb_error::parse_error: return dswy::error_code::parse_error;
        case adb_error::node_not_found: return dswy::error_code::not_found;
        case adb_error::device_offline: return dswy::error_code::unavailable;
        case adb_error::device_unauthorized: return dswy::error_code::unavailable;
        case adb_error::internal_error:
        default: return dswy::error_code::internal_error;
    }
}

} // namespace comm::adb

// ==============================================================================
// 变量别名向后兼容区（旧函数名 to_mylib_error 内联转发到 to_dswy_error）
// ==============================================================================

namespace comm::adb {

inline dswy::error_code to_mylib_error(adb_error e) noexcept {
    return to_dswy_error(e);
}

} // namespace comm::adb
