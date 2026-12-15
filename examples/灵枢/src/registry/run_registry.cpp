/**
 * @file run_registry.cpp
 * @brief 运行注册表实现（原子写 + 进程内互斥 + 损坏 JSON 降级）
 */

#include "registry/run_registry.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <exception>
#include <span>
#include <utility>

#include "config/path_text.h"
#include "file/file.hpp"
#include "file/path.hpp"
#include "id/uid.hpp"
#include "parser/json/json_value.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace lingshu {
namespace {

constexpr const char* kEntriesKey = "entries";
constexpr const char* kTokenKey = "run_token";
constexpr const char* kModelKey = "model";
constexpr const char* kParamsKey = "params";
constexpr const char* kPidKey = "pid";
constexpr const char* kCreatedAtKey = "created_at";
constexpr const char* kNoteKey = "note";
constexpr const char* kExternalTokenKey = "external_task_token";

std::string now_iso8601() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    char buffer[32] = {0};
#ifdef _WIN32
    std::tm tm_buf = {};
    gmtime_s(&tm_buf, &t);
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm_buf);
#else
    std::tm tm_buf = {};
    const std::tm* ptm = gmtime_r(&t, &tm_buf);
    if (ptm != nullptr) {
        std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", ptm);
    }
#endif
    return std::string(buffer);
}

// 默认进程存活判定：只观测，不终止任何进程。OpenProcess 失败（进程已退出、
// 权限不足或 PID 不存在）与 GetExitCodeProcess 非 STILL_ACTIVE 都视为死亡；
// 权限不足时可能误判存活进程为死亡，故调用方（含单测）可注入更准确的判定。
bool default_pid_alive(std::int64_t pid) {
#ifdef _WIN32
    if (pid <= 0) {
        return false;
    }
    HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                   static_cast<DWORD>(pid));
    if (process == nullptr) {
        return false;
    }
    DWORD code = 0;
    const BOOL ok = ::GetExitCodeProcess(process, &code);
    ::CloseHandle(process);
    return ok != FALSE && code == STILL_ACTIVE;
#else
    return pid > 0;
#endif
}

parser::json::json_value entry_to_json(const RunRegistryEntry& entry) {
    using parser::json::json_value;
    json_value::object_type obj;
    obj[kTokenKey] = json_value(entry.run_token);
    obj[kModelKey] = json_value(entry.model);
    obj[kPidKey] = json_value(static_cast<int>(entry.pid));
    obj[kCreatedAtKey] = json_value(entry.created_at);
    obj[kNoteKey] = json_value(entry.note);
    obj[kExternalTokenKey] = json_value(entry.external_task_token);

    json_value::object_type params;
    for (const auto& [key, value] : entry.params) {
        params[key] = json_value(value);
    }
    obj[kParamsKey] = json_value(std::move(params));
    return json_value(std::move(obj));
}

RunRegistryEntry json_to_entry(const parser::json::json_value& value) {
    RunRegistryEntry entry;
    try {
        if (!value.is_object()) return entry;
        const auto& obj = value.as_object();
        auto get_string = [&obj](const std::string& key) -> std::string {
            auto it = obj.find(key);
            if (it == obj.end() || !it->second.is_string()) return std::string();
            return it->second.as_string();
        };
        entry.run_token = get_string(kTokenKey);
        entry.model = get_string(kModelKey);
        entry.created_at = get_string(kCreatedAtKey);
        entry.note = get_string(kNoteKey);
        // 旧版注册表文件无此键时按空串处理（外部会话为空，内部会话同语义）。
        entry.external_task_token = get_string(kExternalTokenKey);

        auto pid_it = obj.find(kPidKey);
        if (pid_it != obj.end() && pid_it->second.is_number()) {
            entry.pid = static_cast<std::int64_t>(pid_it->second.as_int());
        }
        auto params_it = obj.find(kParamsKey);
        if (params_it != obj.end() && params_it->second.is_object()) {
            for (const auto& [key, val] : params_it->second.as_object()) {
                if (val.is_string()) {
                    entry.params[key] = val.as_string();
                } else if (val.is_number()) {
                    entry.params[key] = std::to_string(static_cast<int>(val.as_int()));
                }
            }
        }
    } catch (const std::exception&) {
        return RunRegistryEntry{};
    }
    return entry;
}

} // namespace

std::filesystem::path default_run_registry_path() {
    std::error_code ec;
    const fs::path exe = file::get_executable_path();
    const fs::path dir = exe.has_parent_path() ? exe.parent_path() : fs::current_path(ec);
    return dir / "run_registry.json";
}

RunRegistry::RunRegistry(std::filesystem::path registry_path)
    : path_(registry_path.empty() ? default_run_registry_path() : std::move(registry_path)) {}

std::string RunRegistry::generate_run_token() {
    std::string token = uid::generate_sk_token();
    if (!uid::is_valid_sk_token(token)) {
        token.clear();
    }
    return token;
}

std::vector<RunRegistryEntry> RunRegistry::load_unlocked() const {
    std::vector<RunRegistryEntry> entries;
    std::error_code ec;
    if (!fs::exists(path_, ec) || ec) return entries;

    const auto bytes = file::read_bytes(path_);
    if (!bytes.ok()) return entries;

    try {
        const std::string text(reinterpret_cast<const char*>(bytes.value().data()),
                               bytes.value().size());
        const auto root = parser::json::json_value::parse(text);
        if (!root.is_object()) return entries;
        const auto& obj = root.as_object();
        auto it = obj.find(kEntriesKey);
        if (it == obj.end() || !it->second.is_array()) return entries;
        for (const auto& item : it->second.as_array()) {
            RunRegistryEntry entry = json_to_entry(item);
            if (!entry.run_token.empty()) {
                entries.push_back(std::move(entry));
            }
        }
    } catch (const std::exception&) {
        return std::vector<RunRegistryEntry>{};
    }
    return entries;
}

bool RunRegistry::write_unlocked(const std::vector<RunRegistryEntry>& entries,
                                 std::string& error) const {
    using parser::json::json_value;
    try {
        json_value::array_type arr;
        arr.reserve(entries.size());
        for (const auto& entry : entries) {
            arr.push_back(entry_to_json(entry));
        }
        json_value::object_type root;
        root[kEntriesKey] = json_value(std::move(arr));
        const std::string text = json_value(std::move(root)).serialize();

        const fs::path parent = path_.parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            if (!fs::exists(parent, ec)) {
                const auto mkdir_result = file::mkdir(parent, true);
                if (!mkdir_result.ok() && mkdir_result.error() != file::mkdir_error::path_exists) {
                    error = "创建注册表目录失败: " + mkdir_result.error_string();
                    return false;
                }
            }
        }

        file::write_options opts;
        opts.atomic = true;
        const auto result = file::write_bytes(
            path_, std::span<const std::uint8_t>(
                       reinterpret_cast<const std::uint8_t*>(text.data()), text.size()),
            opts);
        if (!result.ok()) {
            error = "写入注册表失败: " + result.error_string();
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        error = std::string("写入注册表异常: ") + ex.what();
        return false;
    }
}

bool RunRegistry::register_entry(const RunRegistryEntry& entry, std::string& error) {
    if (entry.run_token.empty()) {
        error = "登记失败: run-token 为空";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RunRegistryEntry> entries = load_unlocked();
    for (const auto& existing : entries) {
        if (uid::sk_token_equal(existing.run_token, entry.run_token)) {
            error = "登记失败: run-token 已存在";
            return false;
        }
    }
    RunRegistryEntry stored = entry;
    if (stored.created_at.empty()) {
        stored.created_at = now_iso8601();
    }
    entries.push_back(std::move(stored));
    return write_unlocked(entries, error);
}

bool RunRegistry::query_by_token(const std::string& run_token, RunRegistryEntry& out) const {
    if (run_token.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : load_unlocked()) {
        if (uid::sk_token_equal(entry.run_token, run_token)) {
            out = entry;
            return true;
        }
    }
    return false;
}

bool RunRegistry::query_by_external_task_token(const std::string& task_token,
                                               RunRegistryEntry& out) const {
    if (task_token.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : load_unlocked()) {
        // 空字段是「非外部会话」，不参与比对，避免与空 token 误命中。
        if (entry.external_task_token.empty()) continue;
        if (uid::sk_token_equal(entry.external_task_token, task_token)) {
            out = entry;
            return true;
        }
    }
    return false;
}

bool RunRegistry::query_by_pid(std::int64_t pid, RunRegistryEntry& out) const {
    if (pid <= 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : load_unlocked()) {
        if (entry.pid == pid) {
            out = entry;
            return true;
        }
    }
    return false;
}

bool RunRegistry::remove_by_token(const std::string& run_token, std::string& error) {
    if (run_token.empty()) {
        error = "删除失败: run-token 为空";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RunRegistryEntry> entries = load_unlocked();
    const auto before = entries.size();
    entries.erase(
        std::remove_if(entries.begin(), entries.end(),
                       [&run_token](const RunRegistryEntry& entry) {
                           return uid::sk_token_equal(entry.run_token, run_token);
                       }),
        entries.end());
    if (entries.size() == before) {
        error = "删除失败: run-token 不存在";
        return false;
    }
    return write_unlocked(entries, error);
}

bool RunRegistry::remove_by_pid(std::int64_t pid, std::string& error) {
    if (pid <= 0) {
        error = "删除失败: PID 非法";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RunRegistryEntry> entries = load_unlocked();
    const auto before = entries.size();
    entries.erase(
        std::remove_if(entries.begin(), entries.end(),
                       [pid](const RunRegistryEntry& entry) { return entry.pid == pid; }),
        entries.end());
    if (entries.size() == before) {
        error = "删除失败: PID 不存在";
        return false;
    }
    return write_unlocked(entries, error);
}

std::vector<RunRegistryEntry> RunRegistry::list_all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RunRegistryEntry> entries = load_unlocked();
    std::sort(entries.begin(), entries.end(),
              [](const RunRegistryEntry& a, const RunRegistryEntry& b) {
                  return a.run_token < b.run_token;
              });
    return entries;
}

int RunRegistry::prune_dead_entries(std::function<bool(std::int64_t)> alive,
                                    std::string* error) {
    if (!alive) {
        alive = default_pid_alive;
    }
    if (error != nullptr) {
        error->clear();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RunRegistryEntry> entries = load_unlocked();
    const auto before = entries.size();
    entries.erase(
        std::remove_if(entries.begin(), entries.end(),
                       [&alive](const RunRegistryEntry& entry) {
                           if (entry.pid <= 0) {
                               return false;  // 未知 PID 保留，不猜删
                           }
                           return !alive(entry.pid);
                       }),
        entries.end());
    const int removed = static_cast<int>(before - entries.size());
    if (removed > 0) {
        std::string write_error;
        if (!write_unlocked(entries, write_error)) {
            if (error != nullptr) {
                *error = "清理死条目后写回失败: " + write_error;
            }
            return 0;  // 未落盘：不报告成功，内存中的变动丢弃（下次再清）
        }
    }
    return removed;
}

} // namespace lingshu
