#pragma once

#include <string>
#include <memory>
#include <vector>
#include <functional>
#include <set>
#include "client/network/api_client.h"
#include "UI/Window/core/ui_types.h"
#include "UI/Window/window_id.h"
#include "UI/Window/window_context.h"
#include "UI/Window/scene.h"
#include "UI/Window/control/base.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/sidebar.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/toolbar.h"
#include "UI/Window/control/model/popup.h"
#include "UI/Window/control/model/context_menu.h"
#include "client/ui/file_list_widget.h"

namespace mycloud {

class MainWindow {
public:
    MainWindow();
    ~MainWindow();

    bool initialize(const std::string& title);
    void run();
    void shutdown();

    void set_api_client(std::shared_ptr<ApiClient> client);

    void set_title(const std::string& title);
    std::string get_title() const;

    bool is_running() const { return running_; }

private:
    void init_scene_controls(ui::scene& s);

    void load_files(const std::string& path);
    void navigate_to_directory(const std::string& path);
    void go_back();
    void refresh_current();

    void on_upload_click();
    void on_new_folder_click();
    void on_refresh_click();
    void on_delete_click();
    void on_download_click();
    void on_download_file(const FileMetadata& file);
    void on_delete_file(const FileMetadata& file);
    void on_rename_file(const FileMetadata& file);

    void on_sidebar_select(int item_id);
    void on_file_double_click(size_t index, const FileMetadata* file);
    void on_file_selection_changed(const std::set<size_t>& indices);
    void on_file_right_click(size_t index, const FileMetadata* file, int screen_x, int screen_y);

    void update_path_display();
    void update_status_display();
    void update_toolbar_state();
    void calculate_layout();

    void show_new_folder_dialog();
    void show_delete_confirm(const std::vector<FileMetadata>& files);
    void show_rename_dialog(const FileMetadata& file);

    std::string title_;
    std::shared_ptr<ApiClient> api_client_;
    std::string current_path_ = "/";
    std::string last_error_;

    ui::window_id window_id_;
    bool initialized_ = false;
    bool running_ = false;

    ui::control::label* lbl_title_ = nullptr;
    ui::control::label* lbl_path_ = nullptr;
    ui::control::sidebar* sidebar_ = nullptr;
    FileListWidget* file_list_ = nullptr;
    ui::control::status_bar* status_bar_ = nullptr;

    std::vector<std::string> navigation_history_;
    size_t history_index_ = 0;
    std::vector<FileMetadata> current_files_;
    FileListWidget::FileFilter current_filter_ = FileListWidget::FileFilter::All;
    bool is_loading_ = false;
    int selected_count_ = 0;

    ui::control::context_menu* context_menu_ = nullptr;
    ui::control::popup_manager* popup_mgr_ = nullptr;
};

} // namespace mycloud
