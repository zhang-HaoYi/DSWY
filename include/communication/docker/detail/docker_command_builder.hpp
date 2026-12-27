/**
 * @file docker_command_builder.hpp
 * @brief Docker CLI 命令构造器
 * @details 将 command_request 及高层选项序列化为可执行的 Docker 命令字符串。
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

namespace docker_ipc::detail {

/**
 * @brief 命令构造器
 * @details 负责把结构化请求转换为安全转义后的命令行字符串。
 */
class DSWY_API command_builder {
public:
    /**
     * @brief 从通用 command_request 构造命令字符串
     * @param req 请求对象
     * @return 构造好的命令字符串
     */
    static std::string build(const command_request& req);

    /**
     * @brief 构造 docker run 命令
     * @param image 镜像名
     * @param command 容器内要执行的命令（可为空）
     * @param opts 运行选项
     * @return 命令字符串
     */
    static std::string build_run(const std::string& image,
                                  const std::vector<std::string>& command,
                                  const run_options& opts);

    /**
     * @brief 构造 docker exec 命令
     * @param container 容器 ID 或名称
     * @param command 要执行的命令
     * @param opts exec 选项
     * @return 命令字符串
     */
    static std::string build_exec(const std::string& container,
                                   const std::vector<std::string>& command,
                                   const exec_options& opts);

    /**
     * @brief 构造 docker build 命令
     * @param path 构建上下文路径
     * @param tag 镜像标签
     * @param options 额外选项
     * @return 命令字符串
     */
    static std::string build_build(const std::string& path,
                                    const std::string& tag,
                                    const std::map<std::string, std::string>& options);

    /**
     * @brief 构造 docker network create 命令
     * @param name 网络名称
     * @param driver 驱动类型
     * @param options 额外选项
     * @return 命令字符串
     */
    static std::string build_network_create(const std::string& name,
                                             const std::string& driver,
                                             const std::map<std::string, std::string>& options);

    /**
     * @brief 安全转义单个参数
     * @param arg 原始参数
     * @return 转义后的参数
     */
    static std::string escape_arg(const std::string& arg);
};

} // namespace docker_ipc::detail
