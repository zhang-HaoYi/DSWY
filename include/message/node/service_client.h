#pragma once

/**
 * @file service_client.h
 * @brief 服务客户端 — 调用远程服务
 */

#include "message_base.h"
#include "transport.h"
#include <string>
#include <functional>
#include <memory>
#include <optional>

namespace message::node {

/**
 * @brief 服务客户端模板类
 * 
 * 调用远程/同进程服务，发送请求并等待响应。
 * 
 * @tparam ReqT 请求类型，默认 nlohmann::json
 * @tparam RespT 响应类型，默认 nlohmann::json
 * 
 * @code
 * auto client = node->create_service_client<nlohmann::json, nlohmann::json>(
 *     "/get_detection", "127.0.0.1", 8081);
 * auto result = client.call({{"image_id", 1}});
 * @endcode
 */
template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
class service_client {
public:
    service_client() = default;

    /**
     * @brief 构造服务客户端
     * @param name 服务名
     * @param host 目标主机地址（跨进程时使用，同进程可留空）
     * @param port 目标端口（跨进程时使用，同进程传 0）
     * @param transport 传输层
     */
    service_client(std::string name, std::string host, int port,
                   std::shared_ptr<transport> transport)
        : name_(std::move(name))
        , target_host_(std::move(host))
        , target_port_(port)
        , transport_(std::move(transport))
    {}

    /**
     * @brief 调用服务
     * @param req 请求数据
     * @param timeout_ms 超时毫秒数
     * @return 响应数据，超时/失败返回 std::nullopt
     */
    std::optional<RespT> call(const ReqT& req, int timeout_ms = 5000) {
        if (!transport_) return std::nullopt;

        message_base req_msg;
        req_msg.topic = name_;
        req_msg.payload = req;
        std::string raw_request = req_msg.serialize_request();

        std::string raw_response = transport_->call_service(
            target_host_, target_port_, name_, raw_request, timeout_ms);

        if (raw_response.empty()) return std::nullopt;

        try {
            auto resp_msg = message_base::deserialize_response(raw_response);
            return resp_msg.payload.get<RespT>();
        } catch (...) {
            return std::nullopt;
        }
    }

    /// 获取服务名
    std::string get_name() const { return name_; }

    /// 获取目标主机
    std::string get_target_host() const { return target_host_; }

    /// 获取目标端口
    int get_target_port() const { return target_port_; }

    /// 设置目标地址
    void set_target(const std::string& host, int port) {
        target_host_ = host;
        target_port_ = port;
    }

    /// 是否有效
    bool valid() const { return transport_ != nullptr && !name_.empty(); }

    operator bool() const { return valid(); }

private:
    std::string name_;
    std::string target_host_;
    int target_port_ = 0;
    std::shared_ptr<transport> transport_;
};

} // namespace message::node
