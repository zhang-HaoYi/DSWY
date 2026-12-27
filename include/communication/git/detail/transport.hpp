/**
 * @file transport.hpp
 * @brief git 下层执行层（实现细节）
 * @details 三层结构中的最底层：
 *          - CommandRunner：执行器抽象（依赖注入点，测试可注入 mock，生产用
 *            ProcessRunner）；
 *          - ProcessRunner：comm::ProcessPipe argv 化一次性执行，不拼 shell 字符串；
 *          - make_*_argv：各操作的 argv 构造与参数校验（纯函数，可单测）。
 *
 * 约束：
 *          - 公共头不得暴露进程管道细节：本头不引入 communication 的进程管道头，
 *            ProcessRunner 的实现只在 src 侧 transport.cpp 中出现；
 *          - 环境变量与路径均为 UTF-8；
 *          - 本目录（detail/）的符号跨 TU（含单测）使用，以 DSWY_API 导出
 *            （非对外承诺 API），仅 git 子模块内部与单测使用。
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


#include "../git_error.hpp"
#include "../git_types.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace comm::git::detail {

/**
 * @brief 一次性命令执行结果（二进制安全）
 */
struct ExecResult {
    unsigned long exit_code = 0;  ///< 子进程退出码
    std::string out;              ///< stdout 原始字节
    std::string err;              ///< stderr 摘要（截断，用于错误信息）
    bool timed_out = false;       ///< 是否因超时被中止
};

/**
 * @brief 执行器抽象（依赖注入点）
 * @details 生产路径用 ProcessRunner；单测可注入 fake_runner 记录 argv 并返回
 *          脚本化结果，从而在无 git 环境下覆盖参数构造与错误归一化。
 */
class DSWY_API CommandRunner {
public:
    CommandRunner() = default;
    virtual ~CommandRunner() = default;

    CommandRunner(const CommandRunner&) = default;
    CommandRunner& operator=(const CommandRunner&) = default;
    CommandRunner(CommandRunner&&) = default;
    CommandRunner& operator=(CommandRunner&&) = default;

    /**
     * @brief 执行一次 argv 化子进程
     * @param executable 可执行文件路径（UTF-8）
     * @param argv 启动参数（第一项是子命令，如 clone / pull）
     * @param timeout_ms 超时（毫秒）；<= 0 由实现取默认值
     * @param max_output_bytes 输出上限（字节）；<= 0 由实现取默认值
     * @return ExecResult；启动失败/读写失败/输出超限返回对应 GitError
     */
    virtual GitResult<ExecResult> run(const std::string& executable,
                                        const std::vector<std::string>& argv,
                                        int timeout_ms,
                                        std::size_t max_output_bytes) = 0;

    /**
     * @brief 执行一次 argv 化子进程并逐块上报输出
     * @details 默认实现忽略回调并转调 run；需要进度上报的执行器覆盖此方法。
     *          回调按 stdout/stderr 到达顺序逐块触发，不受 max_output_bytes 截断影响。
     */
    virtual GitResult<ExecResult> run_with_progress(const std::string& executable,
                                                      const std::vector<std::string>& argv,
                                                      int timeout_ms,
                                                      std::size_t max_output_bytes,
                                                      const GitProgressFn& on_progress = {});
};

/**
 * @brief 默认执行器：comm::ProcessPipe argv 化执行
 * @details 不引入文本 shell，不拼接命令行；stdout/stderr 由进程管道后台读线程
 *          同步排空，避免子进程写满管道缓冲导致死锁。
 */
class DSWY_API ProcessRunner final : public CommandRunner {
public:
    GitResult<ExecResult> run(const std::string& executable,
                                const std::vector<std::string>& argv,
                                int timeout_ms,
                                std::size_t max_output_bytes) override;

    GitResult<ExecResult> run_with_progress(const std::string& executable,
                                              const std::vector<std::string>& argv,
                                              int timeout_ms,
                                              std::size_t max_output_bytes,
                                              const GitProgressFn& on_progress = {}) override;
};

/// 构造 git clone 参数（校验 url/destination 非空且无控制字符；位置参数前插 --）
DSWY_API GitResult<std::vector<std::string>> make_clone_argv(const std::string& url,
                                                             const std::string& destination,
                                                             const CloneOptions& options);

/// 构造 git -C <dir> pull 参数（校验 repo_dir 非空且无控制字符）
DSWY_API GitResult<std::vector<std::string>> make_pull_argv(const std::string& repo_dir,
                                                            const PullOptions& options);

/// 构造 git --version 参数
DSWY_API GitResult<std::vector<std::string>> make_version_argv();

/**
 * @brief 执行结果归一化（超时/非零退出 → 对应 GitError）
 * @param operation 子命令名（clone / pull / --version），用于错误信息
 * @return 成功返回 success；超时返回 timeout；退出码非 0 返回 nonzero_exit
 *         （message 含 stderr 摘要，截断到 1 KiB）
 */
DSWY_API GitResult<void> normalize(const std::string& operation, const ExecResult& value);

} // namespace comm::git::detail
