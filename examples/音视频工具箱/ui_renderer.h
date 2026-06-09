/**
 * @file ui_renderer.h
 * @brief 极简风格 UI 渲染器
 * 
 * 布局：
 * - 左侧：任务入口（转换、下载等）
 * - 右侧：任务列表（进度展示）
 * - 顶部：工具栏（开始、暂停、删除等）
 */

#pragma once

#include <string>
#include <vector>
#include <memory>
#include <functional>

#include "task_manager.h"
#include "../../include/message/print.hpp"
#include "../../include/message/ansi.hpp"
#include "../../include/message/console.hpp"

namespace av {

/**
 * @brief UI 颜色主题
 */
struct UITheme {
    std::string primary = std::string(ansi::cyan);
    std::string secondary = std::string(ansi::yellow);
    std::string success = std::string(ansi::green);
    std::string error = std::string(ansi::red);
    std::string warning = std::string(ansi::yellow);
    std::string muted = std::string(ansi::reset);
    std::string highlight = std::string(ansi::magenta);
};

/**
 * @brief 菜单项
 */
struct MenuItem {
    std::string key;
    std::string label;
    std::string description;
    std::function<void()> action;
    bool enabled = true;
};

/**
 * @brief UI 渲染器
 */
class UIRenderer {
public:
    UIRenderer();
    ~UIRenderer() = default;

    // 初始化
    void init();

    // 渲染主界面
    void render();

    // 渲染组件
    void render_header();
    void render_menu();
    void render_task_list();
    void render_status_bar();
    void render_help();

    // 交互
    void handle_input();
    void run_interactive();

    // 菜单管理
    void add_menu_item(const MenuItem& item);
    void set_menu_items(const std::vector<MenuItem>& items);

    // 状态更新
    void set_status(const std::string& status);
    void show_message(const std::string& message, bool is_error = false);

    // 刷新
    void refresh();
    void clear_screen();

    // 获取输入
    std::string prompt(const std::string& label);
    int select(const std::string& label, const std::vector<std::string>& options);

private:
    void draw_box(int x, int y, int width, int height, const std::string& title = "");
    void draw_progress_bar(int x, int y, int width, double percent, const std::string& label);
    void draw_task_item(const std::shared_ptr<Task>& task, int y);
    std::string format_task_status(TaskStatus status);
    std::string format_task_type(TaskType type);
    std::string format_time(std::chrono::system_clock::time_point time);
    std::string format_duration(double seconds);

    UITheme theme_;
    std::vector<MenuItem> menu_items_;
    std::string current_status_;
    std::string message_;
    bool message_is_error_ = false;
    int selected_menu_index_ = 0;
    int selected_task_index_ = 0;
    int max_visible_tasks_ = 10;
    bool running_ = false;
};

/**
 * @brief 创建主菜单项
 */
std::vector<MenuItem> create_main_menu();

} // namespace av
