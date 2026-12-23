/**
 * @file v1_runtime.cpp
 * @brief v1 API 后端运行时实现（jit 按需拉起 / model_ttl 卸载 / cache_ttl 缓存）
 *
 * C3：全部失败以错误串 + 建议 HTTP 状态码返回，不让异常逃逸。
 * C6：卸载前确认 PID 与登记项一致且进程仍存活，只终止本实例拉起的进程。
 */
#include "v1/v1_runtime.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

#include "commands/model_resolve.h"
#include "commands/run_plan.h"
#include "commands/runtime_params.h"
#include "communication/llama/llama_api.hpp"
#include "communication/llama/llama_server.hpp"
#include "config/lingshu_config.h"
#include "config/model_config.h"
#include "config/path_text.h"
#include "registry/run_registry.h"
#include "resource/external_memory_client.h"
#include "resource/resource_gate.h"

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#else
  #include <signal.h>
  #include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace lingshu {
namespace v1 {
namespace {

constexpr int kReadyTimeoutMs = 60000;
constexpr int kReadyIntervalMs = 200;

/// 按活动后端解析 llama-server 路径（C9）：显式后端读 bin/llama_<backend>/；
/// auto 时旧平铺 bin/ 优先，其次按 cuda/rocm/vk/cpu 顺序找已构建的子目录。
fs::path resolve_llama_server_exe(const fs::path& exe_dir) {
    const LingshuConfig cfg = load_config(exe_dir);
    const fs::path bin = exe_dir / "bin";
    if (cfg.llama_backend != "auto") {
        return bin / ("llama_" + cfg.llama_backend) / "llama-server.exe";
    }
    std::error_code ec;
    const fs::path legacy = bin / "llama-server.exe";
    if (fs::is_regular_file(legacy, ec) && !ec) {
        return legacy;
    }
    const char* const names[] = {"cuda", "rocm", "vk", "cpu"};
    for (const char* name : names) {
        const fs::path candidate = bin / ("llama_" + std::string(name)) / "llama-server.exe";
        if (fs::is_regular_file(candidate, ec) && !ec) {
            return candidate;
        }
    }
    return legacy;  // 一个都没构建：保留旧口径，错误提示指向常规位置
}

/// 时间点格式化为 ISO 8601 UTC（T2 running_models 的 last_access_at）
std::string format_utc_iso8601(std::chrono::system_clock::time_point tp) {
    const std::time_t raw = std::chrono::system_clock::to_time_t(tp);
    std::tm tm_value{};
#ifdef _WIN32
    gmtime_s(&tm_value, &raw);
#else
    gmtime_r(&raw, &tm_value);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_value, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

/// 确认进程身份（C6）：只认本进程持有过的 PID，且进程仍存活。
bool process_matches_and_alive(std::uint64_t pid) {
    if (pid == 0) {
        return false;
    }
#ifdef _WIN32
    HANDLE h = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                             static_cast<DWORD>(pid));
    if (h == nullptr) {
        return false;
    }
    DWORD code = 0;
    const bool alive = ::GetExitCodeProcess(h, &code) != 0 && code == STILL_ACTIVE;
    ::CloseHandle(h);
    return alive;
#else
    return ::kill(static_cast<pid_t>(pid), 0) == 0;
#endif
}

} // namespace

V1Runtime::V1Runtime(fs::path exe_dir, ModelCache* model_cache, V1Config config)
    : exe_dir_(std::move(exe_dir)), model_cache_(model_cache), config_(std::move(config)) {}

V1Runtime::~V1Runtime() {
    shutdown();
}

int V1Runtime::ensure_model(const std::string& model, std::string& error, int& http_status,
                            const V1RequestOverride& overrides) {
    error.clear();
    http_status = 200;
    if (model.empty()) {
        error = "缺少 model 字段";
        http_status = 400;
        return 0;
    }
    // 请求级覆盖 jit（0/1）；cache_ttl/model_ttl 覆盖只影响请求态，未持久化到 config。
    const bool effective_jit = overrides.jit >= 0 ? (overrides.jit != 0) : config_.jit;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = loaded_.find(model);
        if (it != loaded_.end()) {
            it->second.last_access = std::chrono::steady_clock::now();
            return it->second.port;
        }
    }

    // jit=0：只转发已加载模型（不发闸门、不拉进程）
    if (!effective_jit) {
        error = "模型未加载且 jit=0，拒绝自动拉起：" + model;
        http_status = 404;
        return 0;
    }

    // 用与 --run 完全一致的启动计划口径定位模型（只读文件系统 + 一次端口 bind 探测）
    int plan_exit = 0;
    std::string plan_error;
    // 请求覆盖参数由上层合并后传入（本期简化为空）；context_length 必须显式带上
    // 内置缺省 4096：空 map 会让 build_server_extra_args 一个 --ctx-size 都不下发，
    // 而闸门估算侧又按 gguf 广告上限算 KV，两侧口径分叉（C2 同源要求）。
    const std::map<std::string, std::string> params = {
        {"context_length", std::to_string(kDefaultContextTokens)}};

    // T1 预算分目录：该模型 params.json 存在时优先模型侧预算（含 0 = 不设限），
    // 缺目录缺文件回落 V1Config 的全局兜底（config.json 快照，后端启动时无模型上下文）
    std::uint64_t kv_budget_bytes = config_.kv_cache_budget_bytes;
    int context_budget_tokens = config_.context_budget_tokens;
    {
        const fs::path params_path = model_params_file(exe_dir_, model);
        std::error_code params_ec;
        if (!params_path.empty() && fs::is_regular_file(params_path, params_ec) &&
            !params_ec) {
            std::vector<std::string> param_warnings;
            const std::map<std::string, std::string> model_params =
                load_model_params(exe_dir_, model, param_warnings);
            try {
                const std::string& kv_text = model_params.at("kv_cache_budget_bytes");
                std::size_t pos = 0;
                const long long kv_value = std::stoll(kv_text, &pos, 10);
                if (pos == kv_text.size() && kv_value >= 0) {
                    kv_budget_bytes = static_cast<std::uint64_t>(kv_value);
                }
            } catch (...) {
                // 键缺失或形态异常：保持全局兜底值
            }
            try {
                const std::string& ctx_text = model_params.at("context_budget_tokens");
                std::size_t pos = 0;
                const long long ctx_value = std::stoll(ctx_text, &pos, 10);
                if (pos == ctx_text.size() && ctx_value >= 0 &&
                    ctx_value <= 1048576LL) {
                    context_budget_tokens = static_cast<int>(ctx_value);
                }
            } catch (...) {
                // 键缺失或形态异常：保持全局兜底值
            }
        }
    }

    const RunLaunchPlan plan = build_run_launch_plan(model, config_.models_dir_utf8, params,
                                                     0, plan_exit, plan_error,
                                                     context_budget_tokens);
    if (plan_exit != 0) {
        error = plan_error.empty() ? "模型定位失败" : plan_error;
        http_status = 404;
        return 0;
    }

    // 闸门四参口径（T4 预算）：predict -> try_acquire，失败一律拒绝不拉起
    std::string predict_error;
    MemoryBudget budget;
    budget.kv_cache_budget_bytes = kv_budget_bytes;
    budget.context_budget_tokens = context_budget_tokens;
    const ResourceRequirement requirement =
        predict_requirement(plan.model_dir, params, budget, predict_error);
    if (!requirement.input_valid) {
        error = predict_error.empty() ? "模型路径无效" : predict_error;
        http_status = 400;
        return 0;
    }
    const GateDecision decision = try_acquire(requirement);
    if (decision.status != GateStatus::ok) {
        error = "资源闸门拒绝加载：" + decision.reason;
        http_status = 503;
        return 0;
    }

    // 拉起 llama-server（失败路径统一回滚闸门记账）
    auto server = std::make_shared<comm::llama::LlamaServer>();
    comm::llama::ServerConfig sc;
    sc.executable_path = to_utf8(resolve_llama_server_exe(exe_dir_));
    sc.model_path = plan.gguf_path;
    sc.host = "127.0.0.1";
    sc.port = static_cast<std::uint16_t>(plan.llama_port);
    sc.extra_args = plan.extra_args;
    sc.shutdown_path = "";
    sc.ready_timeout_ms = kReadyTimeoutMs;
    sc.ready_interval_ms = kReadyIntervalMs;
    sc.stop_grace_ms = 3000;

    const auto started = server->start(sc);
    if (!started.ok()) {
        release(requirement);
        release_external_token(decision.task_token);
        error = "拉起 llama-server 失败：" + started.error_string();
        http_status = 503;
        return 0;
    }
    const auto ready = server->wait_ready();
    if (!ready.ok()) {
        (void)server->stop();
        release(requirement);
        release_external_token(decision.task_token);
        error = "llama-server 未就绪：" + ready.error_string();
        http_status = 503;
        return 0;
    }

    // 登记运行注册表（任务 token 权威、外部回显，与 ctl token 严格分离）
    std::string run_token;
    {
        RunRegistry reg(exe_dir_ / "run_registry.json");
        RunRegistryEntry entry;
        entry.run_token = RunRegistry::generate_run_token();
        entry.model = model;
        entry.pid = static_cast<std::int64_t>(server->process_id());
        entry.note = "v1-jit-session";
        // 外部 acquire 放行时把外部回显的任务 token 一并登记：外部回调卸载按该
        // 字段命中本条目，撤销键也与 T3 记账键一致；内部模式 decision.task_token
        // 为空，登记为空字段（与 LoadedModel.external_task_token 同源）。
        entry.external_task_token = decision.task_token;
        std::string register_error;
        if (entry.run_token.empty() || !reg.register_entry(entry, register_error)) {
            (void)server->stop();
            release(requirement);
            release_external_token(decision.task_token);
            error = "登记运行会话失败：" + register_error;
            http_status = 503;
            return 0;
        }
        run_token = entry.run_token;
    }

    LoadedModel item;
    item.model_name = model;
    item.port = plan.llama_port;
    item.run_token = run_token;
    item.external_task_token = decision.task_token;
    item.server = std::move(server);
    item.requirement = requirement;
    item.gate_acquired = true;
    item.last_access = std::chrono::steady_clock::now();

    int port = item.port;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        loaded_[model] = std::move(item);
    }
    return port;
}

void V1Runtime::touch(const std::string& model) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = loaded_.find(model);
    if (it != loaded_.end()) {
        it->second.last_access = std::chrono::steady_clock::now();
    }
}

int V1Runtime::unload_one_locked(const std::string& model, bool verify_pid) {
    const auto it = loaded_.find(model);
    if (it == loaded_.end()) {
        return 0;
    }
    LoadedModel item = std::move(it->second);
    loaded_.erase(it);

    // C6：仅终止本实例亲自拉起并登记到 RunRegistry 的进程，且确认 PID 身份。
    bool safe = item.server != nullptr;
    if (safe && verify_pid) {
        safe = process_matches_and_alive(item.server->process_id());
    }
    if (safe) {
        (void)item.server->stop();
    }
    if (!item.run_token.empty()) {
        RunRegistry reg(exe_dir_ / "run_registry.json");
        std::string remove_error;
        (void)reg.remove_by_token(item.run_token, remove_error);
    }
    if (item.gate_acquired) {
        release(item.requirement);
        release_external_token(item.external_task_token);
    }
    return 1;
}

int V1Runtime::sweep_idle() {
    if (config_.model_ttl <= 0) {
        return 0;
    }
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::string> idle_models;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& item : loaded_) {
            const auto age = std::chrono::duration_cast<std::chrono::seconds>(
                now - item.second.last_access);
            if (age.count() >= config_.model_ttl) {
                idle_models.push_back(item.first);
            }
        }
    }
    int unloaded = 0;
    for (const auto& model : idle_models) {
        std::lock_guard<std::mutex> lock(mutex_);
        unloaded += unload_one_locked(model, true);
    }
    return unloaded;
}

int V1Runtime::sweep_all_idle() {
    std::vector<std::string> models;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& item : loaded_) {
            models.push_back(item.first);
        }
    }
    int unloaded = 0;
    for (const auto& model : models) {
        std::lock_guard<std::mutex> lock(mutex_);
        unloaded += unload_one_locked(model, true);
    }
    return unloaded;
}

bool V1Runtime::cache_get(const std::string& key, std::string& out) {
    if (config_.cache_ttl <= 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = cache_.find(key);
    if (it == cache_.end()) {
        return false;
    }
    const auto age = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now() - it->second.stored);
    if (age.count() >= config_.cache_ttl) {
        cache_.erase(it);
        return false;
    }
    out = it->second.body;
    return true;
}

void V1Runtime::cache_put(const std::string& key, const std::string& body) {
    if (config_.cache_ttl <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    CacheEntry entry;
    entry.stored = std::chrono::steady_clock::now();
    entry.body = body;
    cache_[key] = std::move(entry);
}

void V1Runtime::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = loaded_.begin(); it != loaded_.end();) {
        const std::string model = it->first;
        ++it;
        unload_one_locked(model, true);
    }
    cache_.clear();
}

bool V1Runtime::has_model(const std::string& model) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return loaded_.find(model) != loaded_.end();
}

std::vector<std::string> V1Runtime::list_loaded_models() const {
    std::vector<std::string> names;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& item : loaded_) {
            names.push_back(item.first);
        }
    }
    // 合并 ModelCache 已扫描到的模型清单（去重），GET /v1/models 返回已加载模型
    if (model_cache_ != nullptr) {
        for (const auto& item : model_cache_->list()) {
            if (item.name.empty()) continue;
            if (std::find(names.begin(), names.end(), item.name) == names.end()) {
                names.push_back(item.name);
            }
        }
    }
    return names;
}

std::vector<LiveModel> V1Runtime::list_live_models() const {
    std::vector<LiveModel> out;
    const auto now_steady = std::chrono::steady_clock::now();
    const auto now_sys = std::chrono::system_clock::now();
    std::lock_guard<std::mutex> lock(mutex_);
    out.reserve(loaded_.size());
    for (const auto& entry : loaded_) {
        const LoadedModel& item = entry.second;
        LiveModel view;
        view.model_name = item.model_name.empty() ? entry.first : item.model_name;
        view.state = "running";
        view.port = item.port;
        view.pid = item.server ? static_cast<int>(item.server->process_id()) : 0;
        view.run_token = item.run_token;
        const auto idle = now_steady - item.last_access;
        view.idle_seconds = std::chrono::duration<double>(idle).count();
        const auto last_sys =
            now_sys - std::chrono::duration_cast<std::chrono::system_clock::duration>(idle);
        view.last_access_at = format_utc_iso8601(last_sys);
        out.push_back(std::move(view));
    }
    return out;
}

void V1Runtime::inject_loaded_for_test(const std::string& model, int port) {
    LoadedModel item;
    item.model_name = model;
    item.port = port;
    item.last_access = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(mutex_);
    loaded_[model] = std::move(item);
}

std::string request_cache_key(const std::string& request_body) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char c : request_body) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    char buf[32] = {};
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(hash));
    return std::string(buf);
}

} // namespace v1
} // namespace lingshu
