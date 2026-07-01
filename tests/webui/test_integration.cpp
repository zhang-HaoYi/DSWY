#include <cassert>
#include <iostream>
#include <thread>
#include <chrono>

// Include all webui headers
#include "rhi/webui/core/webui_context.h"
#include "rhi/webui/core/webui_device.h"
#include "rhi/webui/protocol/http_server.h"
#include "rhi/webui/protocol/websocket_server.h"
#include "rhi/webui/bridge/command_bridge.h"
#include "rhi/webui/bridge/command_queue.h"

void test_full_initialization() {
    std::cout << "=== test_full_initialization ===" << std::endl;
    
    // 创建上下文
    rhi::webui::webui_context ctx;
    assert(!ctx.is_valid());
    
    // 初始化
    bool ok = ctx.initialize();
    assert(ok);
    assert(ctx.is_valid());
    
    // 获取设备
    auto* device = ctx.get_device();
    assert(device != nullptr);
    
    // 创建资源
    auto buf = device->create_buffer(1024, "ARRAY_BUFFER", "STATIC_DRAW");
    assert(buf.is_valid());
    
    auto tex = device->create_texture(256, 256, "RGBA");
    assert(tex.is_valid());
    
    auto shader = device->create_shader("vertex");
    assert(shader.is_valid());
    
    auto program = device->create_program();
    assert(program.is_valid());
    
    std::cout << "Resources created: " << device->get_resource_count() << std::endl;
    
    // 清理
    ctx.shutdown();
    assert(!ctx.is_valid());
    
    std::cout << "test_full_initialization PASSED" << std::endl;
}

void test_command_translation() {
    std::cout << "=== test_command_translation ===" << std::endl;
    
    rhi::webui::command_bridge bridge;
    
    // 测试各种命令翻译
    auto buf_cmd = bridge.translate_buffer_create(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    assert(buf_cmd["command"] == "createBuffer");
    
    auto tex_cmd = bridge.translate_texture_create(2, 256, 256, "RGBA");
    assert(tex_cmd["command"] == "createTexture");
    
    auto draw_cmd = bridge.translate_draw_arrays("TRIANGLES", 0, 3);
    assert(draw_cmd["command"] == "drawArrays");
    
    auto draw_elem_cmd = bridge.translate_draw_elements("TRIANGLES", 6, "UNSIGNED_INT", 0);
    assert(draw_elem_cmd["command"] == "drawElements");
    
    std::cout << "test_command_translation PASSED" << std::endl;
}

void test_command_queue_batch() {
    std::cout << "=== test_command_queue_batch ===" << std::endl;
    
    rhi::webui::command_queue queue;
    rhi::webui::command_bridge bridge;
    
    // 推送多个命令
    for (int i = 0; i < 10; i++) {
        auto cmd = bridge.translate_draw_arrays("TRIANGLES", i * 3, 3);
        queue.push(std::move(cmd), i);
    }
    
    assert(queue.size() == 10);
    
    // 刷新
    auto cmds = queue.flush();
    assert(cmds.size() == 10);
    assert(queue.empty());
    
    // 验证命令
    for (size_t i = 0; i < cmds.size(); i++) {
        assert(cmds[i].request_id == i);
        assert(cmds[i].command["command"] == "drawArrays");
    }
    
    std::cout << "test_command_queue_batch PASSED" << std::endl;
}

void test_http_server_basic() {
    std::cout << "=== test_http_server_basic ===" << std::endl;
    
    rhi::webui::http_server server(9096);
    
    server.set_request_handler([](const rhi::webui::http_request& req) -> rhi::webui::http_response {
        if (req.path == "/api/test") {
            auto resp = rhi::webui::http_response::ok("application/json");
            std::string body = R"({"status":"ok"})";
            resp.body.assign(body.begin(), body.end());
            return resp;
        }
        return rhi::webui::http_response::not_found();
    });
    
    bool ok = server.start();
    assert(ok);
    assert(server.is_running());
    assert(server.get_port() == 9096);
    
    server.stop();
    assert(!server.is_running());
    
    std::cout << "test_http_server_basic PASSED" << std::endl;
}

void test_websocket_server_basic() {
    std::cout << "=== test_websocket_server_basic ===" << std::endl;
    
    rhi::webui::websocket_server server(9097);
    
    bool message_received = false;
    server.set_message_handler([&](uint32_t id, const std::string& msg) {
        message_received = true;
    });
    
    bool ok = server.start();
    assert(ok);
    assert(server.is_running());
    assert(server.get_port() == 9097);
    
    server.stop();
    assert(!server.is_running());
    
    std::cout << "test_websocket_server_basic PASSED" << std::endl;
}

int main() {
    std::cout << "Running WebUI integration tests..." << std::endl;
    std::cout << std::endl;
    
    test_full_initialization();
    std::cout << std::endl;
    
    test_command_translation();
    std::cout << std::endl;
    
    test_command_queue_batch();
    std::cout << std::endl;
    
    test_http_server_basic();
    std::cout << std::endl;
    
    test_websocket_server_basic();
    std::cout << std::endl;
    
    std::cout << "=== All integration tests PASSED ===" << std::endl;
    return 0;
}
