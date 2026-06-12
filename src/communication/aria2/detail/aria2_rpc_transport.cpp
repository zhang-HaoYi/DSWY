/**
 * @file aria2_rpc_transport.cpp
 * @brief aria2 JSON-RPC 通信层实现
 * @details 封装 HTTP/JSON-RPC 协议通信，负责请求构建和响应解析
 */

#include "communication/aria2/detail/aria2_rpc_transport.hpp"
#include "communication/shared_detail.hpp"
#include "message/print.hpp"

#include <random>
#include <thread>
#include <chrono>

namespace aria2_rpc::detail {

/// 生成随机请求 ID
std::string generate_id() {
    static std::random_device rd;
    static std::mt19937 gen(rd());
    static std::uniform_int_distribution<> dis(0, 999999999);
    return std::to_string(dis(gen));
}

// ======================== rpc_transport ========================

rpc_transport::rpc_transport(const std::string& host, int port)
    : host_(host)
    , port_(port) {
    print(MES::_log, "rpc_transport 初始化: " + host + ":" + std::to_string(port));
}

rpc_response rpc_transport::send_request(const std::string& method,
                                          const nlohmann::json& params) {
    std::lock_guard<std::mutex> lock(mutex_);

    nlohmann::json request = {
        {"jsonrpc", "2.0"},
        {"method", method},
        {"id", generate_id()},
        {"params", params}
    };

    httplib::Client client(host_, port_);
    client.set_connection_timeout(connect_timeout_);
    client.set_read_timeout(read_timeout_);
    client.set_write_timeout(write_timeout_);

    auto res = client.Post("/jsonrpc", request.dump(), "application/json");

    if (!res) {
        auto err = res.error();
        comm::detail::throw_error("HTTP 请求失败: " + httplib::to_string(err));
    }

    if (res->status != 200) {
        comm::detail::throw_error("HTTP 请求返回错误状态码: " + std::to_string(res->status));
    }

    try {
        nlohmann::json response_json = nlohmann::json::parse(res->body);
        return rpc_response::parse_from_json(response_json);
    } catch (const nlohmann::json::exception& e) {
        comm::detail::throw_error("解析 RPC 响应失败: " + std::string(e.what()));
    }
}

void rpc_transport::set_timeout(int connect_sec, int read_sec, int write_sec) {
    connect_timeout_ = connect_sec;
    read_timeout_ = read_sec;
    write_timeout_ = write_sec;
}

std::pair<std::string, int> rpc_transport::parse_url(const std::string& url) {
    std::string host = "localhost";
    int port = 6800;

    size_t pos = url.find("://");
    if (pos != std::string::npos) {
        pos += 3;
    } else {
        pos = 0;
    }

    size_t colon_pos = url.find(':', pos);
    size_t slash_pos = url.find('/', pos);

    if (colon_pos != std::string::npos && (slash_pos == std::string::npos || colon_pos < slash_pos)) {
        host = url.substr(pos, colon_pos - pos);
        size_t port_start = colon_pos + 1;
        size_t port_end = slash_pos != std::string::npos ? slash_pos : url.size();
        port = std::stoi(url.substr(port_start, port_end - port_start));
    } else if (slash_pos != std::string::npos) {
        host = url.substr(pos, slash_pos - pos);
    } else if (pos < url.size()) {
        host = url.substr(pos);
    }

    return {host, port};
}

} // namespace aria2_rpc::detail
