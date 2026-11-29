/**
 * @file escape.cpp
 * @brief adb 设备侧转义、参数校验与 raw 审计实现
 */

#include "communication/adb/detail/escape.hpp"
#include "message/print.hpp"

#include <cstddef>
#include <string>
#include <utility>

namespace comm::adb::detail {
namespace {

/// 描述用短摘要，避免长命令刷屏
std::string short_for_log(const std::string& text, std::size_t limit = 160) {
    if (text.size() <= limit) {
        return text;
    }
    return text.substr(0, limit) + "...(截断)";
}

/// 拒绝 NUL/CR/LF/控制字符；成功返回 true
bool scanner_rejects(std::string& reason, const std::string& text) {
    if (text.empty()) {
        reason = "空参数";
        return true;
    }
    for (char ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c == 0x00) {
            reason = "参数含 NUL";
            return true;
        }
        if (c == '\r' || c == '\n') {
            reason = "参数含换行（\\r/\\n）";
            return true;
        }
        if (c < 0x20 || c == 0x7f) {
            reason = "参数含控制字符";
            return true;
        }
    }
    return false;
}

} // namespace

std::string shell_quote(const std::string& token) {
    std::string quoted;
    quoted.reserve(token.size() + 2);
    quoted.push_back('\'');
    for (char ch : token) {
        if (ch == '\'') {
            // 结束单引号、转义一个单引号、再重新开始单引号
            quoted += "'\\''";
        } else {
            quoted.push_back(ch);
        }
    }
    quoted.push_back('\'');
    return quoted;
}

adb_result<void> validate_argv_token(const std::string& token) {
    std::string reason;
    if (scanner_rejects(reason, token)) {
        return adb_result<void>::failure(adb_error::invalid_argument, reason);
    }
    return adb_result<void>::success();
}

adb_result<std::string> quote_for_device(const std::string& token) {
    auto checked = validate_argv_token(token);
    if (!checked.ok()) {
        return adb_result<std::string>::failure(checked.error(), checked.message());
    }
    return adb_result<std::string>::success(shell_quote(token));
}

adb_result<std::string> build_device_command(const std::vector<std::string>& argv) {
    if (argv.empty()) {
        return adb_result<std::string>::failure(adb_error::invalid_argument, "命令参数为空");
    }
    std::string command;
    for (const auto& token : argv) {
        auto quoted = quote_for_device(token);
        if (!quoted.ok()) {
            return adb_result<std::string>::failure(quoted.error(), quoted.message());
        }
        if (!command.empty()) {
            command.push_back(' ');
        }
        command += quoted.value();
    }
    return adb_result<std::string>::success(std::move(command));
}

adb_result<std::string> make_raw_command(const std::string& raw, const adb_auth& auth) {
    if (!auth.allow_unsafe_raw) {
        return adb_result<std::string>::failure(
            adb_error::unsafe_raw_forbidden,
            "raw 字符串命令入口需要显式 allow_unsafe（adb_auth::allow_unsafe_raw）");
    }
    std::string reason;
    if (scanner_rejects(reason, raw)) {
        return adb_result<std::string>::failure(adb_error::invalid_argument, reason);
    }
    const std::string serial = auth.serial.empty() ? "<未绑定>" : auth.serial;
    const std::string audit_reason = auth.reason.empty() ? "<未提供>" : auth.reason;
    print(MES::_log, "<adb> raw 命令审计 serial=" + serial + " reason=" + audit_reason +
                         " cmd=" + short_for_log(raw));
    return adb_result<std::string>::success(raw);
}

} // namespace comm::adb::detail
