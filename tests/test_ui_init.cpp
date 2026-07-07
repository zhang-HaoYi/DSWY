#define WIN32_LEAN_AND_MEAN
#include <cassert>
#include <iostream>
#include "UI/Window/core/ui_types.h"
#include "UI/Window/window_id.h"
#include "UI/Window/window_context.h"
#include "UI/Window/window_manager.h"
#include "UI/Window/scene.h"
#include "UI/Window/theme.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/sidebar.h"
#include "UI/Window/control/model/toolbar.h"
#include "UI/Window/control/model/popup.h"
#include "UI/Window/control/model/context_menu.h"
#include "message/api/message_api.h"
#include <SDL2/SDL.h>

using namespace ui;

int main(int argc, char* argv[]) {
    MES::set_log_enable(true);

    // 步骤1: 创建窗口
    LOG_INFO("步骤1: 创建窗口");
    ui_config cfg;
    cfg.title = "my-cloud UI 初始化测试";
    cfg.width = 1024;
    cfg.height = 720;
    cfg.vsync = true;
    cfg.custom_titlebar = true;
    cfg.borderless = true;

    auto& wm = window_manager::get();
    window_id wid = wm.create_window(cfg);
    assert(wid.is_valid());
    LOG_INFO("窗口创建成功");

    theme_manager::get().init();
    theme_manager::get().set_fluent_light();

    auto& ctx = wm.get_window(wid);
    auto& scene = ctx.get_scene();
    scene.on_enter();
    LOG_INFO("场景已激活");

    // 步骤2: 添加 label 控件
    LOG_INFO("步骤2: 添加 label");
    auto* lbl1 = scene.add_control<control::label>("测试标题");
    assert(lbl1 != nullptr);
    lbl1->set_bounds(rect(16, 14, 160, 24));
    LOG_INFO("label 创建成功");

    auto* lbl2 = scene.add_control<control::label>("/");
    assert(lbl2 != nullptr);
    lbl2->set_bounds(rect(180, 14, 400, 24));
    LOG_INFO("label2 创建成功");

    // 步骤3: 添加 sidebar
    LOG_INFO("步骤3: 添加 sidebar");
    auto* sb = scene.add_control<control::sidebar>("");
    assert(sb != nullptr);
    sb->set_show_tabs(false);
    sb->set_show_search(false);
    control::sidebar_section sec;
    sec.title = "快速访问";
    sec.id = 1;
    sec.expanded = true;
    sec.items.push_back({"全部文件", "", 101});
    sb->add_section(sec);
    LOG_INFO("sidebar 创建成功");

    // 步骤4: 添加 status_bar
    LOG_INFO("步骤4: 添加 status_bar");
    auto* st = scene.add_control<control::status_bar>("");
    assert(st != nullptr);
    control::status_section ss;
    ss.text = "就绪";
    ss.width = 300;
    st->add_section(ss);
    LOG_INFO("status_bar 创建成功");

    // 步骤5: 添加 context_menu
    LOG_INFO("步骤5: 添加 context_menu");
    auto* cm = scene.add_control<control::context_menu>("");
    assert(cm != nullptr);
    LOG_INFO("context_menu 创建成功");

    // 步骤6: 访问 popup_manager
    LOG_INFO("步骤6: 访问 popup_manager");
    auto& pm = control::popup_manager::instance();
    (void)pm;
    LOG_INFO("popup_manager 访问成功");

    LOG_INFO("=== 所有控件初始化成功 ===");

    // 运行几帧
    LOG_INFO("进入主循环 (2秒)");
    bool running = true;
    int frames = 0;
    while (running && frames < 120) {
        wm.process_events();
        if (wm.window_count() == 0) break;
        wm.update(0.016f);

        auto* adapter = ctx.adapter();
        if (adapter && adapter->get_ui_context()) {
            auto* renderer = adapter->get_ui_context()->get_renderer();
            if (renderer) {
                adapter->begin_frame();
                scene.render(renderer);
                adapter->end_frame();
                adapter->render_ui();
            }
        } else {
            wm.render_all();
        }
        frames++;
        SDL_Delay(16);
    }

    LOG_INFO("测试完成，渲染 {} 帧", frames);
    return 0;
}
