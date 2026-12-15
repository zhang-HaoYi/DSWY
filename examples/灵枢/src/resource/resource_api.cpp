/**
 * @file resource_api.cpp
 * @brief /api/resource/* 旁路端点实现（T6）
 *
 * 设计要点（方案 §6 T6）：
 * - 查询端点复用 T5 的 predict_requirement + can_load，返回 allowed/reason/
 *   vram_bytes/ram_bytes/degraded；资源不足是 200 业务判定（allowed=false），
 *   输入非法 400，探测失败 503（对应 GateStatus 退 2/3 语义）。
 * - 释放端点按 run_token 或 pid 在 RunRegistry 定位持有人，终止其进程后清条目；
 *   pid 通道是外部协调器「强制释放任意模型」的路径，run-token 通道是会话
 *   自证身份的路径，二者都要求 ctl token + 命中注册表条目。
 * - C3 退出码：本端点不改变后端退 3 条件——token 生成失败、start 失败仍由
 *   role_server 退 3；鉴权失败只回 401（与 /api/command 同口径）。
 * - C6：绝不按端口杀进程；只终止注册表登记且由本端点定位到的 PID。
 * - T8 卸载端点：按任务 token 查 RunRegistry → 确认 PID 身份 → terminate_pid →
 *   清注册表 → 闸门 release → 撤销外部预算；两类 token 严格独立（C11）。
 * - C4：中文路径一律经 path_text.h 的 u8 通道；退出路径仍只在 role_server。
 */
#include "resource/resource_api.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// 网络头先行：保证 winsock2 -> windows.h 的包含顺序（与 role_server.cpp 同）
#include "network/api/http_server.hpp"
#include "network/network.hpp"

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#else
  #include <csignal>
  #include <sys/types.h>
  #include <unistd.h>
#endif

#include "commands/model_resolve.h"
#include "config/lingshu_config.h"
#include "config/path_text.h"
#include "id/uid.hpp"
#include "model_scope/model_scope_client.h"
#include "parser/json/json_value.h"
#include "registry/run_registry.h"
#include "resource/resource_gate.h"
#include "server/ctl_file.h"

namespace fs = std::filesystem;

namespace lingshu {
namespace {

using parser::json::json_value;
using network::http::request;
using network::http::response;

// ============================================================================
// HTTP 工具（与 role_server 同口径；本模块自带副本避免跨 TU 私有符号依赖）
// ============================================================================

std::string find_header_ci(const network::http::headers_type& headers,
                           const std::string& name) {
    auto lower = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (const auto& kv : headers) {
        if (kv.first.size() != name.size()) {
            continue;
        }
        bool same = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (lower(kv.first[i]) != lower(name[i])) {
                same = false;
                break;
            }
        }
        if (same) {
            return kv.second;
        }
    }
    return std::string();
}

bool authorized(const request& req, const std::string& ctl_token) {
    if (ctl_token.empty()) {
        return false;
    }
    const std::string auth = find_header_ci(req.headers, "Authorization");
    const std::string prefix = "Bearer ";
    if (auth.size() <= prefix.size() || auth.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    return uid::sk_token_equal(auth.substr(prefix.size()), ctl_token);
}

response json_response(int status, const std::string& body) {
    response resp;
    resp.status_code = status;
    resp.reason_phrase = network::http::default_reason_phrase(status);
    resp.headers["Content-Type"] = "application/json; charset=utf-8";
    resp.headers["Cache-Control"] = "no-cache";
    resp.body = body;
    return resp;
}

response unauthorized_response() {
    return json_response(401, "{\"code\":401,\"error\":"
                                  "\u672a\u6388\u6743\uff08Bearer "
                                  "\u4ee4\u724c\u7f3a\u5931\u6216\u4e0d\u5339\u914d\uff09\"}");
}

response method_not_allowed() {
    response resp = json_response(405, "{\"code\":405,\"error\":\"method_not_allowed\"}");
    resp.headers["Allow"] = "POST";
    return resp;
}

/// 错误响应体：code 必须与真实 HTTP 状态一致（调用方传入 status，
/// 不再硬编码 400——否则 500 响应的体会写成 code:400，误导客户端）。
std::string error_body(int status, const std::string& message) {
    return "{\"code\":" + std::to_string(status) + ",\"error\":" +
           json_value(message).serialize() + "}";
}

// ============================================================================
// 模型定位与进程终止
// ============================================================================

// 模型定位不再在本文件保留私有副本（T8 归一）：直接调用 commands/model_resolve.h
// 导出的 lingshu::resolve_model_dir(models_dir, model)——与 --run 的
// resolve_run_model_dir、业务命令的 resolve_installed_model_dir 是同一实现，
// 三处对同一模型名的判定逐分支等价。未命中时该函数返回构造出的候选路径
// （可能不存在），handle_query 随后靠 predict_requirement 的 exists 检查得
// input_valid=false 并回 400——所以它绝不能把「未命中」改成返回空 path。

/// 终止指定 PID（只针对注册表条目定位到的会话进程；用户态只观测不杀其它进程）。
bool terminate_pid(std::int64_t pid) {
    if (pid <= 0) {
        return false;
    }
#ifdef _WIN32
    if (static_cast<std::uint64_t>(pid) > static_cast<std::uint64_t>(UINT32_MAX)) {
        return false;
    }
    HANDLE handle = ::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (handle == nullptr) {
        // 进程可能已退出：视为「无需再杀」，由调用方按 pid_alive 判定。
        return !pid_alive(static_cast<std::uint32_t>(pid));
    }
    const BOOL ok = ::TerminateProcess(handle, 1);
    ::CloseHandle(handle);
    return ok != FALSE;
#else
    if (static_cast<std::uint64_t>(pid) > static_cast<std::uint64_t>(INT32_MAX)) {
        return false;
    }
    if (::kill(static_cast<pid_t>(pid), SIGKILL) == 0) {
        return true;
    }
    // ESRCH 表示已退出；其它 errno 视为失败。
    return !pid_alive(static_cast<std::uint32_t>(pid));
#endif
}

// ============================================================================
// T8 外部回调卸载：PID 身份确认（C6）
// ============================================================================

/// 测试注入的进程身份判定函数（进程级，仅供自动化覆盖身份确认分支）
ProcessIdentityVerifier g_unload_identity_verifier = nullptr;

/// 内置身份判定：确认 PID 仍存活（只观测，不终止任何进程）。
/// PID 来自 RunRegistry 命中条目，不是端口扫描结果；存活即视为该登记会话进程，
/// 与 v1_runtime.cpp 的 process_matches_and_alive 同口径。
bool default_identity_verifier(std::int64_t pid, const std::string& /*model*/) {
    return pid > 0 && pid_alive(static_cast<std::uint32_t>(pid));
}

/// 终止前确认身份：测试注入优先，否则走内置实现。
bool confirm_registered_process(std::int64_t pid, const std::string& model) {
    ProcessIdentityVerifier verifier = g_unload_identity_verifier;
    if (verifier != nullptr) {
        return verifier(pid, model);
    }
    return default_identity_verifier(pid, model);
}

std::map<std::string, std::string> collect_params(const json_value& body) {
    std::map<std::string, std::string> params;
    const json_value& v = body["params"];
    if (!v.is_object()) {
        return params;
    }
    for (const auto& [key, val] : v.as_object()) {
        if (val.is_string()) {
            params[key] = val.as_string();
        } else if (val.is_number()) {
            params[key] = std::to_string(static_cast<long long>(val.as_number()));
        } else if (val.is_boolean()) {
            params[key] = val.as_bool() ? "1" : "0";
        }
    }
    return params;
}

/// 双通道取 run-token：优先 HTTP 头，缺失时回退 JSON 体字段。
std::string pick_run_token(const request& req, const json_value& body) {
    const std::string from_header = find_header_ci(req.headers, "X-Run-Token");
    if (!from_header.empty()) {
        return from_header;
    }
    const json_value& v = body["run_token"];
    return v.is_string() ? v.as_string() : std::string();
}

// ============================================================================
// POST /api/resource/query
// ============================================================================

response handle_query(const request& req, const fs::path& exe_dir,
                      const std::string& ctl_token) {
    if (!authorized(req, ctl_token)) {
        return unauthorized_response();
    }
    json_value body;
    try {
        body = json_value::parse(req.body);
    } catch (const std::exception& e) {
        return json_response(
            400, error_body(400, std::string("请求体不是合法 JSON：") + e.what()));
    } catch (...) {
        return json_response(400, error_body(400, "请求体不是合法 JSON"));
    }
    if (!body.is_object()) {
        return json_response(400, error_body(400, "请求体须为 JSON 对象"));
    }
    const json_value& model_v = body["model"];
    if (!model_v.is_string() || model_v.as_string().empty()) {
        return json_response(400, error_body(400, "缺少 model 字段"));
    }
    // query 的 run-token 只作格式校验（持有人自证），资源判定与持有人无关。
    const std::string run_token = pick_run_token(req, body);
    if (!run_token.empty() && !uid::is_valid_sk_token(run_token)) {
        return json_response(400, error_body(400, "run_token 格式不合法"));
    }

    const LingshuConfig cfg = load_config(exe_dir);
    const fs::path model_dir = lingshu::resolve_model_dir(cfg.models_dir, model_v.as_string());
    std::string predict_error;
    const ResourceRequirement requirement =
        predict_requirement(model_dir, collect_params(body), predict_error);
    if (!requirement.input_valid) {
        return json_response(400, error_body(400, predict_error.empty() ? "模型路径无效，无法加载"
                                                                       : predict_error));
    }
    const GateDecision decision = can_load(requirement);
    const int status = static_cast<int>(decision.status);
    const int http_status =
        status == static_cast<int>(GateStatus::ok) ? 200
        : status == static_cast<int>(GateStatus::rejected) ? 200
        : status == static_cast<int>(GateStatus::invalid_input) ? 400
                                                               : 503;
    json_value out;
    out["allowed"] = json_value(decision.allowed);
    out["reason"] = json_value(decision.reason);
    out["detail"] = json_value(decision.detail);
    out["vram_bytes"] = json_value(static_cast<double>(requirement.vram_bytes));
    out["ram_bytes"] = json_value(static_cast<double>(requirement.ram_bytes));
    out["degraded"] = json_value(decision.degraded);
    out["status"] = json_value(status);
    out["gate_exit_code"] = json_value(status);
    return json_response(http_status,
                         "{\"code\":" + std::to_string(status) + ",\"data\":" + out.serialize() +
                             "}");
}

// ============================================================================
// POST /api/resource/release
// ============================================================================

response handle_release(const request& req, const fs::path& exe_dir,
                        const std::string& ctl_token) {
    if (!authorized(req, ctl_token)) {
        return unauthorized_response();
    }
    json_value body;
    try {
        body = json_value::parse(req.body);
    } catch (const std::exception& e) {
        return json_response(
            400, error_body(400, std::string("请求体不是合法 JSON：") + e.what()));
    } catch (...) {
        return json_response(400, error_body(400, "请求体不是合法 JSON"));
    }
    if (!body.is_object()) {
        return json_response(400, error_body(400, "请求体须为 JSON 对象"));
    }

    const std::string run_token = pick_run_token(req, body);
    const json_value& pid_v = body["pid"];
    const bool has_pid = pid_v.is_number() && pid_v.as_number() > 0;
    if (run_token.empty() && !has_pid) {
        return json_response(400, error_body(400, "缺少 run_token 或 pid 字段"));
    }
    if (!run_token.empty() && !uid::is_valid_sk_token(run_token)) {
        return json_response(400, error_body(400, "run_token 格式不合法"));
    }

    RunRegistry registry(exe_dir / "run_registry.json");
    RunRegistryEntry entry;
    bool found = false;
    if (!run_token.empty()) {
        found = registry.query_by_token(run_token, entry);
    }
    if (!found && has_pid) {
        found = registry.query_by_pid(static_cast<std::int64_t>(pid_v.as_number()), entry);
    }
    if (!found) {
        return json_response(404, "{\"code\":404,\"error\":"
                                   "\u672a\u627e\u5230\u5bf9\u5e94\u7684\u8fd0\u884c\u4f1a\u8bdd\"}");
    }

    // 只终止注册表定位到的持有人进程；PID 0（未知）视为无进程可终止。
    const bool was_alive = entry.pid > 0 && pid_alive(static_cast<std::uint32_t>(entry.pid));
    bool terminated = true;
    if (was_alive) {
        terminated = terminate_pid(entry.pid);
    }
    // 终止后短暂轮询，给 Windows 内核回收句柄的时间（最多约 200ms）。
    for (int attempt = 0; attempt < 10 && was_alive &&
                          pid_alive(static_cast<std::uint32_t>(entry.pid));
         ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const bool still_alive = was_alive && pid_alive(static_cast<std::uint32_t>(entry.pid));
    if (!terminated || still_alive) {
        return json_response(500, "{\"code\":500,\"error\":"
                                   "\u7ec8\u6b62\u4f1a\u8bdd\u8fdb\u7a0b\u5931\u8d25\uff0c\u6ce8\u518c\u8868\u672a\u66f4\u6539\"}");
    }

    // 删除键必须用**命中条目自身**的 run_token，而不是请求里带来的原始 run_token：
    // 请求可能同时携带「格式合法但注册表不存在」的 run_token + 命中条目的 pid，
    // 此时定位走 pid 通道成功、进程已被终止，若仍按请求 token 删除必然报
    // "run-token 不存在" → 500 且条目残留成死 PID 脏条目。
    // 一条条目只删一次：token 优先，token 为空才按 pid 回退。
    std::string remove_error;
    bool removed = false;
    if (!entry.run_token.empty()) {
        removed = registry.remove_by_token(entry.run_token, remove_error);
    } else if (entry.pid > 0) {
        removed = registry.remove_by_pid(entry.pid, remove_error);
    } else {
        // 条目既无 token 也无 PID，没有可删除的键（按注册表语义视为失败）。
        remove_error = "条目缺少 run-token 与 PID，无法定位删除键";
    }
    if (!removed) {
        return json_response(500, error_body(500, "清理注册表失败：" + remove_error));
    }

    json_value out;
    out["released"] = json_value(true);
    out["model"] = json_value(entry.model);
    out["run_token"] = json_value(entry.run_token);
    out["pid"] = json_value(static_cast<int>(entry.pid));
    out["process_terminated"] = json_value(was_alive);
    return json_response(200, "{\"code\":0,\"data\":" + out.serialize() + "}");
}

// ============================================================================
// POST /api/resource/unload（T8 外部回调卸载）
// ============================================================================

response handle_unload(const request& req, const fs::path& exe_dir,
                       const std::string& ctl_token) {
    // 第一层：Bearer ctl token 鉴权（C11，/api/* 常驻鉴权不变，失败 401）。
    if (!authorized(req, ctl_token)) {
        return unauthorized_response();
    }
    // 第二层：请求体任务 token（run_token / external_task_token，与 ctl token 独立）。
    json_value body;
    try {
        body = json_value::parse(req.body);
    } catch (const std::exception& e) {
        return json_response(
            400, error_body(400, std::string("请求体不是合法 JSON：") + e.what()));
    } catch (...) {
        return json_response(400, error_body(400, "请求体不是合法 JSON"));
    }
    if (!body.is_object()) {
        return json_response(400, error_body(400, "请求体须为 JSON 对象"));
    }

    // 任务 token 双字段别名：external_task_token 优先，回退 run_token；
    // 同时兼容 HTTP 头 X-Run-Token（与 release 通道一致）。
    std::string task_token = pick_run_token(req, body);
    const json_value& ext_v = body["external_task_token"];
    if (ext_v.is_string() && !ext_v.as_string().empty()) {
        task_token = ext_v.as_string();
    }
    if (task_token.empty()) {
        return json_response(400, error_body(400, "缺少 run_token / external_task_token 字段"));
    }
    if (!uid::is_valid_sk_token(task_token)) {
        return json_response(400, error_body(400, "任务 token 格式不合法"));
    }

    // C6：只按任务 token 查 RunRegistry 定位 PID，绝无端口扫描/按端口杀进程路径。
    RunRegistry registry(exe_dir / "run_registry.json");
    RunRegistryEntry entry;
    // 外部回调带来的任务 token 登记在条目 external_task_token 字段（v1 登记时写入），
    // 优先按该字段命中；再回退 run_token，保证既有会话语义与既有测试不破。
    if (!registry.query_by_external_task_token(task_token, entry) &&
        !registry.query_by_token(task_token, entry)) {
        return json_response(404, "{\"code\":404,\"error\":"
                                   "\u672a\u627e\u5230\u5bf9\u5e94\u7684\u8fd0\u884c\u4f1a\u8bdd\"}");
    }

    // PID 身份确认（防 PID 复用误杀）：确认通过才终止，确认失败一律不杀。
    const bool identity_ok = confirm_registered_process(entry.pid, entry.model);
    bool terminated = false;
    if (identity_ok && entry.pid > 0) {
        terminated = terminate_pid(entry.pid);
        if (terminated) {
            // 给内核回收句柄留出时间（最多约 200ms），与 release 端点同口径。
            for (int attempt = 0; attempt < 10 && pid_alive(static_cast<std::uint32_t>(entry.pid));
                 ++attempt) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
    }

    // 清理注册表（用命中条目自身的 token，避免幽灵 token 误删）。
    std::string remove_error;
    bool removed = false;
    if (!entry.run_token.empty()) {
        removed = registry.remove_by_token(entry.run_token, remove_error);
    } else if (entry.pid > 0) {
        removed = registry.remove_by_pid(entry.pid, remove_error);
    } else {
        remove_error = "条目缺少 run-token 与 PID，无法定位删除键";
    }
    if (!removed) {
        return json_response(500, error_body(500, "清理注册表失败：" + remove_error));
    }

    // 闸门回滚 + 外部预算撤销（T3 release 钩子已成形，不重做客户端）：
    // 撤销键取命中条目的 external_task_token，与 T3 以 decision.task_token 记账的
    // 键一致（外部预算才真正撤得到）；该字段为空（非外部会话）时回退请求里的
    // 任务 token，失败不外抛（C3）。
    release_external_token(entry.external_task_token.empty() ? task_token
                                                             : entry.external_task_token);

    json_value out;
    out["unloaded"] = json_value(true);
    out["model"] = json_value(entry.model);
    out["run_token"] = json_value(entry.run_token);
    out["pid"] = json_value(static_cast<int>(entry.pid));
    out["identity_confirmed"] = json_value(identity_ok);
    out["process_terminated"] = json_value(terminated);
    return json_response(200, "{\"code\":0,\"data\":" + out.serialize() + "}");
}

} // namespace

void register_resource_routes(network::api::http_server& server,
                              const fs::path& exe_dir,
                              const std::string& ctl_token) {
    // method::get 是任意方法通配：用 exact 路由接住所有方法，再在 handler 内
    // 自判 POST。exact 同时保证 /api/resource/queryevil 不会命中 query。
    server.get("/api/resource/query",
               [exe_dir, ctl_token](const request& req) -> response {
                   if (req.method_ != network::http::method::post) {
                       return method_not_allowed();
                   }
                   return handle_query(req, exe_dir, ctl_token);
               });
    server.get("/api/resource/release",
               [exe_dir, ctl_token](const request& req) -> response {
                   if (req.method_ != network::http::method::post) {
                       return method_not_allowed();
                   }
                   return handle_release(req, exe_dir, ctl_token);
               });
    // T8 外部回调卸载：exact 路由 + handler 内自判 POST，拒绝 GET 与其它方法。
    server.get("/api/resource/unload",
               [exe_dir, ctl_token](const request& req) -> response {
                   if (req.method_ != network::http::method::post) {
                       return method_not_allowed();
                   }
                   return handle_unload(req, exe_dir, ctl_token);
               });
}

void set_unload_identity_verifier_for_test(ProcessIdentityVerifier verifier) {
    g_unload_identity_verifier = verifier;
}

} // namespace lingshu
