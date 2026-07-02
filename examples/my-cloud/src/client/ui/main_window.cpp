#include "main_window.h"
#include "UI/Window/core/ui_event.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/core/ui_renderer.h"
#include "UI/Window/window_manager.h"
#include "UI/Window/theme.h"
#include "message/api/message_api.h"
#include <SDL2/SDL.h>

using namespace ui;

static constexpr int TITLEBAR_H = 32;
static constexpr int TOOLBAR_Y = TITLEBAR_H + 8;
static constexpr int CONTENT_Y = TITLEBAR_H + 48;

namespace mycloud {

MainWindow::MainWindow() = default;

MainWindow::~MainWindow() {
    shutdown();
}

bool MainWindow::initialize(const std::string& title) {
    title_ = title;

    ui_config cfg;
    cfg.title = title_;
    cfg.width = 1024;
    cfg.height = 680;
    cfg.vsync = true;
    cfg.custom_titlebar = true;
    cfg.borderless = true;

    auto& wm = window_manager::get();
    window_id_ = wm.create_window(cfg);
    if (!window_id_.is_valid()) {
        LOG_ERROR("窗口创建失败");
        return false;
    }

    theme_manager::get().init();
    theme_manager::get().set_fluent_light();

    auto& ctx = wm.get_window(window_id_);
    auto& scene = ctx.get_scene();
    scene.on_enter();
    init_scene_controls(scene);

    initialized_ = true;
    running_ = true;
    LOG_INFO("主窗口初始化完成: {}", title_);
    return true;
}

void MainWindow::init_scene_controls(scene& s) {
    lbl_title_ = s.add_control<control::label>("my-cloud 私有云");
    lbl_title_->set_bounds(rect(20, TITLEBAR_H + 4, 300, 28));
    lbl_title_->set_font_bold(true);

    lbl_path_ = s.add_control<control::label>("/");
    lbl_path_->set_bounds(rect(200, TOOLBAR_Y + 4, 600, 24));

    btn_back_ = s.add_control<control::button>("< 返回上级");
    btn_back_->set_bounds(rect(20, TOOLBAR_Y, 100, 28));

    btn_upload_ = s.add_control<control::button>("上传文件");
    btn_upload_->set_bounds(rect(130, TOOLBAR_Y, 80, 28));

    btn_refresh_ = s.add_control<control::button>("刷新");
    btn_refresh_->set_bounds(rect(820, TOOLBAR_Y, 60, 28));

    sidebar_ = s.add_control<control::sidebar>("");
    sidebar_->set_bounds(rect(10, CONTENT_Y, 180, 540));
    sidebar_->set_show_tabs(false);
    sidebar_->set_show_search(false);

    control::sidebar_section sec;
    sec.title = "快速访问";
    sec.id = 1;
    sec.expanded = true;
    sec.items.push_back({"全部文件", "", 101});
    sec.items.push_back({"图片", "", 102});
    sec.items.push_back({"视频", "", 103});
    sec.items.push_back({"文档", "", 104});
    sec.items.push_back({"音乐", "", 105});
    sidebar_->add_section(sec);

    lbl_status_ = s.add_control<control::label>("就绪");
    lbl_status_->set_bounds(rect(20, 655, 800, 20));
}

void MainWindow::update_file_list(const std::string& path) {
    current_path_ = path;
    if (lbl_path_) lbl_path_->set_text(path);

    if (!api_client_ || !api_client_->is_connected()) {
        if (lbl_status_) lbl_status_->set_text("未连接到服务器");
        return;
    }

    auto files = api_client_->list_files(path);
    LOG_INFO("列出目录: {} ({} 项)", path, files.size());
}

void MainWindow::run() {
    if (!initialized_) return;

    auto& wm = window_manager::get();
    auto& ctx = wm.get_window(window_id_);

    wm.add_global_event_listener([this](window_id source, const ui_event& e) -> bool {
        if (e.type == ui_event_type::key_down) {
            if (auto* kd = e.key()) {
                if (kd->key_code == static_cast<int>(ui_key_code::escape)) {
                    running_ = false;
                    return true;
                }
            }
        }
        return false;
    });

    update_file_list(current_path_);
    LOG_INFO("进入主循环...");

    while (running_) {
        wm.process_events();
        if (wm.window_count() == 0) break;

        wm.update(0.016f);

        auto* adapter = ctx.adapter();
        if (adapter && adapter->get_ui_context()) {
            auto* renderer = adapter->get_ui_context()->get_renderer();
            adapter->begin_frame();
            ctx.get_scene().render(renderer);
            adapter->end_frame();
            adapter->render_ui();
        } else {
            wm.render_all();
        }

        SDL_Delay(16);
    }

    LOG_INFO("主循环退出");
}

void MainWindow::shutdown() {
    if (initialized_) {
        auto& wm = window_manager::get();
        if (wm.window_count() > 0) {
            wm.close_window(window_id_);
        }
        initialized_ = false;
        running_ = false;
        LOG_INFO("窗口已关闭");
    }
}

void MainWindow::set_api_client(std::shared_ptr<ApiClient> client) {
    api_client_ = client;
    LOG_INFO("API客户端已设置");
}

} // namespace mycloud