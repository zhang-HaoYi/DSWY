#pragma once

/**
 * @file terminal_ui.h
 * @brief 终端UI库标准入口
 * 
 * 提供统一的终端UI库入口点，包含初始化、工具函数和便捷接口
 * 该库以画布为核心，不支持鼠标输入功能
 */

#include "types.h"
#include "color.h"
#include "canvas.h"
#include "primitives.h"
#include "i18n.h"
#include "../../message/print.hpp"
#include "../../message/ansi.hpp"
#include "../../message/console.hpp"
#include <iostream>
#include <string>
#include <functional>

namespace ui {
namespace terminal {

/**
 * @brief 终端UI配置
 */
struct terminal_config {
    bool enable_utf8 = true;
    bool enable_ansi_colors = true;
    bool hide_cursor_during_render = true;
    bool clear_screen_on_init = false;
    terminal_color default_background = terminal_color::default_color();
    terminal_color default_foreground = terminal_color::default_color();
};

/**
 * @brief 终端UI管理器
 * 
 * 提供终端UI库的初始化、配置和全局功能
 */
class terminal_ui_manager {
public:
    static terminal_ui_manager& instance() {
        static terminal_ui_manager inst;
        return inst;
    }

    void initialize(const terminal_config& config = terminal_config{}) {
        config_ = config;

        if (config_.enable_utf8) {
            MES::get_console().set_console_utf8();
        }

        if (config_.clear_screen_on_init) {
            clear_screen();
        }

        initialized_ = true;
        log(MES::_inf, "终端UI库初始化完成");
    }

    void shutdown() {
        if (initialized_) {
            std::cout << ansi::reset;
            std::cout << ansi::cursor_show;
            initialized_ = false;
            log(MES::_inf, "终端UI库已关闭");
        }
    }

    [[nodiscard]] bool is_initialized() const { return initialized_; }
    [[nodiscard]] const terminal_config& config() const { return config_; }

    void clear_screen() {
        std::cout << ansi::clear_screen;
        std::cout << ansi::cursor_home;
    }

    void hide_cursor() {
        std::cout << ansi::cursor_hide;
    }

    void show_cursor() {
        std::cout << ansi::cursor_show;
    }

    void set_cursor_position(int x, int y) {
        std::cout << ansi::cursor_position(y + 1, x + 1);
    }

    void set_cursor_position(const point& pos) {
        set_cursor_position(pos.x, pos.y);
    }

    void save_cursor() {
        std::cout << ansi::cursor_save;
    }

    void restore_cursor() {
        std::cout << ansi::cursor_restore;
    }

    void set_color(const terminal_color& fg, const terminal_color& bg = terminal_color::default_color()) {
        std::cout << fg.to_foreground_ansi();
        if (bg.mode() != color_mode::default_mode) {
            std::cout << bg.to_background_ansi();
        }
    }

    void reset_color() {
        std::cout << ansi::reset;
    }

    void print_at(int x, int y, std::string_view text,
                  const terminal_color& fg = terminal_color::default_color(),
                  const terminal_color& bg = terminal_color::default_color()) {
        save_cursor();
        set_cursor_position(x, y);
        set_color(fg, bg);
        std::cout << text;
        reset_color();
        restore_cursor();
    }

    [[nodiscard]] point get_cursor_position() const {
        return cursor_pos_;
    }

    canvas create_canvas(int width, int height) {
        return canvas(width, height);
    }

    canvas create_canvas(const size& sz) {
        return canvas(sz);
    }

    canvas create_full_screen_canvas() {
        return canvas(get_terminal_width(), get_terminal_height());
    }

    [[nodiscard]] int get_terminal_width() const {
        return terminal_width_;
    }

    [[nodiscard]] int get_terminal_height() const {
        return terminal_height_;
    }

    [[nodiscard]] size get_terminal_size() const {
        return size{terminal_width_, terminal_height_};
    }

    void update_terminal_size(int width, int height) {
        terminal_width_ = width;
        terminal_height_ = height;
    }

private:
    terminal_ui_manager() = default;
    ~terminal_ui_manager() {
        shutdown();
    }

    terminal_ui_manager(const terminal_ui_manager&) = delete;
    terminal_ui_manager& operator=(const terminal_ui_manager&) = delete;

    bool initialized_ = false;
    terminal_config config_;
    point cursor_pos_{0, 0};
    int terminal_width_ = 80;
    int terminal_height_ = 24;

    void log(MES::print_type type, const std::string& message) {
        print(type, "[TerminalUI] " + message);
    }
};

inline terminal_ui_manager& ui_manager = terminal_ui_manager::instance();

/**
 * @brief 初始化终端UI库
 */
inline void initialize(const terminal_config& config = terminal_config{}) {
    ui_manager.initialize(config);
}

/**
 * @brief 关闭终端UI库
 */
inline void shutdown() {
    ui_manager.shutdown();
}

/**
 * @brief 检查是否已初始化
 */
[[nodiscard]] inline bool is_initialized() {
    return ui_manager.is_initialized();
}

/**
 * @brief 清屏
 */
inline void clear_screen() {
    ui_manager.clear_screen();
}

/**
 * @brief 隐藏光标
 */
inline void hide_cursor() {
    ui_manager.hide_cursor();
}

/**
 * @brief 显示光标
 */
inline void show_cursor() {
    ui_manager.show_cursor();
}

/**
 * @brief 设置光标位置
 */
inline void set_cursor_position(int x, int y) {
    ui_manager.set_cursor_position(x, y);
}

/**
 * @brief 设置光标位置
 */
inline void set_cursor_position(const point& pos) {
    ui_manager.set_cursor_position(pos);
}

/**
 * @brief 保存光标位置
 */
inline void save_cursor() {
    ui_manager.save_cursor();
}

/**
 * @brief 恢复光标位置
 */
inline void restore_cursor() {
    ui_manager.restore_cursor();
}

/**
 * @brief 设置颜色
 */
inline void set_color(const terminal_color& fg, 
                      const terminal_color& bg = terminal_color::default_color()) {
    ui_manager.set_color(fg, bg);
}

/**
 * @brief 重置颜色
 */
inline void reset_color() {
    ui_manager.reset_color();
}

/**
 * @brief 在指定位置打印文本
 */
inline void print_at(int x, int y, std::string_view text,
                     const terminal_color& fg = terminal_color::default_color(),
                     const terminal_color& bg = terminal_color::default_color()) {
    ui_manager.print_at(x, y, text, fg, bg);
}

/**
 * @brief 创建画布
 */
inline canvas create_canvas(int width, int height) {
    return ui_manager.create_canvas(width, height);
}

/**
 * @brief 创建画布
 */
inline canvas create_canvas(const size& sz) {
    return ui_manager.create_canvas(sz);
}

/**
 * @brief 创建全屏画布
 */
inline canvas create_full_screen_canvas() {
    return ui_manager.create_full_screen_canvas();
}

/**
 * @brief 获取终端宽度
 */
[[nodiscard]] inline int get_terminal_width() {
    return ui_manager.get_terminal_width();
}

/**
 * @brief 获取终端高度
 */
[[nodiscard]] inline int get_terminal_height() {
    return ui_manager.get_terminal_height();
}

/**
 * @brief 获取终端尺寸
 */
[[nodiscard]] inline size get_terminal_size() {
    return ui_manager.get_terminal_size();
}

/**
 * @brief 更新终端尺寸
 */
inline void update_terminal_size(int width, int height) {
    ui_manager.update_terminal_size(width, height);
}

namespace utils {

/**
 * @brief 绘制简单消息框
 */
inline void draw_message_box(canvas& cvs, const rect& area, std::string_view title,
                             std::string_view message,
                             const terminal_color& title_fg = terminal_color::default_color(),
                             const terminal_color& title_bg = terminal_color::default_color(),
                             const terminal_color& message_fg = terminal_color::default_color(),
                             const terminal_color& border_fg = terminal_color::default_color()) {
    if (area.is_empty()) return;

    primitives::draw_titled_border(cvs, area, tr(std::string(title)), border_style::rounded,
                                   border_fg, terminal_color::default_color(),
                                   title_fg, title_bg);

    rect content_area = area;
    content_area.x += 2;
    content_area.y += 2;
    content_area.width -= 4;
    content_area.height -= 4;

    if (!content_area.is_empty()) {
        primitives::draw_multiline_text(cvs, content_area, tr_format(std::string(message)), message_fg);
    }
}

/**
 * @brief 绘制简单菜单
 */
inline void draw_menu(canvas& cvs, const point& pos,
                      const std::vector<std::string>& items,
                      int selected_index = 0,
                      const terminal_color& selected_fg = terminal_color::default_color(),
                      const terminal_color& selected_bg = terminal_color::default_color(),
                      const terminal_color& normal_fg = terminal_color::default_color()) {
    int y = pos.y;
    int canvas_width = cvs.width();

    for (size_t i = 0; i < items.size(); ++i) {
        if (y >= cvs.height()) break;

        std::string prefix = (static_cast<int>(i) == selected_index) ? "▶ " : "  ";
        std::string translated_text = tr(items[i]);
        std::string text = prefix + translated_text;

        int max_width = canvas_width - pos.x;
        std::string truncated = text_width::truncate_by_width(text, max_width);

        if (static_cast<int>(i) == selected_index) {
            cvs.draw_text(pos.x, y, truncated, selected_fg, selected_bg);
        } else {
            cvs.draw_text(pos.x, y, truncated, normal_fg);
        }
        ++y;
    }
}

/**
 * @brief 绘制状态栏
 */
inline void draw_status_bar(canvas& cvs, int y, int width, std::string_view text,
                            const terminal_color& fg = terminal_color::default_color(),
                            const terminal_color& bg = terminal_color::default_color()) {
    if (y < 0 || y >= cvs.height()) return;

    int actual_width = (std::min)(width, cvs.width());
    rect status_rect{0, y, actual_width, 1};
    primitives::draw_progress_bar(cvs, status_rect, 1.0f, fg, bg, fg, bg, U' ', U' ');

    std::string translated_text = tr(std::string(text));
    std::string truncated = text_width::truncate_by_width(translated_text, actual_width - 2);
    point text_pos{1, y};
    cvs.draw_text(text_pos, truncated, fg, bg);
}

/**
 * @brief 绘制标题
 */
inline void draw_title(canvas& cvs, int y, int width, std::string_view title,
                       const terminal_color& fg = terminal_color::default_color(),
                       const terminal_color& bg = terminal_color::default_color(),
                       horizontal_align align = horizontal_align::center) {
    if (y < 0 || y >= cvs.height()) return;

    int actual_width = (std::min)(width, cvs.width());
    rect title_rect{0, y, actual_width, 1};
    primitives::draw_aligned_text(cvs, title_rect, tr(std::string(title)), align, vertical_align::top, fg, bg);
}

}

}
}

using terminal_ui = ui::terminal::terminal_ui_manager;
