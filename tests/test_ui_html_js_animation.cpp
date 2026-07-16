/**
 * @file test_ui_html_js_animation.cpp
 * @brief JS 动画桥接可视化测试
 */

#include <debug/test.hpp>
#include <UI/Window/window_manager.h>
#include <UI/Window/scene.h>
#include <UI/Window/theme.h>
#include <UI/Window/html/ui_html_loader.h>
#include <UI/Window/html/js_animation_bridge.h>
#include <parser/html/js_bridge.h>
#include <iostream>
#include <string_view>

using namespace ui;

DEBUG_TEST(js_animation, create_bridge) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    ui::html::js_animation_bridge bridge(scene, *js_ctx);
    DEBUG_EXPECT_TRUE(true);
}

DEBUG_TEST(js_animation, register_api) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    ui::html::js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();
    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("typeof set_style === 'function'"));
    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("typeof animate === 'function'"));
}

DEBUG_TEST(js_animation, js_set_global_variables) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    ui::html::js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();
    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("var x = 100;"));
    auto x = js_ctx->get_global_string("x");
    DEBUG_EXPECT_TRUE(x.has_value());
}

static int run_visual_demo() {
    auto& wm = ui::window_manager::get();
    ui::theme_manager::get().init();
    ui::theme_manager::get().set_fluent_light();

    ui::ui_config cfg;
    cfg.title = "JS 动画桥接演示";
    cfg.width = 800; cfg.height = 600;
    cfg.resizable = true; cfg.vsync = true;
    cfg.custom_titlebar = true; cfg.borderless = true;
    cfg.clear_color = ui::color::from_hex(0xF5F5F5);

    auto win_id = wm.create_window(cfg);
    if (!win_id.is_valid()) { std::cerr << "创建窗口失败\n"; return 1; }

    auto& ctx = wm.get_window(win_id);
    auto& sc = ctx.get_scene();
    sc.on_enter();

    const char* html = R"(
        <window width="800" height="600">
            <container id="root" x="0" y="32" width="800" height="568" bg-color="#F5F5F5">
                <label id="title" text="JS 动画演示" x="30" y="20" width="300" height="40" text-color="#333333"/>
                <button id="btn_target" text="目标按钮" x="30" y="80" width="140" height="40"
                        bg-color="#FF9800" text-color="#FFFFFF"/>
                <button id="btn_move" text="移动按钮" x="200" y="80" width="140" height="40"
                        bg-color="#00C853" text-color="#FFFFFF"/>
                <label id="info" text="点击按钮测试" x="30" y="150" width="400" height="30" text-color="#666666"/>
            </container>
        </window>
    )";

    auto result = ui::html::load_scene(sc, html);
    if (!result.ok()) { std::cerr << "加载HTML失败\n"; return 1; }

    auto js_ctx_raw = parser::html::create_js_context();
    std::shared_ptr<parser::html::js_context> js_ctx(std::move(js_ctx_raw));
    ui::html::js_animation_bridge bridge(sc, *js_ctx);
    bridge.register_animation_api();

    // 启动时直接测试：改变目标按钮颜色
    js_ctx->evaluate_script(R"(
        __set_style_selector = '#btn_target';
        __set_style_property = 'background_color';
        __set_style_value = '#FF0000';
        set_style();
    )");

    // 启动2秒后：移动目标按钮（验证animate）
    js_ctx->evaluate_script(R"(
        setTimeout(function() {
            __animate_selector = '#btn_target';
            __animate_x = '400';
            __animate_y = '200';
            __animate_duration = '2000';
            animate();
        }, 2000);
    )");

    ctx.set_js_context(js_ctx);

    bool running = true;
    wm.add_global_event_listener([&running](ui::window_id, const ui::ui_event& e) {
        if (e.type == ui::ui_event_type::window_close) { running = false; return true; }
        return false;
    });

    int frame = 0;
    while (running && wm.window_count() > 0) {
        wm.process_events();
        wm.update(1.0f / 60.0f);
        js_ctx->evaluate_script("update_animations()");
        wm.render_all();
        ++frame;
    }

    wm.shutdown_all();
    return 0;
}

int main(int argc, char** argv) {
    bool visual = false;
    for (int i = 1; i < argc; ++i)
        if (std::string_view(argv[i]) == "--visual") visual = true;
    if (visual) return run_visual_demo();
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}