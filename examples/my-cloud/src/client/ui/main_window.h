#pragma once

#include <string>
#include <memory>
#include "client/network/api_client.h"
#include "UI/Window/core/ui_types.h"
#include "UI/Window/window_id.h"
#include "UI/Window/window_context.h"
#include "UI/Window/scene.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/sidebar.h"

namespace mycloud {

class MainWindow {
public:
    MainWindow();
    ~MainWindow();

    bool initialize(const std::string& title);
    void run();
    void shutdown();

    void set_api_client(std::shared_ptr<ApiClient> client);

    bool is_running() const { return running_; }

private:
    void init_scene_controls(ui::scene& s);
    void update_file_list(const std::string& path);

    std::string title_;
    std::shared_ptr<ApiClient> api_client_;
    std::string current_path_ = "/";

    ui::window_id window_id_;
    bool initialized_ = false;
    bool running_ = false;

    ui::control::label* lbl_title_ = nullptr;
    ui::control::label* lbl_path_ = nullptr;
    ui::control::label* lbl_status_ = nullptr;
    ui::control::button* btn_back_ = nullptr;
    ui::control::button* btn_upload_ = nullptr;
    ui::control::button* btn_refresh_ = nullptr;
    ui::control::sidebar* sidebar_ = nullptr;
};

} // namespace mycloud