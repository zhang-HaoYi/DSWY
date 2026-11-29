/**
 * @file adb_session.cpp
 * @brief adb 设备会话门面实现（绑定状态机 + 命令直传安全 + 文件/安装 + 惰性组件）
 */

#include "communication/adb/adb_session.hpp"
#include "communication/adb/adb_client.hpp"
#include "communication/adb/detail/escape.hpp"
#include "communication/adb/detail/transport.hpp"
#include "detail/path_text.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace comm::adb {
namespace {

using steady_clock = std::chrono::steady_clock;

/// stderr/stdout 摘要上限（只用于错误 message 与日志，避免刷屏）
constexpr std::size_t k_max_err_summary = 512;

/// 同类日志限流窗口（毫秒，C13）
constexpr int k_log_throttle_ms = 1000;

/// 同类日志限流（C13：失败/状态变化才打点，且同一类 ≥1s 一条）
bool should_log(const char* key, int window_ms = k_log_throttle_ms) {
    static std::mutex mutex;
    static std::map<std::string, steady_clock::time_point> last_logged;
    std::lock_guard<std::mutex> lock(mutex);
    const auto now = steady_clock::now();
    const auto window = std::chrono::milliseconds(window_ms > 0 ? window_ms : k_log_throttle_ms);
    auto it = last_logged.find(key);
    if (it != last_logged.end() && now - it->second < window) {
        return false;
    }
    last_logged[key] = now;
    return true;
}

/// 单行摘要：CR/LF 折成空格，超长截断（用于日志与错误 message）
std::string summarize(const std::string& text, std::size_t limit = k_max_err_summary) {
    std::string out;
    out.reserve(std::min(text.size(), limit) + 8);
    for (const char ch : text) {
        if (out.size() >= limit) {
            out += "...(截断)";
            break;
        }
        if (ch == '\r' || ch == '\n' || ch == '\t') {
            out.push_back(' ');
        } else if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7f) {
            out.push_back('?');
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

/// 去掉首尾空白（含 \r\n）
std::string trim_text(const std::string& text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    const auto is_pad = [](char ch) {
        return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
    };
    while (begin < end && is_pad(text[begin])) {
        ++begin;
    }
    while (end > begin && is_pad(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

/// 大小写无关子串查找（设备侧错误文本大小写不稳定）
bool contains_ci(const std::string& text, const char* needle) {
    const std::size_t needle_size = std::char_traits<char>::length(needle);
    if (needle_size == 0 || text.size() < needle_size) {
        return false;
    }
    const auto lower = [](char ch) {
        return static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
    };
    for (std::size_t index = 0; index + needle_size <= text.size(); ++index) {
        bool matched = true;
        for (std::size_t offset = 0; offset < needle_size; ++offset) {
            if (lower(text[index + offset]) != lower(needle[offset])) {
                matched = false;
                break;
            }
        }
        if (matched) {
            return true;
        }
    }
    return false;
}

/// 本地路径文本 → 与本地校验同一文件的 UTF-8 文本（T10/P2）
/// 本地存在性校验走 resolve_local_path()（UTF-8 → CP_ACP 回退归一），但 argv 由
/// process_pipe 按 CP_UTF8 解释后 CreateProcessW；若把 ACP 原始字节直接交给 argv，
/// adb 收到的是 U+FFFD（控制台 ACP=936 + GBK 中文路径时「文件不存在」）。
/// 因此 argv 使用同一份归一化 path 转回 UTF-8，保证「校验的文件」=「adb 打开的文件」。
/// 远端（设备侧）路径不经过本函数。
std::string local_path_argv_text(const std::string& text) {
    if (text.empty()) {
        return text;
    }
    const std::filesystem::path local_path = detail::path_text::from_utf8(text);
    if (local_path.empty()) {
        return text; // 编码非法：保留原文，由调用方本地校验返回 invalid_argument
    }
    const std::string utf8 = detail::path_text::to_utf8(local_path);
    return utf8.empty() ? text : utf8;
}

/// 路径清洗后的描述（错误 message 用；T10/P2：统一输出 UTF-8，避免 ACP 字节在日志里乱码）
std::string describe_path(const std::string& path) {
    if (path.empty()) {
        return "<空路径>";
    }
    const std::filesystem::path local_path = detail::path_text::from_utf8(path);
    if (!local_path.empty()) {
        const std::string utf8 = detail::path_text::to_utf8(local_path);
        if (!utf8.empty()) {
            return utf8;
        }
    }
    return path;
}

/// 本地路径解析（T10：编码走 detail/path_text，失败返回错误而非抛出）
adb_result<std::filesystem::path> resolve_local_path(const std::string& text, const char* what) {
    try {
        std::filesystem::path local_path = detail::path_text::from_utf8(text);
        if (local_path.empty()) {
            return adb_result<std::filesystem::path>::failure(
                adb_error::invalid_argument,
                std::string(what) + "路径编码非法: " + describe_path(text));
        }
        return adb_result<std::filesystem::path>::success(std::move(local_path));
    } catch (const std::filesystem::filesystem_error& e) {
        return adb_result<std::filesystem::path>::failure(
            adb_error::invalid_argument,
            std::string(what) + "路径解析失败: " + describe_path(text) + " (" + e.what() + ")");
    } catch (const std::exception& e) {
        return adb_result<std::filesystem::path>::failure(
            adb_error::invalid_argument,
            std::string(what) + "路径解析失败: " + describe_path(text) + " (" + e.what() + ")");
    }
}

/// 本地路径是否存在（不抛异常）
bool local_path_exists(const std::filesystem::path& path) {
    if (path.empty()) {
        return false;
    }
    try {
        std::error_code ec;
        const bool exists = std::filesystem::exists(path, ec);
        return exists && !ec;
    } catch (const std::exception&) {
        return false;
    }
}

} // namespace

// ============================================================================
// detail：门面内部命令构造与校验（实现与离线单测共用）
// ============================================================================

namespace detail {

adb_result<void> validate_shell_command_length(const std::string& command, std::size_t limit) {
    const std::size_t effective_limit = limit == 0 ? k_max_shell_command_bytes : limit;
    if (command.size() > effective_limit) {
        return adb_result<void>::failure(
            adb_error::invalid_argument,
            "命令超长（" + std::to_string(command.size()) + " 字节 > 上限 " +
                std::to_string(effective_limit) + " 字节）");
    }
    return adb_result<void>::success();
}

std::vector<std::string> adb_device_prefix(const std::string& serial) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.emplace_back("-s");
        args.emplace_back(serial);
    }
    return args;
}

adb_result<std::vector<std::string>> make_shell_argv(
    const std::string& serial, const std::vector<std::string>& device_argv) {
    auto built = build_device_command(device_argv);
    if (!built.ok()) {
        return adb_result<std::vector<std::string>>::failure(built.error(), built.message());
    }
    auto length_checked = validate_shell_command_length(built.value());
    if (!length_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(length_checked.error(),
                                                             length_checked.message());
    }
    std::vector<std::string> args = adb_device_prefix(serial);
    args.emplace_back("shell");
    args.push_back(built.value());
    return adb_result<std::vector<std::string>>::success(std::move(args));
}

adb_result<std::vector<std::string>> make_raw_shell_argv(const std::string& serial,
                                                        const std::string& raw) {
    auto token_checked = validate_argv_token(raw);
    if (!token_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(token_checked.error(),
                                                             token_checked.message());
    }
    auto length_checked = validate_shell_command_length(raw);
    if (!length_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(length_checked.error(),
                                                             length_checked.message());
    }
    std::vector<std::string> args = adb_device_prefix(serial);
    args.emplace_back("shell");
    args.push_back(raw);
    return adb_result<std::vector<std::string>>::success(std::move(args));
}

adb_result<std::vector<std::string>> make_exec_argv(
    const std::string& adb_command, const std::string& serial,
    const std::vector<std::string>& device_argv) {
    if (adb_command != "shell" && adb_command != "exec-out" && adb_command != "exec-in") {
        return adb_result<std::vector<std::string>>::failure(
            adb_error::invalid_argument, "不支持的 adb 设备命令: " + adb_command);
    }
    auto built = build_device_command(device_argv);
    if (!built.ok()) {
        return adb_result<std::vector<std::string>>::failure(built.error(), built.message());
    }
    auto length_checked = validate_shell_command_length(built.value());
    if (!length_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(length_checked.error(),
                                                             length_checked.message());
    }
    std::vector<std::string> args = adb_device_prefix(serial);
    args.push_back(adb_command);
    args.push_back(built.value());
    return adb_result<std::vector<std::string>>::success(std::move(args));
}

std::vector<std::string> make_shell_session_argv(const std::string& serial, bool no_pty) {
    std::vector<std::string> args = adb_device_prefix(serial);
    args.emplace_back("shell");
    if (no_pty) {
        args.emplace_back("-T");
    }
    return args;
}

adb_result<std::vector<std::string>> make_push_argv(const std::string& serial,
                                                   const std::string& local,
                                                   const std::string& remote) {
    // 本地路径统一归一化后再进 argv（远端设备路径保持原样）
    const std::string local_utf8 = local_path_argv_text(local);
    auto local_checked = validate_argv_token(local_utf8);
    if (!local_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(
            local_checked.error(), "push 本地路径非法: " + local_checked.message());
    }
    auto remote_checked = validate_argv_token(remote);
    if (!remote_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(
            remote_checked.error(), "push 远端路径非法: " + remote_checked.message());
    }
    std::vector<std::string> args = adb_device_prefix(serial);
    args.emplace_back("push");
    args.push_back(local_utf8);
    args.push_back(remote);
    return adb_result<std::vector<std::string>>::success(std::move(args));
}

adb_result<std::vector<std::string>> make_pull_argv(const std::string& serial,
                                                   const std::string& remote,
                                                   const std::string& local) {
    auto remote_checked = validate_argv_token(remote);
    if (!remote_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(
            remote_checked.error(), "pull 远端路径非法: " + remote_checked.message());
    }
    // 本地路径统一归一化后再进 argv（远端设备路径保持原样）
    const std::string local_utf8 = local_path_argv_text(local);
    auto local_checked = validate_argv_token(local_utf8);
    if (!local_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(
            local_checked.error(), "pull 本地路径非法: " + local_checked.message());
    }
    std::vector<std::string> args = adb_device_prefix(serial);
    args.emplace_back("pull");
    args.push_back(remote);
    args.push_back(local_utf8);
    return adb_result<std::vector<std::string>>::success(std::move(args));
}

adb_result<std::vector<std::string>> make_install_argv(const std::string& serial,
                                                      const std::string& apk, bool replace) {
    // 本地 APK 路径统一归一化后再进 argv（远端口令式参数不受影响）
    const std::string apk_utf8 = local_path_argv_text(apk);
    auto apk_checked = validate_argv_token(apk_utf8);
    if (!apk_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(apk_checked.error(),
                                                             "install APK 路径非法: " +
                                                                 apk_checked.message());
    }
    std::vector<std::string> args = adb_device_prefix(serial);
    args.emplace_back("install");
    if (replace) {
        args.emplace_back("-r");
    }
    args.push_back(apk_utf8);
    return adb_result<std::vector<std::string>>::success(std::move(args));
}

adb_result<std::vector<std::string>> make_get_state_argv(const std::string& serial) {
    std::vector<std::string> args = adb_device_prefix(serial);
    args.emplace_back("get-state");
    return adb_result<std::vector<std::string>>::success(std::move(args));
}

} // namespace detail

// ============================================================================
// adb_session::Impl
// ============================================================================

struct adb_session::Impl {
    explicit Impl(session_options options_in) : options(std::move(options_in)) {}

    session_options options;
    std::atomic<session_state> state{session_state::created};
    std::mutex mutex;

    std::string adb_path;
    std::unique_ptr<detail::adb_transport> transport;
    std::unique_ptr<detail::shell_session> shell;
    std::shared_ptr<screen_stream> screen;
    std::shared_ptr<touch_input> touch;
    std::shared_ptr<ui_inspector> ui;

    session_stats stats_cache; ///< 受 mutex 保护
    std::string last_error;    ///< 受 mutex 保护

    // ------------------------------------------------------------------
    // 通用工具（调用方须持 mutex）
    // ------------------------------------------------------------------

    session_state current_state() const noexcept { return state.load(std::memory_order_acquire); }

    std::string state_text() const { return session_state_name(current_state()); }

    void record_failure(const std::string& message, bool user_visible) {
        last_error = message;
        ++stats_cache.failures;
        // C13：失败才打点，同类限流；bind 失败属于用户可见的一次性失败，用 _err
        if (user_visible) {
            if (should_log("session_bind_failure")) {
                print(MES::_err, "<adb> 会话绑定失败: " + summarize(message, 240));
            }
            return;
        }
        if (should_log("session_failure")) {
            print(MES::_war, "<adb> 会话操作失败: " + summarize(message, 240));
        }
    }

    template <typename T>
    adb_result<T> fail(adb_error error, std::string message, bool user_visible = false) {
        record_failure(message, user_visible);
        return adb_result<T>::failure(error, std::move(message));
    }

    adb_result<void> fail_void(adb_error error, std::string message, bool user_visible = false) {
        record_failure(message, user_visible);
        return adb_result<void>::failure(error, std::move(message));
    }

    adb_result<void> require_ready(const char* what) const {
        switch (current_state()) {
            case session_state::ready:
                return adb_result<void>::success();
            case session_state::closed:
                return adb_result<void>::failure(adb_error::invalid_state,
                                                 std::string(what) + ": 会话已关闭");
            default:
                return adb_result<void>::failure(
                    adb_error::invalid_state,
                    std::string(what) + ": 会话未就绪（当前状态 " + state_text() + "）");
        }
    }

    // ------------------------------------------------------------------
    // 底层执行（调用方须持 mutex）：argv 化 + 超时/退出码/stderr 归一化
    // ------------------------------------------------------------------

    /**
     * @brief 执行一条 adb 命令（可带 stdin）
     * @param label 命令名（错误 message 用，如 "devices -l"）
     * @param args 传给 adb 的参数（不含可执行文件）
     * @param timeout_ms 超时（毫秒；<=0 用 options.io_timeout_ms）
     * @param stdin_data 非空时写入子进程 stdin
     * @param strip_cr 文本输出是否归一化 \r\n → \n
     */
    adb_result<detail::exec_result> run_adb(const std::string& label,
                                            const std::vector<std::string>& args,
                                            int timeout_ms, const std::string* stdin_data,
                                            bool strip_cr = false) {
        if (!transport) {
            return adb_result<detail::exec_result>::failure(adb_error::invalid_state,
                                                            "传输层未初始化");
        }
        detail::exec_options opts;
        opts.timeout_ms = timeout_ms > 0 ? timeout_ms : options.io_timeout_ms;
        opts.strip_cr = strip_cr;
        auto result = transport->run(adb_path, args, opts, stdin_data);
        if (!result.ok()) {
            return result;
        }
        const detail::exec_result& value = result.value();
        if (value.timed_out) {
            return adb_result<detail::exec_result>::failure(
                adb_error::timeout,
                "adb " + label + " 超时（" + std::to_string(opts.timeout_ms) + " ms）");
        }
        if (value.exit_code != 0) {
            const std::string detail_text =
                value.err.empty() ? summarize(value.out) : summarize(value.err);
            return adb_result<detail::exec_result>::failure(
                adb_error::nonzero_exit,
                "adb " + label + " 退出码 " + std::to_string(value.exit_code) + ": " +
                    (detail_text.empty() ? std::string("无 stderr 输出") : detail_text));
        }
        return result;
    }

    /// 设备列表（auto_connect 探测用；不直接计入用户命令统计）
    adb_result<std::vector<device_entry>> list_devices_locked() {
        auto args = detail::make_devices_argv();
        if (!args.ok()) {
            return adb_result<std::vector<device_entry>>::failure(args.error(), args.message());
        }
        auto result = run_adb("devices -l", args.value(), options.command_timeout_ms, nullptr);
        if (!result.ok()) {
            return adb_result<std::vector<device_entry>>::failure(result.error(), result.message());
        }
        return detail::parse_devices_l(result.value().out);
    }

    static const device_entry* find_entry(const std::vector<device_entry>& entries,
                                          const std::string& serial) {
        for (const auto& entry : entries) {
            if (entry.serial == serial) {
                return &entry;
            }
        }
        return nullptr;
    }

    /// auto_connect：serial 含 ':' 且未在线时 connect 并重试一次列表
    adb_result<void> auto_connect_locked() {
        if (!options.auto_connect || options.serial.empty() ||
            options.serial.find(':') == std::string::npos) {
            return adb_result<void>::success();
        }

        auto listed = list_devices_locked();
        if (listed.ok()) {
            if (const device_entry* entry = find_entry(listed.value(), options.serial)) {
                if (entry->online()) {
                    return adb_result<void>::success();
                }
                if (entry->state == "offline") {
                    return adb_result<void>::failure(
                        adb_error::device_offline,
                        "设备 " + options.serial + " 处于 offline 状态");
                }
                if (entry->state == "unauthorized") {
                    return adb_result<void>::failure(
                        adb_error::device_unauthorized,
                        "设备 " + options.serial + " 未授权（unauthorized）");
                }
                return adb_result<void>::failure(
                    adb_error::device_not_found,
                    "设备 " + options.serial + " 状态异常: " + entry->state);
            }
        }
        // 不在线（或列表失败）：connect 后只重试一次列表
        auto connect_args = detail::make_connect_argv(options.serial);
        if (!connect_args.ok()) {
            return adb_result<void>::failure(connect_args.error(), connect_args.message());
        }
        auto connected =
            run_adb("connect", connect_args.value(), options.command_timeout_ms, nullptr);
        if (!connected.ok()) {
            return adb_result<void>::failure(connected.error(), connected.message());
        }
        const std::string output = connected.value().out + connected.value().err;
        if (!contains_ci(output, "connected to") && !contains_ci(output, "already connected")) {
            return adb_result<void>::failure(
                adb_error::device_not_found,
                "adb connect " + options.serial + " 失败: " + summarize(output));
        }
        if (should_log("session_auto_connect")) {
            print(MES::_log, "<adb> auto_connect 已执行: " + options.serial);
        }
        auto retried = list_devices_locked();
        if (retried.ok()) {
            if (const device_entry* entry = find_entry(retried.value(), options.serial)) {
                if (entry->online()) {
                    return adb_result<void>::success();
                }
                if (entry->state == "offline") {
                    return adb_result<void>::failure(
                        adb_error::device_offline,
                        "设备 " + options.serial + " 处于 offline 状态");
                }
                if (entry->state == "unauthorized") {
                    return adb_result<void>::failure(
                        adb_error::device_unauthorized,
                        "设备 " + options.serial + " 未授权（unauthorized）");
                }
            }
        }
        // connect 成功但列表未体现：交给 verify_device（get-state）给最终结论
        return adb_result<void>::success();
    }

    /// verify_device：`adb [-s serial] get-state` 确认设备为 device
    adb_result<void> verify_locked() {
        if (!options.verify_device) {
            return adb_result<void>::success();
        }
        auto args = detail::make_get_state_argv(options.serial);
        if (!args.ok()) {
            return adb_result<void>::failure(args.error(), args.message());
        }
        if (!transport) {
            return adb_result<void>::failure(adb_error::invalid_state, "传输层未初始化");
        }
        detail::exec_options opts;
        opts.timeout_ms = options.command_timeout_ms;
        opts.strip_cr = true;
        auto result = transport->run(adb_path, args.value(), opts, nullptr);
        if (!result.ok()) {
            return adb_result<void>::failure(result.error(), result.message());
        }
        const detail::exec_result& value = result.value();
        if (value.timed_out) {
            return adb_result<void>::failure(
                adb_error::timeout,
                "adb get-state 超时（" + std::to_string(opts.timeout_ms) + " ms）");
        }
        const std::string stdout_text = trim_text(value.out);
        const std::string combined = trim_text(value.out) + "\n" + trim_text(value.err);
        if (value.exit_code != 0) {
            if (contains_ci(combined, "unauthorized")) {
                return adb_result<void>::failure(adb_error::device_unauthorized,
                                                 "设备未授权（unauthorized）: " + summarize(combined));
            }
            if (contains_ci(combined, "offline")) {
                return adb_result<void>::failure(adb_error::device_offline,
                                                 "设备离线（offline）: " + summarize(combined));
            }
            if (contains_ci(combined, "not found") || contains_ci(combined, "no devices") ||
                contains_ci(combined, "more than one device")) {
                return adb_result<void>::failure(
                    adb_error::device_not_found,
                    "设备不存在或不可用: " + summarize(combined));
            }
            return adb_result<void>::failure(
                adb_error::nonzero_exit,
                "adb get-state 退出码 " + std::to_string(value.exit_code) + ": " +
                    summarize(combined));
        }
        if (stdout_text == "device") {
            return adb_result<void>::success();
        }
        if (stdout_text == "offline") {
            return adb_result<void>::failure(adb_error::device_offline,
                                             "设备离线（offline）: " + options.serial);
        }
        if (stdout_text == "unauthorized") {
            return adb_result<void>::failure(
                adb_error::device_unauthorized,
                "设备未授权（unauthorized）: " + options.serial);
        }
        if (stdout_text.empty()) {
            return adb_result<void>::failure(adb_error::device_not_found,
                                             "get-state 无输出（设备可能不存在）");
        }
        return adb_result<void>::failure(adb_error::device_not_found,
                                         "get-state 返回未知状态: " + summarize(stdout_text));
    }

    // ------------------------------------------------------------------
    // 持久 shell（惰性启动 / 失败自愈一次）
    // ------------------------------------------------------------------

    adb_result<detail::shell_session*> ensure_shell_locked() {
        if (!transport) {
            return adb_result<detail::shell_session*>::failure(adb_error::invalid_state,
                                                               "传输层未初始化");
        }
        if (shell && shell->running()) {
            return adb_result<detail::shell_session*>::success(shell.get());
        }
        auto opened = transport->open_shell();
        if (!opened.ok()) {
            return adb_result<detail::shell_session*>::failure(opened.error(), opened.message());
        }
        shell = std::make_unique<detail::shell_session>(std::move(opened.value()));
        return adb_result<detail::shell_session*>::success(shell.get());
    }

    /// 在持久 shell 中执行一批命令（shell_not_running 时重开一次）
    adb_result<std::string> run_shell_batch(const std::vector<std::vector<std::string>>& commands) {
        auto ensured = ensure_shell_locked();
        if (!ensured.ok()) {
            return adb_result<std::string>::failure(ensured.error(), ensured.message());
        }
        auto result = shell->run_batch(commands, options.io_timeout_ms);
        if (result.ok()) {
            stats_cache.shell_restarts = static_cast<std::uint64_t>(shell->restart_count());
            return result;
        }
        if (result.error() != adb_error::shell_not_running) {
            return result;
        }
        // 进程已退出：重开一次再试（只重试一次，不进入重连循环）
        shell.reset();
        auto reopened = ensure_shell_locked();
        if (!reopened.ok()) {
            return adb_result<std::string>::failure(reopened.error(), reopened.message());
        }
        auto retried = shell->run_batch(commands, options.io_timeout_ms);
        if (retried.ok()) {
            stats_cache.shell_restarts = static_cast<std::uint64_t>(shell->restart_count());
        }
        return retried;
    }

    // ------------------------------------------------------------------
    // 公开操作（调用方须持 mutex）
    // ------------------------------------------------------------------

    adb_result<void> bind_locked() {
        const session_state current = current_state();
        if (current == session_state::closed) {
            return fail_void(adb_error::invalid_state, "会话已关闭，不能重新绑定");
        }
        if (current == session_state::ready) {
            return adb_result<void>::success();
        }
        state.store(session_state::created, std::memory_order_release);

        if (!options.serial.empty()) {
            auto serial_checked = validate_serial(options.serial);
            if (!serial_checked.ok()) {
                state.store(session_state::failed, std::memory_order_release);
                return fail_void(serial_checked.error(), serial_checked.message(), true);
            }
        }
        auto resolved = resolve_adb_path(options.adb_path);
        if (!resolved.ok()) {
            state.store(session_state::failed, std::memory_order_release);
            return fail_void(resolved.error(), resolved.message(), true);
        }
        adb_path = resolved.value();

        adb_config transport_config;
        transport_config.adb_path = adb_path;
        transport_config.serial = options.serial;
        transport_config.exec_timeout_ms = options.io_timeout_ms;
        transport_config.shell_ack_timeout_ms = options.io_timeout_ms;
        transport_config.allow_unsafe_raw = options.allow_raw_shell;
        auto created = detail::adb_transport::create(transport_config);
        if (!created.ok()) {
            state.store(session_state::failed, std::memory_order_release);
            return fail_void(created.error(), created.message(), true);
        }
        transport = std::make_unique<detail::adb_transport>(std::move(created.value()));
        state.store(session_state::bound, std::memory_order_release);

        auto connected = auto_connect_locked();
        if (!connected.ok()) {
            transport.reset();
            state.store(session_state::failed, std::memory_order_release);
            return fail_void(connected.error(), connected.message(), true);
        }
        auto verified = verify_locked();
        if (!verified.ok()) {
            transport.reset();
            state.store(session_state::failed, std::memory_order_release);
            return fail_void(verified.error(), verified.message(), true);
        }

        state.store(session_state::ready, std::memory_order_release);
        stats_cache.state = session_state::ready;
        if (should_log("session_ready")) {
            print(MES::_log, "<adb> 会话就绪: path=" + adb_path +
                                 " serial=" + (options.serial.empty() ? "<默认设备>" : options.serial));
        }
        return adb_result<void>::success();
    }

    void close_locked() {
        if (current_state() == session_state::closed) {
            return;
        }
        if (shell) {
            shell->close();
            shell.reset();
        }
        if (screen) {
            screen->stop();
            screen.reset();
        }
        if (touch) {
            touch->stop();
            touch.reset();
        }
        ui.reset();
        transport.reset();
        state.store(session_state::closed, std::memory_order_release);
        stats_cache.state = session_state::closed;
        if (should_log("session_close")) {
            print(MES::_log, "<adb> 会话关闭: serial=" +
                                 (options.serial.empty() ? std::string("<默认设备>") : options.serial));
        }
    }

    adb_result<std::string> shell_locked(const std::vector<std::string>& argv) {
        auto ready = require_ready("shell");
        if (!ready.ok()) {
            return fail<std::string>(ready.error(), ready.message());
        }
        if (argv.empty()) {
            return fail<std::string>(adb_error::invalid_argument, "shell 命令参数为空");
        }
        // 与 make_shell_argv 相同的校验（逐项控制字符 + 转义 + 长度上限）
        auto built = detail::make_shell_argv(options.serial, argv);
        if (!built.ok()) {
            return fail<std::string>(built.error(), built.message());
        }
        auto result = run_shell_batch(std::vector<std::vector<std::string>>{argv});
        if (!result.ok()) {
            return fail<std::string>(result.error(), result.message());
        }
        ++stats_cache.commands;
        return result;
    }

    adb_result<std::string> shell_raw_locked(const std::string& raw, bool allow_unsafe) {
        auto ready = require_ready("shell_raw");
        if (!ready.ok()) {
            return fail<std::string>(ready.error(), ready.message());
        }
        const std::string raw_summary = summarize(raw, 160);
        if (!options.allow_raw_shell) {
            // 拒绝也写审计（MES::_log）：未显式开启 allow_raw_shell 的 raw 调用必须可追溯
            print(MES::_log, "<adb> raw 命令审计拒绝（allow_raw_shell=false） serial=" +
                                 (options.serial.empty() ? std::string("<默认设备>") : options.serial) +
                                 " cmd=" + raw_summary);
            return fail<std::string>(adb_error::unsafe_raw_forbidden,
                        "raw 字符串入口需要显式开启 session_options::allow_raw_shell");
        }
        if (!allow_unsafe) {
            print(MES::_log, "<adb> raw 命令审计拒绝（allow_unsafe=false） serial=" +
                                 (options.serial.empty() ? std::string("<默认设备>") : options.serial) +
                                 " cmd=" + raw_summary);
            return fail<std::string>(adb_error::unsafe_raw_forbidden,
                        "raw 字符串入口需要显式 allow_unsafe=true");
        }
        adb_auth auth;
        auth.serial = options.serial;
        auth.allow_unsafe_raw = true;
        auth.reason = "adb_session::shell_raw";
        auto checked = detail::make_raw_command(raw, auth); // 控制字符校验 + 放行审计
        if (!checked.ok()) {
            return fail<std::string>(checked.error(), checked.message());
        }
        auto args = detail::make_raw_shell_argv(options.serial, checked.value());
        if (!args.ok()) {
            return fail<std::string>(args.error(), args.message());
        }
        auto result = run_adb("shell(raw)", args.value(), options.io_timeout_ms, nullptr, true);
        if (!result.ok()) {
            return fail<std::string>(result.error(), result.message());
        }
        ++stats_cache.commands;
        return adb_result<std::string>::success(std::move(result.value().out));
    }

    adb_result<std::string> exec_out_locked(const std::vector<std::string>& argv) {
        auto ready = require_ready("exec_out");
        if (!ready.ok()) {
            return fail<std::string>(ready.error(), ready.message());
        }
        auto args = detail::make_exec_argv("exec-out", options.serial, argv);
        if (!args.ok()) {
            return fail<std::string>(args.error(), args.message());
        }
        auto result = run_adb("exec-out", args.value(), options.io_timeout_ms, nullptr, false);
        if (!result.ok()) {
            return fail<std::string>(result.error(), result.message());
        }
        ++stats_cache.commands;
        return adb_result<std::string>::success(std::move(result.value().out));
    }

    adb_result<std::string> exec_in_locked(const std::vector<std::string>& argv,
                                           const std::string& data) {
        auto ready = require_ready("exec_in");
        if (!ready.ok()) {
            return fail<std::string>(ready.error(), ready.message());
        }
        auto args = detail::make_exec_argv("exec-in", options.serial, argv);
        if (!args.ok()) {
            return fail<std::string>(args.error(), args.message());
        }
        auto result = run_adb("exec-in", args.value(), options.io_timeout_ms, &data, false);
        if (!result.ok()) {
            return fail<std::string>(result.error(), result.message());
        }
        ++stats_cache.commands;
        return adb_result<std::string>::success(std::move(result.value().out));
    }

    adb_result<void> push_locked(const std::string& local, const std::string& remote,
                                 const transfer_options& transfer) {
        auto ready = require_ready("push");
        if (!ready.ok()) {
            return fail_void(ready.error(), ready.message());
        }
        if (local.empty()) {
            return fail_void(adb_error::invalid_argument, "push 本地路径为空");
        }
        auto local_path = resolve_local_path(local, "push 本地");
        if (!local_path.ok()) {
            return fail_void(local_path.error(), local_path.message());
        }
        if (!local_path_exists(local_path.value())) {
            return fail_void(adb_error::invalid_argument,
                             "push 本地路径不存在: " + describe_path(local));
        }
        auto args = detail::make_push_argv(options.serial, local, remote);
        if (!args.ok()) {
            return fail_void(args.error(), args.message());
        }
        const int timeout_ms = transfer.timeout_ms > 0 ? transfer.timeout_ms : options.io_timeout_ms;
        auto result =
            run_adb("push", args.value(), timeout_ms, nullptr, false);
        if (!result.ok()) {
            return fail_void(result.error(), result.message());
        }
        ++stats_cache.pushes;
        return adb_result<void>::success();
    }

    adb_result<void> pull_locked(const std::string& remote, const std::string& local,
                                 const transfer_options& transfer) {
        auto ready = require_ready("pull");
        if (!ready.ok()) {
            return fail_void(ready.error(), ready.message());
        }
        if (local.empty()) {
            return fail_void(adb_error::invalid_argument, "pull 本地路径为空");
        }
        auto args = detail::make_pull_argv(options.serial, remote, local);
        if (!args.ok()) {
            return fail_void(args.error(), args.message());
        }
        // 本模块选择「自动创建本地父目录」；关闭时缺失父目录直接报错（见头文件说明）
        auto local_path = resolve_local_path(local, "pull 本地");
        if (!local_path.ok()) {
            return fail_void(local_path.error(), local_path.message());
        }
        const std::filesystem::path parent = local_path.value().parent_path();
        std::error_code ec;
        if (!parent.empty() && !std::filesystem::exists(parent, ec)) {
            if (!transfer.create_parent_dirs) {
                return fail_void(adb_error::invalid_argument,
                                 "pull 本地父目录不存在且未开启自动创建: " + describe_path(local));
            }
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                return fail_void(adb_error::invalid_argument,
                                 "pull 无法创建本地父目录: " + describe_path(local) + " (" +
                                     ec.message() + ")");
            }
        }
        const int timeout_ms = transfer.timeout_ms > 0 ? transfer.timeout_ms : options.io_timeout_ms;
        auto result = run_adb("pull", args.value(), timeout_ms, nullptr, false);
        if (!result.ok()) {
            return fail_void(result.error(), result.message());
        }
        ++stats_cache.pulls;
        return adb_result<void>::success();
    }

    adb_result<void> install_locked(const std::string& apk, bool replace) {
        auto ready = require_ready("install");
        if (!ready.ok()) {
            return fail_void(ready.error(), ready.message());
        }
        if (apk.empty()) {
            return fail_void(adb_error::invalid_argument, "install APK 路径为空");
        }
        auto apk_path = resolve_local_path(apk, "install APK ");
        if (!apk_path.ok()) {
            return fail_void(apk_path.error(), apk_path.message());
        }
        if (!local_path_exists(apk_path.value())) {
            return fail_void(adb_error::invalid_argument,
                             "install APK 不存在: " + describe_path(apk));
        }
        std::error_code ec;
        const bool regular = std::filesystem::is_regular_file(apk_path.value(), ec);
        if (!regular || ec) {
            return fail_void(adb_error::invalid_argument,
                             "install APK 不是普通文件: " + describe_path(apk));
        }
        auto args = detail::make_install_argv(options.serial, apk, replace);
        if (!args.ok()) {
            return fail_void(args.error(), args.message());
        }
        auto result = run_adb("install", args.value(), options.io_timeout_ms, nullptr, true);
        if (!result.ok()) {
            return fail_void(result.error(), result.message());
        }
        ++stats_cache.installs;
        return adb_result<void>::success();
    }

    adb_config component_adb_config() const {
        adb_config config;
        config.adb_path = adb_path;
        config.serial = options.serial;
        config.exec_timeout_ms = options.io_timeout_ms;
        config.shell_ack_timeout_ms = options.io_timeout_ms;
        config.allow_unsafe_raw = options.allow_raw_shell;
        return config;
    }

    adb_result<std::shared_ptr<screen_stream>> screen_locked() {
        auto ready = require_ready("screen");
        if (!ready.ok()) {
            return fail<std::shared_ptr<screen_stream>>(ready.error(), ready.message());
        }
        if (!screen) {
            screen = std::make_shared<screen_stream>(component_adb_config());
            if (should_log("session_screen_create")) {
                print(MES::_log, "<adb> 惰性创建屏幕流对象 serial=" +
                                     (options.serial.empty() ? std::string("<默认设备>")
                                                             : options.serial));
            }
        }
        return adb_result<std::shared_ptr<screen_stream>>::success(screen);
    }

    adb_result<std::shared_ptr<touch_input>> touch_locked() {
        auto ready = require_ready("touch");
        if (!ready.ok()) {
            return fail<std::shared_ptr<touch_input>>(ready.error(), ready.message());
        }
        if (!touch) {
            touch_config config;
            config.serial = options.serial;
            // C8：触控必须继承会话已解析的 adb 路径（显式 > env > PATH 已在 bind 时定案），
            // 否则 PATH 中另一个 adb 会被触控路径静默使用。
            config.adb_path = adb_path;
            touch = std::make_shared<touch_input>(config);
            if (should_log("session_touch_create")) {
                print(MES::_log, "<adb> 惰性创建触控对象 serial=" +
                                     (options.serial.empty() ? std::string("<默认设备>")
                                                             : options.serial));
            }
        }
        return adb_result<std::shared_ptr<touch_input>>::success(touch);
    }

    adb_result<std::shared_ptr<ui_inspector>> ui_locked() {
        auto ready = require_ready("ui");
        if (!ready.ok()) {
            return fail<std::shared_ptr<ui_inspector>>(ready.error(), ready.message());
        }
        if (!ui) {
            ui = std::make_shared<ui_inspector>(component_adb_config());
            if (should_log("session_ui_create")) {
                print(MES::_log, "<adb> 惰性创建 UI 查询对象 serial=" +
                                     (options.serial.empty() ? std::string("<默认设备>")
                                                             : options.serial));
            }
        }
        return adb_result<std::shared_ptr<ui_inspector>>::success(ui);
    }

    session_stats snapshot_stats() {
        std::lock_guard<std::mutex> lock(mutex);
        session_stats snapshot = stats_cache;
        snapshot.state = current_state();
        snapshot.last_error = last_error;
        return snapshot;
    }
};

// ============================================================================
// adb_session 公共接口
// ============================================================================

adb_session::adb_session(session_options options) : impl_(std::make_unique<Impl>(std::move(options))) {}

adb_session::~adb_session() {
    if (impl_) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->close_locked();
    }
}

adb_session::adb_session(adb_session&&) noexcept = default;

adb_session& adb_session::operator=(adb_session&&) noexcept = default;

adb_result<void> adb_session::bind() {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->bind_locked();
}

void adb_session::close() {
    if (!impl_) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->close_locked();
}

session_state adb_session::state() const noexcept {
    return impl_ ? impl_->current_state() : session_state::created;
}

bool adb_session::is_ready() const noexcept {
    return state() == session_state::ready;
}

bool adb_session::is_closed() const noexcept {
    return state() == session_state::closed;
}

const session_options& adb_session::options() const noexcept {
    static const session_options k_empty;
    return impl_ ? impl_->options : k_empty;
}

const std::string& adb_session::serial() const noexcept {
    static const std::string k_empty;
    return impl_ ? impl_->options.serial : k_empty;
}

const std::string& adb_session::adb_path() const noexcept {
    static const std::string k_empty;
    return impl_ ? impl_->adb_path : k_empty;
}

std::string adb_session::last_error() const {
    if (!impl_) {
        return "会话未初始化";
    }
    return impl_->snapshot_stats().last_error;
}

session_stats adb_session::stats() const {
    if (!impl_) {
        return session_stats{};
    }
    return impl_->snapshot_stats();
}

adb_result<std::string> adb_session::shell(const std::vector<std::string>& argv) {
    if (!impl_) {
        return adb_result<std::string>::failure(adb_error::internal_error, "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->shell_locked(argv);
}

adb_result<std::string> adb_session::shell_raw(const std::string& raw, bool allow_unsafe) {
    if (!impl_) {
        return adb_result<std::string>::failure(adb_error::internal_error, "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->shell_raw_locked(raw, allow_unsafe);
}

adb_result<std::string> adb_session::exec_out(const std::vector<std::string>& argv) {
    if (!impl_) {
        return adb_result<std::string>::failure(adb_error::internal_error, "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->exec_out_locked(argv);
}

adb_result<std::string> adb_session::exec_in(const std::vector<std::string>& argv,
                                             const std::string& data) {
    if (!impl_) {
        return adb_result<std::string>::failure(adb_error::internal_error, "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->exec_in_locked(argv, data);
}

adb_result<void> adb_session::push(const std::string& local, const std::string& remote,
                                   const transfer_options& options) {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->push_locked(local, remote, options);
}

adb_result<void> adb_session::pull(const std::string& remote, const std::string& local,
                                   const transfer_options& options) {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->pull_locked(remote, local, options);
}

adb_result<void> adb_session::install(const std::string& apk, bool replace) {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->install_locked(apk, replace);
}

adb_result<std::shared_ptr<screen_stream>> adb_session::screen() {
    if (!impl_) {
        return adb_result<std::shared_ptr<screen_stream>>::failure(adb_error::internal_error,
                                                                   "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->screen_locked();
}

adb_result<std::shared_ptr<touch_input>> adb_session::touch() {
    if (!impl_) {
        return adb_result<std::shared_ptr<touch_input>>::failure(adb_error::internal_error,
                                                                 "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->touch_locked();
}

adb_result<std::shared_ptr<ui_inspector>> adb_session::ui() {
    if (!impl_) {
        return adb_result<std::shared_ptr<ui_inspector>>::failure(adb_error::internal_error,
                                                                  "会话未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->ui_locked();
}

} // namespace comm::adb
