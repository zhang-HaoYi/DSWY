/**
 * @file llama_api.cpp
 * @brief llama-server HTTP 接口薄封装实现
 * @details 响应 JSON 只抽本模块承诺的字段（status / content / stop_reason /
 *          tokens_predicted），原始体一律保留；字段缺失按 parse_error 拒绝，
 *          不静默造默认值。
 */

#include "communication/llama/llama_api.hpp"

#include "communication/llama/detail/json_field.hpp"

#include <chrono>
#include <locale>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

namespace comm::llama {
namespace {

/// 非 2xx 的错误描述（体截断为单行，避免日志被大响应淹没)
std::string http_failure_text(const std::string& method, const std::string& path,
                              const HttpResponse& response) {
    std::string body = response.body;
    if (body.size() > 200) {
        body.resize(200);
        body += "...";
    }
    for (char& c : body) {
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    }
    return method + " " + path + " 返回 HTTP " + std::to_string(response.status_code) +
           (body.empty() ? std::string() : "：" + body);
}

/// float 转 JSON 数字文本（经典 locale，避免逗号小数点）
std::string float_to_json(double value) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << value;
    return oss.str();
}

} // namespace

LlamaApi::LlamaApi(std::string host, std::uint16_t port)
    : LlamaApi(std::move(host), port, nullptr) {}

LlamaApi::LlamaApi(std::string host, std::uint16_t port,
                   std::shared_ptr<HttpTransport> transport)
    : host_(host.empty() ? std::string("127.0.0.1") : std::move(host)),
      port_(port),
      transport_(transport ? std::move(transport) : make_socket_transport()) {}

std::string LlamaApi::base_url() const {
    return "http://" + host_ + ":" + std::to_string(port_);
}

llama_result<HttpResponse> LlamaApi::get(const std::string& path) {
    if (path.empty() || path[0] != '/') {
        return llama_result<HttpResponse>::failure(LlamaError::invalid_argument,
                                                   "请求路径必须以 / 开头");
    }
    HttpRequest request;
    request.host = host_;
    request.port = port_;
    request.method = "GET";
    request.path = path;
    return transport_->send(request);
}

llama_result<HttpResponse> LlamaApi::post(const std::string& path, const std::string& body,
                                           const std::string& content_type) {
    if (path.empty() || path[0] != '/') {
        return llama_result<HttpResponse>::failure(LlamaError::invalid_argument,
                                                   "请求路径必须以 / 开头");
    }
    HttpRequest request;
    request.host = host_;
    request.port = port_;
    request.method = "POST";
    request.path = path;
    request.body = body;
    request.content_type = content_type;
    return transport_->send(request);
}

llama_result<HealthReport> LlamaApi::health() {
    auto response = get("/health");
    if (!response.ok()) {
        return llama_result<HealthReport>::failure(response.error(), response.message());
    }
    HealthReport report;
    report.status_code = response.value().status_code;
    report.ready = response.value().ok();
    report.body = std::move(response.value().body);
    if (auto status = detail::json_string_field(report.body, "status"); status.ok()) {
        report.status = std::move(status).value();  // 字段缺失/非字符串时保持空
    }
    return llama_result<HealthReport>::success(std::move(report));
}

llama_result<HealthReport> LlamaApi::wait_ready(int timeout_ms, int interval_ms) {
    if (timeout_ms <= 0 || interval_ms <= 0) {
        return llama_result<HealthReport>::failure(LlamaError::invalid_argument,
                                                   "timeout_ms/interval_ms 必须为正");
    }
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    int attempts = 0;
    std::string last;
    for (;;) {
        ++attempts;
        auto report = health();
        if (report.ok()) {
            if (report.value().ready) return report;
            last = "HTTP " + std::to_string(report.value().status_code) + " 未就绪";
        } else {
            last = report.error_string();  // 传输错误按「尚未就绪」重试
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) break;
        const auto remain =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int sleep_ms = (interval_ms < remain) ? interval_ms : static_cast<int>(remain);
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }
    return llama_result<HealthReport>::failure(
        LlamaError::timeout, "等待就绪超时：attempts=" + std::to_string(attempts) +
                                 "，最后状态：" + last);
}

llama_result<std::string> LlamaApi::props_json() {
    auto response = get("/props");
    if (!response.ok()) {
        return llama_result<std::string>::failure(response.error(), response.message());
    }
    if (!response.value().ok()) {
        return llama_result<std::string>::failure(
            LlamaError::http_error, http_failure_text("GET", "/props", response.value()));
    }
    return llama_result<std::string>::success(std::move(response).value().body);
}

llama_result<CompletionResponse> LlamaApi::complete(const CompletionRequest& request) {
    if (request.prompt.empty()) {
        return llama_result<CompletionResponse>::failure(LlamaError::invalid_argument,
                                                         "prompt 不能为空");
    }
    std::string body = "{\"prompt\":" + detail::json_quote(request.prompt);
    if (request.n_predict >= 0) {
        body += ",\"n_predict\":" + std::to_string(request.n_predict);
    }
    if (request.temperature >= 0.0f) {
        body += ",\"temperature\":" + float_to_json(request.temperature);
    }
    if (!request.stop.empty()) {
        body += ",\"stop\":" + detail::json_string_array(request.stop);
    }
    body += "}";

    auto response = post("/completion", body, "application/json");
    if (!response.ok()) {
        return llama_result<CompletionResponse>::failure(response.error(), response.message());
    }
    if (!response.value().ok()) {
        return llama_result<CompletionResponse>::failure(
            LlamaError::http_error,
            http_failure_text("POST", "/completion", response.value()));
    }

    const std::string& raw = response.value().body;
    CompletionResponse out;
    auto content = detail::json_string_field(raw, "content");
    if (!content.ok()) {
        return llama_result<CompletionResponse>::failure(
            LlamaError::parse_error, "响应缺少 content 字段：" + content.error_string());
    }
    out.content = std::move(content).value();
    if (auto reason = detail::json_string_field(raw, "stop_reason"); reason.ok()) {
        out.stop_reason = std::move(reason).value();
    } else if (auto legacy = detail::json_string_field(raw, "stop"); legacy.ok()) {
        out.stop_reason = std::move(legacy).value();  // 兼容旧版字段名
    }
    if (auto tokens = detail::json_int_field(raw, "tokens_predicted"); tokens.ok()) {
        out.tokens_predicted = static_cast<int>(tokens.value());
    }
    out.raw_json = raw;
    return llama_result<CompletionResponse>::success(std::move(out));
}

} // namespace comm::llama
