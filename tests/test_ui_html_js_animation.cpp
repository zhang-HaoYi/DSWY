/// @file test_ui_html_js_animation.cpp
/// @brief JS 动画桥接单元测试

#include <debug/test.hpp>
#include <UI/Window/html/js_animation_bridge.h>
#include <UI/Window/html/ui_html_loader.h>

using namespace ui::html;

DEBUG_TEST(js_animation, create_bridge) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    js_animation_bridge bridge(scene, *js_ctx);
    DEBUG_EXPECT_TRUE(true);
}

DEBUG_TEST(js_animation, register_api) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();

    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("typeof animate === 'function'"));
    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("typeof set_style === 'function'"));
}

DEBUG_TEST(js_animation, html_build_then_js_evaluate) {
    const char* html = R"(
        <window width="400" height="300">
            <container id="root" x="0" y="0" width="400" height="300" bg-color="#FFFFFF">
                <button id="btn1" text="Click" x="50" y="50" width="100" height="40"/>
            </container>
        </window>
    )";

    ui::scene scene;
    auto result = ui::html::load_scene(scene, html);
    DEBUG_EXPECT_TRUE(result.ok());

    auto js_ctx = parser::html::create_js_context();
    js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();

    // 验证 set_style 函数可调用
    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("set_style('#btn1', 'background_color', '#FF0000');"));
}

DEBUG_TEST(js_animation, js_set_global_variables) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();

    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("var x = 100; var y = 200;"));
    auto x = js_ctx->get_global_string("x");
    auto y = js_ctx->get_global_string("y");
    DEBUG_EXPECT_TRUE(x.has_value());
    DEBUG_EXPECT_TRUE(y.has_value());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}