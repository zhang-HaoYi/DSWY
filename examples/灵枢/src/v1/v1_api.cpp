/**
 * @file v1_api.cpp
 * @brief /lingshu/v1/* OpenAI 兼容端点实现（T5）
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 * C8/C9：流式转发经 make_stream_socket_transport() + http_server stream_route 专用线程。
 * C11：v1_auth=true 才校验 Bearer ctl token，任务 token 与 ctl token 严格分离。
 */
#include "v1/v1_api.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "network/api/http_server.hpp"
#include "network/network.hpp"

#include "communication/llama/llama_api.hpp"
#include "communication/llama/llama_stream_transport.hpp"
#include "communication/llama/llama_transport.hpp"
#include "config/path_text.h"
#include "id/uid.hpp"
#include "parser/json/json_value.h"
#include "v1/tool_call_detector.h"
#include "v1/v1_runtime.h"

namespace fs = std::filesystem;
using parser::json::json_value;
using network::http::request;
using network::http::response;

namespace lingshu {
namespace v1 {
namespace {

/// 大小写不敏感取请求头（本 TU 自带副本，避免跨 TU 私有符号依赖）
std::string find_header_ci(const network::http::headers_type& headers,
                           const std::string& name) {
    auto lower = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (const auto& kv : headers) {
        if (kv.first.size() != name.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (lower(kv.first[i]) != lower(name[i])) { same = false; break; }
        }
        if (same) return kv.second;
    }
    return std::string();
}

/// Bearer ctl token 校验（C11：仅 v1 会话鉴权用；复用 uid::sk_token_equal 常量时间比对）
bool v1_authorized(const request& req, const std::string& ctl_token) {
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

response v1_error(int status, const std::string& message) {
    json_value err;
    err["message"] = json_value(message);
    err["type"] = json_value("invalid_request_error");
    json_value root;
    root["error"] = std::move(err);
    return json_response(status, root.serialize());
}

response unauthorized_response() {
    return v1_error(401, "未授权（Bearer 令牌缺失或不匹配）");
}

/// 统一鉴权门：v1_auth=false 匿名可访；true 才校验 ctl token
bool auth_ok(const request& req, const std::string& ctl_token, bool v1_auth,
             response& failure) {
    if (!v1_auth) return true;
    if (v1_authorized(req, ctl_token)) return true;
    failure = unauthorized_response();
    return false;
}

/// 解析请求体为 JSON 对象（失败返回 nullptr）；解析异常在内部吞掉（C3）
std::unique_ptr<json_value> parse_body(const std::string& text) {
    try {
        auto body = std::make_unique<json_value>(json_value::parse(text));
        if (!body->is_object()) return nullptr;
        return body;
    } catch (...) {
        return nullptr;
    }
}

/// 取 model 字段
std::string model_name(const json_value& body) {
    const auto& v = body["model"];
    return v.is_string() ? v.as_string() : std::string();
}

/// 请求是否流式（stream=true）
bool is_stream(const json_value& body) {
    const auto& v = body["stream"];
    return v.is_boolean() && v.as_bool();
}

/// 请求级覆盖字段（OpenAI 兼容扩展：jit/model_ttl/cache_ttl）
V1RequestOverride request_overrides(const json_value& body) {
    V1RequestOverride out;
    const auto read_int = [&](const char* key) -> int {
        const auto& v = body[key];
        if (v.is_number()) return static_cast<int>(v.as_number());
        if (v.is_string()) {
            try { return std::stoi(v.as_string()); } catch (...) { return -1; }
        }
        return -1;
    };
    out.jit = read_int("jit");
    out.model_ttl = read_int("model_ttl");
    out.cache_ttl = read_int("cache_ttl");
    return out;
}

/// 非流式转发：LlamaApi post 原样返回 llama-server JSON（C12：不拼 history）
std::string forward_nonstream(int port, const std::string& path, const std::string& body) {
    comm::llama::LlamaApi api("127.0.0.1", static_cast<std::uint16_t>(port));
    const auto result = api.post(path, body, "application/json");
    if (!result.ok()) return std::string();
    return result.value().body;
}

/// 流式转发：StreamTransport 中继 + ToolCallDetector 接缝（C8/C9）
void relay_stream(int port, const std::string& path, const std::string& body,
                  network::api::stream_writer& writer) {
    comm::llama::HttpRequest request;
    request.host = "127.0.0.1";
    request.port = static_cast<std::uint16_t>(port);
    request.method = "POST";
    request.path = path;
    request.body = body;
    request.content_type = "application/json";
    request.timeout_ms = 600000;  // 长 SSE：10 分钟总超时，不占线程池 worker

    ToolCallDetector detector;
    auto transport = comm::llama::make_stream_socket_transport();
    const auto sent = transport->send_stream(
        request, [&](const comm::llama::StreamEvent& event) {
            if (writer.fail() || writer.is_finished()) return;
            switch (event.type) {
                case comm::llama::StreamEvent::Type::data: {
                    const ToolCallHit hit = detector.feed(event.data);
                    if (hit.hit) {
                        if (hit.emit_hint) {
                            // 命中：外部不收调用片段，改为另起一行加粗提示
                            json_value notice;
                            notice["id"] = json_value("chatcmpl-v1");
                            notice["object"] = json_value("chat.completion.chunk");
                            json_value msg;
                            msg["role"] = json_value("assistant");
                            msg["content"] = json_value(hit.hint);
                            json_value choice;
                            choice["index"] = json_value(0);
                            choice["delta"] = std::move(msg);
                            choice["finish_reason"] = json_value();
                            json_value::array_type choices;
                            choices.push_back(std::move(choice));
                            notice["choices"] = json_value(std::move(choices));
                            writer.write("data: " + notice.serialize() + "\n\n");
                        }
                        return;  // 抑制调用片段
                    }
                    // 未命中原样透传 SSE 事件（保留 data 行格式）
                    writer.write("data: " + event.data + "\n\n");
                    break;
                }
                case comm::llama::StreamEvent::Type::done:
                    writer.write("data: [DONE]\n\n");
                    break;
                case comm::llama::StreamEvent::Type::error: {
                    json_value err;
                    err["error"] = json_value(event.data);
                    writer.write("data: " + err.serialize() + "\n\n");
                    break;
                }
            }
        });
    (void)sent;
}

/// 注册一个非流式 POST 端点（model 必须已加载或 jit 拉起）
void register_json_post(network::api::http_server& server, const std::string& path,
                        const std::string& llama_path, V1Runtime* runtime,
                        const std::string& ctl_token, bool v1_auth, int cache_ttl) {
    server.post(path, [path, llama_path, runtime, ctl_token, v1_auth, cache_ttl](
                          const request& req) -> response {
        response failure;
        if (!auth_ok(req, ctl_token, v1_auth, failure)) return failure;
        if (req.method_ != network::http::method::post) {
            response resp = json_response(405, "{\"error\":\"method_not_allowed\"}");
            resp.headers["Allow"] = "POST";
            return resp;
        }
        auto body = parse_body(req.body);
        if (!body) return v1_error(400, "请求体须为 JSON 对象");
        const std::string model = model_name(*body);
        if (model.empty()) return v1_error(400, "缺少 model 字段");
        if (runtime == nullptr) return v1_error(503, "v1 运行时未就绪");

        // cache_ttl 仅非流式命中（流式不缓存）；命中直接返回缓存体
        if (cache_ttl > 0 && !is_stream(*body)) {
            const std::string key = request_cache_key(req.body);
            std::string cached;
            if (runtime->cache_get(key, cached)) {
                return json_response(200, cached);
            }
        }
        std::string error;
        int http_status = 200;
        const V1RequestOverride overrides = request_overrides(*body);
        const int port = runtime->ensure_model(model, error, http_status, overrides);
        if (port == 0) return v1_error(http_status, error);
        runtime->touch(model);
        const std::string result = forward_nonstream(port, llama_path, req.body);
        if (result.empty()) return v1_error(502, "llama-server 转发失败");
        const int effective_cache_ttl = overrides.cache_ttl >= 0 ? overrides.cache_ttl : cache_ttl;
        if (effective_cache_ttl > 0 && !is_stream(*body)) {
            runtime->cache_put(request_cache_key(req.body), result);
        }
        return json_response(200, result);
    });
}

/// 注册一个流式 POST 端点（chat/completions、completions）
void register_stream_post(network::api::http_server& server, const std::string& path,
                          const std::string& llama_path, V1Runtime* runtime,
                          const std::string& ctl_token, bool v1_auth) {
    network::api::stream_response sr;
    sr.status_code = 200;
    sr.content_type = "text/event-stream";
    sr.handler = [path, llama_path, runtime, ctl_token, v1_auth](
                     const request& req, network::api::stream_writer& writer) {
        if (v1_auth && !v1_authorized(req, ctl_token)) {
            writer.write("data: " + json_value("未授权").serialize() + "\n\n");
            writer.finish();
            return;
        }
        if (req.method_ != network::http::method::post) {
            writer.write("data: method_not_allowed\n\n");
            writer.finish();
            return;
        }
        auto body = parse_body(req.body);
        if (!body || runtime == nullptr) {
            writer.write("data: invalid_request\n\n");
            writer.finish();
            return;
        }
        const std::string model = model_name(*body);
        std::string error;
        int http_status = 200;
        const V1RequestOverride overrides = request_overrides(*body);
        const int port = runtime->ensure_model(model, error, http_status, overrides);
        if (port == 0) {
            writer.write("data: " + json_value(error).serialize() + "\n\n");
            writer.finish();
            return;
        }
        runtime->touch(model);
        relay_stream(port, llama_path, req.body, writer);
        writer.finish();
    };
    server.stream_route(path, network::http::method::post, std::move(sr));
}

} // namespace

void register_v1_routes(network::api::http_server& server,
                        const fs::path& exe_dir, V1Runtime* runtime,
                        const LingshuConfig& cfg, const std::string& ctl_token) {
    (void)exe_dir;
    const bool v1_auth = cfg.v1_auth;
    const int cache_ttl = cfg.cache_ttl;

    // GET /v1/models：复用 ModelCache::list()（ModelCache 由 runtime 持有）
    server.get("/lingshu/v1/models", [runtime, ctl_token, v1_auth](
                   const request& req) -> response {
        response failure;
        if (!auth_ok(req, ctl_token, v1_auth, failure)) return failure;
        if (req.method_ != network::http::method::get &&
            req.method_ != network::http::method::head) {
            response resp = json_response(405, "{\"error\":\"method_not_allowed\"}");
            resp.headers["Allow"] = "GET, HEAD";
            return resp;
        }
        json_value::array_type data;
        if (runtime != nullptr) {
            // runtime 暴露 model_cache 列表需要访问器；这里用 has_model 无法枚举，
            // 故在 runtime 内提供 list_loaded_models()。
            for (const auto& item : runtime->list_loaded_models()) {
                json_value entry;
                entry["id"] = json_value(item);
                entry["object"] = json_value("model");
                entry["owned_by"] = json_value("lingshu");
                data.push_back(std::move(entry));
            }
        }
        json_value root;
        root["object"] = json_value("list");
        root["data"] = json_value(std::move(data));
        return json_response(200, root.serialize());
    });

    // chat/completions 与 completions：真流式（C8/C9）
    register_stream_post(server, "/lingshu/v1/chat/completions", "/v1/chat/completions",
                         runtime, ctl_token, v1_auth);
    register_stream_post(server, "/lingshu/v1/completions", "/v1/completions",
                         runtime, ctl_token, v1_auth);

    // responses / embeddings：非流式（JSON 透传）
    register_json_post(server, "/lingshu/v1/responses", "/v1/responses",
                       runtime, ctl_token, v1_auth, cache_ttl);
    register_json_post(server, "/lingshu/v1/embeddings", "/v1/embeddings",
                       runtime, ctl_token, v1_auth, cache_ttl);
}

} // namespace v1
} // namespace lingshu
