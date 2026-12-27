// ==============================================================================
// test_command_bridge.cpp
// WebUI 命令桥接（RHI 到 WebGL 命令翻译）单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/bridge/command_bridge.h"

#include <string>

DEBUG_TEST(webui_command_bridge, buffer_create_translation) {
    rhi::webui::command_bridge bridge;
    const auto cmd = bridge.translate_buffer_create(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    DEBUG_EXPECT_TRUE(cmd["command"] == "createBuffer");
    DEBUG_EXPECT_EQ(static_cast<int>(cmd["id"]), 1);
    DEBUG_EXPECT_EQ(static_cast<int>(cmd["size"]), 1024);
    DEBUG_EXPECT_TRUE(cmd["target"] == "ARRAY_BUFFER");
    DEBUG_EXPECT_TRUE(cmd["usage"] == "STATIC_DRAW");
}

DEBUG_TEST(webui_command_bridge, texture_create_translation) {
    rhi::webui::command_bridge bridge;
    const auto cmd = bridge.translate_texture_create(2, 256, 256, "RGBA");
    DEBUG_EXPECT_TRUE(cmd["command"] == "createTexture");
    DEBUG_EXPECT_EQ(static_cast<int>(cmd["id"]), 2);
    DEBUG_EXPECT_EQ(static_cast<int>(cmd["width"]), 256);
    DEBUG_EXPECT_EQ(static_cast<int>(cmd["height"]), 256);
    DEBUG_EXPECT_TRUE(cmd["format"] == "RGBA");
}

DEBUG_TEST(webui_command_bridge, draw_translation) {
    rhi::webui::command_bridge bridge;
    const auto arrays = bridge.translate_draw_arrays("TRIANGLES", 0, 3);
    DEBUG_EXPECT_TRUE(arrays["command"] == "drawArrays");
    DEBUG_EXPECT_TRUE(arrays["mode"] == "TRIANGLES");
    DEBUG_EXPECT_EQ(static_cast<int>(arrays["first"]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(arrays["count"]), 3);

    const auto elements = bridge.translate_draw_elements("TRIANGLES", 6, "UNSIGNED_INT", 0);
    DEBUG_EXPECT_TRUE(elements["command"] == "drawElements");
    DEBUG_EXPECT_TRUE(elements["mode"] == "TRIANGLES");
    DEBUG_EXPECT_EQ(static_cast<int>(elements["count"]), 6);
    DEBUG_EXPECT_TRUE(elements["type"] == "UNSIGNED_INT");
    DEBUG_EXPECT_EQ(static_cast<int>(elements["offset"]), 0);
}

DEBUG_TEST(webui_command_bridge, shader_create_translation) {
    rhi::webui::command_bridge bridge;
    const auto cmd = bridge.translate_shader_create(3, "vertex");
    DEBUG_EXPECT_TRUE(cmd["command"] == "createShader");
    DEBUG_EXPECT_EQ(static_cast<int>(cmd["id"]), 3);
    DEBUG_EXPECT_TRUE(cmd["type"] == "vertex");
}

DEBUG_TEST(webui_command_bridge, uniform_translation) {
    rhi::webui::command_bridge bridge;
    const auto cmd1f = bridge.translate_uniform_1f(10, 1.0f);
    DEBUG_EXPECT_TRUE(cmd1f["command"] == "uniform1f");
    DEBUG_EXPECT_EQ(static_cast<int>(cmd1f["location"]), 10);
    DEBUG_EXPECT_TRUE(cmd1f["value"][0] == 1.0f);

    const auto cmd4f = bridge.translate_uniform_4f(11, 1.0f, 2.0f, 3.0f, 4.0f);
    DEBUG_EXPECT_TRUE(cmd4f["command"] == "uniform4f");
    DEBUG_EXPECT_EQ(static_cast<int>(cmd4f["location"]), 11);
    DEBUG_EXPECT_TRUE(cmd4f["value"][0] == 1.0f);
    DEBUG_EXPECT_TRUE(cmd4f["value"][1] == 2.0f);
    DEBUG_EXPECT_TRUE(cmd4f["value"][2] == 3.0f);
    DEBUG_EXPECT_TRUE(cmd4f["value"][3] == 4.0f);
}

DEBUG_TEST(webui_command_bridge, state_translation) {
    rhi::webui::command_bridge bridge;
    const auto enable_cmd = bridge.translate_enable("DEPTH_TEST");
    DEBUG_EXPECT_TRUE(enable_cmd["command"] == "enable");
    DEBUG_EXPECT_TRUE(enable_cmd["capability"] == "DEPTH_TEST");

    const auto viewport_cmd = bridge.translate_viewport(0, 0, 800, 600);
    DEBUG_EXPECT_TRUE(viewport_cmd["command"] == "viewport");
    DEBUG_EXPECT_EQ(static_cast<int>(viewport_cmd["x"]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(viewport_cmd["y"]), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(viewport_cmd["width"]), 800);
    DEBUG_EXPECT_EQ(static_cast<int>(viewport_cmd["height"]), 600);

    const auto clear_cmd = bridge.translate_clear("COLOR_BUFFER_BIT");
    DEBUG_EXPECT_TRUE(clear_cmd["command"] == "clear");
    DEBUG_EXPECT_TRUE(clear_cmd["mask"] == "COLOR_BUFFER_BIT");
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
