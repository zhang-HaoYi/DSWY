#include <cassert>
#include <iostream>
#include <memory>
#include "rhi/webui/core/webui_context.h"
#include "rhi/webui/core/webui_device.h"

void test_device_creation() {
    rhi::webui::webui_device device;
    
    auto buf = device.create_buffer(1024, "ARRAY_BUFFER", "STATIC_DRAW");
    assert(buf.is_valid());
    assert(buf.id() == 1);
    
    auto tex = device.create_texture(256, 256, "RGBA");
    assert(tex.is_valid());
    assert(tex.id() == 2);
    
    auto shader = device.create_shader("vertex");
    assert(shader.is_valid());
    assert(shader.id() == 3);
    
    auto program = device.create_program();
    assert(program.is_valid());
    assert(program.id() == 4);
    
    assert(device.get_resource_count() == 4);
    
    std::cout << "test_device_creation PASSED" << std::endl;
}

void test_context_lifecycle() {
    rhi::webui::webui_context ctx;
    assert(!ctx.is_valid());
    
    bool ok = ctx.initialize();
    assert(ok);
    assert(ctx.is_valid());
    assert(ctx.get_device() != nullptr);
    
    ctx.shutdown();
    assert(!ctx.is_valid());
    assert(ctx.get_device() == nullptr);
    
    std::cout << "test_context_lifecycle PASSED" << std::endl;
}

void test_device_resources() {
    rhi::webui::webui_device device;
    
    auto buf = device.create_buffer(1024, "ARRAY_BUFFER", "STATIC_DRAW");
    auto* buf_ptr = device.get_buffer(buf);
    assert(buf_ptr != nullptr);
    assert(buf_ptr->get_id() == buf.id());
    
    auto tex = device.create_texture(256, 256, "RGBA");
    auto* tex_ptr = device.get_texture(tex);
    assert(tex_ptr != nullptr);
    assert(tex_ptr->get_id() == tex.id());
    
    // 测试销毁
    device.destroy_buffer(buf);
    assert(device.get_buffer(buf) == nullptr);
    assert(device.get_resource_count() == 1);
    
    device.destroy_texture(tex);
    assert(device.get_texture(tex) == nullptr);
    assert(device.get_resource_count() == 0);
    
    std::cout << "test_device_resources PASSED" << std::endl;
}

void test_context_server_start() {
    rhi::webui::webui_context ctx;
    ctx.initialize();
    
    bool ok = ctx.start_servers(9094, 9095);
    assert(ok);
    
    // 服务器启动后可以获取客户端数量
    size_t count = ctx.get_client_count();
    assert(count == 0); // 没有客户端连接
    
    ctx.shutdown();
    
    std::cout << "test_context_server_start PASSED" << std::endl;
}

int main() {
    test_device_creation();
    test_context_lifecycle();
    test_device_resources();
    test_context_server_start();
    std::cout << "All device tests PASSED" << std::endl;
    return 0;
}
