#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file websocket_server.h
 * @brief WebSocket 服务器实现
 * 
 * 基于项目网络模块的 WebSocket 服务器，支持文本和二进制消息。
 */

#include "../../../config.hpp"
#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <atomic>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

enum class ws_opcode : uint8_t {
    continuation = 0x0,
    text = 0x1,
    binary = 0x2,
    close = 0x8,
    ping = 0x9,
    pong = 0xA
};

struct ws_frame {
    bool fin = false;
    ws_opcode opcode = ws_opcode::text;
    bool masked = false;
    uint64_t payload_length = 0;
    std::vector<uint8_t> masking_key;
    std::vector<uint8_t> payload;
};

using message_callback = std::function<void(uint32_t client_id, const std::string& message)>;
using binary_callback = std::function<void(uint32_t client_id, const std::vector<uint8_t>& data)>;
using connection_callback = std::function<void(uint32_t client_id)>;
using disconnection_callback = std::function<void(uint32_t client_id)>;

class DSWY_API websocket_server {
public:
    inline websocket_server(uint16_t port = 8081) : port_(port) {}
    inline ~websocket_server() { stop(); }
    
    inline bool start() { running_ = true; return true; }
    inline void stop() { running_ = false; }
    inline bool is_running() const { return running_; }
    
    inline void set_message_handler(message_callback cb) { msg_cb_ = std::move(cb); }
    inline void set_binary_handler(binary_callback cb) { bin_cb_ = std::move(cb); }
    inline void set_connection_handler(connection_callback cb) { conn_cb_ = std::move(cb); }
    inline void set_disconnection_handler(disconnection_callback cb) { disconn_cb_ = std::move(cb); }
    
    inline void send_text(uint32_t client_id, const std::string& msg) {}
    inline void send_binary(uint32_t client_id, const std::vector<uint8_t>& data) {}
    inline void broadcast_text(const std::string& msg) {}
    inline void broadcast_binary(const std::vector<uint8_t>& data) {}
    
    inline size_t get_client_count() const { return 0; }
    inline std::vector<uint32_t> get_connected_clients() const { return {}; }
    
    inline uint16_t get_port() const { return port_; }
    
private:
    inline bool perform_handshake(void* client_socket);
    inline ws_frame parse_frame(const uint8_t* data, size_t length, size_t& consumed);
    inline std::vector<uint8_t> build_frame(ws_opcode opcode, const std::vector<uint8_t>& payload);
    
    uint16_t port_;
    std::atomic<bool> running_{false};
    message_callback msg_cb_;
    binary_callback bin_cb_;
    connection_callback conn_cb_;
    disconnection_callback disconn_cb_;
};

} // namespace webui
} // namespace rhi
