/**
 * @file server_process.hpp
 * @brief llama-server 子进程封装与 argv 构建（实现细节）
 * @details 对 comm::ProcessPipe 的薄包装（PIMPL，不在此头引入进程管道头），
 *          外加 ServerConfig 到 argv 数组的纯函数构建，便于单测钉住参数口径。
 *          约束：detail 符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 *          公共头不得包含。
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


#include "../llama_error.hpp"
#include "../llama_types.hpp"
#include <memory>
#include <string>
#include <vector>

namespace comm {
class ProcessPipe;
} // namespace comm

namespace comm::llama::detail {

/**
 * @brief 按 ServerConfig 构建 llama-server 的 argv（不含可执行文件本身）
 * @details 顺序：--model（可选）--host --port --ctx-size（可选）--threads（可选）
 *          再原样追加 extra_args；空 host 回退 127.0.0.1。
 */
DSWY_API std::vector<std::string> build_server_argv(const ServerConfig& config);

/**
 * @brief 子进程句柄封装：spawn / 探活 / 退出码 / 强停 / 原生句柄
 * @details 单个实例只承载一轮进程；再次 spawn 会先回收上一轮。
 *          强停（terminate）幂等，内部走 ProcessPipe::stop（先等待后强制终止）。
 */
class DSWY_API ServerProcess {
public:
    ServerProcess();
    ~ServerProcess();

    ServerProcess(const ServerProcess&) = delete;
    ServerProcess& operator=(const ServerProcess&) = delete;

    /**
     * @brief 以 argv 数组启动子进程
     * @param executable 可执行文件（UTF-8）
     * @param argv 参数列表（逐项按 argv 语义传递，元字符不解释）
     * @param working_dir 工作目录；空则继承父进程
     */
    llama_result<void> spawn(const std::string& executable,
                             const std::vector<std::string>& argv,
                             const std::string& working_dir);

    /// 是否已有进程对象（spawn 成功后为 true，直到对象析构）
    bool spawned() const noexcept;

    /// 进程是否仍存活
    bool alive() const;

    /// 进程退出码（未退出或无进程为 0）
    unsigned long exit_code() const;

    /// 强制停止并回收资源（幂等）
    void terminate();

    /// 平台原生句柄（Windows HANDLE / POSIX pid 转指针；无进程为 nullptr）
    void* native_handle() const;

    /// 进程 PID（无进程为 0）
    unsigned long process_id() const;

private:
    std::unique_ptr<comm::ProcessPipe> pipe_;
};

} // namespace comm::llama::detail
