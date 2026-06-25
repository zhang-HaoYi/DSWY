#pragma once

/**
 * @file service_server.h
 * @brief 服务端 — 提供请求/响应服务
 */

#include "message_base.h"
#include "transport.h"
#include <string>
#include <functional>
#include <memory>

namespace message::node {

/**
 * @brief 服务端模板类
 * 
 * 提供命名服务，接收请求并返回响应。
 * 支持同进程直调和跨进程 HTTP 两种模式。
 * 
 * @tparam ReqT 请求类型，默认 nlohmann::json
 * @tparam RespT 响应类型，默认 nlohmann::json
 * 
 * @code
 * auto svc = node->advertise_service<nlohmann::json, nlohmann::json>(
 *     "/get_detection", [](const nlohmann::json& req) -> nlohmann::json {
 *         return {{"detections", {}}};
 *     });
 * @endcode
 */
template<typename ReqT = nlohmann::json, typename RespT = nlohmann::json>
class service_server {
public:
    using Handler = std::function<RespT(const ReqT&)>;

    service_server() = default;

    service_server(std::string name, std::shared_ptr<transport> transport)
        : name_(std::move(name))
        , transport_(std::move(transport))
    {}

    /// 设置服务处理函数
    void set_handler(Handler handler) {
        handler_ = std::move(handler);
    }

    /// 注册到传输层（开始接受请求）
    void advertise() {
        if (!transport_ || !handler_) return;

        transport_->advertise_service(name_,
            [this](const std::string& request_data) -> std::string {
                try {
                    auto base = message_base::deserialize_request(request_data);
                    ReqT req = base.payload.get<ReqT>();
                    RespT resp = handler_(req);
                    message_base resp_msg;
                    resp_msg.payload = resp;
                    return resp_msg.serialize_response();
                } catch (...) {
                    nlohmann::json err = {{"error", "service handler failed"}};
                    message_base resp_msg;
                    resp_msg.payload = err;
                    return resp_msg.serialize_response();
                }
            });
    }

    /// 获取服务名
    std::string get_name() const { return name_; }

    /// 是否有效
    bool valid() const { return transport_ != nullptr && !name_.empty(); }

    operator bool() const { return valid(); }

private:
    std::string name_;
    std::shared_ptr<transport> transport_;
    Handler handler_;
};

} // namespace message::node
