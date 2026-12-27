/**
 * @file adb_session.hpp
 * @brief adb 设备会话门面（设备绑定、命令直传、文件与安装、组件复用）
 * @details T6 的上层入口之一：一个 adb_session 绑定一台设备（或 adb 默认设备），
 *          负责「生命周期状态机 + 命令直传安全 + push/pull/install + 惰性组件访问」，
 *          屏幕流/触控/UI 树复用既有 screen_stream / touch_input / ui_inspector，
 *          以组合转发方式暴露（无虚函数、无注册器，不参与 communicate 分发）。
 *
 * 状态机（session_state）：
 * @verbatim
 *   created ──bind()──► bound ──verify_device 通过──► ready
 *      │                  │                             │
 *      └──── bind 失败 ───┴────────────► failed         │
 *   created/bound/ready/failed ──close()──► closed      │
 *   closed：任何需要设备的操作返回 adb_error::invalid_state（close 幂等）
 * @endverbatim
 * - created：已构造，尚未解析 adb 路径/校验序列号；
 * - bound：adb 路径已解析、序列号已校验、传输层已就绪（仅在 bind() 内部短暂存在）；
 * - ready：绑定完成且（verify_device = true 时）adb -s <serial> get-state 返回 device；
 * - closed：已关闭（底层持久 shell 已停止、惰性组件已 stop()）。
 *
 * 命令直传安全（C8 / T6）：
 * - 序列号复用 T1 的 validate_serial 白名单（首字符字母/数字，其后 [A-Za-z0-9._:-]）；
 * - shell() / exec_out() / exec_in() 只接受 argv 向量：逐项校验（NUL / 换行 / 其它控制
 *   字符拒绝），并逐项做设备侧 POSIX 单引号转义；metacharacter（; | && $()  反引号）
 *   因此失去语义，不会拼成直达外壳的命令字符串；
 * - shell_raw() 是唯一的原样字符串入口：必须同时满足 session_options::allow_raw_shell
 *   与调用参数 allow_unsafe，否则返回 unsafe_raw_forbidden；放行/拒绝都会写审计日志
 *   （MES::_log，C13：只有状态变化/失败才打点，热路径不打）；
 * - 单条设备侧命令总长上限 64 KiB（detail::k_max_shell_command_bytes）；
 * - 所有 adb 交互都经 detail::adb_transport（comm::ProcessPipe argv 化），不做 shell 文本拼接。
 *
 * 文件与安装：
 * - push(local, remote)：本地路径必须存在（invalid_argument），remote 非空且无控制字符；
 * - pull(remote, local)：remote 同上；本地父目录不存在时自动创建
 *   （transfer_options::create_parent_dirs = true，关闭后缺失父目录返回 invalid_argument）；
 * - install(apk, replace = true)：APK 必须是存在的普通文件（否则 invalid_argument），
 *   replace 走 -r；adb 失败时把 stderr 摘要（截断） 放进错误 message（nonzero_exit）。
 *
 * 线程与并发：同一实例的公开接口内部串行化（互斥量保护状态与惰性组件），
 * state() / serial() / stats() 等只读快照可在任意线程调用；bind() 只需成功一次，
 * 之后重复调用是幂等的成功返回。
 *
 * 公共头约束（C2）：不包含进程管道/线程池/内存令牌等实现细节头，实现细节全部收在 .cpp 中；
 * 类无虚函数（PIMPL + 组合转发）。
 *
 * 典型用法：
 * @code
 *   comm::adb::adb_client client;
 *   auto session = client.create_session("127.0.0.1:16480");   // auto_connect + verify_device 默认开
 *   if (!session.ok() || !session.value()->bind().ok()) { ... }
 *   auto out = session.value()->exec_out({"getprop", "ro.build.version.sdk"});
 *   session.value()->push("E:/tmp/a.txt", "/data/local/tmp/a.txt");
 *   auto screen = session.value()->screen();   // 惰性创建，未 start()
 *   session.value()->close();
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


#include "adb_config.hpp"
#include "adb_error.hpp"
#include "adb_types.hpp"
#include "screen_stream.hpp"
#include "touch_input.hpp"
#include "ui_inspector.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace comm::adb {

/**
 * @brief 会话生命周期状态
 * @details 取值 0 起始便于日志/断言；bound 只作为 bind() 内部过渡态存在
 *          （解析路径 → 校验序列号 → 传输层就绪），随后立即进入 ready 或 failed。
 */
enum class session_state : std::uint8_t {
    created = 0, ///< 已构造，未绑定
    bound,       ///< adb 路径已解析、序列号已校验、传输层就绪（bind 内部过渡态）
    ready,       ///< 绑定完成，可执行设备命令
    closed,      ///< 已关闭（幂等；此后设备操作返回 invalid_state）
    failed       ///< 绑定失败（可再次 bind() 重试）
};

/// session_state 的短名称（日志/断言用）
inline constexpr const char* session_state_name(session_state state) noexcept {
    switch (state) {
        case session_state::created: return "created";
        case session_state::bound: return "bound";
        case session_state::ready: return "ready";
        case session_state::closed: return "closed";
        case session_state::failed: return "failed";
        default: return "unknown";
    }
}

/**
 * @brief 会话/客户端配置
 * @details 字符串均按 UTF-8 解释；adb_path 为空时按「显式 > DSWY_ADB_PATH > PATH」解析。
 */
struct session_options {
    std::string adb_path;              ///< adb 可执行文件路径（空 = 环境变量/PATH 解析）
    std::string serial;                ///< 绑定设备序列号（空 = 不追加 -s，由 adb 选默认设备）
    int command_timeout_ms = 10000;    ///< 控制类命令（get-state/connect/version/devices）超时
    int io_timeout_ms = 15000;         ///< IO 类命令（shell 批 ack / exec-out / exec-in / push / pull / install）超时
    bool allow_raw_shell = false;      ///< 是否允许 raw 字符串入口（必须显式开启，且逐次显式 allow_unsafe）
    bool auto_connect = true;          ///< serial 含 ':' 且离线时自动 adb connect（仅重试一次）
    bool verify_device = true;         ///< bind 后用 get-state 确认设备为 device（否则绑定即 ready）
};

/**
 * @brief 文件传输选项
 */
struct transfer_options {
    int timeout_ms = 0;                ///< 0 表示用 session_options::io_timeout_ms
    bool create_parent_dirs = true;    ///< pull 时自动创建本地父目录（false 时缺失即报错）
};

/**
 * @brief 会话统计快照（只读副本）
 */
struct session_stats {
    std::uint64_t commands = 0;        ///< 成功的 shell/exec 命令数
    std::uint64_t failures = 0;        ///< 失败的命令/文件操作数
    std::uint64_t shell_restarts = 0;  ///< 持久 shell 因 ack 超时自动重启次数
    std::uint64_t pushes = 0;          ///< 成功的 push 次数
    std::uint64_t pulls = 0;           ///< 成功的 pull 次数
    std::uint64_t installs = 0;        ///< 成功的 install 次数
    session_state state = session_state::created; ///< 快照时的状态
    std::string last_error;            ///< 最近一次失败原因（中文，成功不清空）
};

/**
 * @brief 设备会话（PIMPL，不可拷贝、可移动）
 * @details 一个实例只持有一条 ADP 通道：一个持久 shell（惰性启动）+ 一个传输层；
 *          screen()/touch()/ui() 惰性创建并缓存组件对象（不自动 start/connect，
 *          避免门面构造即产生设备副作用）。
 */
class DSWY_API adb_session {
public:
    /// 构造未绑定会话（options.serial 为空表示 adb 默认设备）
    explicit adb_session(session_options options = session_options{});

    ~adb_session();

    adb_session(adb_session&&) noexcept;
    adb_session& operator=(adb_session&&) noexcept;
    adb_session(const adb_session&) = delete;
    adb_session& operator=(const adb_session&) = delete;

    /**
     * @brief 绑定设备：解析 adb 路径 → 校验序列号 → auto_connect（可选）→ get-state 确认（可选）
     * @return 成功时状态为 ready；失败返回具体错误（serial_invalid / adb_not_found /
     *         adb_path_invalid / device_offline / device_unauthorized / device_not_found /
     *         timeout / nonzero_exit），状态置 failed（closed 时返回 invalid_state）
     *
     * 幂等：已 ready 时重复调用直接成功；closed 之后不可再 bind。
     */
    adb_result<void> bind();

    /// 关闭会话（幂等）：停止持久 shell 与惰性组件，状态置 closed
    void close();

    /// 当前状态
    session_state state() const noexcept;

    /// 是否 ready
    bool is_ready() const noexcept;

    /// 是否已关闭
    bool is_closed() const noexcept;

    /// 配置（只读）
    const session_options& options() const noexcept;

    /// 绑定序列号（未设置为空）
    const std::string& serial() const noexcept;

    /// 已解析的 adb 可执行文件路径（bind 之前可能为空）
    const std::string& adb_path() const noexcept;

    /// 最近一次失败原因（中文，成功不清空；快照，可跨线程读取）
    std::string last_error() const;

    /// 统计快照
    session_stats stats() const;

    /**
     * @brief 在持久 shell 中执行一条设备命令（argv 逐项校验 + 设备侧单引号转义）
     * @param argv 设备侧命令参数（非空；逐项拒绝 NUL/CR/LF/控制字符；单条命令总长 ≤ 64 KiB）
     * @return 命令 stdout（已剥离 \r，不含 ack 哨兵）；命令退出码非 0 返回 nonzero_exit
     *
     * 说明：首次调用会惰性启动 adb shell -T 持久会话；ack 超时按 T1 策略自动重启一次。
     * 未 ready / closed 返回 invalid_state。
     */
    adb_result<std::string> shell(const std::vector<std::string>& argv);

    /**
     * @brief 原样字符串入口（唯一不转义通道，必须显式授权且写审计日志）
     * @param raw 设备侧命令行（如 echo hi | cat；仍拒绝 NUL/CR/LF/控制字符）
     * @param allow_unsafe 本次调用是否显式声明「允许不受转义保护」
     * @return 命令 stdout；session_options::allow_raw_shell = false 或 allow_unsafe = false
     *         时返回 unsafe_raw_forbidden（拒绝与放行都会写 MES::_log 审计日志）
     *
     * 说明：raw 通过 adb shell <raw> 的单个 argv 元素下发给设备，不经过本模块转义，
     *       因此 metacharacter 在设备侧是生效的——这正是「unsafe」的含义。
     */
    adb_result<std::string> shell_raw(const std::string& raw, bool allow_unsafe);

    /**
     * @brief adb exec-out（二进制安全，不经 PTY）：返回原始 stdout 字节
     * @param argv 设备侧命令 argv（校验/转义规则同 shell()）
     */
    adb_result<std::string> exec_out(const std::vector<std::string>& argv);

    /**
     * @brief adb exec-in：把 data 写入设备命令 stdin
     * @param argv 设备侧命令 argv（设备命令必须自行消费完数据后退出，否则超时）
     * @param data 写入字节串（允许二进制/换行；线程侧的 argv 校验不作用于 data）
     */
    adb_result<std::string> exec_in(const std::vector<std::string>& argv, const std::string& data);

    /**
     * @brief adb push <local> <remote>
     * @param local 本地路径（必须存在；文件/目录均可）
     * @param remote 设备侧路径（非空、无控制字符）
     */
    adb_result<void> push(const std::string& local, const std::string& remote,
                          const transfer_options& options = transfer_options{});

    /**
     * @brief adb pull <remote> <local>
     * @param remote 设备侧路径（非空、无控制字符）
     * @param local 本地路径（父目录缺失时按 options.create_parent_dirs 自动创建）
     */
    adb_result<void> pull(const std::string& remote, const std::string& local,
                          const transfer_options& options = transfer_options{});

    /**
     * @brief adb install [-r] <apk>
     * @param apk 本地 APK（必须存在且为普通文件，否则 invalid_argument）
     * @param replace 是否追加 -r
     */
    adb_result<void> install(const std::string& apk, bool replace = true);

    /**
     * @brief 惰性获取屏幕流对象（仅构造，不 start；同一会话内复用同一实例）
     * @return 未 ready/closed 返回 invalid_state
     */
    adb_result<std::shared_ptr<screen_stream>> screen();

    /**
     * @brief 惰性获取触控对象（仅构造，不 connect；同一会话内复用同一实例）
     * @return 未 ready/closed 返回 invalid_state
     */
    adb_result<std::shared_ptr<touch_input>> touch();

    /**
     * @brief 惰性获取 UI 查询对象（仅构造，不 dump；同一会话内复用同一实例）
     * @return 未 ready/closed 返回 invalid_state
     */
    adb_result<std::shared_ptr<ui_inspector>> ui();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/**
 * @brief T6 门面内部命令构造与校验（实现细节，不属公开 API；跨 TU 使用故以 DSWY_API 导出）
 * @details 所有函数返回的 vector 是传给 adb 可执行文件的参数列表（argv，不含可执行文件本身），
 *          与 detail::adb_transport::run(executable, argv) 的 argv 参数一一对应；
 *          门面实现与离线单测共用同一份构造逻辑，保证「测试断言的 argv 就是实际下发的 argv」。
 */
namespace detail {

/// 设备侧单条命令总长上限（64 KiB）
inline constexpr std::size_t k_max_shell_command_bytes = 64 * 1024;

/**
 * @brief 校验设备侧单行命令长度（超限返回 invalid_argument）
 * @param command 已转义的单行命令
 * @param limit 上限（默认 64 KiB）
 */
DSWY_API adb_result<void> validate_shell_command_length(
    const std::string& command, std::size_t limit = k_max_shell_command_bytes);

/// adb 设备前缀参数：serial 非空时返回 {"-s", serial}，否则空
DSWY_API std::vector<std::string> adb_device_prefix(const std::string& serial);

/**
 * @brief 构造 adb shell <单引号转义命令> 的参数
 * @param serial 设备序列号（空 = 不加 -s）
 * @param device_argv 设备侧命令 argv（逐项校验 + 转义；总长 ≤ 64 KiB）
 */
DSWY_API adb_result<std::vector<std::string>> make_shell_argv(
    const std::string& serial, const std::vector<std::string>& device_argv);

/**
 * @brief 构造 raw 一次性 shell 参数（原样单 argv 元素，不转义；仍拒绝控制字符与超长）
 * @param serial 设备序列号
 * @param raw 调用方自行拼接的命令行
 */
DSWY_API adb_result<std::vector<std::string>> make_raw_shell_argv(const std::string& serial,
                                                                 const std::string& raw);

/**
 * @brief 构造一次性 adb 设备命令参数（shell / exec-out / exec-in）
 * @param adb_command 子命令名（"shell" / "exec-out" / "exec-in"）
 * @param serial 设备序列号（空 = 不加 -s）
 * @param device_argv 设备侧命令 argv
 */
DSWY_API adb_result<std::vector<std::string>> make_exec_argv(
    const std::string& adb_command, const std::string& serial,
    const std::vector<std::string>& device_argv);

/// 构造持久 shell 进程参数：{"-s", serial, "shell"[, "-T"]}
DSWY_API std::vector<std::string> make_shell_session_argv(const std::string& serial, bool no_pty);

/// 构造 adb push <local> <remote> 参数（{"-s", serial, "push", local, remote}）
DSWY_API adb_result<std::vector<std::string>> make_push_argv(const std::string& serial,
                                                             const std::string& local,
                                                             const std::string& remote);

/// 构造 adb pull <remote> <local> 参数（{"-s", serial, "pull", remote, local}）
DSWY_API adb_result<std::vector<std::string>> make_pull_argv(const std::string& serial,
                                                             const std::string& remote,
                                                             const std::string& local);

/// 构造 adb install [-r] <apk> 参数（{"-s", serial, "install"[, "-r"], apk}）
DSWY_API adb_result<std::vector<std::string>> make_install_argv(const std::string& serial,
                                                                const std::string& apk,
                                                                bool replace);

/// 构造 adb [-s serial] get-state 参数
DSWY_API adb_result<std::vector<std::string>> make_get_state_argv(const std::string& serial);

} // namespace detail

} // namespace comm::adb
