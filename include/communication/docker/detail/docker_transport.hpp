/**
 * @file docker_transport.hpp
 * @brief Docker 命令传输层
 * @details 负责执行 Docker 命令并解析响应。Linux 下真实执行，Windows 下为空桩。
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


#include "../docker_types.hpp"
#include "../docker_result.hpp"
#include <string>
#include <memory>

namespace docker_ipc::detail {

/**
 * @brief Docker 命令传输层
 * @details 参考 aria2c 的 rpc_transport，将请求转换为系统命令并返回响应。
 */
class DSWY_API docker_transport {
public:
    docker_transport();
    ~docker_transport();

    docker_transport(const docker_transport&) = delete;
    docker_transport& operator=(const docker_transport&) = delete;

    /**
     * @brief 检查 docker 可执行文件是否可用
     * @return 是否可用
     */
    static bool is_docker_available();

    /**
     * @brief 检查 Docker daemon 是否正在运行
     * @return 是否运行中
     */
    static bool is_daemon_running();

    /**
     * @brief 执行构造好的 Docker 命令字符串
     * @param command 完整命令字符串（含 "docker" 前缀）
     * @param timeout_sec 超时时间（秒，0 表示不超时）
     @return 命令响应或错误
     */
    docker_result<command_response> execute(const std::string& command, int timeout_sec = 60);

    /**
     * @brief 执行通用 command_request
     * @param req 请求对象
     * @param timeout_sec 超时时间（秒）
     * @return 命令响应或错误
     */
    docker_result<command_response> execute_request(const command_request& req, int timeout_sec = 60);

    /**
     * @brief 执行原始命令字符串（用户直接传入）
     * @param raw_command 用户输入的原始命令字符串
     * @param timeout_sec 超时时间（秒）
     * @return 命令响应或错误
     */
    docker_result<command_response> execute_raw(const std::string& raw_command, int timeout_sec = 60);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace docker_ipc::detail
