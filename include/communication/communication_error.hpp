#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"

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
 * @file communication_error.hpp
 * @brief communication 模块统一错误码
 * @details 将 communication 模块内 bool/异常混合的错误处理迁移到 dswy::result<T, E>
 */

#include "../dswy/result.hpp"
#include <string>

namespace comm {

/**
 * @brief communication 模块领域错误码
 */
enum class communication_error {
    success = 0,            ///< 成功
    process_not_running,    ///< 进程未运行
    write_failed,           ///< 写入失败
    read_failed,            ///< 读取失败
    process_start_failed,   ///< 进程启动失败
    executable_not_found,   ///< 可执行文件未找到
    python_not_found,       ///< Python 环境未找到
    venv_creation_failed,   ///< 虚拟环境创建失败
    venv_not_found,         ///< 虚拟环境未找到
    venv_delete_failed,     ///< 虚拟环境删除失败
    uv_not_found,           ///< uv 包管理器未找到
    ffmpeg_not_found,       ///< FFmpeg 未找到
    media_probe_failed,     ///< 媒体文件探测失败
    download_failed,        ///< 模型/文件下载失败
    model_not_found,        ///< 模型未找到
    whisper_not_available,  ///< Whisper 不可用
    aria2_not_available,    ///< aria2 不可用
    docker_not_available,   ///< Docker 不可用
    docker_command_failed,  ///< Docker 命令执行失败
    rpc_error,              ///< RPC 调用错误
    internal_error          ///< 内部错误
};

/**
 * @brief communication 模块统一返回值别名
 */
template<typename T>
using comm_result = dswy::result<T, communication_error>;

/**
 * @brief ADL 重载：communication_error 的中文描述
 */
inline std::string error_message(communication_error e) {
    switch (e) {
        case communication_error::success: return "成功";
        case communication_error::process_not_running: return "进程未运行";
        case communication_error::write_failed: return "写入失败";
        case communication_error::read_failed: return "读取失败";
        case communication_error::process_start_failed: return "进程启动失败";
        case communication_error::executable_not_found: return "可执行文件未找到";
        case communication_error::python_not_found: return "Python 环境未找到";
        case communication_error::venv_creation_failed: return "虚拟环境创建失败";
        case communication_error::venv_not_found: return "虚拟环境未找到";
        case communication_error::venv_delete_failed: return "虚拟环境删除失败";
        case communication_error::uv_not_found: return "uv 包管理器未找到";
        case communication_error::ffmpeg_not_found: return "FFmpeg 未找到";
        case communication_error::media_probe_failed: return "媒体文件探测失败";
        case communication_error::download_failed: return "下载失败";
        case communication_error::model_not_found: return "模型未找到";
        case communication_error::whisper_not_available: return "Whisper 不可用";
        case communication_error::aria2_not_available: return "aria2 不可用";
        case communication_error::docker_not_available: return "Docker 不可用";
        case communication_error::docker_command_failed: return "Docker 命令执行失败";
        case communication_error::rpc_error: return "RPC 调用错误";
        case communication_error::internal_error: return "内部错误";
        default: return "未知通信错误";
    }
}

/**
 * @brief 将 communication_error 映射为 dswy::error_code
 */
inline dswy::error_code to_dswy_error(communication_error e) {
    switch (e) {
        case communication_error::success: return dswy::error_code::success;
        case communication_error::executable_not_found:
        case communication_error::python_not_found:
        case communication_error::venv_not_found:
        case communication_error::uv_not_found:
        case communication_error::ffmpeg_not_found:
        case communication_error::model_not_found:
        case communication_error::whisper_not_available:
        case communication_error::aria2_not_available:
        case communication_error::docker_not_available:
            return dswy::error_code::not_found;
        case communication_error::process_start_failed:
        case communication_error::venv_creation_failed:
        case communication_error::venv_delete_failed:
        case communication_error::download_failed:
        case communication_error::media_probe_failed:
        case communication_error::docker_command_failed:
        case communication_error::rpc_error:
            return dswy::error_code::io_error;
        case communication_error::process_not_running:
        case communication_error::write_failed:
        case communication_error::read_failed:
            return dswy::error_code::io_error;
        case communication_error::internal_error:
        default:
            return dswy::error_code::internal_error;
    }
}

} // namespace comm

// ==============================================================================
// 变量别名向后兼容区（旧函数名 to_mylib_error 内联转发到 to_dswy_error）
// ==============================================================================

namespace comm {

inline dswy::error_code to_mylib_error(communication_error e) {
    return to_dswy_error(e);
}

} // namespace comm
