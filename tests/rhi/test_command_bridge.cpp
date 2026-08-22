#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "rhi/webui/bridge/command_bridge.h"

void test_buffer_create_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_buffer_create(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
    
    assert(cmd["command"] == "createBuffer");
    assert(cmd["id"] == 1);
    assert(cmd["size"] == 1024);
    assert(cmd["target"] == "ARRAY_BUFFER");
    assert(cmd["usage"] == "STATIC_DRAW");
    
    std::cout << "test_buffer_create_translation PASSED" << std::endl;
}

void test_texture_create_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_texture_create(2, 256, 256, "RGBA");
    
    assert(cmd["command"] == "createTexture");
    assert(cmd["id"] == 2);
    assert(cmd["width"] == 256);
    assert(cmd["height"] == 256);
    assert(cmd["format"] == "RGBA");
    
    std::cout << "test_texture_create_translation PASSED" << std::endl;
}

void test_draw_arrays_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_draw_arrays("TRIANGLES", 0, 3);
    
    assert(cmd["command"] == "drawArrays");
    assert(cmd["mode"] == "TRIANGLES");
    assert(cmd["first"] == 0);
    assert(cmd["count"] == 3);
    
    std::cout << "test_draw_arrays_translation PASSED" << std::endl;
}

void test_draw_elements_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_draw_elements("TRIANGLES", 6, "UNSIGNED_INT", 0);
    
    assert(cmd["command"] == "drawElements");
    assert(cmd["mode"] == "TRIANGLES");
    assert(cmd["count"] == 6);
    assert(cmd["type"] == "UNSIGNED_INT");
    assert(cmd["offset"] == 0);
    
    std::cout << "test_draw_elements_translation PASSED" << std::endl;
}

void test_shader_create_translation() {
    rhi::webui::command_bridge bridge;
    auto cmd = bridge.translate_shader_create(3, "vertex");
    
    assert(cmd["command"] == "createShader");
    assert(cmd["id"] == 3);
    assert(cmd["type"] == "vertex");
    
    std::cout << "test_shader_create_translation PASSED" << std::endl;
}

void test_uniform_translation() {
    rhi::webui::command_bridge bridge;
    
    auto cmd1f = bridge.translate_uniform_1f(10, 1.0f);
    assert(cmd1f["command"] == "uniform1f");
    assert(cmd1f["location"] == 10);
    assert(cmd1f["value"][0] == 1.0f);
    
    auto cmd4f = bridge.translate_uniform_4f(11, 1.0f, 2.0f, 3.0f, 4.0f);
    assert(cmd4f["command"] == "uniform4f");
    assert(cmd4f["location"] == 11);
    assert(cmd4f["value"][0] == 1.0f);
    assert(cmd4f["value"][1] == 2.0f);
    assert(cmd4f["value"][2] == 3.0f);
    assert(cmd4f["value"][3] == 4.0f);
    
    std::cout << "test_uniform_translation PASSED" << std::endl;
}

void test_state_translation() {
    rhi::webui::command_bridge bridge;
    
    auto enable_cmd = bridge.translate_enable("DEPTH_TEST");
    assert(enable_cmd["command"] == "enable");
    assert(enable_cmd["capability"] == "DEPTH_TEST");
    
    auto viewport_cmd = bridge.translate_viewport(0, 0, 800, 600);
    assert(viewport_cmd["command"] == "viewport");
    assert(viewport_cmd["x"] == 0);
    assert(viewport_cmd["y"] == 0);
    assert(viewport_cmd["width"] == 800);
    assert(viewport_cmd["height"] == 600);
    
    auto clear_cmd = bridge.translate_clear("COLOR_BUFFER_BIT");
    assert(clear_cmd["command"] == "clear");
    assert(clear_cmd["mask"] == "COLOR_BUFFER_BIT");
    
    std::cout << "test_state_translation PASSED" << std::endl;
}

int main() {
    test_buffer_create_translation();
    test_texture_create_translation();
    test_draw_arrays_translation();
    test_draw_elements_translation();
    test_shader_create_translation();
    test_uniform_translation();
    test_state_translation();
    std::cout << "All command bridge tests PASSED" << std::endl;
    return 0;
}
