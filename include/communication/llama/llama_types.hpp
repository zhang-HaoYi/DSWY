/**
 * @file llama_types.hpp
 * @brief llama 子模块公共值类型
 * @details 启动配置、子进程状态机、停机与健康/推理的结构化结果。
 *          本头只放纯数据类型与枚举，不含实现细节。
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


#include <cstdint>
#include <ostream>
#include <string>
#include <vector>

namespace comm::llama {

/**
 * @brief llama-server 子进程状态机
 * @details 转移：idle -> running -> stopping -> stopped；
 *          等待就绪期间进程退出或强停失败转入 failed（failed 可再次 start）。
 */
enum class ServerState {
    idle,      ///< 未启动
    running,   ///< 已拉起（是否就绪由 health 判定，与进程存活是两回事）
    stopping,  ///< 停止流程进行中（优雅停机等待或强制兜底）
    stopped,   ///< 已停止（正常停止或自行退出）
    failed     ///< 异常终止（启动失败、等待就绪期间退出、强停失败）
};

/**
 * @brief ServerState 的流输出重载（测试断言与日志用）
 */
inline std::ostream& operator<<(std::ostream& os, ServerState s) {
    switch (s) {
        case ServerState::idle: os << "idle"; break;
        case ServerState::running: os << "running"; break;
        case ServerState::stopping: os << "stopping"; break;
        case ServerState::stopped: os << "stopped"; break;
        case ServerState::failed: os << "failed"; break;
        default: os << "unknown"; break;
    }
    return os;
}

/**
 * @brief llama-server 启动与运行配置
 * @details 全部参数经 argv 数组传递（不经文本 shell）；数值字段为 0 时
 *          不生成对应命令行开关。
 */
struct ServerConfig {
    std::string executable_path;                 ///< llama-server 可执行文件（UTF-8）
    std::string model_path;                      ///< 模型文件路径；空则不传 --model
    std::string host = "127.0.0.1";              ///< 监听地址（探活与 HTTP 面用）
    std::uint16_t port = 8080;                   ///< 监听端口（1..65535）
    int ctx_size = 0;                            ///< 上下文长度；0 则不传 --ctx-size
    int threads = 0;                             ///< 推理线程数；0 则不传 --threads
    std::vector<std::string> extra_args;         ///< 原样透传的尾部参数（含空格/元字符也按单参传递）
    std::string working_dir;                     ///< 子进程工作目录；空则继承父进程
    std::string shutdown_path = "/admin/shutdown";  ///< 优雅停机端点；空则跳过优雅停机直接强停
    int ready_timeout_ms = 30000;                ///< wait_ready 默认总超时
    int ready_interval_ms = 100;                 ///< wait_ready 默认轮询间隔
    int stop_grace_ms = 3000;                    ///< 优雅停机等待进程自行退出的上限
};

/**
 * @brief stop() 的结构化结果
 */
struct StopReport {
    bool graceful = false;    ///< 是否经 HTTP 优雅停机且进程自行退出（false = 强制兜底）
    bool was_running = false; ///< 调用时进程是否仍在运行
};

/**
 * @brief /health 的结构化结果
 * @details 任何 HTTP 响应都算传输成功（就绪与否看 ready）；只有传输层失败
 *          才是 llama_result 错误。llama-server 加载模型期间返回 503。
 */
struct HealthReport {
    bool ready = false;       ///< 2xx 即视为就绪
    int status_code = 0;      ///< 原始状态码（未收到响应时为 0）
    std::string status;       ///< 响应体 status 字段（缺失时为空）
    std::string body;         ///< 原始响应体（保留扩展字段）
};

/**
 * @brief 推理请求（POST /completion 薄封装）
 * @details 负值/空值字段不写入请求 JSON（n_predict < 0、temperature < 0、stop 为空）。
 */
struct CompletionRequest {
    std::string prompt;                     ///< 提示词（必填，非空）
    int n_predict = -1;                     ///< 最大生成 token 数；负值不传
    float temperature = -1.0f;              ///< 采样温度；负值不传
    std::vector<std::string> stop;          ///< 停止词列表；为空不传
};

/**
 * @brief 推理响应（结构化字段 + 原始 JSON）
 */
struct CompletionResponse {
    std::string content;          ///< 生成文本（content 字段）
    std::string stop_reason;      ///< 停止原因（stop_reason，兼容旧字段 stop）
    int tokens_predicted = -1;    ///< 预测 token 数（tokens_predicted，缺失为 -1）
    std::string raw_json;         ///< 原始响应体（扩展字段保底）
};

} // namespace comm::llama
