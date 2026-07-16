/// @file test_ui_html_js_animation.cpp
/// @brief JS 动画桥接单元测试

#include <debug/test.hpp>
#include <UI/Window/html/js_animation_bridge.h>

using namespace ui::html;

DEBUG_TEST(js_animation, create_bridge) {
    // 创建测试上下文
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    js_animation_bridge bridge(scene, *js_ctx);
    EXPECT_TRUE(true);
}

DEBUG_TEST(js_animation, register_api) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();
    
    // 验证函数已注册
    EXPECT_TRUE(js_ctx->evaluate_script("typeof animate === 'function'"));
    EXPECT_TRUE(js_ctx->evaluate_script("typeof set_style === 'function'"));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}