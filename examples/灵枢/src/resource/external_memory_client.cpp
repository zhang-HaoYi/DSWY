/**
 * @file external_memory_client.cpp
 * @brief T3 外部内存调控客户端实现（HTTP 非流式 JSON 往返 + fail-closed）
 */
#include "resource/external_memory_client.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

// 网络头先行：保证 winsock2 -> windows.h 包含顺序（与 role_server.cpp 同）
#include "network/api/http_client.hpp"
#include "network/api/http_server.hpp"  // 注册端点挂载（exact 路由）
#include "network/core/url_parser.hpp"  // P1：解析绝对 URL 填 http_client_config.base_url
#include "network/network.hpp"

#include "id/uid.hpp"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头
#include "resource/resource_gate.h"

namespace lingshu {
namespace {

using parser::json::json_value;

std::mutex g_registration_mutex;
ExternalRegistration g_registration;
bool g_registered = false;

std::mutex g_config_mutex;
ExternalMemoryConfig g_config;

std::mutex g_post_mutex;
ExternalHttpPost g_test_post;

/// 外部请求默认超时（config 未给正整数时使用）
constexpr int kDefaultExternalTimeoutMs = 2000;

/// 硬截止的宽限：库层 socket 超时若生效会先报错，这里只兜住库层失效的挂起。
/// 取 250ms 既能吸收线程创建与建连抖动，又让实测耗时明显低于 2 倍超时值。
constexpr int kDeadlineGraceMs = 250;

/// 放弃等待后遗留的 worker 上限：外部永久挂起时若每次 acquire 都留下一个
/// 永不返回的线程，线程数会随重试次数无界增长。到上限即直接 fail-closed
/// （超时语义不变，只是不再新开线程），worker 结束后自行归还名额。
constexpr int kMaxOutstandingHangWorkers = 8;

std::atomic<int> g_outstanding_hang_workers{0};

/// 一次请求的结果，由等待方与 worker 线程共享（shared_ptr 保活，
/// 超时 detach 后 worker 仍只能触碰这份堆对象，不碰调用方栈）
struct PostOutcome {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool ok = false;
    ExternalHttpResponse response;
    std::string error;
};

bool http_post_blocking(const std::string& url, const std::string& body,
                        const std::string& auth_token, int timeout_ms,
                        ExternalHttpResponse& response, std::string& error) {
    try {
        // P1：http_client 构造期即用 base_url 解析 host/port 建连接池，execute 只从池取连接，
        // 不会按请求 URL 重连。因此必须从绝对 url 提取 scheme://host:port 填 cfg.base_url，
        // 再以相对路径发请求（与全仓 frontend_protocol.cpp / role_server.cpp 惯例一致）。
        network::http::url parsed;
        if (!parsed.parse(url)) {
            error = "外部 URL 解析失败：" + url;
            return false;
        }
        std::string base = parsed.scheme + "://" + parsed.host;
        if (parsed.port != 0) {
            base += ":" + std::to_string(parsed.port);
        }
        network::api::http_client_config cfg;
        cfg.base_url = base;
        cfg.connect_timeout_ms = timeout_ms > 0 ? static_cast<std::uint32_t>(timeout_ms) : 2000U;
        cfg.read_timeout_ms = cfg.connect_timeout_ms;
        cfg.write_timeout_ms = cfg.connect_timeout_ms;
        cfg.follow_redirects = false;
        network::api::http_client client(cfg);
        if (!auth_token.empty()) {
            client.set_default_header("Authorization", "Bearer " + auth_token);
        }
        // 用解析出的 path 作为相对路径（含前导 /），避免再次拼接绝对 URL
        std::string path = parsed.path.empty() ? std::string("/") : parsed.path;
        const network::http::response resp = client.post(path, body, "application/json");
        response.status_code = resp.status_code;
        response.body = resp.body;
        if (response.body.empty() && !resp.body_binary.empty()) {
            response.body.assign(resp.body_binary.begin(), resp.body_binary.end());
        }
        if (resp.status_code < 200 || resp.status_code >= 300) {
            error = "外部返回 HTTP " + std::to_string(resp.status_code);
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = std::string("外部请求异常：") + e.what();
        return false;
    } catch (...) {
        error = "外部请求异常（未知）";
        return false;
    }
}

/// 在 worker 线程执行一次真实 HTTP POST，等待方最多等 deadline_ms。
/// 超时即放弃等待、返回失败（fail-closed），并 detach worker：
/// worker 只持有 shared_ptr<PostOutcome> 与自己的参数副本，不会触碰已返回的栈对象。
/// 因此即便库层 socket 无读超时（tcp_client 默认 socket_config timeout_ms=0），
/// 调用方耗时也被 external_memory_timeout_ms 封顶。
bool run_blocking_post_with_deadline(const std::string& url, const std::string& body,
                                     const std::string& auth_token, int timeout_ms,
                                     ExternalHttpResponse& response, std::string& error) {
    const int wait_ms = timeout_ms > 0 ? timeout_ms : kDefaultExternalTimeoutMs;
    const int deadline_ms = wait_ms + kDeadlineGraceMs;

    // 名额预留：已遗留太多永不返回的 worker 时不再新开线程，直接 fail-closed
    int outstanding = g_outstanding_hang_workers.load();
    if (outstanding >= kMaxOutstandingHangWorkers) {
        error = "外部请求超时（已放弃等待的请求过多，本次直接放弃）";
        return false;
    }
    g_outstanding_hang_workers.fetch_add(1);

    std::shared_ptr<PostOutcome> outcome = std::make_shared<PostOutcome>();

    std::thread worker;
    try {
        worker = std::thread([outcome, url, body, auth_token, timeout_ms]() {
            bool ok = false;
            ExternalHttpResponse resp;
            std::string err;
            try {
                ok = http_post_blocking(url, body, auth_token, timeout_ms, resp, err);
            } catch (const std::exception& e) {
                ok = false;
                err = std::string("外部请求异常：") + e.what();
            } catch (...) {
                ok = false;
                err = "外部请求异常（未知）";
            }
            std::lock_guard<std::mutex> lock(outcome->mutex);
            outcome->ok = ok;
            outcome->response = std::move(resp);
            outcome->error = std::move(err);
            outcome->done = true;
            // 正常返回的 worker 归还名额；被 detach 后若最终也返回，同样归还
            g_outstanding_hang_workers.fetch_sub(1);
            outcome->cv.notify_all();
        });
    } catch (...) {
        // 线程创建失败：名额必须归还，否则会永久压低上限
        g_outstanding_hang_workers.fetch_sub(1);
        error = "外部请求超时（工作线程创建失败，本次直接放弃）";
        return false;
    }

    bool finished = false;
    {
        std::unique_lock<std::mutex> lock(outcome->mutex);
        finished = outcome->cv.wait_for(
            lock, std::chrono::milliseconds(deadline_ms),
            [&outcome]() { return outcome->done; });
        if (finished) {
            response = outcome->response;
            error = outcome->error;
        }
    }

    if (!finished) {
        // 放弃等待：worker 仍在跑，detach 后由它自己收尾（结果无人读取）
        worker.detach();
        error = "外部请求超时（" + std::to_string(wait_ms) + "ms 内未返回应答）";
        return false;
    }

    worker.join();
    return outcome->ok;
}

bool do_post(const std::string& url, const std::string& body,
             const std::string& auth_token, int timeout_ms,
             ExternalHttpResponse& response, std::string& error) {
    ExternalHttpPost post;
    {
        std::lock_guard<std::mutex> lock(g_post_mutex);
        post = g_test_post;
    }
    if (post) {
        try {
            return post(url, body, auth_token, timeout_ms, response, error);
        } catch (...) {
            error = "外部请求桩异常";
            return false;
        }
    }
    return run_blocking_post_with_deadline(url, body, auth_token, timeout_ms,
                                           response, error);
}

std::string now_stamp() {
    // 仅用于诊断展示（进程内存注册信息），不参与逻辑判定
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    return std::to_string(millis);
}

std::string join_url(const std::string& base_url, const std::string& path) {
    if (base_url.empty()) {
        return std::string();
    }
    if (base_url.back() == '/') {
        return base_url + path;
    }
    return base_url + "/" + path;
}

/// 大小写不敏感取请求头（库 headers 是精确键 map）
std::string find_header_ci(const network::http::headers_type& headers, const std::string& name) {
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

network::http::response make_json_response(int status, const std::string& body) {
    network::http::response resp;
    resp.status_code = status;
    resp.reason_phrase = network::http::default_reason_phrase(status);
    resp.headers["Content-Type"] = "application/json; charset=utf-8";
    resp.headers["Cache-Control"] = "no-cache";
    resp.body = body;
    return resp;
}

void build_budget_body(const ResourceRequirement& requirement,
                       const std::string& task_token,
                       json_value& out) {
    json_value::object_type obj;
    obj["vram_bytes"] = json_value(static_cast<double>(requirement.vram_bytes));
    obj["ram_bytes"] = json_value(static_cast<double>(requirement.ram_bytes));
    obj["kv_cache_bytes"] = json_value(static_cast<double>(requirement.kv_cache_bytes));
    obj["weights_bytes"] = json_value(static_cast<double>(requirement.weights_bytes));
    obj["hidden_estimate"] = json_value(static_cast<double>(requirement.hidden_estimate));
    // 上下文需求以 KV cache 字节承载，同时把 hidden 维度作为上下文预算的启发式基数
    obj["context_estimate"] = json_value(static_cast<double>(requirement.hidden_estimate));
    obj["task_token"] = json_value(task_token);
    out = json_value(std::move(obj));
}

} // namespace

bool external_ctl_authorized(const network::http::request& req, const std::string& ctl_token) {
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

network::http::response handle_external_register(const network::http::request& req,
                                                 const std::string& ctl_token) {
    if (req.method_ != network::http::method::post) {
        network::http::response resp = make_json_response(
            405, "{\"code\":405,\"error\":\"method_not_allowed\"}");
        resp.headers["Allow"] = "POST";
        return resp;
    }
    if (!external_ctl_authorized(req, ctl_token)) {
        return make_json_response(
            401, std::string("{\"code\":401,\"error\":") +
                     json_value("未授权（Bearer 令牌缺失或不匹配）").serialize() + "}");
    }
    json_value body;
    try {
        body = json_value::parse(req.body);
    } catch (const std::exception& e) {
        return make_json_response(
            400, std::string("{\"code\":400,\"error\":") +
                     json_value(std::string("请求体不是合法 JSON：") + e.what()).serialize() +
                     "}");
    } catch (...) {
        return make_json_response(400, "{\"code\":400,\"error\":\"请求体不是合法 JSON\"}");
    }
    if (!body.is_object()) {
        return make_json_response(400, "{\"code\":400,\"error\":\"请求体须为 JSON 对象\"}");
    }
    const json_value& base_url_v = body["base_url"];
    const json_value& callback_token_v = body["callback_token"];
    if (!base_url_v.is_string() || base_url_v.as_string().empty()) {
        return make_json_response(
            400, "{\"code\":400,\"error\":\"缺少 base_url 字段或类型错误\"}");
    }
    std::string callback_token;
    if (!callback_token_v.is_null()) {
        if (!callback_token_v.is_string()) {
            return make_json_response(
                400, "{\"code\":400,\"error\":\"callback_token 字段类型错误\"}");
        }
        callback_token = callback_token_v.as_string();
    }
    std::string reg_error;
    if (!external_register(base_url_v.as_string(), callback_token, reg_error)) {
        return make_json_response(400, std::string("{\"code\":400,\"error\":") +
                                          json_value(reg_error).serialize() + "}");
    }
    // 任务 token 与 ctl token 独立：不回显任何 ctl token
    return make_json_response(
        200, "{\"code\":0,\"data\":{\"registered\":true,\"base_url\":" +
                 json_value(base_url_v.as_string()).serialize() + "}}");
}

void register_external_memory_routes(network::api::http_server& server,
                                     const std::string& ctl_token) {
    // method::get 通配任意方法；用 exact 路由接住，handler 内自判 POST
    server.get("/api/resource/external/register",
               [ctl_token](const network::http::request& req) -> network::http::response {
                   return handle_external_register(req, ctl_token);
               });
}

bool external_register(const std::string& base_url, const std::string& callback_token,
                       std::string& error) {
    error.clear();
    if (base_url.empty()) {
        error = "外部 base_url 不能为空";
        return false;
    }
    ExternalRegistration reg;
    reg.base_url = base_url;
    reg.callback_token = callback_token;
    reg.registered_at = now_stamp();
    try {
        std::lock_guard<std::mutex> lock(g_registration_mutex);
        g_registration = std::move(reg);
        g_registered = true;
    } catch (...) {
        error = "外部注册信息写入失败";
        return false;
    }
    return true;
}

bool external_registered(ExternalRegistration& out) {
    std::lock_guard<std::mutex> lock(g_registration_mutex);
    if (!g_registered) {
        return false;
    }
    out = g_registration;
    return true;
}

void external_clear_registration() {
    std::lock_guard<std::mutex> lock(g_registration_mutex);
    g_registration = ExternalRegistration{};
    g_registered = false;
}

std::string external_make_task_token() {
    try {
        const std::string token = uid::generate_sk_token();
        return uid::is_valid_sk_token(token) ? token : std::string();
    } catch (...) {
        return std::string();
    }
}

void configure_external_memory(const ExternalMemoryConfig& config) {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config = config;
    // config 预置地址视为「外部注册」（总开关打开且地址非空），重启失效
    if (config.control && !config.base_url.empty()) {
        ExternalRegistration reg;
        reg.base_url = config.base_url;
        reg.callback_token = config.callback_token;
        reg.registered_at = now_stamp();
        std::lock_guard<std::mutex> reg_lock(g_registration_mutex);
        g_registration = std::move(reg);
        g_registered = true;
    }
}

bool external_acquire(const ResourceRequirement& requirement, GateDecision& decision) {
    ExternalRegistration reg;
    if (!external_registered(reg)) {
        return false;
    }
    decision = GateDecision{};
    decision.detail = "外部内存调控：base_url=" + reg.base_url;

    // 任务 token 由灵枢生成并上传；外部只允许回显，绝不采纳外部指定的 token
    const std::string task_token = external_make_task_token();
    if (task_token.empty()) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "外部内存调控：任务 token 生成失败，拒绝加载";
        return true; // fail-closed
    }

    json_value body;
    try {
        build_budget_body(requirement, task_token, body);
    } catch (...) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "外部内存调控：预算打包失败，拒绝加载";
        return true;
    }

    int timeout_ms = 2000;
    {
        std::lock_guard<std::mutex> lock(g_config_mutex);
        if (g_config.timeout_ms > 0) {
            timeout_ms = g_config.timeout_ms;
        }
    }
    ExternalHttpResponse response;
    std::string error;
    // P2：acquire 与 release 鉴权口径对称——两者都带回调 token。
    // 外部若校验回调 token，acquire 缺 token 会恒被拒 → 全部加载永久 fail-closed。
    const bool ok = do_post(join_url(reg.base_url, "acquire"), body.serialize(),
                            reg.callback_token, timeout_ms, response, error);
    if (!ok) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "外部内存调控：acquire 请求失败（" + error + "），拒绝加载";
        return true;
    }

    json_value parsed;
    try {
        parsed = json_value::parse(response.body);
    } catch (...) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "外部内存调控：acquire 响应不是合法 JSON，拒绝加载";
        return true;
    }
    if (!parsed.is_object()) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "外部内存调控：acquire 响应非对象，拒绝加载";
        return true;
    }
    const json_value& allowed_v = parsed["allowed"];
    const json_value& returned_token_v = parsed["task_token"];
    const bool allowed = allowed_v.is_boolean() && allowed_v.as_bool();
    if (!allowed) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "外部内存调控：外部拒绝加载（allowed=false），拒绝加载";
        return true;
    }
    if (!returned_token_v.is_string() || returned_token_v.as_string().empty()) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "外部内存调控：外部未回显 task_token，拒绝加载";
        return true;
    }
    if (returned_token_v.as_string() != task_token) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "外部内存调控：外部回显 task_token 不一致，拒绝加载";
        return true;
    }

    decision.status = GateStatus::ok;
    decision.allowed = true;
    decision.reason = "外部内存调控：外部放行";
    decision.task_token = task_token;
    return true;
}

void external_release(const std::string& task_token) {
    if (task_token.empty()) {
        return;
    }
    ExternalRegistration reg;
    if (!external_registered(reg)) {
        return;
    }
    int timeout_ms = 2000;
    {
        std::lock_guard<std::mutex> lock(g_config_mutex);
        if (g_config.timeout_ms > 0) {
            timeout_ms = g_config.timeout_ms;
        }
    }
    json_value::object_type obj;
    obj["task_token"] = json_value(task_token);
    const std::string body = json_value(std::move(obj)).serialize();
    ExternalHttpResponse response;
    std::string error;
    // 撤销失败不逃逸：外部侧令牌有超时回收兜底，这里只做 best-effort
    (void)do_post(join_url(reg.base_url, "release"), body, reg.callback_token,
                  timeout_ms, response, error);
}

void install_external_gate_hooks() {
    set_external_acquire_hook(&external_acquire);
    set_external_release_hook(&external_release);
}

void uninstall_external_gate_hooks() {
    set_external_acquire_hook(nullptr);
    set_external_release_hook(nullptr);
}

void set_external_http_post_for_test(ExternalHttpPost post) {
    std::lock_guard<std::mutex> lock(g_post_mutex);
    g_test_post = std::move(post);
}

} // namespace lingshu
