/**
 * @file frontend_protocol.cpp
 * @brief 前端协议辅助层实现：探活 / 重入拉起 / 转发（方案 0.2、0.1）
 *
 * 本 TU 只做协议搬运与进程重入，不含任何业务判断（约束 C1）；退出相关输出
 * 由调用方（role_launcher / role_forward）经 std::cout/std::cerr 完成，本 TU
 * 不引入 MES（约束 C2）。网络操作统一先 network::init()（幂等）。
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 */

#include "roles/frontend_protocol.h"

#include <chrono>
#include <exception>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "network/api/http_client.hpp"
#include "network/network.hpp"

#include "communication/process_pipe.hpp"
#include "config/path_text.h"
#include "file/path.hpp"

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// path → 本地窄串（仅交给 CreateProcess 等系统进程接口；失败回退 UTF-8）
std::string to_native_narrow(const fs::path& p) {
    try {
        return p.string();
    } catch (...) {
        return to_utf8(p);
    }
}

/// 从响应取文本体（resp.body 优先，空时回退二进制缓冲）
std::string response_payload(const network::http::response& resp) {
    if (!resp.body.empty()) {
        return resp.body;
    }
    if (!resp.body_binary.empty()) {
        return std::string(resp.body_binary.begin(), resp.body_binary.end());
    }
    return std::string();
}

} // namespace

health_probe_report probe_health(uint16_t port, int timeout_ms) {
    health_probe_report report;
    try {
        if (!network::init()) {
            report.detail = "网络子系统初始化失败";
            return report;
        }
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = static_cast<uint32_t>(timeout_ms);
        config.read_timeout_ms = static_cast<uint32_t>(timeout_ms);
        config.follow_redirects = false;
        network::api::http_client client(config);

        const network::http::response resp = client.get("/health");
        if (resp.status_code == 0) {
            report.detail = "无响应（连接失败或被拒绝）";
            return report;
        }
        if (resp.status_code != 200) {
            report.result = health_probe_result::wrong;
            report.detail = "HTTP 状态码 " + std::to_string(resp.status_code) + "（约定 200）";
            return report;
        }

        const parser::json::json_value body = parser::json::json_value::parse(response_payload(resp));
        if (body.is_null() || !body.is_object()) {
            report.result = health_probe_result::wrong;
            report.detail = "响应体不是 JSON 对象";
            return report;
        }
        const bool status_ok = body["status"].is_string() && body["status"].as_string() == "ok";
        const bool service_ok = body["service"].is_string() && body["service"].as_string() == "lingshu";
        if (!status_ok || !service_ok) {
            report.result = health_probe_result::wrong;
            report.detail = "缺少约定状态字段（status=ok / service=lingshu）";
            return report;
        }
        report.result = health_probe_result::healthy;
        report.detail = "200 + status=ok, service=lingshu";
    } catch (const std::exception& e) {
        report.detail = std::string("探活异常：") + e.what();
    } catch (...) {
        report.detail = "探活异常（未知）";
    }
    return report;
}

bool spawn_self_server(uint16_t port, std::string& error) {
    try {
        const fs::path exe = file::get_executable_path();
        const fs::path dir = exe.parent_path();
        // 仅此处（进程接口）用 native 窄串，其余路径一律 UTF-8（网关 path_text 同口径）
        comm::ProcessPipe pipe;
        pipe.init(to_native_narrow(exe), {"--server", "--port", std::to_string(port)},
                  to_native_narrow(dir));
        const comm::comm_result<void> started = pipe.start();
        if (!started.ok()) {
            error = started.error_string();
            return false;
        }
        pipe.detach();  // 后台独立于本进程运行
        return true;
    } catch (const std::exception& e) {
        error = std::string("拉起自身异常：") + e.what();
        return false;
    } catch (...) {
        error = "拉起自身异常（未知）";
        return false;
    }
}

bool wait_until_ready(uint16_t port, int attempts, int interval_ms, std::string& detail) {
    detail.clear();
    for (int i = 1; i <= attempts; ++i) {
        const health_probe_report probe = probe_health(port, 800);
        if (probe.result == health_probe_result::healthy) {
            detail = "第 " + std::to_string(i) + "/" + std::to_string(attempts) + " 次探测就绪";
            return true;
        }
        detail = "第 " + std::to_string(i) + "/" + std::to_string(attempts) +
                 " 次探测失败：" + probe.detail;
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
    }
    detail += "（等待 " + std::to_string(attempts * interval_ms) + "ms 超时）";
    return false;
}

bool forward_task(uint16_t port, const std::string& token, task_reply& reply,
                  int& http_status, std::string& error, int read_timeout_ms) {
    http_status = 0;
    reply = task_reply();
    try {
        if (!network::init()) {
            error = "网络子系统初始化失败";
            return false;
        }
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 2000;
        const int safe_timeout = (read_timeout_ms >= 2000 && read_timeout_ms <= 10000)
                                     ? read_timeout_ms : 5000;
        config.read_timeout_ms = static_cast<uint32_t>(safe_timeout);
        config.follow_redirects = false;
        network::api::http_client client(config);

        network::http::request req;
        req.set_method(network::http::method::get);
        req.set_url(build_task_url(port));
        // 令牌原样设置（与 forward_command 同口径：不编码、不加校验）
        req.headers["Authorization"] = "Bearer " + token;

        const network::http::response resp = client.send(req);
        http_status = static_cast<int>(resp.status_code);
        if (resp.status_code == 0) {
            error = "任务查询后端不可达（无响应）";
            return false;
        }
        reply = parse_task_reply(response_payload(resp));
        if (!reply.valid) {
            error = "任务查询响应不是约定的 JSON 协议体";
        }
        return true;
    } catch (const std::exception& e) {
        error = std::string("任务查询异常：") + e.what();
        return false;
    } catch (...) {
        error = "任务查询异常（未知）";
        return false;
    }
}

bool forward_command(uint16_t port, const std::string& token, const std::string& cmd,
                     const std::vector<std::string>& args, command_reply& reply,
                     int& http_status, std::string& error) {
    http_status = 0;
    reply = command_reply();
    try {
        if (!network::init()) {
            error = "网络子系统初始化失败";
            return false;
        }
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 2000;
        config.read_timeout_ms = 10000;
        config.follow_redirects = false;
        network::api::http_client client(config);

        network::http::request req;
        req.set_method(network::http::method::post);
        req.set_url("http://127.0.0.1:" + std::to_string(port) + "/api/command");
        req.set_json(build_command_payload(cmd, args));
        // 令牌原样设置（等价 TryAddWithoutValidation：不编码、不加校验，保留特殊字符）
        req.headers["Authorization"] = "Bearer " + token;

        const network::http::response resp = client.send(req);
        http_status = static_cast<int>(resp.status_code);
        if (resp.status_code == 0) {
            error = "后端不可达（无响应）";
            return false;
        }
        reply = parse_command_reply(response_payload(resp));
        if (!reply.valid) {
            error = "后端响应不是约定的 JSON 协议体";
        }
        return true;
    } catch (const std::exception& e) {
        error = std::string("转发异常：") + e.what();
        return false;
    } catch (...) {
        error = "转发异常（未知）";
        return false;
    }
}

bool request_shutdown(uint16_t port, const std::string& token, int& http_status,
                      std::string& error) {
    http_status = 0;
    try {
        if (!network::init()) {
            error = "网络子系统初始化失败";
            return false;
        }
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 2000;
        config.read_timeout_ms = 3000;
        config.follow_redirects = false;
        network::api::http_client client(config);

        network::http::request req;
        req.set_method(network::http::method::post);
        req.set_url("http://127.0.0.1:" + std::to_string(port) + "/admin/shutdown");
        req.set_json("{}");
        // 令牌原样设置（与 forward_command 同口径：不编码、不加校验）
        req.headers["Authorization"] = "Bearer " + token;

        const network::http::response resp = client.send(req);
        http_status = static_cast<int>(resp.status_code);
        if (resp.status_code == 0) {
            error = "后端不可达（无响应）";
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = std::string("停机请求异常：") + e.what();
        return false;
    } catch (...) {
        error = "停机请求异常（未知）";
        return false;
    }
}

} // namespace lingshu
