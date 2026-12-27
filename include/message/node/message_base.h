#pragma once

/**
 * @file message_base.h
 * @brief 消息基类 — JSON 序列化/反序列化
 */

#include <string>
#include <nlohmann/json.hpp>
#include "../../config.hpp"
#include "../message_compat.h"

namespace MES::node {

/// 归一化名称：去除开头的 '/'（统一 topic/service 名称格式）
inline std::string normalize_name(const std::string& name) {
    std::string result = name;
    while (!result.empty() && result.front() == '/') {
        result.erase(result.begin());
    }
    return result;
}

/**
 * @brief 通信消息基类
 * 
 * 所有跨节点传输的消息都封装为此结构。
 * 内部使用 nlohmann::json 作为负载容器，
 * 提供 serialize/deserialize 进行字符串序列化。
 */
struct message_base {
    std::string topic;              ///< 主题名（如 "/camera/image"）
    std::string type;               ///< 消息类型标识（如 "json"）
    nlohmann::json payload;         ///< 负载数据

    /// 序列化为 JSON 字符串
    std::string serialize() const {
        nlohmann::json doc;
        doc["topic"] = topic;
        doc["type"] = type;
        doc["payload"] = payload;
        return doc.dump();
    }

    /// 从 JSON 字符串反序列化
    static message_base deserialize(const std::string& raw) {
        auto doc = nlohmann::json::parse(raw);
        message_base msg;
        msg.topic = doc.value("topic", "");
        msg.type = doc.value("type", "json");
        msg.payload = doc.value("payload", nlohmann::json{});
        return msg;
    }

    /// 序列化服务请求
    std::string serialize_request() const {
        nlohmann::json doc;
        doc["service"] = topic;
        doc["type"] = type;
        doc["request"] = payload;
        return doc.dump();
    }

    /// 反序列化服务请求
    static message_base deserialize_request(const std::string& raw) {
        auto doc = nlohmann::json::parse(raw);
        message_base msg;
        msg.topic = doc.value("service", "");
        msg.type = doc.value("type", "json");
        msg.payload = doc.value("request", nlohmann::json{});
        return msg;
    }

    /// 序列化服务响应
    std::string serialize_response() const {
        nlohmann::json doc;
        doc["response"] = payload;
        doc["ok"] = true;
        return doc.dump();
    }

    /// 反序列化服务响应
    static message_base deserialize_response(const std::string& raw) {
        auto doc = nlohmann::json::parse(raw);
        message_base msg;
        msg.payload = doc.value("response", nlohmann::json{});
        return msg;
    }
};

} // namespace MES::node
