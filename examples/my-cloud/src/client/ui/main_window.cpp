#include "main_window.h"
#include "UI/Window/core/ui_event.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/core/ui_renderer.h"
#include "UI/Window/window_manager.h"
#include "UI/Window/theme.h"
#include "message/api/message_api.h"
#include <SDL2/SDL.h>
#include <algorithm>

using namespace ui;

namespace mycloud {

static constexpr int SIDEBAR_ITEM_ID_ALL = 101;
static constexpr int SIDEBAR_ITEM_ID_IMAGE = 102;
static constexpr int SIDEBAR_ITEM_ID_VIDEO = 103;
static constexpr int SIDEBAR_ITEM_ID_DOC = 104;
static constexpr int SIDEBAR_ITEM_ID_MUSIC = 105;

static constexpr int HEADER_HEIGHT = 48;
static constexpr int TOOLBAR_HEIGHT = 44;
static constexpr int SIDEBAR_WIDTH = 200;
static constexpr int STATUS_HEIGHT = 28;

struct ToolbarBtn {
    std::string text;
    ui::rect bounds;
    bool enabled = true;
    std::function<void()> callback;
};

MainWindow::MainWindow() = default;
MainWindow::~MainWindow() { shutdown(); }

void MainWindow::set_title(const std::string& title) {
    title_ = title;
    if (lbl_title_) lbl_title_->set_text(title);
}

std::string MainWindow::get_title() const { return title_; }

bool MainWindow::initialize(const std::string& title) {
    title_ = title;
    ui_config cfg;
    cfg.title = title_;
    cfg.width = 1024;
    cfg.height = 720;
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

void MainWindow::init_scene_controls(ui::scene& s) {
    lbl_title_ = s.add_control<control::label>(title_);
    lbl_title_->set_bounds(rect(16, HEADER_HEIGHT / 2 - 10, 160, 24));
    lbl_title_->set_font_bold(true);
    lbl_path_ = s.add_control<control::label>("/");
    lbl_path_->set_bounds(rect(180, HEADER_HEIGHT / 2 - 10, 400, 24));

    sidebar_ = s.add_control<control::sidebar>("");
    sidebar_->set_show_tabs(false);
    sidebar_->set_show_search(false);
    sidebar_->set_resizable_right(true);

    control::sidebar_section sec;
    sec.title = "\xe5\xbf\xab\xe9\x80\x9f\xe8\xae\xbf\xe9\x97\xae";
    sec.id = 1;
    sec.expanded = true;
    sec.items.push_back({"\xe5\x85\xa8\xe9\x83\xa8\xe6\x96\x87\xe4\xbb\xb6", "", SIDEBAR_ITEM_ID_ALL});
    sec.items.push_back({"\xe5\x9b\xbe\xe7\x89\x87", "", SIDEBAR_ITEM_ID_IMAGE});
    sec.items.push_back({"\xe8\xa7\x86\xe9\xa2\x91", "", SIDEBAR_ITEM_ID_VIDEO});
    sec.items.push_back({"\xe6\x96\x87\xe6\xa1\xa3", "", SIDEBAR_ITEM_ID_DOC});
    sec.items.push_back({"\xe9\x9f\xb3\xe4\xb9\x90", "", SIDEBAR_ITEM_ID_MUSIC});
    sidebar_->add_section(sec);
    sidebar_->set_on_item_select([this](int id) { on_sidebar_select(id); });
    sidebar_->select_item(SIDEBAR_ITEM_ID_ALL);

    // FileListWidget 不加入 scene 控制列表（有兼容性问题）
    // 直接作为独立对象创建，在主循环中手动渲染
    file_list_ = new FileListWidget();
    file_list_->set_on_item_double_click([this](size_t idx, const FileMetadata* file) {
        on_file_double_click(idx, file);
    });
    file_list_->set_on_selection_changed([this](const std::set<size_t>& indices) {
        on_file_selection_changed(indices);
    });

    status_bar_ = s.add_control<control::status_bar>("");
    if (status_bar_) {
        control::status_section st;
        st.text = "\xe5\xb0\xb1\xe7\xbb\xaa";
        st.width = 300;
        status_bar_->add_section(st);
        control::status_section sc;
        sc.text = "0 \xe4\xb8\xaa\xe6\x96\x87\xe4\xbb\xb6";
        sc.width = 150;
        status_bar_->add_section(sc);
    }

    context_menu_ = s.add_control<control::context_menu>("");
    popup_mgr_ = &control::popup_manager::instance();

    calculate_layout();
}

void MainWindow::calculate_layout() {
    auto& wm = window_manager::get();
    if (wm.window_count() == 0) return;
    auto& ctx = wm.get_window(window_id_);
    int w = ctx.adapter() ? ctx.adapter()->get_width() : 1024;
    int h = ctx.adapter() ? ctx.adapter()->get_height() : 720;

    if (lbl_title_) lbl_title_->set_bounds(rect(16, HEADER_HEIGHT / 2 - 10, 160, 24));
    if (lbl_path_) lbl_path_->set_bounds(rect(180, HEADER_HEIGHT / 2 - 10, w - 200, 24));
    if (sidebar_) sidebar_->set_bounds(rect(0, HEADER_HEIGHT + TOOLBAR_HEIGHT, SIDEBAR_WIDTH,
        h - HEADER_HEIGHT - TOOLBAR_HEIGHT - STATUS_HEIGHT));
    if (file_list_) {
        int cw = w - SIDEBAR_WIDTH - 2;
        file_list_->set_bounds(rect(SIDEBAR_WIDTH + 1, HEADER_HEIGHT + TOOLBAR_HEIGHT + 1,
            cw, h - HEADER_HEIGHT - TOOLBAR_HEIGHT - STATUS_HEIGHT - 2));
        file_list_->set_column_widths(std::max(200, cw - 300), 100, 120);
    }
    if (status_bar_) status_bar_->set_bounds(rect(0, h - STATUS_HEIGHT, w, STATUS_HEIGHT));
}

void MainWindow::load_files(const std::string& path) {
    if (!api_client_ || !api_client_->is_connected()) {
        last_error_ = "\xe6\x9c\xaa\xe8\xbf\x9e\xe6\x8e\xa5\xe5\x88\xb0\xe6\x9c\x8d\xe5\x8a\xa1\xe5\x99\xa8";
        update_status_display();
        return;
    }
    is_loading_ = true;
    update_status_display();
    try {
        current_files_ = api_client_->list_files(path);
        if (file_list_) {
            file_list_->set_files(current_files_);
            file_list_->set_filter(current_filter_);
        }
    } catch (const std::exception& e) {
        last_error_ = std::string("\xe8\xaf\xb7\xe6\xb1\x82\xe5\xa4\xb1\xe8\xb4\xa5: ") + e.what();
        current_files_.clear();
        if (file_list_) file_list_->set_files(current_files_);
    } catch (...) {
        last_error_ = "\xe8\xaf\xb7\xe6\xb1\x82\xe5\xa4\xb1\xe8\xb4\xa5: \xe6\x9c\xaa\xe7\x9f\xa5\xe9\x94\x99\xe8\xaf\xaf";
        current_files_.clear();
        if (file_list_) file_list_->set_files(current_files_);
    }
    is_loading_ = false;
    update_path_display();
    update_status_display();
}

void MainWindow::navigate_to_directory(const std::string& path) {
    if (navigation_history_.empty() || navigation_history_[history_index_] != current_path_) {
        if (history_index_ < navigation_history_.size() - 1)
            navigation_history_.erase(navigation_history_.begin() + history_index_ + 1, navigation_history_.end());
        navigation_history_.push_back(current_path_);
        history_index_ = navigation_history_.size() - 1;
    }
    current_path_ = path;
    current_filter_ = FileListWidget::FileFilter::All;
    sidebar_->select_item(SIDEBAR_ITEM_ID_ALL);
    load_files(path);
}

void MainWindow::go_back() {
    if (current_path_ == "/") return;
    auto parent = current_path_;
    if (parent.back() == '/') parent.pop_back();
    auto slash = parent.find_last_of('/');
    parent = (slash != std::string::npos) ? parent.substr(0, slash) : "/";
    if (parent.empty()) parent = "/";
    navigate_to_directory(parent);
}

void MainWindow::refresh_current() { load_files(current_path_); }
void MainWindow::on_upload_click() { LOG_INFO("上传按钮点击"); }
void MainWindow::on_refresh_click() { refresh_current(); }
void MainWindow::on_new_folder_click() { show_new_folder_dialog(); }

void MainWindow::on_delete_click() {
    auto selected = file_list_->get_selected_files();
    if (!selected.empty()) show_delete_confirm(selected);
}

void MainWindow::on_download_click() {
    auto selected = file_list_->get_selected_files();
    for (const auto& f : selected) {
        if (f.type != FileType::DIRECTORY) { on_download_file(f); break; }
    }
}

void MainWindow::on_download_file(const FileMetadata& file) {
    if (!api_client_ || !api_client_->is_connected()) return;
    auto result = api_client_->download_file_to_path(file.path, file.name);
    last_error_ = result.success ?
        ("\xe4\xb8\x8b\xe8\xbd\xbd\xe6\x88\x90\xe5\x8a\x9f: " + file.name) :
        ("\xe4\xb8\x8b\xe8\xbd\xbd\xe5\xa4\xb1\xe8\xb4\xa5: " + file.name);
    update_status_display();
}

void MainWindow::on_delete_file(const FileMetadata& file) {
    if (!api_client_ || !api_client_->is_connected()) return;
    api_client_->delete_file(file.path);
    refresh_current();
}

void MainWindow::on_rename_file(const FileMetadata& file) { show_rename_dialog(file); }

void MainWindow::on_sidebar_select(int item_id) {
    switch (item_id) {
        case SIDEBAR_ITEM_ID_ALL:    current_filter_ = FileListWidget::FileFilter::All; break;
        case SIDEBAR_ITEM_ID_IMAGE:  current_filter_ = FileListWidget::FileFilter::Image; break;
        case SIDEBAR_ITEM_ID_VIDEO:  current_filter_ = FileListWidget::FileFilter::Video; break;
        case SIDEBAR_ITEM_ID_DOC:    current_filter_ = FileListWidget::FileFilter::Document; break;
        case SIDEBAR_ITEM_ID_MUSIC:  current_filter_ = FileListWidget::FileFilter::Music; break;
        default: return;
    }
    if (file_list_) file_list_->set_filter(current_filter_);
    update_status_display();
}

void MainWindow::on_file_double_click(size_t index, const FileMetadata* file) {
    if (!file) return;
    if (file->type == FileType::DIRECTORY) navigate_to_directory(file->path);
    else on_download_file(*file);
}

void MainWindow::on_file_selection_changed(const std::set<size_t>& indices) {
    selected_count_ = static_cast<int>(indices.size());
    update_status_display();
}

void MainWindow::on_file_right_click(size_t index, const FileMetadata* file, int screen_x, int screen_y) {
    if (!file || !context_menu_) return;
    context_menu_->clear_items();
    if (file->type != FileType::DIRECTORY) {
        context_menu_->add_item("\xe4\xb8\x8b\xe8\xbd\xbd", [this, file]() { on_download_file(*file); });
    }
    context_menu_->add_item("\xe9\x87\x8d\xe5\x91\xbd\xe5\x90\x8d", [this, file]() { on_rename_file(*file); });
    context_menu_->add_item("\xe5\x88\xa0\xe9\x99\xa4", [this, file]() { on_delete_file(*file); });
    context_menu_->show_at(screen_x, screen_y);
}

void MainWindow::update_path_display() {
    if (lbl_path_) lbl_path_->set_text(current_path_);
}

void MainWindow::update_status_display() {
    if (!status_bar_) return;
    bool has_err = !last_error_.empty();
    std::string text = is_loading_ ? "\xe5\x8a\xa0\xe8\xbd\xbd\xe4\xb8\xad..." :
        has_err ? last_error_ : "\xe5\xb0\xb1\xe7\xbb\xaa";
    status_bar_->set_section_text(0, text);
    int cnt = static_cast<int>(file_list_ ? file_list_->get_files().size() : 0);
    std::string ct = std::to_string(cnt) + " \xe4\xb8\xaa\xe6\x96\x87\xe4\xbb\xb6";
    if (selected_count_ > 0) ct += " (\xe5\xb7\xb2\xe9\x80\x89 " + std::to_string(selected_count_) + " \xe4\xb8\xaa)";
    status_bar_->set_section_text(1, ct);
}

void MainWindow::update_toolbar_state() {}

void MainWindow::show_new_folder_dialog() {
    if (!popup_mgr_) return;
    popup_mgr_->show_input("\xe6\x96\xb0\xe5\xbb\xba\xe6\x96\x87\xe4\xbb\xb6\xe5\xa4\xb9",
        "\xe8\xbe\x93\xe5\x85\xa5\xe6\x96\x87\xe4\xbb\xb6\xe5\xa4\xb9\xe5\x90\x8d\xe7\xa7\xb0",
        [this](const std::string& name) {
        if (name.empty()) return;
        std::string np = current_path_;
        if (np.back() != '/') np += '/';
        np += name;
        auto r = api_client_->create_directory(np);
        if (r.success) refresh_current();
        else { last_error_ = r.message; update_status_display(); }
    });
}

void MainWindow::show_delete_confirm(const std::vector<FileMetadata>& files) {
    if (!popup_mgr_) return;
    popup_mgr_->show_confirm("\xe5\x88\xa0\xe9\x99\xa4\xe7\xa1\xae\xe8\xae\xa4",
        "\xe7\xa1\xae\xe5\xae\x9a\xe5\x88\xa0\xe9\x99\xa4\xe9\x80\x89\xe4\xb8\xad\xe7\x9a\x84\xe6\x96\x87\xe4\xbb\xb6?",
        [this, files](bool ok) {
        if (!ok) return;
        for (const auto& f : files) api_client_->delete_file(f.path);
        refresh_current();
    });
}

void MainWindow::show_rename_dialog(const FileMetadata& file) {
    if (!popup_mgr_) return;
    popup_mgr_->show_input("\xe9\x87\x8d\xe5\x91\xbd\xe5\x90\x8d", file.name, [this, file](const std::string& nn) mutable {
        if (nn.empty() || nn == file.name) return;
        std::string np = file.path;
        auto pos = np.find_last_of('/');
        np = (pos != std::string::npos) ? np.substr(0, pos + 1) + nn : "/" + nn;
        auto r = api_client_->move_file(file.path, np);
        if (r.success) refresh_current();
        else { last_error_ = "\xe9\x87\x8d\xe5\x91\xbd\xe5\x90\x8d\xe5\xa4\xb1\xe8\xb4\xa5"; update_status_display(); }
    });
}

void MainWindow::run() {
    if (!initialized_) return;
    auto& wm = window_manager::get();
    auto& ctx = wm.get_window(window_id_);
    calculate_layout();

    // 全局事件监听
    ToolbarBtn btn_back, btn_upload, btn_mkdir, btn_refresh, btn_delete;
    btn_back.text = "<< \xe8\xbf\x94\xe5\x9b\x9e";
    btn_back.callback = [this]() { go_back(); };
    btn_upload.text = "\xe2\x86\x91 \xe4\xb8\x8a\xe4\xbc\xa0";
    btn_upload.callback = [this]() { on_upload_click(); };
    btn_mkdir.text = "+ \xe6\x96\xb0\xe5\xbb\xba";
    btn_mkdir.callback = [this]() { show_new_folder_dialog(); };
    btn_refresh.text = "\xe2\x86\xbb \xe5\x88\xb7\xe6\x96\xb0";
    btn_refresh.callback = [this]() { refresh_current(); };
    btn_delete.text = "\xe2\x9c\x97 \xe5\x88\xa0\xe9\x99\xa4";
    btn_delete.callback = [this]() { on_delete_click(); };

    wm.add_global_event_listener([&](window_id source, const ui_event& e) -> bool {
        if (e.type == ui_event_type::key_down) {
            auto* kd = e.key();
            if (kd && kd->key_code == static_cast<int>(ui_key_code::escape)) {
                if (context_menu_ && context_menu_->is_visible()) { context_menu_->hide(); return true; }
                if (popup_mgr_ && popup_mgr_->has_popup()) { popup_mgr_->close(); return true; }
                running_ = false;
                return true;
            }
            return false;
        }
        if (e.type == ui_event_type::mouse_button_down) {
            auto* m = e.mouse();
            if (!m) return false;
            int mx = m->x, my = m->y;

            // 传递鼠标事件到 FileListWidget（独立对象，不在 scene 中）
            if (file_list_) {
                ui_event fl_ev = e;
                if (file_list_->handle_event(fl_ev)) return true;
            }

            if (my >= HEADER_HEIGHT && my < HEADER_HEIGHT + TOOLBAR_HEIGHT) {
                auto hit = [&](ToolbarBtn& btn) -> bool {
                    return btn.enabled && btn.bounds.contains(mx, my) ? (btn.callback(), true) : false;
                };
                if (hit(btn_back) || hit(btn_upload) || hit(btn_mkdir) ||
                    hit(btn_refresh) || hit(btn_delete)) return true;
            }
            if (context_menu_ && context_menu_->is_visible()) {
                ui_event ctx_ev = e;
                context_menu_->handle_event(ctx_ev);
                return true;
            }
        }
        if (e.type == ui_event_type::mouse_wheel) {
            if (file_list_) {
                ui_event wl_ev = e;
                if (file_list_->handle_event(wl_ev)) return true;
            }
        }
        return false;
    });

    load_files(current_path_);
    LOG_INFO("进入主循环...");

    int prev_w = 0, prev_h = 0;

    while (running_) {
        wm.process_events();
        if (wm.window_count() == 0) break;
        wm.update(0.016f);

        auto* adapter = ctx.adapter();
        if (adapter && adapter->get_ui_context()) {
            int w = adapter->get_width();
            int h = adapter->get_height();
            if (w != prev_w || h != prev_h) {
                calculate_layout();
                prev_w = w; prev_h = h;
            }
            auto* renderer = adapter->get_ui_context()->get_renderer();
            if (!renderer) { SDL_Delay(16); continue; }

            adapter->begin_frame();
            ctx.get_scene().render(renderer);
            // 手动渲染 FileListWidget
            if (file_list_) {
                file_list_->render(renderer);
            }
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
        delete file_list_;
        file_list_ = nullptr;
        auto& wm = window_manager::get();
        if (wm.window_count() > 0) wm.close_window(window_id_);
        initialized_ = false;
        running_ = false;
    }
}

void MainWindow::set_api_client(std::shared_ptr<ApiClient> client) {
    api_client_ = client;
}

} // namespace mycloud
