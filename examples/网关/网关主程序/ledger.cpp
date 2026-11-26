/**
 * @file ledger.cpp
 * @brief JSON 台账实现（json_value 读写 + 原子落盘 + 损坏降级）
 *
 * C12：本 TU 只包含 parser/json/json_value.h，**禁止**与 json_parser.h 同 TU。
 * 路径：一切 path ↔ 字符串走 path_text.hpp（to_utf8 / path_from_utf8），禁裸 .string()。
 * 异常：所有 fs 与 JSON 解析操作包 try/catch，降级为 degraded，绝不逃逸。
 */

#include "ledger.hpp"

#include <exception>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "auth_util.hpp"              // now_epoch_seconds / 常量时间 token 比较封装
#include "file/file.hpp"
#include "message/print.hpp"          // LOG_WARN/LOG_ERROR（运行期，非退出路径）
#include "parser/json/json_value.h"   // C12：仅此 JSON 头
#include "path_text.hpp"

namespace fs = std::filesystem;

namespace gateway {
namespace {

using parser::json::json_value;

/// 条目 → JSON 对象（字段顺序无关；键名即台账契约）
json_value entry_to_json(const ledger_entry& e) {
    json_value obj;
    obj["username"] = json_value(e.username);
    obj["role"] = json_value(role_to_string(e.role));
    obj["password_algo"] = json_value(e.password_algo);
    obj["password_iterations"] = json_value(e.password_iterations);
    obj["password_salt"] = json_value(e.password_salt);
    obj["password_hash"] = json_value(e.password_hash);
    obj["token"] = json_value(e.token);
    obj["issued_at"] = json_value(static_cast<double>(e.issued_at));
    obj["expires_at"] = json_value(static_cast<double>(e.expires_at));
    obj["status"] = json_value(status_to_string(e.status));
    obj["revoked_at"] = json_value(static_cast<double>(e.revoked_at));
    obj["quota_per_minute"] = json_value(e.quota_per_minute);
    return obj;
}

/// JSON 对象 → 条目（缺字段按默认值；类型不符按默认值，不抛异常）
ledger_entry json_to_entry(const json_value& obj) {
    ledger_entry e;
    auto str_of = [&obj](const char* key) -> std::string {
        const auto& v = obj[key];
        return v.is_string() ? v.as_string() : std::string();
    };
    auto int_of = [&obj](const char* key, long long fallback) -> long long {
        const auto& v = obj[key];
        return v.is_number() ? static_cast<long long>(v.as_number()) : fallback;
    };

    e.username = str_of("username");
    e.role = role_from_string(str_of("role"));
    e.password_algo = str_of("password_algo");
    if (e.password_algo.empty()) {
        e.password_algo = k_password_algo;
    }
    e.password_iterations = static_cast<int>(int_of("password_iterations", k_password_iterations));
    e.password_salt = str_of("password_salt");
    e.password_hash = str_of("password_hash");
    e.token = str_of("token");
    e.issued_at = int_of("issued_at", 0);
    e.expires_at = int_of("expires_at", 0);
    e.status = status_from_string(str_of("status"));
    e.revoked_at = int_of("revoked_at", 0);
    e.quota_per_minute = static_cast<int>(int_of("quota_per_minute", 120));
    return e;
}

/// 台账根对象 → 条目数组（结构不符返回 false，由调用方判定 corrupted）
bool parse_root(const json_value& root, std::vector<ledger_entry>& out) {
    if (root.is_null() || !root.is_object()) {
        return false;
    }
    const auto& entries = root["entries"];
    if (entries.is_null()) {
        return true;  // 允许空台账 {"version":1}
    }
    if (!entries.is_array()) {
        return false;
    }
    out.clear();
    out.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& item = entries[i];
        if (!item.is_object()) {
            return false;
        }
        out.push_back(json_to_entry(item));
    }
    return true;
}

/// 台账 → 文本（带 version 与 entries）
std::string serialize_ledger(const std::vector<ledger_entry>& entries) {
    json_value array;
    for (const ledger_entry& e : entries) {
        // 非 const 下标访问：先替换为 array 再 push_back
        array[array.size()] = entry_to_json(e);
    }
    json_value root;
    root["version"] = json_value(1);
    root["entries"] = array;
    return root.serialize();
}

} // namespace

// ==================== 加载 ====================

ledger_load_status token_ledger::load(const std::string& path_utf8, std::string& warning) {
    warning.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    path_ = path_utf8;
    entries_.clear();
    degraded_reason_.clear();
    status_ = ledger_load_status::missing;

    try {
        const fs::path p = path_from_utf8(path_utf8);
        if (p.empty()) {
            status_ = ledger_load_status::io_error;
            degraded_reason_ = "台账路径为空（配置异常）";
            warning = degraded_reason_ + "，鉴权接口将返回 503（C7 降级，进程照常启动）";
            return status_;
        }

        std::error_code ec;
        // ⚠ 不能用 `is_regular_file(p, ec) && !ec` 判「不存在」：标准规定文件不存在时
        //   该重载同样会设置 ec（ENOENT），会把全新首启误判成 IO 降级（实测踩中）。
        //   先 exists() 明确区分「不存在（正常首启）」与「存在但读不到（降级）」。
        const bool exists = fs::exists(p, ec);
        if (ec) {
            // exists() 也可能因权限/路径非法置错；ENOENT 归为「不存在」而非降级
            if (ec == std::errc::no_such_file_or_directory) {
                status_ = ledger_load_status::missing;
                return status_;
            }
            status_ = ledger_load_status::io_error;
            degraded_reason_ = "台账路径检查失败：" + ec.message();
            warning = degraded_reason_ + "，鉴权接口将返回 503（C7 降级，进程照常启动）";
            return status_;
        }
        if (!exists) {
            status_ = ledger_load_status::missing;  // 全新首启
            return status_;
        }
        ec.clear();
        if (!fs::is_regular_file(p, ec) || ec) {
            status_ = ledger_load_status::io_error;
            degraded_reason_ = "台账路径不是普通文件（可能是目录）：" +
                               (ec ? ec.message() : std::string("非普通文件"));
            warning = degraded_reason_ + "，鉴权接口将返回 503（C7 降级，进程照常启动）";
            return status_;
        }

        auto text = file::read_text(p);
        if (!text) {
            status_ = ledger_load_status::io_error;
            degraded_reason_ = "台账读取失败：" + text.error_string();
            warning = degraded_reason_ + "，鉴权接口将返回 503（C7 降级，进程照常启动）";
            return status_;
        }

        std::vector<ledger_entry> parsed;
        bool parsed_ok = false;
        try {
            const json_value root = json_value::parse(text.value());
            parsed_ok = parse_root(root, parsed);
        } catch (const std::exception& e) {
            status_ = ledger_load_status::corrupted;
            degraded_reason_ = std::string("台账 JSON 解析失败：") + e.what();
            warning = degraded_reason_ + "，鉴权接口将返回 503（C7 降级，进程照常启动）";
            return status_;
        }

        if (!parsed_ok) {
            status_ = ledger_load_status::corrupted;
            degraded_reason_ = "台账结构非法（期望 {\"version\":1,\"entries\":[...]}）";
            warning = degraded_reason_ + "，鉴权接口将返回 503（C7 降级，进程照常启动）";
            return status_;
        }

        entries_ = std::move(parsed);
        status_ = ledger_load_status::ok;
        return status_;
    } catch (const std::exception& e) {
        status_ = ledger_load_status::io_error;
        degraded_reason_ = std::string("台账加载异常：") + e.what();
        warning = degraded_reason_ + "，鉴权接口将返回 503（C7 降级，进程照常启动）";
        return status_;
    } catch (...) {
        status_ = ledger_load_status::io_error;
        degraded_reason_ = "台账加载异常（未知）";
        warning = degraded_reason_ + "，鉴权接口将返回 503（C7 降级，进程照常启动）";
        return status_;
    }
}

bool token_ledger::degraded() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_ == ledger_load_status::corrupted || status_ == ledger_load_status::io_error;
}

std::string token_ledger::degraded_reason() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return degraded_reason_;
}

std::string token_ledger::path() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return path_;
}

std::vector<ledger_entry> token_ledger::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_;
}

bool token_ledger::find_by_token(const std::string& token, ledger_entry& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const ledger_entry& e : entries_) {
        // 常量时间比较（C6/T1）；命中后再判状态/过期由调用方完成
        if (uid_token_equal(e.token, token)) {
            out = e;
            return true;
        }
    }
    return false;
}

bool token_ledger::find_by_username(const std::string& username, ledger_entry& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    // 修复轮 2：同名可以有多个条目（admin 吊销后重新签发 = 追加一条新 token）。
    // 原实现「返回首个同名条目」会在旧条目仍是 revoked/过期时命中它，导致
    // 「Bearer 新 token 200，但用户名+密码登录仍 401」的自相矛盾。
    // 现语义：优先返回 **active 且未过期** 的条目；一个都没有时回退为原语义
    // （首个同名条目），从而不改变「用户名是否存在」与「已吊销/已过期」的判定。
    const long long now = now_epoch_seconds();
    bool found = false;
    ledger_entry first_match;
    for (const ledger_entry& e : entries_) {
        if (e.username != username) {
            continue;
        }
        if (!found) {
            first_match = e;
            found = true;
        }
        if (e.status == token_status::active && (e.expires_at == 0 || e.expires_at > now)) {
            out = e;
            return true;
        }
    }
    if (found) {
        out = first_match;
        return true;
    }
    return false;
}

std::vector<ledger_entry> token_ledger::find_all_by_username(const std::string& username) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ledger_entry> matches;
    for (const ledger_entry& e : entries_) {
        if (e.username == username) {
            matches.push_back(e);
        }
    }
    return matches;
}

bool token_ledger::username_exists(const std::string& username) const {
    ledger_entry ignored;
    return find_by_username(username, ignored);
}

bool token_ledger::has_active_admin() const {
    std::lock_guard<std::mutex> lock(mutex_);
    // 修复轮 1：必须把 expires_at 计入「可用」。原实现只看 role+status，admin token
    // 过期后仍被判为「有可用 admin」→ 重启不再 bootstrap，而初始密码随机不落盘，
    // 管理面永久锁死（只能手改台账）。过期 admin 等价于没有 admin。
    const long long now = now_epoch_seconds();
    for (const ledger_entry& e : entries_) {
        if (e.role == user_role::admin && e.status == token_status::active &&
            (e.expires_at == 0 || e.expires_at > now)) {
            return true;
        }
    }
    return false;
}

// ==================== 变更 + 落盘 ====================

bool token_ledger::add_entry(const ledger_entry& entry, std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_ == ledger_load_status::corrupted || status_ == ledger_load_status::io_error) {
        error = "台账处于降级状态（" + degraded_reason_ + "），拒绝写入以免覆盖原始文件";
        return false;
    }
    entries_.push_back(entry);
    if (!save_locked(error)) {
        entries_.pop_back();  // 落盘失败则回滚内存，保持「内存 == 磁盘」语义
        return false;
    }
    return true;
}

bool token_ledger::revoke_token(const std::string& token, std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_ == ledger_load_status::corrupted || status_ == ledger_load_status::io_error) {
        error = "台账处于降级状态（" + degraded_reason_ + "），拒绝写入以免覆盖原始文件";
        return false;
    }
    for (ledger_entry& e : entries_) {
        if (uid_token_equal(e.token, token)) {
            if (e.status == token_status::revoked) {
                error = "该 token 已处于吊销状态";
                return false;
            }
            e.status = token_status::revoked;
            e.revoked_at = now_epoch_seconds();
            if (!save_locked(error)) {
                return false;
            }
            return true;
        }
    }
    error = "台账中不存在该 token";
    return false;
}

bool token_ledger::set_quota(const std::string& token, int quota_per_minute, std::string& error) {
    error.clear();
    if (quota_per_minute <= 0) {
        error = "配额需为正整数";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_ == ledger_load_status::corrupted || status_ == ledger_load_status::io_error) {
        error = "台账处于降级状态（" + degraded_reason_ + "），拒绝写入以免覆盖原始文件";
        return false;
    }
    for (ledger_entry& e : entries_) {
        if (uid_token_equal(e.token, token)) {
            e.quota_per_minute = quota_per_minute;
            if (!save_locked(error)) {
                return false;
            }
            return true;
        }
    }
    error = "台账中不存在该 token";
    return false;
}

bool token_ledger::save(std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    return save_locked(error);
}

// ==================== 原子落盘（内部，调用方已持锁） ====================

bool token_ledger::save_locked(std::string& error) {
    error.clear();
    try {
        const fs::path p = path_from_utf8(path_);
        if (p.empty()) {
            error = "台账路径为空";
            return false;
        }

        // 原子写：临时文件 + rename（file::write_options.atomic 默认 true，
        // 实现即「写 <path>.tmp → rename 覆盖」，崩溃不留半截台账）
        file::write_options opts;
        opts.enc = file::encoding::utf8;
        opts.create_parents = true;
        opts.atomic = true;

        const std::string text = serialize_ledger(entries_);
        auto written = file::write_text(p, text, opts);
        if (!written) {
            error = "台账落盘失败：" + written.error_string();
            LOG_ERROR("鉴权: 台账落盘失败 {}（{}）", path_, error);
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = std::string("台账落盘异常：") + e.what();
        LOG_ERROR("鉴权: 台账落盘异常 {}（{}）", path_, e.what());
        return false;
    } catch (...) {
        error = "台账落盘异常（未知）";
        LOG_ERROR("鉴权: 台账落盘异常（未知）{}", path_);
        return false;
    }
}

} // namespace gateway
