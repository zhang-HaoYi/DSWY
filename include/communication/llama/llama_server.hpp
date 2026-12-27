/**
 * @file llama_server.hpp
 * @brief llama-server 子进程生命周期管理
 * @details 启动（argv 化）/ 就绪轮询（HTTP health + 超时 + 进程死亡检测）/
 *          停止（HTTP 优雅停机 + 强制兜底）与状态、句柄管理。
 *          进程管道与 HTTP 传输均为实现细节：本头不引入
 *          communication/process_pipe.hpp，也不引入 detail 头。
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


#include "llama_api.hpp"
#include "llama_error.hpp"
#include "llama_types.hpp"
#include <cstdint>
#include <memory>

namespace comm::llama {

/**
 * @brief llama-server 进程生命周期门面（PIMPL）
 * @details 单线程使用；非拷贝、可移动。析构时若进程仍存活则强制停止
 *          （不发 HTTP，保证析构快速返回；优雅停机请显式调用 stop）。
 */
class DSWY_API LlamaServer {
public:
    LlamaServer();
    ~LlamaServer();

    LlamaServer(const LlamaServer&) = delete;
    LlamaServer& operator=(const LlamaServer&) = delete;
    LlamaServer(LlamaServer&& other) noexcept;
    LlamaServer& operator=(LlamaServer&& other) noexcept;

    /**
     * @brief 启动子进程（argv 数组，不经文本 shell）
     * @param config 启动配置（executable_path 必填、port 必须 1..65535）
     * @details 进程仍在运行时重复 start 返回 invalid_state；
     *          上一轮已停止/失败后允许再次 start（重新拉起）。
     */
    llama_result<void> start(const ServerConfig& config);

    /// 用 config 的 ready_timeout_ms/ready_interval_ms 等待就绪
    llama_result<void> wait_ready();

    /**
     * @brief 等待 /health 就绪
     * @param timeout_ms 总超时（必须为正）
     * @param interval_ms 轮询间隔（必须为正）
     * @param transport 可注入传输（mock/自定义）；空则用内置 socket 传输
     * @details 每次轮询先查进程存活：进程退出返回 process_not_running 并把
     *          状态置为 failed；传输错误按未就绪重试；超时返回 timeout。
     */
    llama_result<void> wait_ready(int timeout_ms, int interval_ms,
                                  std::shared_ptr<HttpTransport> transport = nullptr);

    /**
     * @brief 停止子进程：优雅（HTTP shutdown 端点）+ 强制兜底
     * @return StopReport（graceful/was_running）；未启动返回 invalid_state
     * @details shutdown_path 非空且 POST 返回 2xx 时，在 stop_grace_ms 内等待
     *          进程自行退出；否则（端点缺失/请求失败/等待超时）强制停止兜底。
     *          幂等：已停止的实例再次 stop 返回 was_running=false 的成功。
     */
    llama_result<StopReport> stop();

    ServerState state() const noexcept;

    /// 进程是否存活（未启动或已退出为 false）
    bool process_alive() const;

    /// 进程退出码（未退出/未知为 0；强停后为停止方写入值）
    unsigned long process_exit_code() const;

    /// 进程 PID（未启动为 0）
    unsigned long process_id() const;

    /// 平台原生进程句柄（Windows 为 HANDLE，POSIX 为 pid 转指针；无则 nullptr）
    void* native_process_handle() const;

    const ServerConfig& config() const noexcept;

    /**
     * @brief 取本进程 HTTP 接口面
     * @param transport 可注入传输；空则用内置 socket 传输
     * @details 未 start 时按配置默认值（127.0.0.1:8080）构造。
     */
    LlamaApi api(std::shared_ptr<HttpTransport> transport = nullptr) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace comm::llama
