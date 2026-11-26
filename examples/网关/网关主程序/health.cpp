/**
 * @file health.cpp
 * @brief /health 探活实现（network::api::http_client + json_value 判定）
 *
 * C12：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 */

#include "health.hpp"

#include <exception>
#include <string>

#include "network/api/http_client.hpp"
#include "parser/json/json_value.h"  // C12：仅此 JSON 头

namespace gateway {

probe_report probe_health(uint16_t port, int timeout_ms) {
    probe_report report;
    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = static_cast<uint32_t>(timeout_ms);
        config.read_timeout_ms = static_cast<uint32_t>(timeout_ms);
        config.follow_redirects = false;
        network::api::http_client client(config);

        const network::http::response resp = client.get("/health");

        if (resp.status_code == 0) {
            report.result = probe_result::unreachable;
            report.detail = "无响应（连接失败或被拒绝）";
            return report;
        }
        if (resp.status_code != 200) {
            report.result = probe_result::wrong;
            report.detail = "HTTP 状态码 " + std::to_string(resp.status_code) + "（约定 200）";
            return report;
        }

        std::string payload = resp.body;
        if (payload.empty() && !resp.body_binary.empty()) {
            payload.assign(resp.body_binary.begin(), resp.body_binary.end());
        }

        const parser::json::json_value body = parser::json::json_value::parse(payload);
        if (body.is_null() || !body.is_object()) {
            report.result = probe_result::wrong;
            report.detail = "响应体不是 JSON 对象";
            return report;
        }

        const bool status_ok =
            body["status"].is_string() && body["status"].as_string() == "ok";
        const bool service_ok =
            body["service"].is_string() && body["service"].as_string() == "gateway";
        if (!status_ok || !service_ok) {
            report.result = probe_result::wrong;
            report.detail = "缺少约定状态字段（status=ok / service=gateway）";
            return report;
        }

        report.result = probe_result::healthy;
        report.detail = "200 + {\"status\":\"ok\",\"service\":\"gateway\"}";
        return report;
    } catch (const std::exception& e) {
        report.result = probe_result::unreachable;
        report.detail = std::string("连接异常: ") + e.what();
        return report;
    } catch (...) {
        report.result = probe_result::unreachable;
        report.detail = "连接异常（未知）";
        return report;
    }
}

} // namespace gateway
