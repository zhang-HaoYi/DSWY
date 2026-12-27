#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file message.h
 * @brief 消息协议定义
 * 
 * 定义 WebSocket 通信的消息格式，支持 JSON 控制消息和二进制数据。
 */

#include "../core/webui_types.h"
#include <vector>
#include <cstdint>
#include <cstring>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

constexpr uint32_t MESSAGE_MAGIC = 0x52484957; // "RHIW"

enum class message_type : uint8_t {
    json_command = 0x01,
    binary_data = 0x02,
    json_response = 0x03,
    error_response = 0x04
};

#pragma pack(push, 1)
struct message_header {
    uint32_t magic;
    message_type type;
    uint32_t payload_size;
    uint64_t request_id;
};
#pragma pack(pop)

struct message {
    message_header header;
    std::vector<uint8_t> payload;
    
    bool is_valid() const {
        return header.magic == MESSAGE_MAGIC;
    }
    
    static message create_json_command(uint64_t req_id, const std::vector<uint8_t>& json_data) {
        message msg;
        msg.header.magic = MESSAGE_MAGIC;
        msg.header.type = message_type::json_command;
        msg.header.payload_size = static_cast<uint32_t>(json_data.size());
        msg.header.request_id = req_id;
        msg.payload = json_data;
        return msg;
    }
    
    static message create_binary_data(uint64_t req_id, uint32_t resource_id, const void* data, size_t size) {
        message msg;
        msg.header.magic = MESSAGE_MAGIC;
        msg.header.type = message_type::binary_data;
        msg.header.payload_size = static_cast<uint32_t>(4 + size); // resource_id + data
        msg.header.request_id = req_id;
        msg.payload.resize(4 + size);
        std::memcpy(msg.payload.data(), &resource_id, 4);
        std::memcpy(msg.payload.data() + 4, data, size);
        return msg;
    }
    
    static message create_response(uint64_t req_id, bool success, const std::vector<uint8_t>& json_data = {}) {
        message msg;
        msg.header.magic = MESSAGE_MAGIC;
        msg.header.type = success ? message_type::json_response : message_type::error_response;
        msg.header.payload_size = static_cast<uint32_t>(json_data.size());
        msg.header.request_id = req_id;
        msg.payload = json_data;
        return msg;
    }
};

inline bool validate_header(const message_header& h) {
    return h.magic == MESSAGE_MAGIC;
}

// 序列化/反序列化辅助函数
inline std::vector<uint8_t> serialize_message(const message& msg) {
    std::vector<uint8_t> result(sizeof(message_header) + msg.payload.size());
    std::memcpy(result.data(), &msg.header, sizeof(message_header));
    if (!msg.payload.empty()) {
        std::memcpy(result.data() + sizeof(message_header), msg.payload.data(), msg.payload.size());
    }
    return result;
}

inline message deserialize_message(const uint8_t* data, size_t size) {
    message msg;
    if (size < sizeof(message_header)) {
        return msg;
    }
    std::memcpy(&msg.header, data, sizeof(message_header));
    if (!validate_header(msg.header)) {
        return msg;
    }
    if (size >= sizeof(message_header) + msg.header.payload_size) {
        msg.payload.resize(msg.header.payload_size);
        std::memcpy(msg.payload.data(), data + sizeof(message_header), msg.header.payload_size);
    }
    return msg;
}

} // namespace webui
} // namespace rhi
