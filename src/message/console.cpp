/**
 * @file console.cpp
 * @brief 控制台管理类实现
 */

#include "message/console.hpp"
#include <locale.h>

namespace MES {

    console_manager& console_manager::get_instance() {
        static console_manager instance;
        if (!instance.is_init) {
            instance.check_TTY();
            instance.set_console_utf8();
            instance.is_init = true;
        }
        return instance;
    }

    console_manager::console_manager() 
        : now_bg_color(ansi::bg_black)
        , now_color(ansi::white)
    {}

    console_manager::~console_manager() {
        std::cout << ansi::reset;
    }

    std::mutex& console_manager::get_mutex() {
        return mtx_;
    }

    void console_manager::set_console_utf8() {
#if defined(_WIN32) || defined(_WIN64)
        SetConsoleCP(CP_UTF8);
        SetConsoleOutputCP(CP_UTF8);

        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut != INVALID_HANDLE_VALUE) {
            DWORD mode;
            if (GetConsoleMode(hOut, &mode)) {
                SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
            }
        }

        setlocale(LC_ALL, "zh_CN.UTF-8");
#endif
    }

    void console_manager::check_TTY() {
        if (!is_init) {
#if defined(_WIN32) || defined(_WIN64)
            is_TTY = true;
#else
            is_TTY = isatty(STDOUT_FILENO) != 0;
#endif
        }
    }

    bool console_manager::is_TTY_available() const {
        return is_TTY;
    }

    void console_manager::set_color(std::string_view color, bool is_internal) {
        if (!is_internal) std::lock_guard<std::mutex> lock(mtx_);
        std::cout << color;
        now_color = color;
    }

    void console_manager::set_bg_color(std::string_view color, bool is_internal) {
        if (!is_internal) std::lock_guard<std::mutex> lock(mtx_);
        std::cout << color;
        now_bg_color = color;
    }

    void console_manager::clear_screen(bool is_internal) {
        std::cout << ansi::clear_screen;
        set_cursor_pos(0, 0, true);
    }

    void console_manager::set_cursor_pos(int x, int y, bool is_internal) {
        if (!is_internal) std::lock_guard<std::mutex> lock(mtx_);
        std::cout << ansi::cursor_position(x, y);
    }

    void console_manager::move_cursor(int x, int y, bool is_internal) {
        if (!is_internal) std::lock_guard<std::mutex> lock(mtx_);
        std::cout << ansi::cursor_move(x, y);
    }

    void console_manager::cursor_back_to_line_head(bool is_internal) {
        if (!is_internal) std::lock_guard<std::mutex> lock(mtx_);
        std::cout << "\r";
    }

    void console_manager::save_cursor_pos(bool is_internal) {
        if (!is_internal) std::lock_guard<std::mutex> lock(mtx_);
        std::cout << ansi::cursor_save;
    }

    void console_manager::restore_cursor_pos(bool is_internal) {
        if (!is_internal) std::lock_guard<std::mutex> lock(mtx_);
        std::cout << ansi::cursor_restore;
    }

    console_manager& get_console() {
        return console_manager::get_instance();
    }

}  // namespace MES
