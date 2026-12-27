// ==============================================================================
// test_websocket_server.cpp
// WebUI WebSocket 协议服务单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/protocol/websocket_server.h"

#include <cstdint>
#include <string>
#include <vector>

DEBUG_TEST(webui_websocket_server, frame_creation) {
    rhi::webui::ws_frame frame;
    frame.fin = true;
    frame.opcode = rhi::webui::ws_opcode::text;
    frame.masked = false;
    frame.payload = {0x48, 0x65, 0x6C, 0x6C, 0x6F};
    frame.payload_length = 5;
    DEBUG_EXPECT_TRUE(frame.fin);
    DEBUG_EXPECT_TRUE(frame.opcode == rhi::webui::ws_opcode::text);
    DEBUG_EXPECT_EQ(frame.payload.size(), static_cast<size_t>(5));
}

DEBUG_TEST(webui_websocket_server, server_creation) {
    rhi::webui::websocket_server server(9091);
    DEBUG_EXPECT_EQ(server.get_port(), 9091);
    DEBUG_EXPECT_FALSE(server.is_running());
}

DEBUG_TEST(webui_websocket_server, lifecycle) {
    rhi::webui::websocket_server server(9092);
    DEBUG_EXPECT_FALSE(server.is_running());
    const bool ok = server.start();
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_TRUE(server.is_running());
    server.stop();
    DEBUG_EXPECT_FALSE(server.is_running());
}

DEBUG_TEST(webui_websocket_server, callbacks_default_inactive) {
    rhi::webui::websocket_server server(9093);
    bool message_received = false;
    bool binary_received = false;
    bool client_connected = false;
    bool client_disconnected = false;
    server.set_message_handler([&](uint32_t, const std::string&) { message_received = true; });
    server.set_binary_handler([&](uint32_t, const std::vector<uint8_t>&) { binary_received = true; });
    server.set_connection_handler([&](uint32_t) { client_connected = true; });
    server.set_disconnection_handler([&](uint32_t) { client_disconnected = true; });
    DEBUG_EXPECT_FALSE(message_received);
    DEBUG_EXPECT_FALSE(binary_received);
    DEBUG_EXPECT_FALSE(client_connected);
    DEBUG_EXPECT_FALSE(client_disconnected);
}

DEBUG_TEST(webui_websocket_server, opcode_values) {
    DEBUG_EXPECT_EQ(static_cast<uint8_t>(rhi::webui::ws_opcode::text), static_cast<uint8_t>(0x1));
    DEBUG_EXPECT_EQ(static_cast<uint8_t>(rhi::webui::ws_opcode::binary), static_cast<uint8_t>(0x2));
    DEBUG_EXPECT_EQ(static_cast<uint8_t>(rhi::webui::ws_opcode::close), static_cast<uint8_t>(0x8));
    DEBUG_EXPECT_EQ(static_cast<uint8_t>(rhi::webui::ws_opcode::ping), static_cast<uint8_t>(0x9));
    DEBUG_EXPECT_EQ(static_cast<uint8_t>(rhi::webui::ws_opcode::pong), static_cast<uint8_t>(0xA));
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
