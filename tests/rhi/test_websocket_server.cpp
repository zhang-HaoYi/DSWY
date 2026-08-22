#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include <functional>
#include <cstdint>
#include "rhi/webui/protocol/websocket_server.h"

void test_ws_frame_creation() {
    rhi::webui::ws_frame frame;
    frame.fin = true;
    frame.opcode = rhi::webui::ws_opcode::text;
    frame.masked = false;
    frame.payload = {0x48, 0x65, 0x6C, 0x6C, 0x6F}; // "Hello"
    frame.payload_length = 5;
    
    assert(frame.fin == true);
    assert(frame.opcode == rhi::webui::ws_opcode::text);
    assert(frame.payload.size() == 5);
    
    std::cout << "test_ws_frame_creation PASSED" << std::endl;
}

void test_ws_server_creation() {
    rhi::webui::websocket_server server(9091);
    assert(server.get_port() == 9091);
    assert(!server.is_running());
    
    std::cout << "test_ws_server_creation PASSED" << std::endl;
}

void test_ws_server_lifecycle() {
    rhi::webui::websocket_server server(9092);
    
    assert(!server.is_running());
    
    bool ok = server.start();
    assert(ok);
    assert(server.is_running());
    
    server.stop();
    assert(!server.is_running());
    
    std::cout << "test_ws_server_lifecycle PASSED" << std::endl;
}

void test_ws_callbacks() {
    rhi::webui::websocket_server server(9093);
    
    bool message_received = false;
    bool binary_received = false;
    bool client_connected = false;
    bool client_disconnected = false;
    
    server.set_message_handler([&](uint32_t id, const std::string& msg) {
        message_received = true;
    });
    
    server.set_binary_handler([&](uint32_t id, const std::vector<uint8_t>& data) {
        binary_received = true;
    });
    
    server.set_connection_handler([&](uint32_t id) {
        client_connected = true;
    });
    
    server.set_disconnection_handler([&](uint32_t id) {
        client_disconnected = true;
    });
    
    // 回调设置成功（实际调用需要客户端连接）
    assert(!message_received);
    assert(!binary_received);
    assert(!client_connected);
    assert(!client_disconnected);
    
    std::cout << "test_ws_callbacks PASSED" << std::endl;
}

void test_ws_opcodes() {
    // 测试 opcode 枚举值
    assert(static_cast<uint8_t>(rhi::webui::ws_opcode::text) == 0x1);
    assert(static_cast<uint8_t>(rhi::webui::ws_opcode::binary) == 0x2);
    assert(static_cast<uint8_t>(rhi::webui::ws_opcode::close) == 0x8);
    assert(static_cast<uint8_t>(rhi::webui::ws_opcode::ping) == 0x9);
    assert(static_cast<uint8_t>(rhi::webui::ws_opcode::pong) == 0xA);
    
    std::cout << "test_ws_opcodes PASSED" << std::endl;
}

int main() {
    test_ws_frame_creation();
    test_ws_server_creation();
    test_ws_server_lifecycle();
    test_ws_callbacks();
    test_ws_opcodes();
    std::cout << "All WebSocket server tests PASSED" << std::endl;
    return 0;
}
