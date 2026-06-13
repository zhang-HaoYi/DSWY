// Window UI 主题演示程序
// 展示 4 套内置主题 + 运行时切换 + 所有控件视觉样式
// 纯视觉演示，键盘快捷键切换主题

#define WIN32_LEAN_AND_MEAN
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif

#include "UI/Window/adapter/sdl2_window_adapter.h"
#include "UI/Window/theme.h"
#include "UI/Window/core/style.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/control/model/panel.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/text_editor.h"
#include "UI/Window/control/model/scroll_list.h"
#include "UI/Window/control/text_input.h"
#include "UI/Window/core/ui_event.h"
#include "message/print.hpp"
#include <iostream>
#include <string>
#include <memory>
#include <vector>

using namespace ui;

// ============================================================
// 键控主题索引
// ============================================================
static const std::vector<std::string> kThemeNames = {
    "Fluent Light", "Fluent Dark", "Material Light", "Material Dark"
};

static int s_theme_index = 0;

// ============================================================
int main(int argc, char* argv[]) {
    print(MES::_inf, "=== Window UI Theme Demo ===");

    // 初始化主题管理器并注册内置主题
    theme_manager::get().init();
    print(MES::_inf, std::string("Default theme: ") + theme_manager::get().active().name);

    // 查找默认主题索引
    auto active_name = theme_manager::get().active().name;
    for (size_t i = 0; i < kThemeNames.size(); i++) {
        if (kThemeNames[i] == active_name) { s_theme_index = static_cast<int>(i); break; }
    }

    // 创建 SDL2 窗口
    std::unique_ptr<sdl2::window> window;
    try {
        window = std::make_unique<sdl2::window>(
            "Window UI Theme Demo",
            1000, 700,
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE,
            win::backend_rendering::sdl2
        );
    } catch (const std::exception& e) {
        print(MES::_err, std::string("Window creation failed: ") + e.what());
        return -1;
    }

    auto adapter = ui::create_sdl2_adapter(window.get(), false);
    if (!adapter) { print(MES::_err, "Failed to create adapter"); return -1; }

    ui::ui_window_adapter_config config;
    if (!adapter->initialize(config)) { print(MES::_err, "Failed init adapter"); return -1; }

    auto* ui_ctx = adapter->get_ui_context();
    if (!ui_ctx) { print(MES::_err, "No UI context"); return -1; }

    auto* device = ui_ctx->get_device();
    if (device) { ui::font_manager::instance().set_device(device); }

    // ============================================================
    // 创建控件
    // ============================================================

    // 主面板
    control::panel main_panel;
    main_panel.set_title("Theme Demo - Press 1/2/3/4 or T to switch");
    main_panel.set_bounds({0, 0, 1000, 700});
    main_panel.set_elevation(0);
    main_panel.set_border_radius(0);
    main_panel.set_show_header(true);

    // 卡片面板（带阴影）
    control::panel card_panel;
    card_panel.set_title("Elevation Card");
    card_panel.set_bounds({680, 60, 300, 260});
    card_panel.set_elevation(2);
    card_panel.set_border_radius(8);

    // 排版标签
    control::label headline_label;
    headline_label.set_text("Headline 20px Bold");
    headline_label.set_bounds({16, 50, 400, 30});
    headline_label.get_style().set_typography_headline();

    control::label body_label;
    body_label.set_text("Body text 14px. Theme-aware typography flows with the current theme palette.");
    body_label.set_bounds({16, 88, 500, 40});
    body_label.get_style().set_typography_body();
    body_label.get_style().word_wrap = true;

    control::label caption_label;
    caption_label.set_text("Caption 12px - subtle detail text using on_surface_variant");
    caption_label.set_bounds({16, 136, 500, 20});
    caption_label.get_style().set_typography_caption();

    // 按钮变体
    control::button btn_filled;
    btn_filled.set_text("Filled Button");
    btn_filled.set_bounds({16, 175, 130, 32});

    control::button btn_outlined;
    btn_outlined.set_text("Outlined Button");
    btn_outlined.set_bounds({156, 175, 140, 32});

    control::button btn_text;
    btn_text.set_text("Text Button");
    btn_text.set_bounds({306, 175, 100, 32});

    // 文本编辑器
    control::text_editor editor;
    editor.set_text("// Syntax Highlight Demo\n#include <iostream>\n\nint main() {\n    std::string msg = \"Hello, Theme!\";\n    std::cout << msg << std::endl;\n    return 0;\n}");
    editor.set_bounds({16, 225, 640, 210});
    control::editor_theme et;
    et.font_size = 13;
    et.sync_from_theme();
    editor.set_theme(et);

    // 滚动列表
    control::scroll_list list;
    list.set_bounds({16, 455, 640, 200});
    list.set_item_height(28);
    for (int i = 0; i < 20; i++) {
        control::list_item item;
        item.text = "List Item " + std::to_string(i + 1);
        item.subtitle = "item " + std::to_string(i + 1);
        item.enabled = (i % 5 != 0);
        list.add_item(item);
    }

    // 窗口大小变化回调
    auto resize_controls = [&](int w, int h) {
        main_panel.set_bounds({0, 0, w, h});
        card_panel.set_bounds({w - 320, 60, 300, 260});
    };

    int cur_w = adapter->get_width();
    int cur_h = adapter->get_height();
    resize_controls(cur_w, cur_h);

    print(MES::_inf, "Controls created. Keys: 1-4 select theme, T toggle, ESC quit.");

    // ============================================================
    // 主循环
    // ============================================================
    bool running = true;
    bool theme_changed = true;

    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_KEYDOWN) {
                int key = event.key.keysym.sym;
                if (key == SDLK_ESCAPE) {
                    running = false;
                } else if (key >= SDLK_1 && key <= SDLK_4) {
                    int idx = key - SDLK_1;
                    if (idx < static_cast<int>(kThemeNames.size())) {
                        s_theme_index = idx;
                        theme_manager::get().set_active(kThemeNames[idx]);
                        theme_changed = true;
                    }
                } else if (key == SDLK_t) {
                    theme_manager::get().toggle_light_dark();
                    theme_changed = true;
                }
            } else if (event.type == SDL_WINDOWEVENT) {
                if (event.window.event == SDL_WINDOWEVENT_RESIZED) {
                    cur_w = event.window.data1;
                    cur_h = event.window.data2;
                    resize_controls(cur_w, cur_h);
                }
            }
        }

        // 主题变更 → 同步编辑器
        if (theme_changed) {
            auto current = theme_manager::get().active().name;
            // 更新索引
            for (size_t i = 0; i < kThemeNames.size(); i++) {
                if (kThemeNames[i] == current) { s_theme_index = static_cast<int>(i); break; }
            }
            // 更新编辑器主题
            control::editor_theme new_et;
            new_et.font_size = 13;
            new_et.sync_from_theme();
            editor.set_theme(new_et);
            // 更新卡标题
            main_panel.set_title("Theme Demo - Keys: 1-4 select, T toggle  |  " + current);
            theme_changed = false;
            print(MES::_inf, std::string("Theme: ") + current);
        }

        // ===== 渲染 =====
        adapter->begin_frame();
        auto* renderer = ui_ctx->get_renderer();
        if (renderer) {
            // 绘制背景（使用主题背景色）
            renderer->draw_rect(rect(0, 0, cur_w, cur_h),
                theme_manager::get().palette().background, color::transparent(), 0);

            // 渲染所有控件
            main_panel.render(renderer);
            card_panel.render(renderer);

            headline_label.render(renderer);
            body_label.render(renderer);
            caption_label.render(renderer);

            btn_filled.render(renderer);
            btn_outlined.render(renderer);
            btn_text.render(renderer);

            editor.render(renderer);
            list.render(renderer);

            // 卡片内提示
            renderer->draw_text("This card uses\nelevation=2\nborder_radius=8",
                point(card_panel.get_bounds().x + 16, card_panel.get_bounds().y + 50),
                font_manager::instance().get_default_font(),
                theme_manager::get().palette().on_surface_variant);

            // 右下角主题状态
            auto& pal = theme_manager::get().palette();
            std::string status = "Theme: " + theme_manager::get().active().name
                               + " (1-4 switch, T toggle)";
            renderer->draw_text(status,
                point(16, cur_h - 30),
                font_manager::instance().get_default_font(13),
                pal.on_surface_variant);
        }
        adapter->end_frame();
        adapter->render_ui();

        SDL_Delay(1);
    }

    // ===== 清理 =====
    editor.set_text("");
    ui::font_manager::instance().clear();
    adapter->shutdown();

    print(MES::_inf, "Theme Demo closed.");
    return 0;
}
