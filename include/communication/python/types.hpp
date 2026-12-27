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


/**
 * @file types.hpp
 * @brief Python 模块类型定义
 * @details 定义 Python 模块中使用的枚举类型和结构体
 */

namespace python {

/**
 * @brief 服务状态枚举
 * @details 用于表示 Python 服务进程的运行状态
 */
typedef enum {
    STOPPED = 0,      ///< 已停止
    STARTING = 1,     ///< 启动中
    RUNNING = 2,      ///< 运行中
    STOPPING = 3,     ///< 停止中
    SERVICE_ERROR = 4 ///< 错误状态
} ServiceStatus;

/**
 * @brief 脚本状态枚举
 * @details 用于表示 Python 脚本的执行状态
 */
typedef enum {
    SCRIPT_STOPPED = 0,  ///< 已停止
    SCRIPT_STARTING = 1, ///< 启动中
    SCRIPT_RUNNING = 2,  ///< 运行中
    SCRIPT_STOPPING = 3, ///< 停止中
    SCRIPT_ERROR = 4     ///< 错误状态
} ScriptStatus;

/**
 * @brief 消息类型枚举
 * @details 用于进程间通信时的消息分类
 */
typedef enum {
    COMMAND = 0,    ///< 命令消息
    RESPONSE = 1,   ///< 响应消息
    ERROR_MSG = 2   ///< 错误消息
} MessageType;

/**
 * @brief 资源使用情况结构体
 * @details 用于监控 Python 进程的资源占用
 */
typedef struct {
    float cpu_usage;      ///< CPU 使用率（0-100）
    float memory_usage;   ///< 内存使用率（0-100）
    float disk_usage;     ///< 磁盘使用率（0-100）
    float network_usage;  ///< 网络使用率（0-100）
} ResourceUsage;

} // namespace python
