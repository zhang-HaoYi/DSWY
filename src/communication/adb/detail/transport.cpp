/**
 * @file transport.cpp
 * @brief adb 下层传输层实现（ProcessPipe argv 化 + 持久 shell ack 协议）
 */

#include "communication/adb/detail/transport.hpp"
#include "communication/adb/detail/escape.hpp"
#include "communication/process_pipe.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace comm::adb::detail {
namespace {

using steady_clock = std::chrono::steady_clock;

/// stderr 摘要上限（只用于错误信息）
constexpr std::size_t k_max_err_summary = 2048;

/// 同类日志限流（C13：热路径/重试循环不得逐次刷屏）
bool should_log(const char* key, int window_ms) {
    static std::mutex mutex;
    static std::map<std::string, steady_clock::time_point> last_logged;
    std::lock_guard<std::mutex> lock(mutex);
    const auto now = steady_clock::now();
    const auto window = std::chrono::milliseconds(window_ms > 0 ? window_ms : 1000);
    auto it = last_logged.find(key);
    if (it != last_logged.end() && now - it->second < window) {
        return false;
    }
    last_logged[key] = now;
    return true;
}

/// 64 位随机值（ack 哨兵 nonce/随机段）
std::uint64_t random_u64() {
    static std::mutex mutex;
    static std::mt19937_64 engine{std::random_device{}()};
    std::lock_guard<std::mutex> lock(mutex);
    return engine();
}

/// 16 进制小写（定长 16）
std::string to_hex(std::uint64_t value) {
    static const char k_digits[] = "0123456789abcdef";
    char buffer[16];
    for (int i = 15; i >= 0; --i) {
        buffer[i] = k_digits[value & 0x0F];
        value >>= 4;
    }
    return std::string(buffer, sizeof(buffer));
}

/// 生成 ack 哨兵：会话 nonce + 递增序号 + 每次随机段。
/// 只含 [A-Za-z0-9_]，可直接交给设备 shell echo，无需额外转义。
std::string make_ack_token(std::uint64_t session_nonce, unsigned long long seq) {
    return "__MYLIB_ADB_ACK_" + to_hex(session_nonce) + "_" + std::to_string(seq) + "_" +
           to_hex(random_u64()) + "__";
}

/// 行内可忽略的填充字符（\r 与首尾空白；不含 \n/\r 之外的换行语义）
bool is_line_pad(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

/**
 * @brief 在 pending 中判定 ack 行（带设备侧退出码）
 * @details ack 判定为「整行去掉 \r 与首尾空白后 = token 或 token + 全数字退出码」，不做子串匹配：
 *          - 命令输出里含相似 token 文本（哪怕 token 被包在其它文本中）不会误判；
 *          - PTY 回显整行命令（行内含 `echo <token>` 文本）不会误判；
 *          - 退出码由设备侧 `echo <token>$?` 带回，命令失败不再被当成成功。
 *          命中后把该行（含行尾 \n）从 pending 删除，out 为其之前的输出，status 为退出码。
 * @return true 表示命中并分割完成；false 表示尚未出现完整 ack 行，需要继续读
 */
bool try_take_ack_line(std::string& pending, const std::string& token, std::string& out,
                       int& status) {
    std::size_t line_start = 0;
    while (line_start < pending.size()) {
        const std::size_t nl = pending.find('\n', line_start);
        if (nl == std::string::npos) {
            return false;  // 半行：等更多数据
        }
        std::size_t begin = line_start;
        std::size_t end = nl;
        while (end > begin && is_line_pad(pending[end - 1])) {
            --end;
        }
        while (begin < end && is_line_pad(pending[begin])) {
            ++begin;
        }
        const std::size_t line_size = end - begin;
        bool matched = false;
        int parsed_status = 0;
        if (line_size >= token.size() &&
            pending.compare(begin, token.size(), token) == 0) {
            const std::size_t suffix_begin = begin + token.size();
            bool suffix_is_digits = true;
            for (std::size_t index = suffix_begin; index < end; ++index) {
                if (pending[index] < '0' || pending[index] > '9') {
                    suffix_is_digits = false;
                    break;
                }
            }
            if (suffix_is_digits) {
                matched = true;
                if (end > suffix_begin) {
                    long long value = 0;
                    for (std::size_t index = suffix_begin; index < end; ++index) {
                        value = value * 10 + (pending[index] - '0');
                        if (value > 1000000) {  // 异常长数字：按非 0 处理，避免溢出
                            value = 1;
                            break;
                        }
                    }
                    parsed_status = static_cast<int>(value);
                }
            }
        }
        if (matched) {
            out.assign(pending, 0, line_start);
            status = parsed_status;
            pending.erase(0, nl + 1);
            return true;
        }
        line_start = nl + 1;
    }
    return false;
}

/// \r\n → \n；孤立 \r → \n
std::string strip_cr(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') {
                continue;
            }
            out.push_back('\n');
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

/// 剥掉开头的换行（ack 剥离后的残留）
void trim_leading_newlines(std::string& text) {
    std::size_t pos = 0;
    while (pos < text.size() && (text[pos] == '\r' || text[pos] == '\n')) {
        ++pos;
    }
    if (pos > 0) {
        text.erase(0, pos);
    }
}

} // namespace

// ============================================================================
// shell_session
// ============================================================================

struct shell_session::Impl {
    struct target_t {
        std::string executable;
        std::vector<std::string> argv;
        adb_config config;
        bool valid = false;
    } target;

    comm::ProcessPipe pipe;
    bool running = false;
    int restart_count = 0;
    std::uint64_t last_write_us = 0;
    std::string last_error;
    std::string pending;
    unsigned long long ack_seq = 0;
    std::uint64_t session_nonce = 0;

    /// 按 target 启动子进程（不重置重启计数）
    adb_result<void> spawn() {
        if (!target.valid) {
            last_error = "shell 会话未配置";
            return adb_result<void>::failure(adb_error::invalid_argument, last_error);
        }
        pipe.init(target.executable, target.argv);
        pipe.set_max_buffer_size(target.config.max_output_bytes);
        auto started = pipe.start();
        if (!started.ok()) {
            running = false;
            last_error = started.error_string();
            return adb_result<void>::failure(adb_error::process_start_failed, last_error);
        }
        running = true;
        pending.clear();
        return adb_result<void>::success();
    }
};

shell_session::shell_session() : impl_(std::make_unique<Impl>()) {}

shell_session::shell_session(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

shell_session::~shell_session() {
    close();
}

shell_session::shell_session(shell_session&&) noexcept = default;

shell_session& shell_session::operator=(shell_session&&) noexcept = default;

adb_result<void> shell_session::start(const adb_transport& transport) {
    if (!transport.ready()) {
        return adb_result<void>::failure(adb_error::adb_path_invalid,
                                         "adb 路径未解析，无法启动 shell 会话");
    }
    adb_config config = transport.config();
    if (!config.serial.empty()) {
        auto serial_checked = validate_serial(config.serial);
        if (!serial_checked.ok()) {
            return serial_checked;
        }
    }
    std::vector<std::string> argv = transport.global_args();
    argv.emplace_back("shell");
    if (config.prefer_no_pty) {
        // -T：关闭 PTY，避免命令回显/换行翻译干扰 ack 解析
        argv.emplace_back("-T");
    }
    print(MES::_log, "<adb> 启动持久 shell: " + transport.adb_path());
    return start_with(transport.adb_path(), argv, config);
}

adb_result<void> shell_session::start_with(const std::string& executable,
                                           const std::vector<std::string>& argv,
                                           const adb_config& config) {
    if (executable.empty()) {
        return adb_result<void>::failure(adb_error::invalid_argument, "shell 可执行文件为空");
    }
    close();
    impl_->target.executable = executable;
    impl_->target.argv = argv;
    impl_->target.config = config;
    impl_->target.valid = true;
    impl_->ack_seq = 0;
    impl_->session_nonce = random_u64();
    impl_->restart_count = 0;
    impl_->last_error.clear();
    impl_->pending.clear();
    return impl_->spawn();
}

adb_result<std::string> shell_session::run_batch(
    const std::vector<std::vector<std::string>>& commands, int timeout_ms) {
    if (!impl_) {
        return adb_result<std::string>::failure(adb_error::internal_error, "shell 会话未初始化");
    }
    if (commands.empty()) {
        return adb_result<std::string>::failure(adb_error::invalid_argument, "命令列表为空");
    }
    if (!impl_->running || !impl_->pipe.is_running()) {
        impl_->running = false;
        impl_->last_error = "shell 会话未运行或进程已退出";
        return adb_result<std::string>::failure(adb_error::shell_not_running, impl_->last_error);
    }

    const int configured_timeout = impl_->target.config.shell_ack_timeout_ms;
    int ack_timeout = timeout_ms > 0 ? timeout_ms : configured_timeout;
    if (ack_timeout <= 0) {
        ack_timeout = 3000;
    }
    const std::size_t max_output = impl_->target.config.max_output_bytes;
    const int log_throttle_ms = impl_->target.config.log_throttle_ms;

    std::string collected;
    for (const auto& argv : commands) {
        auto built = build_device_command(argv);
        if (!built.ok()) {
            return adb_result<std::string>::failure(built.error(), built.message());
        }
        const std::string command_text = built.value();

        bool acked = false;
        int ack_status = 0;
        int restarts = 0;
        while (!acked) {
            ++impl_->ack_seq;
            const std::string token = make_ack_token(impl_->session_nonce, impl_->ack_seq);
            // `{ cmd; } 2>/dev/null; echo <token>$?`：设备侧退出码随 ack 行带回，
            // 命令失败（sendevent 打不开节点等）不会再被当成 ack 成功。
            const std::string line =
                "{ " + command_text + "; } 2>/dev/null; echo " + token + "$?\n";

            // 部分写：按实际写入字节续写，只有 <= 0 才算失败
            const auto write_started = steady_clock::now();
            std::size_t offset = 0;
            bool write_failed = false;
            while (offset < line.size()) {
                const int written = impl_->pipe.write(line.data() + offset, line.size() - offset);
                if (written <= 0) {
                    write_failed = true;
                    break;
                }
                offset += static_cast<std::size_t>(written);
            }
            impl_->last_write_us = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(steady_clock::now() -
                                                                     write_started)
                    .count());
            if (write_failed) {
                impl_->running = false;
                impl_->pipe.stop();
                impl_->last_error = "写入 shell stdin 失败";
                return adb_result<std::string>::failure(adb_error::process_io_failed,
                                                        impl_->last_error);
            }

            const auto deadline = steady_clock::now() + std::chrono::milliseconds(ack_timeout);
            std::string command_output;
            bool timed_out = false;
            while (true) {
                // deadline 先判、再用剩余时间夹紧单次 read，消除「读超时 20ms」带来的溢出
                const auto now = steady_clock::now();
                if (now >= deadline) {
                    timed_out = true;
                    break;
                }
                const auto remaining_us =
                    std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
                const int slice_ms = static_cast<int>(
                    std::max<long long>(1, std::min<long long>(20, (remaining_us + 999) / 1000)));
                std::string chunk = impl_->pipe.read_output(slice_ms);
                if (!chunk.empty()) {
                    impl_->pending += chunk;
                    if (impl_->pending.size() > max_output) {
                        impl_->pipe.stop();
                        impl_->running = false;
                        impl_->pending.clear();
                        impl_->last_error = "shell 输出超过上限";
                        return adb_result<std::string>::failure(
                            adb_error::output_limit_exceeded, impl_->last_error);
                    }
                }
                if (try_take_ack_line(impl_->pending, token, command_output, ack_status)) {
                    trim_leading_newlines(impl_->pending);
                    acked = true;
                    break;
                }
                if (!impl_->pipe.is_running()) {
                    impl_->running = false;
                    impl_->pending.clear();
                    impl_->last_error =
                        "shell 进程已退出（常见原因：无可达设备 / adb server 不可用）";
                    return adb_result<std::string>::failure(adb_error::shell_not_running,
                                                            impl_->last_error);
                }
            }

            if (acked) {
                collected += strip_cr(command_output);
                if (ack_status != 0) {
                    // 设备侧命令失败：把退出码透出，调用方（触控/探针）据此判失败
                    impl_->last_error = "命令退出码 " + std::to_string(ack_status) + ": " +
                                        command_text.substr(0, 120);
                    if (should_log("shell_nonzero", log_throttle_ms)) {
                        print(MES::_war, "<adb> " + impl_->last_error);
                    }
                    return adb_result<std::string>::failure(adb_error::nonzero_exit,
                                                            impl_->last_error);
                }
                break;
            }
            if (!timed_out) {
                // 不可达分支：保守按超时处理
                timed_out = true;
            }

            // ack 超时：清理旧进程后按配置重启并重发同一条命令
            impl_->last_error = "shell ack 超时";
            const int max_restarts = impl_->target.config.max_shell_restarts;
            if (restarts < max_restarts) {
                ++restarts;
                ++impl_->restart_count;
                if (should_log("shell_ack_restart", log_throttle_ms)) {
                    print(MES::_war, "<adb> shell ack 超时，自动重启会话（第 " +
                                         std::to_string(restarts) + " 次）");
                }
                impl_->pipe.stop();
                impl_->running = false;
                auto restarted = impl_->spawn();
                if (!restarted.ok()) {
                    impl_->last_error = "shell 自动重启失败: " + restarted.error_string();
                    return adb_result<std::string>::failure(adb_error::shell_restart_failed,
                                                            impl_->last_error);
                }
                continue;
            }

            impl_->pipe.stop();
            impl_->running = false;
            impl_->pending.clear();
            if (should_log("shell_ack_timeout", log_throttle_ms)) {
                print(MES::_err, "<adb> shell ack 超时且重试耗尽: " +
                                     command_text.substr(0, 120));
            }
            return adb_result<std::string>::failure(adb_error::shell_ack_timeout,
                                                    impl_->last_error);
        }
    }
    return adb_result<std::string>::success(std::move(collected));
}

void shell_session::close() {
    if (!impl_) {
        return;
    }
    if (impl_->running || impl_->pipe.is_running()) {
        print(MES::_log, "<adb> 关闭持久 shell 会话");
    }
    impl_->pipe.stop();
    impl_->running = false;
    impl_->pending.clear();
}

bool shell_session::running() const {
    return impl_ && impl_->running && impl_->pipe.is_running();
}

int shell_session::restart_count() const {
    return impl_ ? impl_->restart_count : 0;
}

std::uint64_t shell_session::last_write_us() const {
    return impl_ ? impl_->last_write_us : 0;
}

const std::string& shell_session::last_error() const {
    static const std::string k_empty;
    return impl_ ? impl_->last_error : k_empty;
}

// ============================================================================
// adb_transport
// ============================================================================

adb_transport::adb_transport(adb_config config) : config_(std::move(config)) {}

adb_result<adb_transport> adb_transport::create(adb_config config) {
    auto resolved = resolve_adb_path(config.adb_path);
    if (!resolved.ok()) {
        return adb_result<adb_transport>::failure(resolved.error(), resolved.message());
    }
    config.adb_path = resolved.value();
    if (!config.serial.empty()) {
        auto serial_checked = validate_serial(config.serial);
        if (!serial_checked.ok()) {
            return adb_result<adb_transport>::failure(serial_checked.error(),
                                                      serial_checked.message());
        }
    }
    print(MES::_log, "<adb> 传输层就绪: path=" + config.adb_path +
                         " serial=" + (config.serial.empty() ? "<未绑定>" : config.serial));
    return adb_result<adb_transport>::success(adb_transport(std::move(config)));
}

std::vector<std::string> adb_transport::global_args() const {
    std::vector<std::string> args;
    if (!config_.serial.empty()) {
        args.emplace_back("-s");
        args.emplace_back(config_.serial);
    }
    return args;
}

adb_result<exec_result> adb_transport::run(const std::string& executable,
                                           const std::vector<std::string>& argv,
                                           const exec_options& opts,
                                           const std::string* stdin_data) const {
    if (executable.empty()) {
        return adb_result<exec_result>::failure(adb_error::invalid_argument,
                                                "可执行文件路径为空");
    }

    int timeout_ms = opts.timeout_ms > 0 ? opts.timeout_ms : config_.exec_timeout_ms;
    if (timeout_ms <= 0) {
        timeout_ms = 15000;
    }
    std::size_t max_output = opts.max_output_bytes > 0 ? opts.max_output_bytes
                                                       : config_.max_output_bytes;
    if (max_output == 0) {
        max_output = 8 * 1024 * 1024;
    }

    comm::ProcessPipe pipe(executable, argv);
    pipe.set_max_buffer_size(max_output);
    auto started = pipe.start();
    if (!started.ok()) {
        return adb_result<exec_result>::failure(adb_error::process_start_failed,
                                                started.error_string());
    }

    if (stdin_data != nullptr && !stdin_data->empty()) {
        // comm::ProcessPipe 不提供 stdin 半关闭：调用方应保证远端命令自行消费后退出
        std::size_t offset = 0;
        while (offset < stdin_data->size()) {
            const int written = pipe.write(stdin_data->data() + offset,
                                           stdin_data->size() - offset);
            if (written <= 0) {
                pipe.stop();
                return adb_result<exec_result>::failure(adb_error::process_io_failed,
                                                        "写入子进程 stdin 失败");
            }
            offset += static_cast<std::size_t>(written);
        }
    }

    exec_result result;
    const auto deadline = steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool over_limit = false;
    while (true) {
        std::string chunk = pipe.read_output(20);
        if (!chunk.empty()) {
            result.out += chunk;
            if (result.out.size() > max_output) {
                over_limit = true;
                break;
            }
        }
        if (!pipe.is_running() && chunk.empty()) {
            break;
        }
        if (steady_clock::now() >= deadline) {
            if (!pipe.is_running() && chunk.empty()) {
                break;
            }
            result.timed_out = true;
            break;
        }
    }

    // 正常结束/超时前再排空已到达的数据
    std::string tail = pipe.read_output(0);
    if (!tail.empty()) {
        result.out += tail;
        if (result.out.size() > max_output) {
            over_limit = true;
        }
    }
    result.err = pipe.read_error(0);
    if (result.err.size() > k_max_err_summary) {
        result.err.resize(k_max_err_summary);
    }
    result.exit_code = pipe.get_exit_code();
    pipe.stop();

    if (over_limit) {
        if (should_log("output_limit", config_.log_throttle_ms)) {
            print(MES::_err, "<adb> 命令输出超过上限（" + std::to_string(max_output) +
                                 " 字节），已中止: " + executable);
        }
        return adb_result<exec_result>::failure(adb_error::output_limit_exceeded,
                                                "输出超过上限，已中止子进程");
    }
    if (result.timed_out && should_log("exec_timeout", config_.log_throttle_ms)) {
        print(MES::_err, "<adb> 命令执行超时（" + std::to_string(timeout_ms) +
                             " ms）: " + executable);
    }
    if (opts.strip_cr) {
        result.out = strip_cr(result.out);
    }
    return adb_result<exec_result>::success(std::move(result));
}

adb_result<exec_result> adb_transport::run_adb_command(const std::string& adb_command,
                                                       const std::vector<std::string>& argv,
                                                       const exec_options& opts,
                                                       const std::string* stdin_data) const {
    if (!ready()) {
        return adb_result<exec_result>::failure(adb_error::adb_path_invalid,
                                                "adb 路径未解析");
    }
    // 设备侧命令：逐个参数转义后拼成单条命令行
    auto built = build_device_command(argv);
    if (!built.ok()) {
        return adb_result<exec_result>::failure(built.error(), built.message());
    }

    std::vector<std::string> full_argv = global_args();
    full_argv.push_back(adb_command);
    full_argv.push_back(built.value());

    auto result = run(config_.adb_path, full_argv, opts, stdin_data);
    if (!result.ok()) {
        return result;
    }
    const exec_result& value = result.value();
    if (value.timed_out) {
        return adb_result<exec_result>::failure(
            adb_error::timeout,
            "adb " + adb_command + " 超时（" + std::to_string(opts.timeout_ms > 0
                                                                  ? opts.timeout_ms
                                                                  : config_.exec_timeout_ms) +
                " ms）");
    }
    if (value.exit_code != 0) {
        std::string detail = value.err.empty() ? std::string("无 stderr 输出") : value.err;
        return adb_result<exec_result>::failure(
            adb_error::nonzero_exit,
            "adb " + adb_command + " 退出码 " + std::to_string(value.exit_code) + ": " + detail);
    }
    return result;
}

adb_result<exec_result> adb_transport::exec(const std::vector<std::string>& argv,
                                            const exec_options& opts) const {
    exec_options effective = opts;
    effective.strip_cr = true;  // 文本输出统一剥离 \r
    return run_adb_command("shell", argv, effective, nullptr);
}

adb_result<std::string> adb_transport::exec_out(const std::vector<std::string>& argv,
                                                const exec_options& opts) const {
    exec_options effective = opts;
    effective.strip_cr = false;  // 原始二进制，绝不改写字节
    auto result = run_adb_command("exec-out", argv, effective, nullptr);
    if (!result.ok()) {
        return adb_result<std::string>::failure(result.error(), result.message());
    }
    return adb_result<std::string>::success(std::move(result.value().out));
}

adb_result<exec_result> adb_transport::exec_in(const std::vector<std::string>& argv,
                                               const std::string& stdin_data,
                                               const exec_options& opts) const {
    exec_options effective = opts;
    return run_adb_command("exec-in", argv, effective, &stdin_data);
}

shell_session adb_transport::create_shell() const {
    return shell_session();
}

adb_result<shell_session> adb_transport::open_shell() const {
    shell_session session;
    auto started = session.start(*this);
    if (!started.ok()) {
        return adb_result<shell_session>::failure(started.error(), started.message());
    }
    return adb_result<shell_session>::success(std::move(session));
}

} // namespace comm::adb::detail
