#pragma once

/**
 * @file terminal_ui.h
 * @brief 终端UI库标准入口
 *
 * 提供统一的终端UI库入口点，包含初始化、画布管理、终端原始模式控制
 * 不再暴露免费函数包装器，所有操作通过 terminal_ui_manager 类进行
 */

#include "types.h"
#include "color.h"
#include "canvas.h"
#include "primitives.h"
#include "i18n.h"
#include "text_utils.h"
#include "../../message/ansi.hpp"
#include "../../message/console.hpp"
#include <iostream>
#include <string>
#include <string_view>
#include <vector>
#include <functional>
#include <optional>

#ifdef _WIN32
#include <windows.h>
#include <conio.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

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
 * 单例类，提供终端UI库的初始化、配置、全局功能
 * 统一管理终端原始模式、按键读取和画布工厂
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

        query_terminal_size();

        if (config_.clear_screen_on_init) {
            clear_screen();
        }

        initialized_ = true;
    }

    void shutdown() {
        if (initialized_) {
            disable_raw_mode();
            std::cout << ansi::reset;
            std::cout << ansi::cursor_show;
            initialized_ = false;
        }
    }

    [[nodiscard]] bool is_initialized() const { return initialized_; }
    [[nodiscard]] const terminal_config& config() const { return config_; }

    // ---- 终端控制 ----

    void clear_screen() {
        std::cout << ansi::clear_screen;
        std::cout << ansi::cursor_home;
    }

    void hide_cursor() { std::cout << ansi::cursor_hide; }
    void show_cursor() { std::cout << ansi::cursor_show; }

    void set_cursor_position(int x, int y) {
        std::cout << ansi::cursor_position(y + 1, x + 1);
    }

    void set_cursor_position(const point& pos) {
        set_cursor_position(pos.x, pos.y);
    }

    void save_cursor() { std::cout << ansi::cursor_save; }
    void restore_cursor() { std::cout << ansi::cursor_restore; }

    void set_color(const terminal_color& fg,
                   const terminal_color& bg = terminal_color::default_color()) {
        std::cout << fg.to_foreground_ansi();
        if (bg.mode() != color_mode::default_mode) {
            std::cout << bg.to_background_ansi();
        }
    }

    void reset_color() { std::cout << ansi::reset; }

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

    // ---- 画布工厂 ----

    canvas create_canvas(int width, int height) { return canvas(width, height); }
    canvas create_canvas(const size& sz) { return canvas(sz); }

    canvas create_full_screen_canvas() {
        return canvas(get_terminal_width(), get_terminal_height());
    }

    // ---- 终端尺寸 ----

    [[nodiscard]] int get_terminal_width() const { return terminal_width_; }
    [[nodiscard]] int get_terminal_height() const { return terminal_height_; }
    [[nodiscard]] size get_terminal_size() const { return size{terminal_width_, terminal_height_}; }

    void update_terminal_size(int width, int height) {
        terminal_width_ = width;
        terminal_height_ = height;
    }

    void query_terminal_size() {
#ifdef _WIN32
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (h_out != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h_out, &csbi)) {
            terminal_width_ = csbi.srWindow.Right - csbi.srWindow.Left + 1;
            terminal_height_ = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
        }
#else
        struct winsize ws;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
            terminal_width_ = ws.ws_col;
            terminal_height_ = ws.ws_row;
        }
#endif
    }

    bool check_terminal_resize() {
        int old_w = terminal_width_;
        int old_h = terminal_height_;
        query_terminal_size();
        return terminal_width_ != old_w || terminal_height_ != old_h;
    }

    // ---- 终端原始模式（Win32） ----

    /**
     * @brief 启用终端原始模式（禁用回显、行缓冲等）
     * 用于交互式输入场景
     */
    bool enable_raw_mode() {
#ifdef _WIN32
        h_stdin_ = GetStdHandle(STD_INPUT_HANDLE);
        if (h_stdin_ == INVALID_HANDLE_VALUE) return false;

        if (!GetConsoleMode(h_stdin_, &original_console_mode_)) return false;

        DWORD new_mode = original_console_mode_;
        new_mode &= ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT
                       | ENABLE_MOUSE_INPUT | ENABLE_WINDOW_INPUT);
        // 不启用 ENABLE_VIRTUAL_TERMINAL_INPUT，因为 _getch() 使用传统扫描码
        // 启用 VT 输入会导致方向键产生 \x1b[A 序列，与 _getch() 的 0/0xE0 前缀冲突
        return SetConsoleMode(h_stdin_, new_mode) != 0;
#else
        // POSIX raw mode could be added here
        return false;
#endif
    }

    /**
     * @brief 恢复终端原始模式
     */
    void disable_raw_mode() {
#ifdef _WIN32
        if (h_stdin_ != INVALID_HANDLE_VALUE && original_console_mode_ != 0) {
            SetConsoleMode(h_stdin_, original_console_mode_);
            h_stdin_ = INVALID_HANDLE_VALUE;
            original_console_mode_ = 0;
        }
#endif
    }

    /// 无按键
    static constexpr int KEY_NONE = -1;

    /**
     * @brief 检查是否有按键输入
     */
    bool kbhit() const {
#ifdef _WIN32
        if (h_stdin_ == INVALID_HANDLE_VALUE) return false;
        DWORD events = 0;
        if (!GetNumberOfConsoleInputEvents(h_stdin_, &events)) return false;
        return events > 0;
#else
        return false;
#endif
    }

    /**
     * @brief 非阻塞读取一个按键
     * @return 按键码，无按键时返回 KEY_NONE
     */
    int read_key_nowait() {
#ifdef _WIN32
        if (h_stdin_ == INVALID_HANDLE_VALUE) return KEY_NONE;
        INPUT_RECORD rec;
        DWORD read = 0;
        while (PeekConsoleInput(h_stdin_, &rec, 1, &read) && read > 0) {
            // 消费该事件
            ReadConsoleInput(h_stdin_, &rec, 1, &read);
            if (rec.EventType != KEY_EVENT) continue;
            if (!rec.Event.KeyEvent.bKeyDown) continue;
            return translate_key(rec.Event.KeyEvent.uChar.AsciiChar,
                                 rec.Event.KeyEvent.wVirtualScanCode);
        }
        return KEY_NONE;
#else
        return KEY_NONE;
#endif
    }

    /**
     * @brief 读取一个按键（阻塞）
     * @return 按键对应的码点，特殊键用负值或转义序列
     */
    int read_key() {
#ifdef _WIN32
        // 优先使用非阻塞方式读取（兼容渲染循环）
        int key = read_key_nowait();
        if (key != KEY_NONE) return key;
        // 回退到阻塞读取
        INPUT_RECORD rec;
        DWORD read = 0;
        while (true) {
            if (ReadConsoleInput(h_stdin_, &rec, 1, &read) && read > 0) {
                if (rec.EventType != KEY_EVENT) continue;
                if (!rec.Event.KeyEvent.bKeyDown) continue;
                return translate_key(rec.Event.KeyEvent.uChar.AsciiChar,
                                     rec.Event.KeyEvent.wVirtualScanCode);
            }
            return 0;
        }
#else
        return std::cin.get();
#endif
    }

private:
    /**
     * @brief 将 INPUT_RECORD 翻译为内部键码
     */
    static int translate_key(char ascii, WORD scan_code) {
        if (ascii == 0 || ascii == 0xE0) {
            switch (scan_code) {
                case 72: return 0x0100;  // ↑
                case 80: return 0x0101;  // ↓
                case 75: return 0x0102;  // ←
                case 77: return 0x0103;  // →
                case 83: return 0x0104;  // Delete
                case 71: return 0x0105;  // Home
                case 79: return 0x0106;  // End
                case 73: return 0x0107;  // Page Up
                case 81: return 0x0108;  // Page Down
                default: return 0;
            }
        }
        if (ascii == '\r' || ascii == '\b' || ascii == '\t' || ascii == '\n')
            return ascii;
        if (static_cast<unsigned char>(ascii) >= 32)
            return ascii;
        return 0;
    }

private:
    terminal_ui_manager() = default;
    ~terminal_ui_manager() { shutdown(); }
    terminal_ui_manager(const terminal_ui_manager&) = delete;
    terminal_ui_manager& operator=(const terminal_ui_manager&) = delete;

    bool initialized_ = false;
    terminal_config config_;
    int terminal_width_ = 80;
    int terminal_height_ = 24;

#ifdef _WIN32
    HANDLE h_stdin_ = INVALID_HANDLE_VALUE;
    DWORD original_console_mode_ = 0;
#endif
};

namespace utils {

/**
 * @brief 绘制简单消息框
 */
inline void draw_message_box(canvas& cvs, const rect& area, std::string_view title,
                             std::string_view message,
                             const terminal_color& title_fg = colors::opencode::title,
                             const terminal_color& title_bg = colors::opencode::bg,
                             const terminal_color& message_fg = colors::opencode::fg,
                             const terminal_color& border_fg = colors::opencode::border) {
    if (area.is_empty()) return;

    primitives::draw_titled_border(cvs, area, title, border_style::rounded,
                                   border_fg, terminal_color::default_color(),
                                   title_fg, title_bg);

    rect content_area = area;
    content_area.x += 2;
    content_area.y += 2;
    content_area.width -= 4;
    content_area.height -= 4;

    if (!content_area.is_empty()) {
        primitives::draw_multiline_text(cvs, content_area, message, message_fg);
    }
}

/**
 * @brief 绘制简单菜单
 */
inline void draw_menu(canvas& cvs, const point& pos,
                      const std::vector<std::string>& items,
                      int selected_index = 0,
                      const terminal_color& selected_fg = colors::opencode::fg,
                      const terminal_color& selected_bg = colors::opencode::accent,
                      const terminal_color& normal_fg = colors::opencode::fg) {
    int y = pos.y;
    int canvas_width = cvs.width();

    for (size_t i = 0; i < items.size(); ++i) {
        if (y >= cvs.height()) break;

        std::string prefix = (static_cast<int>(i) == selected_index) ? "▶ " : "  ";
        std::string translated_text = tr(items[i]);
        std::string text = prefix + translated_text;

        int max_width = canvas_width - pos.x;
        std::string truncated = text_utils::truncate_utf8(text, max_width);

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
                            const terminal_color& fg = colors::opencode::fg,
                            const terminal_color& bg = colors::opencode::dim) {
    if (y < 0 || y >= cvs.height()) return;

    int actual_width = (std::min)(width, cvs.width());
    rect status_rect{0, y, actual_width, 1};
    cvs.draw_rect(status_rect, U' ', fg, bg, fill_mode::filled);

    std::string translated_text = tr(std::string(text));
    std::string truncated = text_utils::truncate_utf8(translated_text, actual_width - 2);
    cvs.draw_text({1, y}, truncated, fg, bg);
}

/**
 * @brief 绘制标题
 */
inline void draw_title(canvas& cvs, int y, int width, std::string_view title,
                       const terminal_color& fg = colors::opencode::title,
                       const terminal_color& bg = terminal_color::transparent(),
                       horizontal_align align = horizontal_align::center) {
    if (y < 0 || y >= cvs.height()) return;

    int actual_width = (std::min)(width, cvs.width());
    rect title_rect{0, y, actual_width, 1};
    primitives::draw_aligned_text(cvs, title_rect, tr(std::string(title)),
                                  align, vertical_align::top, fg, bg);
}

} // namespace utils

} // namespace terminal
} // namespace ui
