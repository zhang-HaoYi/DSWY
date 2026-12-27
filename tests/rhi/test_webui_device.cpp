// ==============================================================================
// test_webui_device.cpp
// WebUI 设备与上下文（core 层句柄设备）单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/core/webui_context.h"
#include "rhi/webui/core/webui_device.h"

DEBUG_TEST(webui_core_device, creation) {
    rhi::webui::webui_device device;
    const auto buf = device.create_buffer(1024, "ARRAY_BUFFER", "STATIC_DRAW");
    DEBUG_EXPECT_TRUE(buf.is_valid());
    DEBUG_EXPECT_EQ(buf.id(), 1u);

    const auto tex = device.create_texture(256, 256, "RGBA");
    DEBUG_EXPECT_TRUE(tex.is_valid());
    DEBUG_EXPECT_EQ(tex.id(), 2u);

    const auto shader = device.create_shader("vertex");
    DEBUG_EXPECT_TRUE(shader.is_valid());
    DEBUG_EXPECT_EQ(shader.id(), 3u);

    const auto program = device.create_program();
    DEBUG_EXPECT_TRUE(program.is_valid());
    DEBUG_EXPECT_EQ(program.id(), 4u);
    DEBUG_EXPECT_EQ(device.get_resource_count(), static_cast<size_t>(4));
}

DEBUG_TEST(webui_core_context, lifecycle) {
    rhi::webui::webui_context ctx;
    DEBUG_EXPECT_FALSE(ctx.is_valid());
    DEBUG_EXPECT_TRUE(ctx.initialize());
    DEBUG_EXPECT_TRUE(ctx.is_valid());
    DEBUG_EXPECT_TRUE(ctx.get_device() != nullptr);
    ctx.shutdown();
    DEBUG_EXPECT_FALSE(ctx.is_valid());
    DEBUG_EXPECT_TRUE(ctx.get_device() == nullptr);
}

DEBUG_TEST(webui_core_device, resources) {
    rhi::webui::webui_device device;
    const auto buf = device.create_buffer(1024, "ARRAY_BUFFER", "STATIC_DRAW");
    auto* buf_ptr = device.get_buffer(buf);
    DEBUG_EXPECT_TRUE(buf_ptr != nullptr);
    if (buf_ptr) DEBUG_EXPECT_EQ(buf_ptr->get_id(), buf.id());

    const auto tex = device.create_texture(256, 256, "RGBA");
    auto* tex_ptr = device.get_texture(tex);
    DEBUG_EXPECT_TRUE(tex_ptr != nullptr);
    if (tex_ptr) DEBUG_EXPECT_EQ(tex_ptr->get_id(), tex.id());

    device.destroy_buffer(buf);
    DEBUG_EXPECT_TRUE(device.get_buffer(buf) == nullptr);
    DEBUG_EXPECT_EQ(device.get_resource_count(), static_cast<size_t>(1));
    device.destroy_texture(tex);
    DEBUG_EXPECT_TRUE(device.get_texture(tex) == nullptr);
    DEBUG_EXPECT_EQ(device.get_resource_count(), static_cast<size_t>(0));
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
