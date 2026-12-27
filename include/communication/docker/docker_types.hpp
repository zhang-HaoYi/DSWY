/**
 * @file docker_types.hpp
 * @brief Docker IPC 子模块公共类型定义
 * @details 包含命令请求/响应结构体、容器/镜像/网络信息结构体，
 *          数据格式设计参考 aria2c 的请求/响应模式。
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


#include "../../mylib/result.hpp"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include <map>
#include <cstdint>

namespace docker_ipc {

/**
 * @brief Docker 命令请求结构体
 * @details 将高层 API 调用序列化为 Docker CLI 命令字符串。
 */
struct DSWY_API command_request {
    std::string method;                       ///< 方法名，如 "container.run"、"image.pull"
    std::vector<std::string> positional;      ///< 位置参数列表
    std::map<std::string, std::string> options; ///< 选项映射（键值对）
    std::map<std::string, std::string> env;   ///< 额外环境变量

    /**
     * @brief 向位置参数列表追加参数
     * @param args 要追加的参数
     * @return 自身引用，支持链式调用
     */
    command_request& add_positional(std::initializer_list<std::string> args);

    /**
     * @brief 设置选项
     * @param key 选项名
     * @param value 选项值
     * @return 自身引用，支持链式调用
     */
    command_request& set_option(const std::string& key, const std::string& value);
};

/**
 * @brief Docker 命令响应结构体
 * @details 封装命令执行后的退出码、标准输出、标准错误及可选的 JSON 解析结果。
 */
struct DSWY_API command_response {
    bool success = false;     ///< 命令是否成功执行（exit_code == 0）
    int exit_code = 0;        ///< 进程退出码
    std::string stdout_text;  ///< 标准输出文本
    std::string stderr_text;  ///< 标准错误文本
    nlohmann::json parsed;    ///< 尝试按 JSON 解析后的结果（解析失败时为空对象）
};

/**
 * @brief 容器信息结构体
 */
struct DSWY_API container_info {
    std::string id;        ///< 容器短 ID
    std::string image;     ///< 镜像名
    std::string command;   ///< 启动命令
    std::string created;   ///< 创建时间
    std::string status;    ///< 状态（如 Up、Exited）
    std::string ports;     ///< 端口映射字符串
    std::string names;     ///< 容器名称

    /**
     * @brief 从 docker ps --format json 的单行 JSON 解析
     * @param json 单行 JSON 对象
     * @return 解析后的容器信息
     */
    static container_info parse_from_json(const nlohmann::json& json);
};

/**
 * @brief 镜像信息结构体
 */
struct DSWY_API image_info {
    std::string id;        ///< 镜像 ID
    std::string repository; ///< 仓库名
    std::string tag;       ///< 标签
    std::string created;   ///< 创建时间
    std::string size;      ///< 大小字符串

    /**
     * @brief 从 docker images --format json 的单行 JSON 解析
     * @param json 单行 JSON 对象
     * @return 解析后的镜像信息
     */
    static image_info parse_from_json(const nlohmann::json& json);
};

/**
 * @brief 网络信息结构体
 */
struct DSWY_API network_info {
    std::string id;        ///< 网络 ID
    std::string name;      ///< 网络名称
    std::string driver;    ///< 驱动类型
    std::string scope;     ///< 作用域

    /**
     * @brief 从 docker network ls --format json 的单行 JSON 解析
     * @param json 单行 JSON 对象
     * @return 解析后的网络信息
     */
    static network_info parse_from_json(const nlohmann::json& json);
};

/**
 * @brief exec 命令执行选项
 */
struct DSWY_API exec_options {
    bool interactive = false;   ///< 是否交互式（-i）
    bool tty = false;           ///< 是否分配 TTY（-t）
    bool detach = false;        ///< 是否在后台运行（-d）
    std::string user;           ///< 以指定用户执行（--user）
    std::string workdir;        ///< 工作目录（--workdir）
    std::map<std::string, std::string> env; ///< 环境变量（--env）
};

/**
 * @brief 容器运行选项
 */
struct DSWY_API run_options {
    std::string name;                ///< 容器名称（--name）
    std::vector<std::string> ports;  ///< 端口映射（-p）
    std::vector<std::string> volumes; ///< 卷映射（-v）
    std::vector<std::string> env;    ///< 环境变量（-e）
    std::vector<std::string> labels; ///< 标签（-l）
    std::string network;             ///< 网络（--network）
    bool detach = true;              ///< 是否在后台运行（-d）
    bool remove = false;             ///< 停止后自动删除（--rm）
    std::string memory;              ///< 内存限制（--memory）
    std::string cpu;                 ///< CPU 限制（--cpus）
};

} // namespace docker_ipc
