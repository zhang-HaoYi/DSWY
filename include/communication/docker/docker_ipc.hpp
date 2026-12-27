/**
 * @file docker_ipc.hpp
 * @brief Docker IPC 客户端库
 * @details 仿 aria2c 进程间通信架构，提供 Docker 命令透传与常用命令封装。
 *          Linux 平台完整实现，Windows 平台保留完全一致 API 但内部为空桩。
 *
 * 使用示例：
 * @code
 * docker_ipc::docker_client client;
 *
 * // 透传执行原始命令
 * auto result = client.execute_raw("docker --version");
 * if (result.ok()) {
 *     std::cout << result.value().stdout_text;
 * }
 *
 * // 封装接口
 * auto list_result = client.container_ps(true);
 * if (list_result.ok()) {
 *     for (const auto& c : list_result.value()) {
 *         std::cout << c.id << " " << c.names << "\\n";
 *     }
 * }
 * @endcode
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


#include "docker_error.hpp"
#include "docker_result.hpp"
#include "docker_types.hpp"
#include "detail/docker_transport.hpp"
#include "detail/docker_command_builder.hpp"
#include <memory>
#include <string>
#include <vector>
#include <map>

namespace docker_ipc {

/**
 * @brief Docker IPC 客户端外观类
 * @details 提供 Docker 命令的透传执行与常用命令的高层封装。
 *          所有公共方法均返回 mylib::result<T, docker_error>。
 */
class DSWY_API docker_client {
public:
    /**
     * @brief 构造函数
     */
    docker_client();

    /**
     * @brief 析构函数
     */
    ~docker_client();

    // 禁止拷贝，允许移动
    docker_client(const docker_client&) = delete;
    docker_client& operator=(const docker_client&) = delete;
    docker_client(docker_client&&) noexcept;
    docker_client& operator=(docker_client&&) noexcept;

    // ======================== 通用查询 ========================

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
     * @brief 获取库版本
     * @return 版本字符串
     */
    static std::string version();

    // ======================== 原始命令透传 ========================

    /**
     * @brief 执行用户输入的原始 Docker 命令字符串
     * @param raw_command 原始命令字符串，必须以 "docker" 开头
     * @param timeout_sec 超时时间（秒）
     * @return 命令响应
     */
    docker_result<command_response> execute_raw(const std::string& raw_command, int timeout_sec = 60);

    /**
     * @brief 执行通用 command_request
     * @param req 请求对象
     * @param timeout_sec 超时时间（秒）
     * @return 命令响应
     */
    docker_result<command_response> execute_request(const command_request& req, int timeout_sec = 60);

    // ======================== 容器管理 ========================

    /**
     * @brief 运行新容器
     * @param image 镜像名
     * @param command 容器启动后执行的命令
     * @param opts 运行选项
     * @return 容器 ID 或错误
     */
    docker_result<std::string> container_run(const std::string& image,
                                              const std::vector<std::string>& command = {},
                                              const run_options& opts = run_options{});

    /**
     * @brief 列出容器
     * @param all 是否包含已停止容器
     * @return 容器列表
     */
    docker_result<std::vector<container_info>> container_ps(bool all = false);

    /**
     * @brief 启动容器
     * @param id 容器 ID 或名称
     * @return 操作结果
     */
    docker_result<void> container_start(const std::string& id);

    /**
     * @brief 停止容器
     * @param id 容器 ID 或名称
     * @param timeout 等待超时（秒）
     * @return 操作结果
     */
    docker_result<void> container_stop(const std::string& id, int timeout = 10);

    /**
     * @brief 删除容器
     * @param id 容器 ID 或名称
     * @param force 是否强制删除
     * @return 操作结果
     */
    docker_result<void> container_rm(const std::string& id, bool force = false);

    /**
     * @brief 在运行中的容器内执行命令
     * @param id 容器 ID 或名称
     * @param command 要执行的命令
     * @param opts exec 选项
     * @return 命令输出
     */
    docker_result<std::string> container_exec(const std::string& id,
                                               const std::vector<std::string>& command,
                                               const exec_options& opts = exec_options{});

    /**
     * @brief 获取容器日志
     * @param id 容器 ID 或名称
     * @param tail 显示最近多少行
     * @return 日志内容
     */
    docker_result<std::string> container_logs(const std::string& id, int tail = 100);

    /**
     * @brief 查看容器详情
     * @param id 容器 ID 或名称
     * @return JSON 详情
     */
    docker_result<nlohmann::json> container_inspect(const std::string& id);

    // ======================== 镜像操作 ========================

    /**
     * @brief 列出镜像
     * @return 镜像列表
     */
    docker_result<std::vector<image_info>> image_list();

    /**
     * @brief 拉取镜像
     * @param name 镜像名
     * @param tag 标签
     * @return 操作结果
     */
    docker_result<void> image_pull(const std::string& name, const std::string& tag = "latest");

    /**
     * @brief 删除镜像
     * @param id 镜像 ID 或名称
     * @param force 是否强制删除
     * @return 操作结果
     */
    docker_result<void> image_rm(const std::string& id, bool force = false);

    /**
     * @brief 构建镜像
     * @param path 构建上下文路径
     * @param tag 镜像标签
     * @param options 额外选项
     * @return 构建输出
     */
    docker_result<std::string> image_build(const std::string& path,
                                            const std::string& tag,
                                            const std::map<std::string, std::string>& options = {});

    // ======================== 网络配置 ========================

    /**
     * @brief 列出网络
     * @return 网络列表
     */
    docker_result<std::vector<network_info>> network_list();

    /**
     * @brief 创建网络
     * @param name 网络名称
     * @param driver 驱动类型
     * @param options 额外选项
     * @return 操作结果
     */
    docker_result<void> network_create(const std::string& name,
                                        const std::string& driver = "bridge",
                                        const std::map<std::string, std::string>& options = {});

    /**
     * @brief 删除网络
     * @param id 网络 ID 或名称
     * @return 操作结果
     */
    docker_result<void> network_rm(const std::string& id);

    /**
     * @brief 查看网络详情
     * @param id 网络 ID 或名称
     * @return JSON 详情
     */
    docker_result<nlohmann::json> network_inspect(const std::string& id);

private:
    std::unique_ptr<detail::docker_transport> transport_;
};

} // namespace docker_ipc
