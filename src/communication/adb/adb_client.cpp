/**
 * @file adb_client.cpp
 * @brief adb 客户端门面实现（路径绑定 / devices -l 解析 / connect / create_session / version）
 */

#include "communication/adb/adb_client.hpp"
#include "communication/adb/detail/transport.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace comm::adb {
namespace {

using steady_clock = std::chrono::steady_clock;

/// stderr/stdout 摘要上限（只用于错误 message 与日志）
constexpr std::size_t k_max_err_summary = 512;

/// 同类日志限流窗口（毫秒，C13）
constexpr int k_log_throttle_ms = 1000;

/// 同类日志限流（C13：失败/状态变化才打点）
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

/// 单行摘要：CR/LF 折成空格，超长截断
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

/// 去掉首尾空白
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

/// 大小写无关子串查找（adb 输出大小写不稳定）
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

/// 一行是否应在 devices 解析时跳过（表头 / daemon 提示 / server 兼容性提示）
bool is_device_list_noise(const std::string& line) {
    if (line.empty()) {
        return true;
    }
    if (line[0] == '*') {
        return true;
    }
    if (line.rfind("List of devices attached", 0) == 0) {
        return true;
    }
    if (line.rfind("adb server", 0) == 0) {
        return true;
    }
    return false;
}
/// 拆分空白分隔的 token（不做引号解析：devices -l 的字段不含空格）
std::vector<std::string> split_whitespace(const std::string& line) {
    std::vector<std::string> tokens;
    std::size_t index = 0;
    while (index < line.size()) {
        while (index < line.size() &&
               (line[index] == ' ' || line[index] == '\t' || line[index] == '\r')) {
            ++index;
        }
        const std::size_t begin = index;
        while (index < line.size() && line[index] != ' ' && line[index] != '\t' &&
               line[index] != '\r') {
            ++index;
        }
        if (index > begin) {
            tokens.push_back(line.substr(begin, index - begin));
        }
    }
    return tokens;
}

/// `key:value` 字段拆分（首次 ':' 分隔；没有 ':' 返回 false）
bool split_field(const std::string& token, std::string& key, std::string& value) {
    const std::size_t colon = token.find(':');
    if (colon == std::string::npos || colon == 0) {
        return false;
    }
    key = token.substr(0, colon);
    value = token.substr(colon + 1);
    return true;
}

/**
 * @brief 执行一条一次性 adb 命令（argv 化），把超时/退出码归一化为 adb_error
 * @param adb_path 已解析的 adb 可执行文件路径
 * @param label 命令名（错误 message 用）
 * @param args 传给 adb 的参数（不含可执行文件）
 * @param timeout_ms 超时（毫秒）
 */
adb_result<detail::exec_result> run_adb_once(const std::string& adb_path, const std::string& label,
                                             const std::vector<std::string>& args,
                                             int timeout_ms) {
    if (adb_path.empty()) {
        return adb_result<detail::exec_result>::failure(adb_error::adb_path_invalid,
                                                        "adb 路径为空");
    }
    adb_config config;
    config.adb_path = adb_path;
    config.exec_timeout_ms = timeout_ms > 0 ? timeout_ms : 10000;
    auto created = detail::adb_transport::create(config);
    if (!created.ok()) {
        return adb_result<detail::exec_result>::failure(created.error(), created.message());
    }
    detail::exec_options opts;
    opts.timeout_ms = config.exec_timeout_ms;
    auto result = created.value().run(adb_path, args, opts, nullptr);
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

} // namespace

// ============================================================================
// detail：devices -l 解析与客户端命令构造（与离线单测共用）
// ============================================================================

namespace detail {

adb_result<std::vector<device_entry>> parse_devices_l(const std::string& output) {
    std::vector<device_entry> entries;
    std::istringstream stream(output);
    std::string raw_line;
    while (std::getline(stream, raw_line)) {
        const std::string line = trim_text(raw_line);
        if (is_device_list_noise(line)) {
            continue;
        }
        const std::vector<std::string> tokens = split_whitespace(line);
        if (tokens.size() < 2) {
            // 只有 serial 没有 state：格式异常行，跳过（不让整次查询失败）
            continue;
        }
        device_entry entry;
        entry.serial = tokens[0];
        entry.state = tokens[1];
        // udev 权限不足时 adb 输出 `serial  no permissions (user in plugdev ...)`：
        // 状态含空格，按两段还原为 "no permissions"，避免只取到 "no"
        if (tokens[1] == "no" && tokens.size() >= 3 && tokens[2] == "permissions") {
            entry.state = "no permissions";
        }
        for (std::size_t index = 2; index < tokens.size(); ++index) {
            std::string key;
            std::string value;
            if (!split_field(tokens[index], key, value)) {
                continue;
            }
            if (key == "product") {
                entry.product = value;
            } else if (key == "model") {
                entry.model = value;
            } else if (key == "device") {
                entry.device = value;
            } else if (key == "transport_id") {
                entry.transport_id = value;
            }
        }
        entries.push_back(std::move(entry));
    }
    return adb_result<std::vector<device_entry>>::success(std::move(entries));
}

adb_result<std::vector<std::string>> make_devices_argv() {
    return adb_result<std::vector<std::string>>::success({"devices", "-l"});
}

adb_result<std::vector<std::string>> make_connect_argv(const std::string& host_port) {
    auto serial_checked = validate_serial(host_port);
    if (!serial_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(serial_checked.error(),
                                                             serial_checked.message());
    }
    return adb_result<std::vector<std::string>>::success({"connect", host_port});
}

adb_result<std::vector<std::string>> make_disconnect_argv(const std::string& host_port) {
    if (host_port.empty()) {
        return adb_result<std::vector<std::string>>::success({"disconnect"});
    }
    auto serial_checked = validate_serial(host_port);
    if (!serial_checked.ok()) {
        return adb_result<std::vector<std::string>>::failure(serial_checked.error(),
                                                             serial_checked.message());
    }
    return adb_result<std::vector<std::string>>::success({"disconnect", host_port});
}

adb_result<std::vector<std::string>> make_version_argv() {
    return adb_result<std::vector<std::string>>::success({"version"});
}

} // namespace detail

// ============================================================================
// adb_client::Impl
// ============================================================================

struct adb_client::Impl {
    explicit Impl(session_options options_in) : options(std::move(options_in)) {}

    session_options options;
    mutable std::mutex mutex;
    std::string resolved_path;

    /// 已解析路径（未解析时按 options.adb_path 解析一次并缓存）
    adb_result<std::string> resolve_locked() {
        if (!resolved_path.empty()) {
            return adb_result<std::string>::success(resolved_path);
        }
        auto resolved = resolve_adb_path(options.adb_path);
        if (!resolved.ok()) {
            return resolved;
        }
        resolved_path = resolved.value();
        return resolved;
    }

    /// 列表探测（create_session 的 auto_connect 用；失败不致命）
    adb_result<std::vector<device_entry>> list_locked(const std::string& adb_path) {
        auto args = detail::make_devices_argv();
        if (!args.ok()) {
            return adb_result<std::vector<device_entry>>::failure(args.error(), args.message());
        }
        auto result =
            run_adb_once(adb_path, "devices -l", args.value(), options.command_timeout_ms);
        if (!result.ok()) {
            return adb_result<std::vector<device_entry>>::failure(result.error(), result.message());
        }
        return detail::parse_devices_l(result.value().out);
    }
};

// ============================================================================
// adb_client 公共接口
// ============================================================================

adb_client::adb_client(session_options options) : impl_(std::make_unique<Impl>(std::move(options))) {}

adb_client::~adb_client() = default;

adb_client::adb_client(adb_client&&) noexcept = default;

adb_client& adb_client::operator=(adb_client&&) noexcept = default;

adb_result<std::vector<device_entry>> adb_client::list_devices(const std::string& adb_path,
                                                               int timeout_ms) {
    auto resolved = resolve_adb_path(adb_path);
    if (!resolved.ok()) {
        return adb_result<std::vector<device_entry>>::failure(resolved.error(), resolved.message());
    }
    auto args = detail::make_devices_argv();
    if (!args.ok()) {
        return adb_result<std::vector<device_entry>>::failure(args.error(), args.message());
    }
    const int effective_timeout = timeout_ms > 0 ? timeout_ms : 10000;
    auto result = run_adb_once(resolved.value(), "devices -l", args.value(), effective_timeout);
    if (!result.ok()) {
        return adb_result<std::vector<device_entry>>::failure(result.error(), result.message());
    }
    return detail::parse_devices_l(result.value().out);
}

adb_result<void> adb_client::connect(const std::string& host_port) {
    auto resolved = impl_->resolve_locked();
    if (!resolved.ok()) {
        return adb_result<void>::failure(resolved.error(), resolved.message());
    }
    auto args = detail::make_connect_argv(host_port);
    if (!args.ok()) {
        return adb_result<void>::failure(args.error(), args.message());
    }
    auto result = run_adb_once(resolved.value(), "connect", args.value(),
                               impl_->options.command_timeout_ms);
    if (!result.ok()) {
        return adb_result<void>::failure(result.error(), result.message());
    }
    const std::string output = result.value().out + result.value().err;
    if (!contains_ci(output, "connected to") && !contains_ci(output, "already connected")) {
        if (should_log("client_connect_failed")) {
            print(MES::_war, "<adb> connect 失败: " + summarize(output));
        }
        return adb_result<void>::failure(adb_error::device_not_found,
                                         "adb connect " + host_port + " 失败: " +
                                             summarize(output));
    }
    if (should_log("client_connect")) {
        print(MES::_log, "<adb> connect 成功: " + host_port);
    }
    return adb_result<void>::success();
}

adb_result<void> adb_client::disconnect(const std::string& host_port) {
    auto resolved = impl_->resolve_locked();
    if (!resolved.ok()) {
        return adb_result<void>::failure(resolved.error(), resolved.message());
    }
    auto args = detail::make_disconnect_argv(host_port);
    if (!args.ok()) {
        return adb_result<void>::failure(args.error(), args.message());
    }
    auto result = run_adb_once(resolved.value(), "disconnect", args.value(),
                               impl_->options.command_timeout_ms);
    if (!result.ok()) {
        return adb_result<void>::failure(result.error(), result.message());
    }
    if (should_log("client_disconnect")) {
        print(MES::_log, "<adb> disconnect: " + (host_port.empty() ? std::string("<全部>") : host_port));
    }
    return adb_result<void>::success();
}

adb_result<std::shared_ptr<adb_session>> adb_client::create_session(const std::string& serial) {
    session_options options = impl_->options;
    return create_session(serial, options);
}

adb_result<std::shared_ptr<adb_session>> adb_client::create_session(
    const std::string& serial, const session_options& options) {
    if (serial.empty()) {
        return adb_result<std::shared_ptr<adb_session>>::failure(adb_error::serial_invalid,
                                                                 "设备序列号为空");
    }
    auto serial_checked = validate_serial(serial);
    if (!serial_checked.ok()) {
        return adb_result<std::shared_ptr<adb_session>>::failure(serial_checked.error(),
                                                                 serial_checked.message());
    }
    session_options effective = options;
    effective.serial = serial;

    std::string adb_path;
    if (!effective.adb_path.empty()) {
        auto resolved = resolve_adb_path(effective.adb_path);
        if (!resolved.ok()) {
            return adb_result<std::shared_ptr<adb_session>>::failure(resolved.error(),
                                                                     resolved.message());
        }
        adb_path = resolved.value();
    } else {
        auto resolved = impl_->resolve_locked();
        if (!resolved.ok()) {
            return adb_result<std::shared_ptr<adb_session>>::failure(resolved.error(),
                                                                     resolved.message());
        }
        adb_path = resolved.value();
    }
    effective.adb_path = adb_path;

    // auto_connect 的「客户端侧」预处理：serial 含 ':' 且不在线时先 connect 一次（best effort）；
    // 最终结论仍由 adb_session::bind() 的 get-state 给出（不会因这里的失败而拒绝创建）。
    if (effective.auto_connect && serial.find(':') != std::string::npos) {
        auto listed = impl_->list_locked(adb_path);
        bool online = false;
        if (listed.ok()) {
            for (const auto& entry : listed.value()) {
                if (entry.serial == serial) {
                    online = entry.online();
                    break;
                }
            }
        }
        if (!online) {
            auto args = detail::make_connect_argv(serial);
            if (args.ok()) {
                auto connected =
                    run_adb_once(adb_path, "connect", args.value(), effective.command_timeout_ms);
                if (!connected.ok()) {
                    if (should_log("client_auto_connect_failed")) {
                        print(MES::_war, "<adb> create_session auto_connect 失败（继续创建会话）: " +
                                             summarize(connected.message()));
                    }
                }
            }
        }
    }

    auto session = std::make_shared<adb_session>(std::move(effective));
    return adb_result<std::shared_ptr<adb_session>>::success(std::move(session));
}

std::string adb_client::adb_path() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->resolved_path;
}

adb_result<void> adb_client::set_adb_path(const std::string& path) {
    auto checked = validate_adb_executable(path);
    if (!checked.ok()) {
        return checked;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->resolved_path = path;
    impl_->options.adb_path = path;
    return adb_result<void>::success();
}

adb_result<std::string> adb_client::version() {
    auto resolved = impl_->resolve_locked();
    if (!resolved.ok()) {
        return adb_result<std::string>::failure(resolved.error(), resolved.message());
    }
    auto args = detail::make_version_argv();
    if (!args.ok()) {
        return adb_result<std::string>::failure(args.error(), args.message());
    }
    auto result = run_adb_once(resolved.value(), "version", args.value(),
                               impl_->options.command_timeout_ms);
    if (!result.ok()) {
        return adb_result<std::string>::failure(result.error(), result.message());
    }
    return adb_result<std::string>::success(trim_text(result.value().out));
}

} // namespace comm::adb
