/**
 * @file transport.hpp
 * @brief adb 下层传输层（实现细节）
 * @details 只经 comm::ProcessPipe + adb CLI 与设备交互：
 *          - argv 化一次性执行（exec / exec-out 二进制 / exec-in）
 *          - 持久 shell 会话（ack 哨兵 + 超时 + 失败重试 + 进程清理）
 *
 * 约束：
 * - 公共头不得暴露进程管道/线程池细节：本头只前置声明 Impl，不引入
 *   communication 的进程管道实现头；
 * - 环境变量与路径均为 UTF-8；
 * - 本目录（detail/）的符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API），
 *   仅 adb 子模块内部与单测使用。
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


#include "../adb_config.hpp"
#include "../adb_error.hpp"
#include "../adb_types.hpp"
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace comm::adb::detail {

/**
 * @brief 一次性命令执行选项
 */
struct exec_options {
    int timeout_ms = 0;                 ///< 0 表示使用 adb_config::exec_timeout_ms
    std::size_t max_output_bytes = 0;   ///< 0 表示使用 adb_config::max_output_bytes
    bool strip_cr = false;              ///< 文本模式：把 \r\n 归一化为 \n
};

/**
 * @brief 一次性命令执行结果（二进制安全）
 */
struct exec_result {
    unsigned long exit_code = 0;  ///< 子进程退出码
    std::string out;              ///< stdout 原始字节（strip_cr 时已归一化）
    std::string err;              ///< stderr 摘要（截断，用于错误信息）
    bool timed_out = false;       ///< 是否因超时被中止
};

class adb_transport;

/**
 * @brief 持久 shell 会话
 * @details 启动一个常驻子进程（通常是 adb shell），向其 stdin 逐条写命令，
 *          用 ack 哨兵判定单条命令完成；ack 超时会自动重启会话并重试一次
 *          （次数由 adb_config::max_shell_restarts 控制），失败/析构时清理进程。
 *
 * 协议：每条命令写成 { <device command>; } 2>/dev/null; echo <ack_token>$?\n，
 * 读取 stdout 直到出现「整行 == ack_token 或 ack_token + <退出码数字>」，返回该行之前的输出
 * （剥离 \r）；退出码非 0 时返回 adb_error::nonzero_exit（不再把失败命令当成成功）。
 * 说明：adb shell 默认关闭 PTY（adb_config::prefer_no_pty 追加 -T），
 * 因此不会出现设备侧命令回显把哨兵提前带回来的情况。
 */
class DSWY_API shell_session {
public:
    shell_session();
    ~shell_session();

    shell_session(shell_session&&) noexcept;
    shell_session& operator=(shell_session&&) noexcept;
    shell_session(const shell_session&) = delete;
    shell_session& operator=(const shell_session&) = delete;

    /**
     * @brief 通过 adb_transport 启动 adb shell 会话
     * @param transport 已就绪的传输层（adb 路径已解析、serial 已校验）
     */
    adb_result<void> start(const adb_transport& transport);

    /**
     * @brief 以任意可执行文件启动会话（协议相同，供单测/内部复用）
     * @param executable 可执行文件路径（UTF-8）
     * @param argv 启动参数
     * @param config 会话参数（ack 超时、重启次数、输出上限）
     */
    adb_result<void> start_with(const std::string& executable,
                                const std::vector<std::string>& argv,
                                const adb_config& config = adb_config{});

    /**
     * @brief 顺序执行一批命令并等待每条的 ack
     * @param commands 每条命令是一个 argv（将被逐个参数转义后发给设备 shell）
     * @param timeout_ms 单条命令 ack 超时；0 表示 adb_config::shell_ack_timeout_ms
     * @return 所有命令输出拼接；协议层失败返回对应错误
     *
     * 注意：某个参数含控制字符/NUL/CR/LF 时返回 invalid_argument；
     * 会话未运行返回 shell_not_running；ack 超时且重启仍失败返回 shell_ack_timeout。
     */
    adb_result<std::string> run_batch(const std::vector<std::vector<std::string>>& commands,
                                      int timeout_ms = 0);

    /// 关闭会话并清理子进程（幂等）
    void close();

    /// 会话进程是否仍在运行
    bool running() const;

    /// ack 超时导致的自动重启次数（诊断用）
    int restart_count() const;

    /**
     * @brief 最近一条命令写入 stdin 的耗时（微秒）
     * @details 用于证明「库侧 submit 开销」与「设备侧执行开销」的分界（触控延迟分析）：
     *          写管道通常是个位数微秒，端到端延迟几乎全部来自设备执行。
     */
    std::uint64_t last_write_us() const;

    /// 最近一次错误的描述（诊断用）
    const std::string& last_error() const;

private:
    friend class adb_transport;
    struct Impl;
    explicit shell_session(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/**
 * @brief adb 传输层
 * @details 持有解析后的 adb 路径与 config；所有 adb 交互都走 argv 化的
 *          子进程执行（ProcessPipe），不做文本 shell 拼接。
 */
class DSWY_API adb_transport {
public:
    adb_transport(const adb_transport&) = default;
    adb_transport& operator=(const adb_transport&) = default;
    adb_transport(adb_transport&&) noexcept = default;
    adb_transport& operator=(adb_transport&&) noexcept = default;

    /**
     * @brief 解析 adb 路径并校验 serial，创建传输层
     * @param config 配置（adb_path 为空时按环境变量/PATH 解析）
     */
    static adb_result<adb_transport> create(adb_config config);

    const adb_config& config() const noexcept { return config_; }
    const std::string& adb_path() const noexcept { return config_.adb_path; }
    bool ready() const noexcept { return !config_.adb_path.empty(); }

    /// adb 全局参数（当前只有 "-s <serial>"）
    std::vector<std::string> global_args() const;

    /**
     * @brief 执行任意可执行文件（二进制安全，供内部与单测复用）
     * @param executable 可执行文件路径
     * @param argv 参数列表
     * @param opts 超时/输出上限/strip_cr
     * @param stdin_data 非空时在启动后写入子进程 stdin（大块数据可能阻塞，建议 < 64 KiB）
     * @return exec_result；启动失败/读写失败/输出超限返回错误
     *
     * 注意：comm::ProcessPipe 不提供 stdin 半关闭接口，因此使用 stdin_data 时
     * 远端命令必须在消费完预期数据后自行退出（例如 head -c N），否则超时。
     */
    adb_result<exec_result> run(const std::string& executable,
                                const std::vector<std::string>& argv,
                                const exec_options& opts = exec_options{},
                                const std::string* stdin_data = nullptr) const;

    /**
     * @brief adb shell（文本）：argv 逐个设备侧转义，输出剥离 \r
     * @return exit_code 非 0 时返回 nonzero_exit（message 含 stderr 摘要）
     */
    adb_result<exec_result> exec(const std::vector<std::string>& argv,
                                 const exec_options& opts = exec_options{}) const;

    /**
     * @brief adb exec-out（原始二进制）
     * @return 原始 stdout 字节；exit_code 非 0 时返回 nonzero_exit
     */
    adb_result<std::string> exec_out(const std::vector<std::string>& argv,
                                     const exec_options& opts = exec_options{}) const;

    /**
     * @brief adb exec-in（向设备命令的 stdin 写入数据）
     * @param argv 设备侧命令 argv
     * @param stdin_data 写入数据
     * @return 执行结果；远端需自行消费数据后退出，否则 timeout
     */
    adb_result<exec_result> exec_in(const std::vector<std::string>& argv,
                                    const std::string& stdin_data,
                                    const exec_options& opts = exec_options{}) const;

    /// 创建（未启动的）shell 会话
    shell_session create_shell() const;

    /// 创建并启动 adb shell 会话
    adb_result<shell_session> open_shell() const;

private:
    explicit adb_transport(adb_config config);

    adb_result<exec_result> run_adb_command(const std::string& adb_command,
                                            const std::vector<std::string>& argv,
                                            const exec_options& opts,
                                            const std::string* stdin_data) const;

    adb_config config_;
};

} // namespace comm::adb::detail
