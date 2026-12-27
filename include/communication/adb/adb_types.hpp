/**
 * @file adb_types.hpp
 * @brief adb 子模块公共基础类型
 * @details 仅包含与传输层相关的 POD 配置/描述结构，不引入进程、线程或编解码细节。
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


#include <cstddef>
#include <string>

namespace comm::adb {

/**
 * @brief adb 传输层配置
 * @details 所有字符串均按 UTF-8 解释（Windows 下由实现转换为宽字符路径）。
 */
struct adb_config {
    std::string adb_path;                 ///< adb 可执行文件路径；空表示按「显式 > DSWY_ADB_PATH > PATH」解析
    std::string serial;                   ///< 绑定设备序列号；空表示不追加 -s（多设备时由 adb 自行报错）
    int exec_timeout_ms = 15000;          ///< 一次性命令默认超时（毫秒）
    int shell_start_timeout_ms = 3000;    ///< 持久 shell 启动后等待可用的预算（毫秒，当前仅用于日志/上层轮询）
    int shell_ack_timeout_ms = 3000;      ///< 持久 shell 单条命令等待 ack 哨兵的超时（毫秒）
    int max_shell_restarts = 1;           ///< 单条命令 ack 超时后允许自动重启会话的次数
    std::size_t max_output_bytes = 8 * 1024 * 1024;  ///< 一次性命令输出上限（字节，默认 8 MiB）
    int log_throttle_ms = 1000;           ///< 同类日志限流窗口（毫秒）
    bool allow_unsafe_raw = false;        ///< 是否允许 raw 字符串命令入口（必须显式开启）
    bool prefer_no_pty = true;            ///< 启动 adb shell 时优先追加 -T 关闭 PTY（避免 \r\n 与命令回显）
};

/**
 * @brief adb devices -l 的设备条目（上层解析结果）
 */
struct device_info {
    std::string serial;          ///< 设备序列号
    std::string state;           ///< device / offline / unauthorized ...
    std::string model;           ///< 型号
    std::string product;         ///< 产品名
    std::string device;          ///< 设备代号
    std::string transport_id;    ///< 传输 id
    std::string android_version; ///< Android 版本（上层补充查询）
    std::string sdk;             ///< SDK 级别（上层补充查询）
    std::string abi;             ///< ABI（上层补充查询）
};

/**
 * @brief 危险/raw 操作的显式授权信息
 * @details 传输层不保存密钥，仅携带调用方声明的授权范围与审计原因；
 *          raw 字符串入口要求 allow_unsafe_raw = true，并记录审计日志。
 */
struct adb_auth {
    std::string serial;            ///< 授权对应的设备序列号（可为空 = 不绑定设备）
    bool allow_unsafe_raw = false; ///< 是否允许 raw 字符串命令
    std::string reason;            ///< 审计原因（建议非空，便于追溯）
};

} // namespace comm::adb
