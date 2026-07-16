/**
 * @file test_ui_html_js_animation.cpp
 * @brief JS 动画桥接单元测试 + 可视化演示
 *
 * 默认作为 debug::test 框架的单元测试运行；传 --visual 参数时打开真实窗口。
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

// =============================================================================
// 命令行单元测试（CTest 默认执行，不弹窗）
// =============================================================================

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

    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("typeof animate === 'function'"));
    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("typeof set_style === 'function'"));
}

DEBUG_TEST(js_animation, js_set_global_variables) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    ui::html::js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();

    DEBUG_EXPECT_TRUE(js_ctx->evaluate_script("var x = 100; var y = 200;"));
    auto x = js_ctx->get_global_string("x");
    auto y = js_ctx->get_global_string("y");
    DEBUG_EXPECT_TRUE(x.has_value());
    DEBUG_EXPECT_TRUE(y.has_value());
}

// =============================================================================
// 真实窗口可视化展示（--visual）
// =============================================================================

static int run_visual_demo() {
    auto& wm = ui::window_manager::get();

    ui::theme_manager::get().init();
    ui::theme_manager::get().set_fluent_light();

    ui::ui_config cfg;
    cfg.title = "JS 动画桥接可视化";
    cfg.width = 800;
    cfg.height = 600;
    cfg.resizable = true;
    cfg.vsync = true;
    cfg.custom_titlebar = true;
    cfg.borderless = true;
    cfg.clear_color = ui::color::from_hex(0xF5F5F5);

    auto win_id = wm.create_window(cfg);
    if (!win_id.is_valid()) {
        std::cerr << "创建窗口失败：未找到可用的 UI 后端（需要 SDL2）\n";
        return 1;
    }

    auto& ctx = wm.get_window(win_id);
    auto& sc = ctx.get_scene();
    sc.on_enter();

    constexpr int titlebar_h = 32;
    const char* html = R"(
        <window width="800" height="600">
            <container id="root" x="0" y="32" width="800" height="568" bg-color="#F5F5F5">
                <label id="title" text="JS 动画桥接演示" x="30" y="20" width="300" height="40"
                       text-color="#333333"/>
                <button id="btn_color" text="变红色" x="30" y="80" width="120" height="40"
                        bg-color="#4080FF" text-color="#FFFFFF"/>
                <button id="btn_reset" text="重置颜色" x="170" y="80" width="120" height="40"
                        bg-color="#FFFFFF" text-color="#333333"/>
                <button id="btn_move" text="移动按钮" x="310" y="80" width="120" height="40"
                        bg-color="#00C853" text-color="#FFFFFF"/>
                <button id="btn_target" text="目标" x="30" y="160" width="120" height="40"
                        bg-color="#FF9800" text-color="#FFFFFF"/>
                <container id="panel" x="30" y="230" width="500" height="200"
                           bg-color="#FFFFFF" border-color="#DDDDDD">
                    <label id="info" text="点击上方按钮查看效果" x="20" y="20"
                           width="400" height="30" text-color="#666666"/>
                </container>
            </container>
        </window>
    )";

    auto result = ui::html::load_scene(sc, html);
    if (!result.ok()) {
        std::cerr << "加载 HTML 失败: " << ui::html::error_message(result.error()) << "\n";
        return 1;
    }

    // 创建 JS 上下文和动画桥接器
    auto js_ctx_raw = parser::html::create_js_context();
    std::shared_ptr<parser::html::js_context> js_ctx(std::move(js_ctx_raw));
    ui::html::js_animation_bridge bridge(sc, *js_ctx);
    bridge.register_animation_api();

    // 注册 JS 脚本
    js_ctx->evaluate_script(R"(
        function click_color() {
            __set_style_selector = '#btn_target';
            __set_style_property = 'background_color';
            __set_style_value = '#FF0000';
            set_style();
            __set_style_selector = '#info';
            __set_style_property = 'text_color';
            __set_style_value = '#FF0000';
            set_style();
        }
        function click_reset() {
            __set_style_selector = '#btn_target';
            __set_style_property = 'background_color';
            __set_style_value = '#FF9800';
            set_style();
            __set_style_selector = '#info';
            __set_style_property = 'text_color';
            __set_style_value = '#666666';
            set_style();
        }
        function click_move() {
            __animate_selector = '#btn_target';
            __animate_x = '300';
            __animate_y = '160';
            __animate_duration = '2000';
            animate();
            __move_clicked = true;
        }
    )");

    // 绑定按钮点击到JS函数
    js_ctx->evaluate_script(R"(
        __on_click_selector = '#btn_color';
        __on_click_func = 'click_color';
        on_click();
        __on_click_selector = '#btn_reset';
        __on_click_func = 'click_reset';
        on_click();
        __on_click_selector = '#btn_move';
        __on_click_func = 'click_move';
        on_click();
    )");

    // 将 JS 上下文绑定到窗口
    ctx.set_js_context(js_ctx);

    bool running = true;
    wm.add_global_event_listener([&running](ui::window_id, const ui::ui_event& e) {
        if (e.type == ui::ui_event_type::window_close) {
            running = false;
            return true;
        }
        return false;
    });

    int frame = 0;
    while (running && wm.window_count() > 0) {
        wm.process_events();
        wm.update(1.0f / 60.0f);
        // 推进JS动画
        js_ctx->evaluate_script("update_animations()");
        // 检查动画状态
        if (frame % 60 == 0) {
            auto clicked = js_ctx->get_global_string("__move_clicked");
            auto tween_count = js_ctx->evaluate_script("typeof __tween_count !== 'undefined' ? __tween_count : -1");
            std::cerr << "[js_visual] frame=" << frame << " clicked=" << (clicked ? *clicked : "null") << "\n";
        }
        wm.render_all();
        ++frame;
        if (frame == 1 || frame == 60) {
            auto* renderer = ctx.adapter()->get_ui_context()->get_renderer();
            std::cerr << "[js_visual] frame=" << frame
                      << " controls=" << sc.get_controls().size()
                      << " draw_calls=" << (renderer ? renderer->get_draw_call_count() : -1)
                      << "\n";
        }
    }

    wm.shutdown_all();
    return 0;
}

// =============================================================================
// 入口
// =============================================================================

int main(int argc, char** argv) {
    bool visual = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--visual") {
            visual = true;
        }
    }

    if (visual) {
        return run_visual_demo();
    }

    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}