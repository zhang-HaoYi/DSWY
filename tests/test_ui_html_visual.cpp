/**
 * @file test_ui_html_visual.cpp
 * @brief Window UI HTML 布局可视化测试
 *
 * 默认作为 debug::test 框架的单元测试运行；传 --visual 参数时打开真实窗口。
 */

#include <debug/test.hpp>
#include <UI/Window/window_manager.h>
#include <UI/Window/scene.h>
#include <UI/Window/html/ui_html_loader.h>
#include <UI/Window/control/model/button.h>
#include <UI/Window/control/model/label.h>
#include <UI/Window/control/model/container.h>

#include <iostream>
#include <string_view>

using namespace ui;

// =============================================================================
// 命令行单元测试（CTest 默认执行，不弹窗）
// =============================================================================

DEBUG_TEST(ui_html_visual, load_scene_has_expected_controls) {
    const char* html = R"(
        <window width="900" height="650">
            <container id="root" x="0" y="0" width="900" height="650" bg-color="#F5F5F5">
                <label id="title" text="HTML 布局可视化" x="30" y="30" width="300" height="40"
                       text-color="#333333"/>
                <button id="ok_btn" text="确定" x="30" y="90" width="120" height="40"
                        bg-color="#4080FF" text-color="#FFFFFF"/>
            </container>
        </window>
    )";

    scene sc;
    auto result = ui::html::load_scene(sc, html);
    DEBUG_ASSERT_TRUE(result.ok());

    // 只有 <container id="root"> 是 scene 的顶层控件，子控件挂在 container 内
    DEBUG_EXPECT_EQ(sc.get_controls().size(), 1u);

    auto* root_model = sc.get_control("root");
    DEBUG_ASSERT_NE(root_model, nullptr);
    auto* root = root_model->get<ui::control::container>();
    DEBUG_ASSERT_NE(root, nullptr);
    DEBUG_EXPECT_EQ(root->child_count(), 2u);

    auto* title = root->children()[0];
    DEBUG_ASSERT_NE(title, nullptr);
    DEBUG_EXPECT_STREQ(title->get_text().c_str(), "HTML 布局可视化");

    auto* ok_btn = root->children()[1];
    DEBUG_ASSERT_NE(ok_btn, nullptr);
    DEBUG_EXPECT_STREQ(ok_btn->get_text().c_str(), "确定");
}

// =============================================================================
// 真实窗口可视化展示（--visual）
// =============================================================================

static int run_visual_demo() {
    auto& wm = ui::window_manager::get();

    ui::ui_config cfg;
    cfg.title = "HTML 布局可视化";
    cfg.width = 900;
    cfg.height = 650;
    cfg.resizable = true;
    cfg.clear_color = ui::color::from_hex(0xF5F5F5);

    auto win_id = wm.create_window(cfg);
    if (!win_id.is_valid()) {
        std::cerr << "创建窗口失败：未找到可用的 UI 后端（需要 SDL2）\n";
        return 1;
    }

    auto& ctx = wm.get_window(win_id);
    auto& sc = ctx.get_scene();

    const char* html = R"(
        <window width="900" height="650">
            <container id="root" x="0" y="0" width="900" height="650" bg-color="#F5F5F5">
                <label id="title" text="HTML 布局可视化" x="30" y="30" width="300" height="40"
                       text-color="#333333"/>
                <button id="ok_btn" text="确定" x="30" y="90" width="120" height="40"
                        bg-color="#4080FF" text-color="#FFFFFF"/>
                <button id="cancel_btn" text="取消" x="170" y="90" width="120" height="40"
                        bg-color="#FFFFFF" text-color="#333333"/>
                <container id="panel" x="30" y="150" width="400" height="200"
                           bg-color="#FFFFFF" border-color="#DDDDDD">
                    <label id="hint" text="子容器内的标签" x="20" y="20" width="200" height="30"
                           text-color="#666666"/>
                    <button id="inner_btn" text="内部按钮" x="20" y="70" width="120" height="36"
                            bg-color="#00C853" text-color="#FFFFFF"/>
                </container>
            </container>
        </window>
    )";

    auto result = ui::html::load_scene(sc, html);
    if (!result.ok()) {
        std::cerr << "加载 HTML 失败: " << ui::html::error_message(result.error()) << "\n";
        return 1;
    }

    bool running = true;
    wm.add_global_event_listener([&running](ui::window_id, const ui::ui_event& e) {
        if (e.type == ui::ui_event_type::window_close) {
            running = false;
            return true;
        }
        return false;
    });

    while (running && wm.window_count() > 0) {
        wm.process_events();
        wm.update(1.0f / 60.0f);
        wm.render_all();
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
