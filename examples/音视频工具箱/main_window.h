/**
 * @file main_window.h
 * @brief 音视频工具箱主窗口 - 基于 Window UI 库
 * 
 * 布局：
 * - 左侧：任务入口面板（转换、下载等）
 * - 右侧：任务列表面板（进度展示）
 * - 顶部：工具栏（开始、暂停、删除等）
 * - 底部：状态栏
 */

#pragma once

#include <string>
#include <vector>
#include <memory>
#include <functional>

#include "task_manager.h"
#include "config_manager.h"

#include "../../include/UI/Window/core/ui_core.h"
#include "../../include/UI/Window/control/model/button.h"
#include "../../include/UI/Window/control/model/label.h"
#include "../../include/UI/Window/control/model/panel.h"
#include "../../include/UI/Window/control/model/toolbar.h"
#include "../../include/UI/Window/control/model/scroll_list.h"
#include "../../include/UI/Window/control/model/layout.h"
#include "../../include/UI/Window/backend/sdl2/sdl2_backend.h"

namespace av {

/**
 * @brief 任务项控件 - 显示单个任务状态
 */
class TaskItemControl : public ui::control::control_base {
public:
    TaskItemControl(std::shared_ptr<Task> task);
    
    ui::control_type get_type() const override {
        return ui::control_type::custom;
    }
    
    void render(ui::ui_renderer* renderer) override;
    void update_from_task();
    
private:
    std::shared_ptr<Task> task_;
    ui::color bg_color_ = ui::color::from_hex(0x2D2D2D);
    ui::color progress_color_ = ui::color::from_hex(0x2196F3);
};

/**
 * @brief 主窗口类
 */
class MainWindow {
public:
    MainWindow();
    ~MainWindow();
    
    // 初始化和运行
    bool initialize();
    void run();
    void shutdown();
    
    // UI 更新
    void refresh_task_list();
    void update_status(const std::string& status);
    void show_message(const std::string& message, bool is_error = false);
    
private:
    // 创建 UI 组件
    void create_layout();
    void create_toolbar();
    void create_left_panel();
    void create_right_panel();
    void create_status_bar();
    
    // 事件处理
    void setup_event_handlers();
    void on_convert_click();
    void on_extract_click();
    void on_compress_click();
    void on_download_click();
    void on_pause_all_click();
    void on_resume_all_click();
    void on_clear_completed_click();
    
    // 渲染
    void render();
    void render_task_list();
    
    // UI 上下文
    std::unique_ptr<ui::ui_context> context_;
    ui::ui_renderer* renderer_ = nullptr;
    
    // 控件
    std::unique_ptr<ui::control::panel> main_panel_;
    std::unique_ptr<ui::control::panel> left_panel_;
    std::unique_ptr<ui::control::panel> right_panel_;
    std::unique_ptr<ui::control::toolbar> toolbar_;
    std::unique_ptr<ui::control::panel> status_bar_;
    
    // 按钮
    std::unique_ptr<ui::control::button> btn_convert_;
    std::unique_ptr<ui::control::button> btn_extract_;
    std::unique_ptr<ui::control::button> btn_compress_;
    std::unique_ptr<ui::control::button> btn_download_;
    std::unique_ptr<ui::control::button> btn_pause_all_;
    std::unique_ptr<ui::control::button> btn_resume_all_;
    std::unique_ptr<ui::control::button> btn_clear_;
    
    // 标签
    std::unique_ptr<ui::control::label> lbl_title_;
    std::unique_ptr<ui::control::label> lbl_status_;
    std::unique_ptr<ui::control::label> lbl_message_;
    
    // 任务列表
    std::vector<std::unique_ptr<TaskItemControl>> task_items_;
    
    // 状态
    std::string current_status_;
    std::string message_;
    bool message_is_error_ = false;
    bool running_ = false;
    
    // 布局常量
    static constexpr int WINDOW_WIDTH = 1024;
    static constexpr int WINDOW_HEIGHT = 768;
    static constexpr int LEFT_PANEL_WIDTH = 280;
    static constexpr int TOOLBAR_HEIGHT = 50;
    static constexpr int STATUS_BAR_HEIGHT = 30;
};

} // namespace av
