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

// ============================================================================
// 颜色主题 - 白色背景
// ============================================================================
struct UITheme {
    // 背景
    static constexpr uint32_t BG_MAIN = 0xFFFFFF;           // 主背景白色
    static constexpr uint32_t BG_PANEL = 0xF5F5F5;          // 面板背景浅灰
    static constexpr uint32_t BG_TOOLBAR = 0xE3F2FD;        // 工具栏浅蓝
    static constexpr uint32_t BG_STATUS = 0xECECEC;         // 状态栏浅灰
    static constexpr uint32_t BG_TASK_ITEM = 0xFAFAFA;      // 任务项背景
    
    // 分隔线
    static constexpr uint32_t SEPARATOR = 0xBDBDBD;         // 分隔线灰色
    static constexpr uint32_t BORDER = 0x9E9E9E;            // 边框灰色
    
    // 文字
    static constexpr uint32_t TEXT_PRIMARY = 0x212121;      // 主文字深灰
    static constexpr uint32_t TEXT_SECONDARY = 0x757575;    // 次要文字灰色
    static constexpr uint32_t TEXT_HINT = 0x9E9E9E;         // 提示文字浅灰
    
    // 按钮
    static constexpr uint32_t BTN_CONVERT = 0x2196F3;       // 转换按钮蓝色
    static constexpr uint32_t BTN_EXTRACT = 0x4CAF50;       // 提取按钮绿色
    static constexpr uint32_t BTN_COMPRESS = 0xFF9800;      // 压缩按钮橙色
    static constexpr uint32_t BTN_DOWNLOAD = 0x9C27B0;      // 下载按钮紫色
    static constexpr uint32_t BTN_CONTROL = 0x607D8B;       // 控制按钮灰蓝
    static constexpr uint32_t BTN_DANGER = 0xF44336;        // 危险按钮红色
    
    // 进度条
    static constexpr uint32_t PROGRESS_BG = 0xE0E0E0;       // 进度条背景
    static constexpr uint32_t PROGRESS_FILL = 0x2196F3;     // 进度条填充
};

// ============================================================================
// 二级UI - 对话框基类
// ============================================================================
class Dialog {
public:
    Dialog(const std::string& title, int width, int height);
    virtual ~Dialog() = default;
    
    void show() { visible_ = true; }
    void hide() { visible_ = false; }
    bool is_visible() const { return visible_; }
    
    void set_position(int x, int y) { x_ = x; y_ = y; }
    
    virtual void render(ui::ui_renderer* renderer) = 0;
    virtual bool handle_mouse_down(int mx, int my) = 0;
    virtual bool handle_mouse_up(int mx, int my) = 0;
    
protected:
    std::string title_;
    int x_ = 0, y_ = 0;
    int width_, height_;
    bool visible_ = false;
};

// ============================================================================
// 转换对话框
// ============================================================================
class ConvertDialog : public Dialog {
public:
    ConvertDialog();
    
    void render(ui::ui_renderer* renderer) override;
    bool handle_mouse_down(int mx, int my) override;
    bool handle_mouse_up(int mx, int my) override;
    
    // 获取用户输入
    std::string get_input_path() const { return input_path_; }
    std::string get_output_path() const { return output_path_; }
    
    // 设置回调
    void set_on_confirm(std::function<void(const std::string&, const std::string&)> cb) {
        on_confirm_ = std::move(cb);
    }
    
private:
    std::string input_path_;
    std::string output_path_;
    std::function<void(const std::string&, const std::string&)> on_confirm_;
    
    // 按钮
    ui::rect btn_browse_input_;
    ui::rect btn_browse_output_;
    ui::rect btn_confirm_;
    ui::rect btn_cancel_;
    
    // 输入框
    ui::rect input_box_;
    ui::rect output_box_;
};

// ============================================================================
// 下载对话框
// ============================================================================
class DownloadDialog : public Dialog {
public:
    DownloadDialog();
    
    void render(ui::ui_renderer* renderer) override;
    bool handle_mouse_down(int mx, int my) override;
    bool handle_mouse_up(int mx, int my) override;
    
    void set_on_confirm(std::function<void(const std::string&, const std::string&)> cb) {
        on_confirm_ = std::move(cb);
    }
    
private:
    std::string url_;
    std::string output_dir_;
    std::function<void(const std::string&, const std::string&)> on_confirm_;
    
    ui::rect url_box_;
    ui::rect btn_confirm_;
    ui::rect btn_cancel_;
};

// ============================================================================
// 任务项控件
// ============================================================================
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
};

// ============================================================================
// 主窗口类
// ============================================================================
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
    
    // 布局常量（public 供对话框使用）
    static constexpr int WINDOW_WIDTH = 1024;
    static constexpr int WINDOW_HEIGHT = 768;
    static constexpr int LEFT_PANEL_WIDTH = 280;
    static constexpr int TOOLBAR_HEIGHT = 50;
    static constexpr int STATUS_BAR_HEIGHT = 30;
    
private:
    // 创建 UI 组件
    void create_layout();
    void setup_event_handlers();
    
    // 事件处理
    void on_convert_click();
    void on_extract_click();
    void on_compress_click();
    void on_download_click();
    void on_pause_all_click();
    void on_resume_all_click();
    void on_clear_completed_click();
    
    // 渲染 - 主函数统一绘制
    void render();
    void render_toolbar();
    void render_left_panel();
    void render_right_panel();
    void render_status_bar();
    void render_separators();       // 渲染分隔线
    void render_dialogs();          // 渲染对话框
    
    // 绘制辅助函数
    void draw_button(ui::ui_renderer* renderer, const ui::rect& bounds, 
                     const std::string& text, uint32_t color, bool hovered = false);
    void draw_separator(ui::ui_renderer* renderer, int x1, int y1, int x2, int y2);
    void draw_box(ui::ui_renderer* renderer, const ui::rect& bounds, 
                  const std::string& text, bool focused = false);
    
    // UI 上下文
    std::unique_ptr<ui::ui_context> context_;
    ui::ui_renderer* renderer_ = nullptr;
    
    // 按钮区域（用于点击检测）
    ui::rect btn_convert_bounds_;
    ui::rect btn_extract_bounds_;
    ui::rect btn_compress_bounds_;
    ui::rect btn_download_bounds_;
    ui::rect btn_pause_all_bounds_;
    ui::rect btn_resume_all_bounds_;
    ui::rect btn_clear_bounds_;
    
    // 按钮悬停状态
    bool btn_convert_hovered_ = false;
    bool btn_extract_hovered_ = false;
    bool btn_compress_hovered_ = false;
    bool btn_download_hovered_ = false;
    bool btn_pause_all_hovered_ = false;
    bool btn_resume_all_hovered_ = false;
    bool btn_clear_hovered_ = false;
    
    // 二级对话框
    std::unique_ptr<ConvertDialog> convert_dialog_;
    std::unique_ptr<DownloadDialog> download_dialog_;
    
    // 任务列表
    std::vector<std::unique_ptr<TaskItemControl>> task_items_;
    
    // 字体
    ui::ui_font* default_font_ = nullptr;
    ui::ui_font* small_font_ = nullptr;
    ui::ui_font* title_font_ = nullptr;
    
    // 状态
    std::string current_status_ = "就绪";
    std::string message_;
    bool message_is_error_ = false;
    bool running_ = false;
};

} // namespace av
